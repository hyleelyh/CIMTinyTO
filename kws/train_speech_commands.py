"""
Quantization-Aware Training (QAT) on Google Speech Commands v2 Dataset.
Trains the 96-byte KWS-SCIM-16 architecture using real human acoustic waveforms
to eliminate the sim-to-real gap, resolve the "STOP" logit depression, and
prevent "GO" / "NO" cross-contamination.

Silicon & Pedagogical Realities:
- Parameter Footprint: Exactly 768 bits (96 bytes) across 3 SCIM macro layers.
  Tile 0 (16x16 = 256 bits), Tile 1 (16x16 = 256 bits), Tile 2 (16x6 = 96 bits).
- Requantization Gain: S_act = 64.0 scales activations to the full 8-bit dynamic range [0, 255]
  matching the physical LFSR SNG comparator.
- Latent Weight Clamping: Clamped to [-1.0, +1.0] after every gradient step to ensure
  high sensitivity and prevent gradient saturation on 1-bit weights.
- Energy Alignment: Real human utterances are centered in the 10,400-sample (650 ms) window
  with temporal jitter (+/- 50 ms) to mimic real-time circular buffer streaming.
"""

import os
import glob
import wave
import json
import torch
import torch.nn as nn
import torch.optim as optim
import numpy as np
from typing import Tuple, List, Dict

from kws.kws_model import KWS_SCIM_16, FixedPointKWSModel
from kws.kws_audio_frontend import extract_mel_filterbank, quantize_spectrogram_to_uint8
from kws.export_kws_weights import export_kws_model_to_json


def read_wav_file(filepath: str) -> np.ndarray:
    """Read a 16-bit mono 16 kHz WAV file and normalize to float32 [-1.0, +1.0]."""
    with wave.open(filepath, 'rb') as w:
        num_frames = w.getnframes()
        frames = w.readframes(num_frames)
        audio = np.frombuffer(frames, dtype=np.int16).astype(np.float32) / 32768.0
        return audio


def extract_energy_centered_window(
    audio: np.ndarray,
    window_samples: int = 10400,
    jitter_samples: int = 800,
    rng: np.random.RandomState = None,
) -> np.ndarray:
    """
    Extract a window of length window_samples centered around the acoustic energy peak,
    with random temporal jitter.
    """
    if len(audio) < 16000:
        audio = np.pad(audio, (0, 16000 - len(audio)))
    elif len(audio) > 16000:
        audio = audio[:16000]

    if rng is None:
        rng = np.random.RandomState()

    # Compute short-term energy envelope
    sq = audio ** 2
    kernel_size = 800  # 50 ms smoothing
    kernel = np.ones(kernel_size, dtype=np.float32) / kernel_size
    env = np.convolve(sq, kernel, mode='same')
    peak_idx = int(np.argmax(env))

    # Center window on peak with jitter
    jitter = rng.randint(-jitter_samples, jitter_samples + 1)
    target_center = peak_idx + jitter

    start = target_center - window_samples // 2
    # Clamp within [0, len(audio) - window_samples]
    max_start = len(audio) - window_samples
    start = max(0, min(max_start, start))

    return audio[start : start + window_samples]


def load_speech_commands_dataset(
    data_dir: str = "data/speech_commands_full",
    class_names: List[str] = None,
    samples_per_class: int = 250,
    seed: int = 42,
) -> Tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """
    Load real audio files, perform energy-centered framing, extract Mel spectrograms,
    and split into train and validation sets.
    """
    if class_names is None:
        class_names = ['silence', 'unknown', 'yes', 'no', 'stop', 'go']

    rng = np.random.RandomState(seed)

    # Class directory mappings
    dir_map = {
        'silence': ['_silence_'],
        'unknown': ['_unknown_', 'up', 'down', 'left', 'right', 'on', 'off'],
        'yes': ['yes'],
        'no': ['no'],
        'stop': ['stop'],
        'go': ['go'],
    }

    train_specs, train_labels = [], []
    val_specs, val_labels = [], []

    print(f"Loading real Speech Commands v2 dataset from {data_dir}...")

    for class_idx, c_name in enumerate(class_names):
        all_files = []
        for subdir in dir_map.get(c_name, [c_name]):
            pattern = os.path.join(data_dir, subdir, "*.wav")
            all_files.extend(glob.glob(pattern))

        rng.shuffle(all_files)
        selected_files = all_files[:samples_per_class]

        num_val = int(len(selected_files) * 0.20)
        val_subset = selected_files[:num_val]
        train_subset = selected_files[num_val:]

        print(f"  Class {class_idx} ({c_name:>7}): {len(train_subset)} train, {len(val_subset)} val files")

        # Process train files
        for fn in train_subset:
            audio = read_wav_file(fn)
            if c_name == 'silence':
                # For silence, extract random 650 ms crop with subtle noise
                start = rng.randint(0, max(1, len(audio) - 10400))
                window = audio[start : start + 10400]
                window = window + rng.normal(0.0, 0.003, size=len(window))
            else:
                window = extract_energy_centered_window(audio, rng=rng)
                # Amplitude scaling augmentation (0.7x to 1.3x)
                scale = rng.uniform(0.7, 1.3)
                window = window * scale
                # Ambient noise augmentation
                window = window + rng.normal(0.0, 0.002, size=len(window))

            spec = extract_mel_filterbank(window)
            u8_spec = quantize_spectrogram_to_uint8(spec)
            train_specs.append(u8_spec)
            train_labels.append(class_idx)

        # Process val files (no random augmentation for deterministic benchmarking)
        for fn in val_subset:
            audio = read_wav_file(fn)
            if c_name == 'silence':
                window = audio[:10400] if len(audio) >= 10400 else np.pad(audio, (0, 10400 - len(audio)))
            else:
                window = extract_energy_centered_window(audio, jitter_samples=0)
            spec = extract_mel_filterbank(window)
            u8_spec = quantize_spectrogram_to_uint8(spec)
            val_specs.append(u8_spec)
            val_labels.append(class_idx)

    # Convert to numpy arrays
    x_train = np.array(train_specs, dtype=np.float32)
    y_train = np.array(train_labels, dtype=np.int64)
    x_val = np.array(val_specs, dtype=np.float32)
    y_val = np.array(val_labels, dtype=np.int64)

    # Shuffle training set
    perm = rng.permutation(len(y_train))
    x_train = x_train[perm]
    y_train = y_train[perm]

    return x_train, y_train, x_val, y_val


def train_speech_commands_model(
    class_names: List[str] = None,
    epochs: int = 40,
    batch_size: int = 32,
    lr: float = 0.01,
    act_gain: float = 64.0,
    export_path: str = "kws/kws_weights_6class.json",
) -> Tuple[KWS_SCIM_16, FixedPointKWSModel, float]:
    """
    Train KWS-SCIM-16 on real Google Speech Commands v2 audio and export to JSON.
    """
    if class_names is None:
        class_names = ['silence', 'unknown', 'yes', 'no', 'stop', 'go']

    num_classes = len(class_names)
    print(f"\n==================================================================")
    print(f"Training KWS-SCIM-16 on Real Speech Commands ({num_classes} Classes: {class_names})")
    print(f"==================================================================")

    x_train_np, y_train_np, x_val_np, y_val_np = load_speech_commands_dataset(
        class_names=class_names, samples_per_class=250, seed=1337
    )

    x_train = torch.tensor(x_train_np)
    y_train = torch.tensor(y_train_np)
    x_val = torch.tensor(x_val_np)
    y_val = torch.tensor(y_val_np)

    print(f"\nTotal Dataset: {len(x_train)} Train, {len(x_val)} Val spectrograms.")

    model = KWS_SCIM_16(num_classes=num_classes, act_gain=act_gain)
    optimizer = optim.Adam(model.parameters(), lr=lr, weight_decay=1e-4)
    criterion = nn.CrossEntropyLoss()

    best_val_acc = 0.0
    best_state_dict = None

    for epoch in range(1, epochs + 1):
        model.train()
        dataset_size = len(x_train)
        perm = torch.randperm(dataset_size)
        running_loss = 0.0
        correct = 0

        for i in range(0, dataset_size, batch_size):
            idx = perm[i : i + batch_size]
            bx, by = x_train[idx], y_train[idx]

            optimizer.zero_grad()
            logits = model(bx)
            loss = criterion(logits, by)
            loss.backward()
            optimizer.step()

            # Latent continuous weight clamping to [-1.0, +1.0]
            with torch.no_grad():
                model.conv1.weight.clamp_(-1.0, 1.0)
                model.conv2.weight.clamp_(-1.0, 1.0)
                model.classifier_weight.clamp_(-1.0, 1.0)

            running_loss += loss.item() * len(by)
            preds = torch.argmax(logits, dim=-1)
            correct += (preds == by).sum().item()

        train_acc = 100.0 * correct / dataset_size

        # Validation evaluation
        model.eval()
        with torch.no_grad():
            val_logits = model(x_val)
            val_preds = torch.argmax(val_logits, dim=-1)
            val_acc = 100.0 * (val_preds == y_val).sum().item() / len(y_val)

        if val_acc > best_val_acc:
            best_val_acc = val_acc
            best_state_dict = {k: v.cpu().clone() for k, v in model.state_dict().items()}

        if epoch % 5 == 0 or epoch == epochs:
            print(f"Epoch {epoch:2d}/{epochs} | Loss: {running_loss/dataset_size:.4f} | Train Acc: {train_acc:5.1f}% | Val Acc: {val_acc:5.1f}% (Best: {best_val_acc:5.1f}%)")

    # Restore best checkpoint
    if best_state_dict is not None:
        model.load_state_dict(best_state_dict)

    # Final per-class evaluation
    model.eval()
    with torch.no_grad():
        val_logits = model(x_val)
        val_preds = torch.argmax(val_logits, dim=-1)
        final_val_acc = 100.0 * (val_preds == y_val).sum().item() / len(y_val)

    print(f"\n==================================================================")
    print(f"Per-Class Validation Performance (Best Checkpoint: {final_val_acc:.1f}%):")
    print(f"==================================================================")
    for c_idx, c_name in enumerate(class_names):
        mask = (y_val == c_idx)
        c_total = mask.sum().item()
        c_correct = (val_preds[mask] == c_idx).sum().item()
        c_acc = 100.0 * c_correct / max(1, c_total)
        c_mean_logits = val_logits[mask].mean(dim=0).cpu().numpy().round(1)
        print(f"Class {c_idx} ({c_name:>7}): {c_acc:5.1f}% ({c_correct}/{c_total}) | Avg Logits: {c_mean_logits.tolist()}")

    # Export to JSON
    export_dict = export_kws_model_to_json(model, export_path, class_names=class_names)
    print(f"\nExported folded weights to {export_path}")

    # Verify parity with fixed-point C model reference
    fixed_model = FixedPointKWSModel(export_dict)
    parity_matches = 0
    total_val = len(x_val_np)
    for i in range(total_val):
        input_spec = x_val_np[i].astype(np.uint8)
        _, fixed_pred, _ = fixed_model.forward(input_spec)
        pt_pred = int(val_preds[i].item())
        if fixed_pred == pt_pred:
            parity_matches += 1

    parity_rate = 100.0 * parity_matches / total_val
    print(f"PyTorch QAT vs. Fixed-Point C Hardware Reference Parity: {parity_rate:.1f}% ({parity_matches}/{total_val} matches)")

    return model, fixed_model, final_val_acc


if __name__ == '__main__':
    train_speech_commands_model(
        class_names=['silence', 'unknown', 'yes', 'no', 'stop', 'go'],
        epochs=40,
        batch_size=32,
        lr=0.01,
        export_path="kws/kws_weights_6class.json"
    )
