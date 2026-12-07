#!/usr/bin/env python3
"""Run one command on the B8000 serial console (/dev/ttyACM0).

The console is a root shell.  We write the command followed by a unique
marker, then read until the marker comes back, so output is unambiguous.

usage: serial.py '<shell command>' [timeout_seconds]
"""
import os
import re
import select
import sys
import termios
import time

DEV = os.environ.get("B8000_SERIAL_DEV", "/dev/ttyACM0")


def run(cmd: str, timeout: float = 20.0) -> str:
    fd = os.open(DEV, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attrs = termios.tcgetattr(fd)
        attrs[0] = 0                      # iflag
        attrs[1] = 0                      # oflag
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[3] = 0                      # lflag: no echo
        attrs[6][termios.VMIN] = 0
        attrs[6][termios.VTIME] = 0
        termios.tcsetattr(fd, termios.TCSANOW, attrs)

        marker = "ZZ%d" % (int(time.time() * 1000) % 1000000)
        payload = "\r\n%s\r\necho %s_DONE_$?\r\n" % (cmd, marker)
        os.write(fd, payload.encode())

        buf = b""
        deadline = time.time() + timeout
        done = re.compile((marker + r"_DONE_(\d+)").encode())
        while time.time() < deadline:
            r, _, _ = select.select([fd], [], [], 0.3)
            if r:
                try:
                    chunk = os.read(fd, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                buf += chunk
                if done.search(buf):
                    break
        text = buf.decode("utf-8", "replace")
        # strip the echoed command line and the marker line
        lines = []
        for ln in text.splitlines():
            if marker in ln:
                continue
            if ln.strip() == cmd.strip():
                continue
            lines.append(ln.rstrip())
        return "\n".join(lines).strip("\n")
    finally:
        os.close(fd)


if __name__ == "__main__":
    c = sys.argv[1]
    t = float(sys.argv[2]) if len(sys.argv) > 2 else 20.0
    print(run(c, t))
