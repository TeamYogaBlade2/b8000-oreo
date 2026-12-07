#!/usr/bin/env python3
"""Grab the B8000 framebuffer through adb and write a PNG.

SurfaceFlinger under PowerVR cannot be captured with `screencap`, so read
/dev/graphics/fb0 directly.  The panel is 1280x800, 32bpp, 2 virtual buffers.

usage: fbgrab.py out.png [buffer_index]
"""
import struct
import subprocess
import sys
import zlib

W, H = 1280, 800


def png(path, pixels, w, h):
    raw = b"".join(b"\x00" + pixels[y * w * 4:(y + 1) * w * 4] for y in range(h))

    def chunk(tag, data):
        c = tag + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    out = b"\x89PNG\r\n\x1a\n"
    out += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
    out += chunk(b"IDAT", zlib.compress(raw, 6))
    out += chunk(b"IEND", b"")
    open(path, "wb").write(out)


def main():
    dst = sys.argv[1]
    buf = int(sys.argv[2]) if len(sys.argv) > 2 else None
    need = W * H * 4 * 2
    data = subprocess.run(
        ["adb", "exec-out", "dd if=/dev/graphics/fb0 bs=4096 count=%d 2>/dev/null" % (need // 4096 + 8)],
        capture_output=True, timeout=180).stdout
    if len(data) < need:
        print("short read: %d" % len(data))
        return 1
    if buf is None:
        # pick the buffer with more distinct colours
        best, bestn = 0, -1
        for i in range(2):
            part = data[i * W * H * 4:(i + 1) * W * H * 4]
            n = len(set(part[k:k + 4] for k in range(0, len(part), 4 * 37)))
            if n > bestn:
                best, bestn = i, n
        buf = best
    part = data[buf * W * H * 4:(buf + 1) * W * H * 4]
    # fb0 is BGRA in memory; PNG wants RGBA
    out = bytearray(len(part))
    out[0::4] = part[2::4]
    out[1::4] = part[1::4]
    out[2::4] = part[0::4]
    out[3::4] = part[3::4]
    png(dst, bytes(out), W, H)
    print("wrote %s (buffer %d)" % (dst, buf))
    return 0


if __name__ == "__main__":
    sys.exit(main())
