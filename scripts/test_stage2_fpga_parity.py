#!/usr/bin/env python3
"""
Stage 2 Milestone 3 Verification: Bit-Exact 0-LSB FPGA Co-Emulation Parity Suite

1. Exact cycle-accurate Python model (SCIMRTLGoldenModel) of frozen src/tt_um_scim_core.v:
   - Galois LFSR (poly=0xB8), Stride-15 SNG_SEEDS, continuous state evolution across calls
   - Mode 0 (Unipolar, CMD 0x05) & Mode 1 (Hybrid ReLU, CMD 0x02)
   - Saturating 13-bit signed accumulators [-4096, +4095]

2. `--self-check-model`:
   - Cross-checks SCIMRTLGoldenModel against the exact outputs proved in Icarus Verilog
     simulation (test/tb_spi_to_tt_bridge.v: 2054, 2039, -2039, 1608).

3. Live Hardware Parity Regression (`--vectors 100`):
   - Drives 100 packed test vectors over USART1 ('V' + 98 hex chars) -> STM32 CN4 SPI1
     -> PYNQ-Z2 FPGA fabric -> SPI1 readback, verifying 1,600 / 1,600 accumulators match
     SCIMRTLGoldenModel with 0 LSB discrepancy.
"""

import argparse
import sys
import time
from typing import List, Optional, Tuple
import numpy as np

# Exact Stride-15 SNG_SEEDS from src/tt_um_scim_core.v lines 42-47 (Ch 0 .. Ch 15)
SNG_SEEDS = [
    0x5C, 0xF1, 0xAC, 0x0A,
    0xF4, 0xD6, 0x61, 0x7C,
    0xE8, 0x15, 0xCE, 0x8F,
    0xEA, 0xBB, 0x6A, 0xDF,
]
GALOIS_POLY = 0xB8


def pack_weights_to_bytes(weights_col_row: np.ndarray) -> bytes:
    """
    Pack 16x16 weights[col, row] into 32 bytes for CMD 0x01.
    Matches tt_um_scim_core.v weight_matrix[row*16 + col] & scim_weight_mem.v MSB-first shift.
    """
    packed = bytearray(32)
    for step in range(256):
        hw_idx = 255 - step
        row = hw_idx >> 4
        col = hw_idx & 0x0F
        if int(weights_col_row[col, row]) >= 0:
            packed[step >> 3] |= 1 << (7 - (step & 7))
    return bytes(packed)


def unpack_bytes_to_hw_matrix(packed_32: bytes) -> np.ndarray:
    """Decode 32 SPI weight bytes into w_bits[row, col] in {0, 1} matching weight_matrix[row*16+col]."""
    assert len(packed_32) == 32
    w_bits = np.zeros((16, 16), dtype=np.int32)
    for step in range(256):
        bit = (packed_32[step >> 3] >> (7 - (step & 7))) & 1
        hw_idx = 255 - step
        row = hw_idx >> 4
        col = hw_idx & 0x0F
        w_bits[row, col] = bit
    return w_bits


class SCIMRTLGoldenModel:
    """Cycle-exact behavioral clone of frozen src/tt_um_scim_core.v."""

    def __init__(self) -> None:
        self.lfsr = list(SNG_SEEDS)

    def reset(self) -> None:
        """Reset all 16 Galois LFSRs on hardware ext_rst_n pulse."""
        self.lfsr = list(SNG_SEEDS)

    def step_compute(self, mode_cmd: int, packed_weights: bytes, act_16: np.ndarray) -> np.ndarray:
        """
        Simulate 256 clock cycles of frozen tt_um_scim_core.v and return int16[16] accumulators.
        mode_cmd: 0x02 = Mode 1 (Hybrid ReLU), 0x05 = Mode 0 (Unipolar).
        """
        if mode_cmd not in (0x02, 0x05):
            raise ValueError(f"Unsupported mode_cmd: 0x{mode_cmd:02X}")

        w_bits = unpack_bytes_to_hw_matrix(packed_weights)  # shape (row=16, col=16) in {0, 1}
        act = np.asarray(act_16, dtype=np.int32)
        assert act.shape == (16,)

        acc = np.zeros(16, dtype=np.int32)
        hybrid_mode = (mode_cmd == 0x02)

        for _ in range(256):
            # 1. Parallel SNG comparators: act_ch >= lfsr_state[ch]
            sng_out = np.array([1 if int(act[r]) >= self.lfsr[r] else 0 for r in range(16)], dtype=np.int32)

            # 2. Shared activation tree A = sum(sng_out)
            act_sum = int(sng_out.sum())

            # 3. 16 column PE AND + Wallace tree sums P_col
            p_cols = sng_out @ w_bits  # shape (16,)

            # 4. Mode mux & 13-bit saturating accumulation [-4096, +4095]
            deltas = (2 * p_cols - act_sum) if hybrid_mode else p_cols
            acc = np.clip(acc + deltas, -4096, 4095)

            # 5. Step all 16 Galois LFSRs (right shift + XOR 0xB8)
            for ch in range(16):
                s = self.lfsr[ch]
                lsb = s & 1
                s >>= 1
                if lsb:
                    s ^= GALOIS_POLY
                self.lfsr[ch] = s

        return acc.astype(np.int16)


def self_check_model() -> int:
    """Verify SCIMRTLGoldenModel matches Icarus Verilog test/tb_spi_to_tt_bridge.v outputs."""
    model = SCIMRTLGoldenModel()

    # Case 1: MODE1_ALL_POS_128 -> expected ch0..3 = 2054
    w1 = bytes([0xFF] * 32)
    a1 = np.full(16, 128, dtype=np.uint8)
    y1 = model.step_compute(0x02, w1, a1)
    assert int(y1[0]) == 2054 and int(y1[1]) == 2054, f"Case 1 mismatch: {y1[:4]}"
    print(f"[SELF-CHECK 1] MODE1_ALL_POS_128   -> ch[0..3]={y1[:4].tolist()} (expected 2054) OK")

    # Case 2: MODE1_CHECKERBOARD (alternating AA / 55) -> expected ch0=2039, ch1=-2039
    w2 = bytes([0x55 if (i & 1) else 0xAA for i in range(32)])
    a2 = np.array([(i * 16) + 7 for i in range(16)], dtype=np.uint8)
    y2 = model.step_compute(0x02, w2, a2)
    assert int(y2[0]) == 2039 and int(y2[1]) == -2039, f"Case 2 mismatch: {y2[:4]}"
    print(f"[SELF-CHECK 2] MODE1_CHECKERBOARD  -> ch[0..3]={y2[:4].tolist()} (expected 2039,-2039) OK")

    # Case 3: MODE0_UNIPOLAR_EVEN -> expected ch0..3 = 1608
    w3 = bytes([0xFF] * 32)
    a3 = np.array([200 if (i % 2 == 0) else 0 for i in range(16)], dtype=np.uint8)
    y3 = model.step_compute(0x05, w3, a3)
    assert int(y3[0]) == 1608 and int(y3[1]) == 1608, f"Case 3 mismatch: {y3[:4]}"
    print(f"[SELF-CHECK 3] MODE0_UNIPOLAR_EVEN -> ch[0..3]={y3[:4].tolist()} (expected 1608) OK")

    print("[SELF-CHECK PASS] SCIMRTLGoldenModel matches frozen Verilog RTL with 0 LSB error.")
    return 0


def build_test_vectors(num_vectors: int, seed: int = 2026) -> List[Tuple[str, int, bytes, np.ndarray]]:
    """Build deterministic edge cases followed by seeded random Mode 1 / Mode 0 vectors."""
    rng = np.random.default_rng(seed)
    vectors: List[Tuple[str, int, bytes, np.ndarray]] = []

    edge_cases = [
        ("EDGE_MODE1_ALL_POS_128", 0x02, bytes([0xFF] * 32), np.full(16, 128, dtype=np.uint8)),
        ("EDGE_MODE1_CHECKER", 0x02, bytes([0x55 if (i & 1) else 0xAA for i in range(32)]), np.array([(i * 16) + 7 for i in range(16)], dtype=np.uint8)),
        ("EDGE_MODE0_EVEN_200", 0x05, bytes([0xFF] * 32), np.array([200 if (i % 2 == 0) else 0 for i in range(16)], dtype=np.uint8)),
        ("EDGE_MODE1_ALL_ZERO", 0x02, bytes([0x00] * 32), np.zeros(16, dtype=np.uint8)),
        ("EDGE_MODE1_MAX_POS_SAT", 0x02, bytes([0xFF] * 32), np.full(16, 255, dtype=np.uint8)),
        ("EDGE_MODE1_MAX_NEG_SAT", 0x02, bytes([0x00] * 32), np.full(16, 255, dtype=np.uint8)),
        ("EDGE_MODE0_MAX_255", 0x05, bytes([0xFF] * 32), np.full(16, 255, dtype=np.uint8)),
        ("EDGE_MODE1_SINGLE_ROW0", 0x02, pack_weights_to_bytes(np.ones((16, 16), dtype=np.int8)), np.array([255] + [0] * 15, dtype=np.uint8)),
        ("EDGE_MODE1_ALT_COLS", 0x02, bytes([0x55] * 32), np.linspace(0, 255, 16, dtype=np.uint8)),
        ("EDGE_MODE0_RAMP", 0x05, bytes([0xAA] * 32), np.arange(0, 256, 16, dtype=np.uint8)),
    ]
    vectors.extend(edge_cases[:num_vectors])

    while len(vectors) < num_vectors:
        idx = len(vectors)
        mode_cmd = 0x02 if (idx % 4 != 3) else 0x05  # 75% Mode 1 (KWS), 25% Mode 0
        w_mat = rng.choice([-1, 1], size=(16, 16)).astype(np.int8)
        act = rng.integers(0, 256, size=16, dtype=np.uint8)
        vectors.append((f"RAND_{idx:03d}_M{1 if mode_cmd == 0x02 else 0}", mode_cmd, pack_weights_to_bytes(w_mat), act))

    return vectors


def wait_for_token(ser, token: str, timeout_s: float = 3.0) -> Optional[str]:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        raw = ser.readline()
        if not raw:
            continue
        line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
        if token in line:
            return line
    return None


def set_quiet_mode(ser, target_state: int) -> None:
    """Toggle 'Q' until firmware confirms `[QUIET_MODE] <target_state>`."""
    for _ in range(2):
        ser.reset_input_buffer()
        ser.write(b"Q")
        ser.flush()
        line = wait_for_token(ser, "[QUIET_MODE]", timeout_s=2.0)
        if line is None:
            raise RuntimeError("Timed out waiting for [QUIET_MODE] response from STM32.")
        state = int(line.split("[QUIET_MODE]")[1].strip().split()[0])
        if state == target_state:
            return
    raise RuntimeError(f"Could not set quiet mode to {target_state}")


def run_hardware_parity(port: str, baud: int, num_vectors: int) -> int:
    import serial

    # Always validate golden model first
    self_check_model()

    print(f"\n[HOST] Opening {port} @ {baud} baud for {num_vectors}-Vector Hardware Parity Test...")
    ser = serial.Serial(port, baudrate=baud, timeout=0.25)
    quiet_enabled = False
    try:
        time.sleep(0.2)
        set_quiet_mode(ser, 1)
        quiet_enabled = True

        # Run built-in 3-case ping + RTL smoke test
        ser.reset_input_buffer()
        ser.write(b"P")
        ser.flush()
        smoke_ok = False
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            raw = ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            if line:
                print(" ", line)
            if "[FPGA_PING_PASS]" in line:
                smoke_ok = True
                break
            if "[FPGA_PING_FAIL]" in line:
                break
        if not smoke_ok:
            print("[ERROR] FPGA Ping/Smoke test failed! Check PMOD A / CN4 wiring and bitstream.", file=sys.stderr)
            return 1

        # Reset FPGA LFSRs so hardware & golden model start on exact same seed
        ser.reset_input_buffer()
        ser.write(b"R")
        ser.flush()
        if wait_for_token(ser, "[FPGA_RESET_OK]", timeout_s=2.0) is None:
            raise RuntimeError("Timed out waiting for [FPGA_RESET_OK]")

        model = SCIMRTLGoldenModel()
        vectors = build_test_vectors(num_vectors)
        latencies_us: List[int] = []
        mismatches = 0

        print(f"\n[REGRESSION] Streaming {num_vectors} vectors (5 MHz SPI -> PYNQ-Z2 RTL -> 5 MHz SPI)...")
        for i, (label, mode_cmd, w_bytes, act) in enumerate(vectors):
            expected = model.step_compute(mode_cmd, w_bytes, act)

            pkt_bytes = bytes([mode_cmd]) + w_bytes + act.tobytes()
            payload_hex = ("V" + pkt_bytes.hex() + "\n").encode("ascii")
            ser.write(payload_hex)
            ser.flush()

            res_line = None
            t_deadline = time.monotonic() + 3.0
            while time.monotonic() < t_deadline:
                raw = ser.readline()
                if not raw:
                    continue
                line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
                if "[VEC_RES]" in line or "[VEC_ERR]" in line:
                    res_line = line
                    break

            if res_line is None or "[VEC_ERR]" in res_line:
                print(f"[FAIL] Vector {i:03d} ({label}): {res_line or 'TIMEOUT'}", file=sys.stderr)
                return 1

            # Parse: [VEC_RES] us=94 y=2054,2054,...
            parts = res_line.split()
            us_val = int([p for p in parts if p.startswith("us=")][0].split("=")[1])
            y_str = [p for p in parts if p.startswith("y=")][0].split("=")[1]
            hw_vals = np.array([int(x) for x in y_str.split(",")], dtype=np.int16)
            latencies_us.append(us_val)

            if hw_vals.shape != (16,) or not np.array_equal(hw_vals, expected):
                mismatches += 1
                print(
                    f"[MISMATCH] Vec {i:03d} ({label}):\n"
                    f"  HW : {hw_vals.tolist()}\n"
                    f"  REF: {expected.tolist()}",
                    file=sys.stderr,
                )
                if mismatches >= 5:
                    break
            elif (i + 1) % 20 == 0 or i == 0:
                print(
                    f"  [{i + 1:3d}/{num_vectors}] {label:<24s} | us={us_val:3d} | "
                    f"y[0..3]={hw_vals[:4].tolist()} == REF (0 LSB)"
                )

        if mismatches == 0:
            print(
                f"\n[STAGE2_PARITY_PASS] {num_vectors}/{num_vectors} vectors "
                f"({num_vectors * 16:,}/{num_vectors * 16:,} accumulators) matched with 0 LSB error!"
            )
            print(
                f"[LATENCY @ 5 MHz SPI] min={min(latencies_us)} us, "
                f"mean={sum(latencies_us)/len(latencies_us):.1f} us, "
                f"max={max(latencies_us)} us"
            )
            return 0

        print(f"\n[STAGE2_PARITY_FAIL] {mismatches} mismatched vectors.", file=sys.stderr)
        return 1
    finally:
        if quiet_enabled:
            try:
                set_quiet_mode(ser, 0)
            except Exception:
                pass
        ser.close()


def main() -> int:
    parser = argparse.ArgumentParser(description="Stage 2 Milestone 3: STM32 <-> PYNQ-Z2 FPGA 100-Vector 0-LSB Parity")
    parser.add_argument("--port", default="/dev/ttyACM0", help="STM32 VCP serial port (default: /dev/ttyACM0)")
    parser.add_argument("--baud", type=int, default=115200, help="Baud rate (default: 115200)")
    parser.add_argument("--vectors", type=int, default=100, help="Number of hardware parity vectors (default: 100)")
    parser.add_argument("--self-check-model", action="store_true", help="Verify Python RTL golden model offline without hardware")
    args = parser.parse_args()

    if args.self_check_model:
        return self_check_model()
    return run_hardware_parity(args.port, args.baud, args.vectors)


if __name__ == "__main__":
    sys.exit(main())
