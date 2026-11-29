"""
Audio Feature Extraction Frontend for CIMTinyTO Voice Keyword Spotting (KWS).
Extracts 16-channel Mel-filterbank spectrograms matching the 16x16 SCIM array.

Silicon Realities:
- 16 Mel channels maps 1:1 to the 16 activation inputs of the SCIM array.
- Frame length 480 samples (30 ms @ 16 kHz), hop 320 samples (20 ms).
- Hann window reduces spectral leakage at frame boundaries.
- Log-energy normalization projects speech dynamics into 8-bit uint8 [0, 255]
  driving the on-chip Linear Feedback Shift Register (LFSR) SNG bank.
"""

import numpy as np


def hz_to_mel(f_hz: float) -> float:
    """Convert frequency in Hertz to Mel scale."""
    return 2595.0 * np.log10(1.0 + f_hz / 700.0)


def mel_to_hz(mel: float) -> float:
    """Convert Mel scale value back to Hertz."""
    return 700.0 * (10.0 ** (mel / 2595.0) - 1.0)


def create_mel_filterbank(
    num_channels: int = 16,
    n_fft: int = 512,
    sample_rate: int = 16000,
    f_min: float = 50.0,
    f_max: float = 4000.0,
) -> np.ndarray:
    """
    Construct triangular Mel filterbank matrix of shape (num_channels, n_fft // 2 + 1).

    Args:
        num_channels: Number of Mel frequency bands (default: 16 matching SCIM rows).
        n_fft: FFT size (default: 512).
        sample_rate: Sampling frequency in Hz (default: 16000).
        f_min: Lower acoustic cutoff frequency in Hz.
        f_max: Upper acoustic cutoff frequency in Hz (telephone bandwidth formant ceiling).

    Returns:
        np.ndarray of shape (num_channels, 257) with triangular weights.
    """
    num_bins = n_fft // 2 + 1
    mel_min = hz_to_mel(f_min)
    mel_max = hz_to_mel(f_max)

    # num_channels + 2 points to define left, center, right of each triangle
    mel_points = np.linspace(mel_min, mel_max, num_channels + 2)
    hz_points = mel_to_hz(mel_points)
    bin_points = np.floor((n_fft + 1) * hz_points / sample_rate).astype(int)
    bin_points = np.clip(bin_points, 0, num_bins - 1)

    filterbank = np.zeros((num_channels, num_bins), dtype=np.float32)
    for m in range(1, num_channels + 1):
        left = bin_points[m - 1]
        center = bin_points[m]
        right = bin_points[m + 1]

        # Rising slope
        if center > left:
            for k in range(left, center):
                filterbank[m - 1, k] = (k - left) / (center - left)
        # Falling slope
        if right > center:
            for k in range(center, right):
                filterbank[m - 1, k] = (right - k) / (right - center)

    # Normalize area of each triangle to prevent high-frequency energy inflation
    area = np.sum(filterbank, axis=1, keepdims=True)
    area = np.where(area > 0, area, 1.0)
    filterbank = filterbank / area

    return filterbank


def extract_mel_filterbank(
    waveform: np.ndarray,
    sample_rate: int = 16000,
    frame_length: int = 480,
    hop_length: int = 320,
    n_fft: int = 512,
    num_channels: int = 16,
    num_frames: int = 32,
    f_min: float = 50.0,
    f_max: float = 4000.0,
) -> np.ndarray:
    """
    Extract log-energy Mel-filterbank spectrogram of shape (num_channels, num_frames).

    Pipeline:
    1. Framing with Hann window (30 ms duration, 20 ms hop).
    2. Real FFT (512-pt) and power spectral density.
    3. 16-channel Mel triangular filterbank dot product.
    4. Logarithmic compression (dB scale).
    5. Truncate/pad to exact temporal dimension `num_frames`.

    Returns:
        np.ndarray of shape (16, num_frames) with float log energies.
    """
    waveform = np.asarray(waveform, dtype=np.float32)

    # Frame slicing
    total_samples = len(waveform)
    if total_samples < frame_length:
        # Pad with zeros if utterance is too short
        waveform = np.pad(waveform, (0, frame_length - total_samples), mode='constant')
        total_samples = len(waveform)

    num_total_frames = max(1, (total_samples - frame_length) // hop_length + 1)
    frames = np.zeros((num_total_frames, frame_length), dtype=np.float32)
    for t in range(num_total_frames):
        start = t * hop_length
        frames[t] = waveform[start : start + frame_length]

    # Apply Hann window: w(n) = 0.5 - 0.5 * cos(2*pi*n / (N-1))
    hann_window = 0.5 - 0.5 * np.cos(2.0 * np.pi * np.arange(frame_length) / (frame_length - 1))
    windowed_frames = frames * hann_window

    # 512-point Real FFT
    spectrum = np.fft.rfft(windowed_frames, n=n_fft, axis=-1)  # (num_total_frames, 257)
    power_spec = (np.abs(spectrum) ** 2) / float(n_fft)

    # Apply Mel filterbank
    filterbank = create_mel_filterbank(
        num_channels=num_channels,
        n_fft=n_fft,
        sample_rate=sample_rate,
        f_min=f_min,
        f_max=f_max,
    )
    # Shape: (num_total_frames, num_channels)
    mel_energies = np.dot(power_spec, filterbank.T)

    # Log compression: log10(E + eps)
    eps = 1e-6
    log_mel = np.log10(mel_energies + eps)  # (num_total_frames, num_channels)

    # Transpose to (num_channels, num_total_frames)
    spec = log_mel.T

    # Pad or truncate to exact target num_frames
    if spec.shape[1] < num_frames:
        pad_width = num_frames - spec.shape[1]
        spec = np.pad(spec, ((0, 0), (0, pad_width)), mode='constant', constant_values=np.min(spec))
    else:
        spec = spec[:, :num_frames]

    return spec


def quantize_spectrogram_to_uint8(
    log_mel_spec: np.ndarray,
    dyn_range_db: float = 60.0,
    silence_threshold_db: float = -38.0,
) -> np.ndarray:
    """
    Quantize floating-point log-Mel spectrogram to unsigned 8-bit integers [0, 255].
    Matches the input activation registers `a_i` driving the SCIM LFSR comparators.

    Dynamic Range Normalization & Silence Gating:
    - If peak energy is below `silence_threshold_db` relative to full scale,
      the entire frame is gated to 0.
    - Silicon Benefit: When activations are 0 (a_i = 0), the LFSR comparators generate
      zero 1s, Wallace tree toggling ceases, and dynamic switching power drops to 0 W!
    - For active speech, values within `dyn_range_db` of peak are mapped linearly to [0, 255].
    """
    max_val = np.max(log_mel_spec)
    
    # Silence gate: log10 power < -4.5 corresponds to -45 dB
    if max_val < (silence_threshold_db / 10.0):
        return np.zeros_like(log_mel_spec, dtype=np.uint8)

    min_val = max_val - (dyn_range_db / 10.0)  # in log10 domain, 10 dB = 1.0

    normalized = (log_mel_spec - min_val) / (max_val - min_val + 1e-9)
    clamped = np.clip(normalized, 0.0, 1.0)
    uint8_spec = np.round(clamped * 255.0).astype(np.uint8)
    return uint8_spec


def _deterministic_hash(s: str) -> int:
    """Deterministic integer hash independent of Python process hash randomization."""
    h = 0
    for c in s:
        h = (h * 31 + ord(c)) & 0x7FFFFFFF
    return h


def _bandpass_noise(
    rng: np.random.RandomState,
    n_samples: int,
    f_low: float,
    f_high: float,
    sr: int = 16000,
) -> np.ndarray:
    """Generate band-limited noise via spectral masking with smooth cosine rolloff."""
    noise = rng.normal(0.0, 1.0, n_samples)
    freqs = np.fft.rfftfreq(n_samples, d=1.0 / sr)
    spec = np.fft.rfft(noise)
    mask = np.zeros_like(freqs)
    in_band = (freqs >= f_low) & (freqs <= f_high)
    mask[in_band] = 1.0
    spec = spec * mask
    filtered = np.fft.irfft(spec, n=n_samples)
    peak = np.max(np.abs(filtered)) + 1e-9
    return (filtered / peak).astype(np.float32)


def _envelope(n_samples: int, attack: float = 0.15, decay: float = 0.20) -> np.ndarray:
    """Smooth raised-cosine attack and decay envelope to prevent spectral splatter."""
    env = np.ones(n_samples, dtype=np.float32)
    n_att = int(n_samples * attack)
    if n_att > 0:
        env[:n_att] = 0.5 * (1.0 - np.cos(np.pi * np.arange(n_att) / n_att))
    n_dec = int(n_samples * decay)
    if n_dec > 0:
        env[-n_dec:] = 0.5 * (1.0 + np.cos(np.pi * np.arange(n_dec) / n_dec))
    return env


def _formant_track(
    f_start: float,
    f_end: float,
    n_samples: int,
    sr: int = 16000,
    f0: float = 130.0,
) -> np.ndarray:
    """Synthesize glottally-modulated resonant formant chirp."""
    t = np.arange(n_samples, dtype=np.float32) / sr
    dur = max(float(n_samples) / sr, 1e-4)
    f_t = f_start + (f_end - f_start) * (t / dur)
    phase = 2.0 * np.pi * np.cumsum(f_t) / sr
    tone = np.sin(phase)
    # Glottal pitch harmonics modulation (fundamental + 2nd harmonic)
    pitch_mod = 1.0 + 0.25 * np.cos(2.0 * np.pi * f0 * t) + 0.10 * np.cos(4.0 * np.pi * f0 * t)
    return (tone * pitch_mod).astype(np.float32)


def generate_synthetic_audio(
    keyword: str,
    duration_s: float = 1.0,
    sample_rate: int = 16000,
    rng: np.random.RandomState = None,
    active_duration: float = None,
    onset: float = None,
    unknown_variant: int = None,
    formant_jitter: float = 1.0,
) -> np.ndarray:
    """
    Generate realistic multi-formant acoustic utterances for unit testing and bring-up verification.

    Keywords:
    - 'silence': White noise floor (-50 dB).
    - 'yes': Palatal glide /j/ (F1: 300->550, F2: 2200->1800) into /ɛ/ followed by alveolar fricative /s/ (3200-4000 Hz).
    - 'no': Low nasal murmur /n/ (240 Hz) transitioning into falling diphthong /oʊ/ (F1: 380->480, F2: 1250->800).
    - 'stop': Sibilant /s/ (3200-4000 Hz) -> silent closure gap -> alveolar burst /t/ -> back vowel /ɑ/ (F1: 750, F2: 1100).
    - 'go': Voiced velar plosive /g/ (130 Hz + 1450 Hz burst) into diphthong /oʊ/ (F1: 480, F2: 950->780).
    - 'unknown': Conversational human vowel negative mining (/ɑ/, /i/, /u/, /ɛ/, /ɔ/, /æ/, /ʌ/).
    """
    if rng is None:
        rng = np.random.RandomState(_deterministic_hash(keyword))

    total_samples = int(duration_s * sample_rate)
    audio = np.zeros(total_samples, dtype=np.float32)

    if keyword == 'silence':
        return (rng.normal(0.0, 0.005, size=total_samples)).astype(np.float32)

    # Active duration & temporal onset
    if active_duration is None:
        dur_s = 0.40
    else:
        dur_s = active_duration
    n_act = int(dur_s * sample_rate)
    n_act = min(n_act, total_samples)

    if onset is None:
        start_idx = int(0.12 * sample_rate)  # 120 ms onset
    else:
        start_idx = int(onset * sample_rate)
    start_idx = max(0, min(start_idx, total_samples - n_act))

    act_audio = np.zeros(n_act, dtype=np.float32)
    f0 = rng.uniform(115.0, 140.0)
    fj = formant_jitter

    if keyword == 'yes':
        # /j/ (F1=300->550, F2=2200->1800) + /ɛ/ (F1=550, F2=1800) -> /s/ (3200-4000)
        n_vowel = int(n_act * 0.65)
        n_fric = n_act - int(n_act * 0.50)
        
        env_v = _envelope(n_vowel, attack=0.15, decay=0.25)
        f1 = _formant_track(300.0 * fj, 550.0 * fj, n_vowel, sample_rate, f0)
        f2 = _formant_track(2200.0 * fj, 1800.0 * fj, n_vowel, sample_rate, f0)
        vowel = (0.5 * f1 + 0.5 * f2) * env_v
        act_audio[:n_vowel] += vowel

        fric = _bandpass_noise(rng, n_fric, 3200.0, 4000.0, sample_rate)
        env_f = _envelope(n_fric, attack=0.2, decay=0.2)
        act_audio[n_act - n_fric:] += 0.70 * fric * env_f

    elif keyword == 'no':
        # /n/ (240 Hz nasal) -> /oʊ/ (F1: 380->480, F2: 1250->800)
        n_nasal = int(n_act * 0.35)
        f_nasal = _formant_track(240.0 * fj, 260.0 * fj, n_nasal, sample_rate, f0) * _envelope(n_nasal, 0.15, 0.2)
        act_audio[:n_nasal] += 0.50 * f_nasal

        n_vowel = n_act - int(n_act * 0.28)
        env_v = _envelope(n_vowel, attack=0.2, decay=0.2)
        f1 = _formant_track(380.0 * fj, 480.0 * fj, n_vowel, sample_rate, f0)
        f2 = _formant_track(1250.0 * fj, 800.0 * fj, n_vowel, sample_rate, f0)
        act_audio[n_act - n_vowel:] += (0.55 * f1 + 0.45 * f2) * env_v

    elif keyword == 'stop':
        # /s/ (3200-4000) -> silent gap -> burst /t/ -> /ɑ/ (F1: 750, F2: 1100) -> /p/
        n_s = int(n_act * 0.28)
        fric_s = _bandpass_noise(rng, n_s, 3200.0, 4000.0, sample_rate) * _envelope(n_s, 0.2, 0.2)
        act_audio[:n_s] += 0.60 * fric_s

        # Plosive closure gap (0.28 to 0.40) is left silent

        # /t/ burst at 0.40
        t_burst_start = int(n_act * 0.40)
        n_burst = int(n_act * 0.06)
        burst = _bandpass_noise(rng, n_burst, 2000.0, 3600.0, sample_rate) * _envelope(n_burst, 0.1, 0.4)
        act_audio[t_burst_start : t_burst_start + n_burst] += 0.65 * burst

        # /ɑ/ vowel from 0.44 to 0.90
        t_vowel_start = int(n_act * 0.44)
        n_vowel = int(n_act * 0.46)
        env_v = _envelope(n_vowel, attack=0.1, decay=0.2)
        f1 = _formant_track(750.0 * fj, 720.0 * fj, n_vowel, sample_rate, f0)
        f2 = _formant_track(1100.0 * fj, 1150.0 * fj, n_vowel, sample_rate, f0)
        act_audio[t_vowel_start : t_vowel_start + n_vowel] += (0.60 * f1 + 0.40 * f2) * env_v

    elif keyword == 'go':
        # /g/ burst (130 Hz + 1450 Hz) -> /oʊ/ (F1: 480, F2: 950->780)
        n_g = int(n_act * 0.20)
        voice_bar = np.sin(2.0 * np.pi * 130.0 * np.arange(n_g) / sample_rate)
        burst_g = _bandpass_noise(rng, n_g, 1300.0, 1700.0, sample_rate)
        act_audio[:n_g] += (0.45 * voice_bar + 0.55 * burst_g) * _envelope(n_g, 0.1, 0.3)

        n_vowel = n_act - int(n_act * 0.16)
        env_v = _envelope(n_vowel, attack=0.15, decay=0.2)
        f1 = _formant_track(480.0 * fj, 440.0 * fj, n_vowel, sample_rate, f0)
        f2 = _formant_track(950.0 * fj, 780.0 * fj, n_vowel, sample_rate, f0)
        act_audio[n_act - n_vowel:] += (0.55 * f1 + 0.45 * f2) * env_v

    else:
        # Unknown: Conversational vowels (negative mining)
        vowel_configs = [
            (750.0, 1150.0), # AA (/ɑ/ father)
            (280.0, 2300.0), # IY (/i/ see)
            (320.0, 850.0),  # UW (/u/ boot)
            (550.0, 1750.0), # EH (/ɛ/ bed)
            (580.0, 850.0),  # AO (/ɔ/ dog)
            (660.0, 1700.0), # AE (/æ/ cat)
            (720.0, 1200.0), # AH (/ʌ/ cup)
        ]
        if unknown_variant is None:
            v_idx = 0 if rng is None else rng.randint(0, len(vowel_configs))
        else:
            v_idx = unknown_variant % len(vowel_configs)
        
        f1_val, f2_val = vowel_configs[v_idx]
        env_v = _envelope(n_act, attack=0.2, decay=0.25)
        f1 = _formant_track(f1_val * fj, f1_val * fj, n_act, sample_rate, f0)
        f2 = _formant_track(f2_val * fj, f2_val * fj, n_act, sample_rate, f0)
        act_audio += (0.50 * f1 + 0.50 * f2) * env_v

    # Peak normalize active audio to 0.8
    peak = np.max(np.abs(act_audio))
    if peak > 0:
        act_audio = 0.8 * (act_audio / peak)

    audio[start_idx : start_idx + n_act] = act_audio
    noise = rng.normal(0.0, 0.008, size=total_samples).astype(np.float32)
    audio += noise

    return audio.astype(np.float32)
