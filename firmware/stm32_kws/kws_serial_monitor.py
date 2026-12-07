#!/usr/bin/env python3
"""
Real-Time Telemetry Monitor & Interactive HUD for STM32 B-U585I-IOT02A Voice KWS.
Auto-detects ST-LINK Virtual COM Port and streams real-time VU-meter, active backend
([FPGA] vs [CPU ]), and Stage 2 interactive keybindings ('f' toggle, 'p' smoke test, 'q' quit).
"""

import glob
import select
import sys
import time

try:
    import serial
except ImportError:
    print("[ERROR] pyserial is required. Run inside .venv (.venv/bin/python3).", file=sys.stderr)
    sys.exit(1)

try:
    import termios
    import tty
except ImportError:
    termios = None
    tty = None


def find_stlink_vcp():
    """Find STM32 ST-LINK VCP device node."""
    by_id = glob.glob("/dev/serial/by-id/*STMicroelectronics*") or glob.glob("/dev/serial/by-id/*STLINK*")
    if by_id:
        return by_id[0]

    acm_ports = sorted(glob.glob("/dev/ttyACM*"))
    if acm_ports:
        return acm_ports[0]

    return None


def format_line(decoded: str) -> str:
    """Apply ANSI color highlighting to live telemetry lines."""
    styled = decoded.replace("[FPGA]", "\033[1;35m[FPGA]\033[0m")
    if "[MATCH]" in decoded:
        return f"\033[1;32m{styled}\033[0m"
    if "[BACKEND]" in decoded or "[FPGA_PING_PASS]" in decoded or "[STAGE 2" in decoded:
        return f"\033[1;33m{styled}\033[0m"
    if "[FPGA_PING_FAIL]" in decoded or "[ERROR]" in decoded:
        return f"\033[1;31m{styled}\033[0m"
    if "[VOICE]" in decoded:
        return f"\033[36m{styled}\033[0m"
    if "Mode: IDLE" in decoded:
        return f"\033[90m{styled}\033[0m"
    if "===" in decoded or "[INIT]" in decoded or "[READY]" in decoded:
        return f"\033[1;33m{styled}\033[0m"
    return styled


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else find_stlink_vcp()

    if not port:
        print("[INFO] No ST-LINK Virtual COM Port detected.")
        print("       Please plug the STM32 B-U585I-IOT02A Discovery Kit into USB (CN8).")
        print("       Scanning every 2 seconds...")
        while not port:
            time.sleep(2.0)
            port = find_stlink_vcp()
        print(f"\n[DETECTED] Board connected at: {port}")

    baud = 115200
    print(f"[CONNECT] Opening serial connection to {port} @ {baud} baud (8N1)...")

    try:
        ser = serial.Serial(port, baudrate=baud, timeout=0.05)
    except Exception as exc:
        print(f"[ERROR] Failed to open port {port}: {exc}", file=sys.stderr)
        sys.exit(1)

    print("[SUCCESS] Serial link established. Streaming telemetry...")
    if sys.stdin.isatty():
        print("[KEYS] Press 'f' = Toggle [FPGA]<->[CPU] | 'p' = FPGA Smoke Test | 'q'/Ctrl+C = Quit")
    print("-" * 80)

    old_term = None
    is_tty = sys.stdin.isatty() and termios is not None and tty is not None
    if is_tty:
        old_term = termios.tcgetattr(sys.stdin.fileno())
        tty.setcbreak(sys.stdin.fileno())

    try:
        while True:
            if is_tty:
                rlist, _, _ = select.select([sys.stdin], [], [], 0.0)
                if rlist:
                    ch = sys.stdin.read(1)
                    if ch in ("q", "Q", "\x03"):
                        print("\n[INFO] Monitor stopped by user.")
                        break
                    if ch in ("f", "F"):
                        ser.write(b"F")
                        ser.flush()
                    elif ch in ("p", "P"):
                        ser.write(b"P")
                        ser.flush()

            line = ser.readline()
            if line:
                decoded = line.decode("utf-8", errors="replace").rstrip("\r\n")
                if decoded:
                    print(format_line(decoded))
    except KeyboardInterrupt:
        print("\n[INFO] Monitor stopped by user.")
    finally:
        if is_tty and old_term is not None:
            termios.tcsetattr(sys.stdin.fileno(), termios.TCSADRAIN, old_term)
        ser.close()


if __name__ == "__main__":
    main()
