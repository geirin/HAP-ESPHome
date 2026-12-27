#!/usr/bin/env python3
"""Serial log from the XIAO over USB that survives resets.

The ESP32-C3/C6 USB port disappears on every restart. This keeps reconnecting, strips the
ANSI colour codes and writes the log to the screen and to a file. Stop with Ctrl+C.

    python3 tools/serial-log.py [port] [-o boot.log]

Without a port it uses the first /dev/cu.usbmodem* it finds. Needs pyserial
(installed together with esptool).
"""
import argparse
import glob
import re
import sys
import time

import serial

ANSI = re.compile(rb"\x1b\[[0-9;]*m")


def find_port(wanted):
    if wanted:
        return wanted if glob.glob(wanted) else None
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    return ports[0] if ports else None


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("port", nargs="?", help="serial port (default: first /dev/cu.usbmodem*)")
    parser.add_argument("-o", "--output", default="serial.log", help="log file (default: serial.log)")
    args = parser.parse_args()

    with open(args.output, "ab") as log:
        waiting = False
        while True:
            port = find_port(args.port)
            if not port:
                if not waiting:
                    print("--- waiting for the port ---", file=sys.stderr)
                    waiting = True
                time.sleep(0.1)
                continue
            try:
                with serial.Serial(port, 115200, timeout=0.2) as ser:
                    print(f"--- connected to {port} ---", file=sys.stderr)
                    waiting = False
                    while True:
                        line = ser.readline()
                        if line:
                            line = ANSI.sub(b"", line)
                            sys.stdout.buffer.write(line)
                            sys.stdout.buffer.flush()
                            log.write(line)
                            log.flush()
            except (serial.SerialException, OSError):
                print("--- port lost, reconnecting ---", file=sys.stderr)
                time.sleep(0.1)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\n--- stopped ---", file=sys.stderr)
