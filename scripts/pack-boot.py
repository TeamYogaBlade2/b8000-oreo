#!/usr/bin/env python3
"""Pack an MTK boot.img in the exact layout this device uses.

Layout (reverse-engineered from the stock image, see backups/README.md):

  0x0000  2048-byte ANDROID! header
  0x0800  512-byte MTK header  (magic 0x58881688, size, "KERNEL")
          zImage
  pad to 2048
          512-byte MTK header  (magic 0x58881688, size, "ROOTFS")
          gzip ramdisk
  pad to 2048

usage: pack-boot.py <kernel_blade10.bin> <ramdisk.img> <out.img>
"""
import struct, sys, os

MAGIC = 0x58881688
PAGE = 2048
KADDR = 0x10008000
RADDR = 0x11000000
SADDR = 0x10f00000
TAGS = 0x10000100
LIMIT = 6 * 1024 * 1024


def pad(b, n=PAGE):
    return b + b"\0" * ((n - len(b) % n) % n)


def mtk_header(payload, name):
    h = bytearray(512)
    struct.pack_into("<II", h, 0, MAGIC, len(payload))
    h[8:8 + len(name)] = name.encode()
    return bytes(h)


def main():
    kbin, rd, out = sys.argv[1], sys.argv[2], sys.argv[3]
    k = open(kbin, "rb").read()
    r = open(rd, "rb").read()

    # kernel_blade10.bin is already "MTK header + zImage"; accept a bare zImage too
    if struct.unpack_from("<I", k, 0)[0] != MAGIC:
        k = mtk_header(k, "KERNEL")
        k += open(kbin, "rb").read()
    if r[:2] != b"\x1f\x8b":
        sys.exit("ramdisk is not gzip")
    if struct.unpack_from("<I", r, 0)[0] == MAGIC:
        sys.exit("ramdisk already has an MTK header")

    img = bytearray()
    hdr = bytearray(PAGE)
    hdr[0:8] = b"ANDROID!"
    struct.pack_into("<IIIIIIIII", hdr, 8,
                     len(k), KADDR, len(r) + 512, RADDR,
                     0, SADDR, TAGS, PAGE, 0)
    img += hdr
    img += k
    img = bytearray(pad(bytes(img)))
    img += mtk_header(r, "ROOTFS") + r
    img = bytearray(pad(bytes(img)))
    if len(img) > LIMIT:
        sys.exit("image %d bytes exceeds %d" % (len(img), LIMIT))
    open(out, "wb").write(img)

    print("kernel payload : %d (mtk hdr + %d)" % (len(k), len(k) - 512))
    print("ramdisk payload: %d + 512 hdr" % len(r))
    print("image size     : %d (limit %d, spare %d)" % (len(img), LIMIT, LIMIT - len(img)))
    print("header check   :", img[:8], "kernel_addr=0x%08x ramdisk_addr=0x%08x tags=0x%08x"
          % (KADDR, RADDR, TAGS))


if __name__ == "__main__":
    main()
