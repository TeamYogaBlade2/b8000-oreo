#!/usr/bin/env python3
"""把 4.4 libhardware.so 的 HAL 搜索路径等长改到私有目录 /data/cam44。

背景（见 b8000-work/docs/CAMERA-PORT.md §8）：4.4 的 libcam.client.so 里
GraphicBufferExtra 通过 hw_get_module("gralloc") 拿 gralloc device，
再用 device->vtable 的扩展函数取 ion fd / MVA 供 ISP 写 preview 帧。
4.4 libhardware 只搜 /vendor/lib/hw、/system/lib/hw、/system/lib，
在 8.1 设备上必然拿到 8.1 的 gralloc.mt6589.so（缺 4.4 需要的扩展），
导致 preview 无帧。

这个补丁把三个前缀全部（等长）改到 /data/cam44，让 hw_get_module
命中我们放在私有目录里的 4.4 gralloc.default.so：

    /vendor/lib/hw  (14) -> /data/cam44/hw (14)
    /system/lib/hw  (14) -> /data/cam44/hw (14)
    /system/lib     (11) -> /data/cam44    (11)

注意：
  * 只改 .rodata 里的字符串，不动任何代码/结构体/重定位，等长替换。
  * 首次会备份成 libhardware.so.orig，可重复执行（幂等）。
  * 依赖：把 4.4 的 gralloc.default.so 放到
    /data/cam44/hw/gralloc.default.so 和 /data/cam44/gralloc.default.so
    （hw_get_module 会按 variant 名拼 <name>.<variant>.so，最后 fallback
    到 <name>.default.so；放两处覆盖两种前缀）。
"""
import argparse
import os
import shutil

OLD = [
    (b"/vendor/lib/hw\x00", b"/data/cam44/hw\x00"),
    (b"/system/lib/hw\x00", b"/data/cam44/hw\x00"),
    (b"/system/lib\x00",    b"/data/cam44\x00"),
]


def patch(path):
    with open(path, "rb") as f:
        data = f.read()

    if all(new in data for _, new in OLD):
        print("already patched")
        return

    for old, new in OLD:
        assert len(old) == len(new), (old, new)
        n = data.count(old)
        if n != 1:
            raise SystemExit(f"expected 1 occurrence of {old!r}, got {n}")
        data = data.replace(old, new, 1)

    if not os.path.exists(path + ".orig"):
        shutil.copy2(path, path + ".orig")
    with open(path, "wb") as f:
        f.write(data)
    print("patched:", path)
    for _, new in OLD:
        print("   ->", new.rstrip(b"\0").decode())


def verify(path):
    with open(path, "rb") as f:
        data = f.read()
    for old, new in OLD:
        print(f"  {old.rstrip(bytes([0])).decode():16} present={old in data}  "
              f"{new.rstrip(bytes([0])).decode():16} present={new in data}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("libhardware", help="path to 4.4 libhardware.so")
    args = ap.parse_args()
    patch(args.libhardware)
    verify(args.libhardware)
