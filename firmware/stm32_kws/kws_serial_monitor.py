#!/usr/bin/env python3
"""
Real-Time Telemetry Monitor & HUD for STM32 B-U585I-IOT02A Voice KWS.
Auto-detects ST-LINK Virtual COM Port and streams real-time VU-meter and inference results.
"""

import sys
import glob
import time
try:
    import serial
except ImportError:
    print("[ERROR] pyserial is not installed. Please run: pip install pyserial")
    sys.exit(1)


def find_stlink_vcp():
    """Find STM32 ST-LINK VCP device node."""
    by_id = glob.glob("/dev/serial/by-id/*STMicroelectronics*") or glob.glob("/dev/serial/by-id/*STLINK*")
    if by_id:
        return by_id[0]
    
    acm_ports = sorted(glob.glob("/dev/ttyACM*"))
    if acm_ports:
        return acm_ports[0]
    
    return None


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else find_stlink_vcp()
    
    if not port:
        print("[INFO] No ST-LINK Virtual COM Port detected.")
        print("       Please plug the STM32 B-U585I-IOT02A Discovery Kit into a USB port on this PC.")
        print("       Scanning every 2 seconds...")
        while not port:
            time.sleep(2.0)
            port = find_stlink_vcp()
        print(f"\n[DETECTED] Board connected at: {port}")

    baud = 115200
    print(f"[CONNECT] Opening serial connection to {port} @ {baud} baud (8N1)...")
    
    try:
        ser = serial.Serial(port, baudrate=baud, timeout=0.1)
    except Exception as e:
        print(f"[ERROR] Failed to open port {port}: {e}")
        sys.exit(1)

    print("[SUCCESS] Serial link established. Streaming telemetry...\n")
    print("-" * 75)

    try:
        while True:
            line = ser.readline()
            if line:
                decoded = line.decode('utf-8', errors='replace').rstrip('\r\n')
                if "[MATCH]" in decoded:
                    # Highlight confident wake-words in bold green
                    print(f"\033[1;32m{decoded}\033[0m")
                elif "[IDLE]" in decoded:
                    # Silence standby in dim gray
                    print(f"\033[90m{decoded}\033[0m")
                elif "[VOICE]" in decoded:
                    # Active speech in cyan
                    print(f"\033[36m{decoded}\033[0m")
                elif "===" in decoded or "[INIT]" in decoded or "[READY]" in decoded:
                    # System headers in yellow
                    print(f"\033[1;33m{decoded}\033[0m")
                else:
                    print(decoded)
    except KeyboardInterrupt:
        print("\n[INFO] Monitor stopped by user.")
    finally:
        ser.close()


if __name__ == "__main__":
    main()
