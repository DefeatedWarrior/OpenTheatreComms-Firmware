#!/usr/bin/env python3
"""Talk to a board's console from a script: reset it, type commands, save what it prints.

    tools/console.py -p /dev/cu.usbmodem101 --reset "auto" "bench"
    tools/console.py -p PORT --log bringup.log --timeout 120 "all"

Each command is typed once the console prompt shows, and the next one waits for the prompt
to come back (or --timeout seconds). Everything the board prints goes to the screen and,
with --log, to a file, so a bring-up run can be attached to an issue or compared later.

Run it with the ESP-IDF Python (after `. $IDF_PATH/export.sh`), which already has pyserial.
"""
import argparse
import re
import sys
import time

import serial

# A prompt on a line of its own, possibly followed by log lines that raced in after it.
PROMPT = re.compile(rb"(^|\n)(test|pack|base)> ?(\r?\n|$)")


def open_port(port, tries=40):
    # The ESP32-S3's own USB port drops off the bus for a moment on reset.
    for _ in range(tries):
        try:
            s = serial.Serial(port, 115200, timeout=0.05)
            return s
        except (serial.SerialException, OSError):
            time.sleep(0.25)
    sys.exit(f"{port}: cannot open")


def reset(s):
    # The same sequence esptool uses for a hard reset: EN low, then released, boot pin high.
    s.dtr = False
    s.rts = True
    time.sleep(0.1)
    s.rts = False


class Console:
    def __init__(self, port, log):
        self.port = port
        self.s = open_port(port)
        self.log = log
        self.buf = b""

    def pump(self):
        try:
            data = self.s.read(4096)
        except (serial.SerialException, OSError):
            self.s.close()
            self.s = open_port(self.port)
            return
        if data:
            sys.stdout.write(data.decode("utf-8", "replace"))
            sys.stdout.flush()
            if self.log:
                self.log.write(data)
                self.log.flush()
            self.buf = (self.buf + data)[-8192:]

    def wait(self, pattern, timeout):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            self.pump()
            if pattern.search(self.buf):
                self.buf = b""
                return True
        return False

    def type(self, line):
        self.buf = b""
        self.s.write(line.encode() + b"\r\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-p", "--port", required=True)
    ap.add_argument("--reset", action="store_true", help="reset the board first")
    ap.add_argument("--log", help="also write everything to this file")
    ap.add_argument("--timeout", type=float, default=60, help="seconds to wait for each prompt")
    ap.add_argument("--then", type=float, default=0, help="keep reading this many seconds at the end")
    ap.add_argument("commands", nargs="*")
    a = ap.parse_args()

    log = open(a.log, "ab") if a.log else None
    c = Console(a.port, log)
    if a.reset:
        reset(c.s)
        time.sleep(0.5)
    ok = True
    if a.commands:
        # Poke the console until it answers with a prompt (it may still be booting).
        for _ in range(int(a.timeout)):
            c.type("")
            if c.wait(PROMPT, 1):
                break
        else:
            print(f"\n[console.py] no prompt after {a.timeout:.0f} s", file=sys.stderr)
            sys.exit(1)
    for cmd in a.commands:
        c.type(cmd)
        if not c.wait(PROMPT, a.timeout):
            print(f"\n[console.py] '{cmd}' did not finish within {a.timeout:.0f} s", file=sys.stderr)
            ok = False
            break
    end = time.monotonic() + a.then
    while time.monotonic() < end:
        c.pump()
    print()
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
