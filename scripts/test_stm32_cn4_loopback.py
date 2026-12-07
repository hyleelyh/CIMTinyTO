#!/usr/bin/env python3
"""
Host diagnostic script for Pillar 6.2 Stage 2 Milestone 1:
Triggers STM32 B-U585I CN4 Pmod SPI1 1-wire loopback self-test ('T')
or slow PA4/PG7 GPIO multimeter toggle check ('G') over ST-LINK VCP.
"""

import argparse
import sys
import time

try:
    import serial
except ImportError:
    print("ERROR: pyserial is required. Run inside project .venv (.venv/bin/python3).", file=sys.stderr)
    sys.exit(2)


def run_diagnostic(port: str, baud: int, gpio_mode: bool) -> int:
    """Connects to STM32 USART1 VCP, triggers 'T' or 'G', and verifies completion."""
    cmd = b"G" if gpio_mode else b"T"
    timeout_s = 8.0 if gpio_mode else 5.0
    label = "CN4 GPIO Toggle Test ('G')" if gpio_mode else "CN4 SPI1 Loopback Self-Test ('T')"

    print(f"[HOST] Opening {port} @ {baud} baud for {label}...")
    try:
        ser = serial.Serial(port, baudrate=baud, timeout=0.25)
    except serial.SerialException as exc:
        print(f"[ERROR] Failed to open {port}: {exc}", file=sys.stderr)
        return 1

    try:
        time.sleep(0.2)
        ser.reset_input_buffer()
        ser.write(cmd)
        ser.flush()

        deadline = time.monotonic() + timeout_s
        passed = False
        failed = False
        capturing = False

        while time.monotonic() < deadline:
            raw = ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")

            if "[CN4 SPI1 GATE-4 SELF-TEST]" in line or "[CN4 GPIO TOGGLE TEST]" in line:
                capturing = True

            if capturing:
                print(line)

            if "[SELFTEST_PASS]" in line or "[GPIO_TEST_DONE]" in line:
                passed = True
                break
            if "[SELFTEST_FAIL]" in line:
                failed = True
                break

        if passed:
            return 0
        if failed:
            return 1

        print(f"[TIMEOUT] Did not receive completion token within {timeout_s:.1f}s.", file=sys.stderr)
        print("Ensure firmware is flashed (`cd firmware/stm32_kws && make flash`) and try again.", file=sys.stderr)
        return 1
    finally:
        ser.close()


def main() -> int:
    parser = argparse.ArgumentParser(description="STM32 B-U585I CN4 SPI1 & GPIO Stage 2 Milestone 1 Diagnostic")
    parser.add_argument("--port", default="/dev/ttyACM0", help="Serial VCP device (default: /dev/ttyACM0)")
    parser.add_argument("--baud", type=int, default=115200, help="Baud rate (default: 115200)")
    parser.add_argument("--gpio", action="store_true", help="Run slow 0V<->3.3V PA4/PG7 GPIO toggle test ('G') instead of SPI1 loopback ('T')")
    args = parser.parse_args()
    return run_diagnostic(args.port, args.baud, args.gpio)


if __name__ == "__main__":
    sys.exit(main())
