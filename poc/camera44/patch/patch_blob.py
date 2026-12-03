#!/usr/bin/env python3
"""对原厂 4.4.2 MTK camera HAL 闭包做最小化补丁，尽量减少运行期 hack。

补丁内容：
  1. camera.default.so / libcam_utils.so 里硬编码的
     "/system/lib/libcam_platform.so" → 私有目录里的同名库
     （等长替换，不破坏任何代码对固定长度字符串的假设）。
  2. 所有 .so 加 DT_RUNPATH=$ORIGIN，让 DT_NEEDED 在自身目录里解析，
     从而**不再需要 LD_LIBRARY_PATH**。

用法:
    ./patch_blob.py <closure_dir> [--libdir /data/cam44]

<cclosure_dir> 是 closure.py 抽出来的 62 个 .so 所在目录（原地打补丁，
补丁前会备份成 *.orig）。需要系统里有 patchelf。
"""

import argparse
import os
import shutil
import subprocess
import sys

PLATFORM_OLD = b"/system/lib/libcam_platform.so"  # 31 字节（含结尾 NUL）
PLATFORM_TARGETS = ("camera.default.so", "libcam_utils.so")


def patch_platform_path(path, libdir):
    """把硬编码的 platform 库路径等长替换成私有目录。"""
    with open(path, "rb") as f:
        data = f.read()

    new = os.path.join(libdir, "libcam_platform.so").encode()
    # 等长替换（原来 30 字节字符串，后面紧跟 NUL，替换后保持同样长度）
    if len(new) != len(PLATFORM_OLD):
        sys.exit(f"<libdir>/libcam_platform.so 必须正好 {len(PLATFORM_OLD)} 字节，"
                 f"当前 {len(new)}: {new!r}")

    if PLATFORM_OLD not in data:
        return False
    count = data.count(PLATFORM_OLD)
    if count != 1:
        sys.exit(f"{path}: 期望 1 处 platform 路径，实际 {count}")

    data = data.replace(PLATFORM_OLD, new)
    with open(path, "wb") as f:
        f.write(data)
    return True


def set_runpath(path):
    r = subprocess.run(["patchelf", "--set-rpath", "$ORIGIN", path],
                       capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"patchelf 失败 {path}: {r.stderr.strip()}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("closure")
    ap.add_argument("--libdir", default="/data/cam44",
                    help="设备上放私有 4.4 库的目录（必须 30 字符，默认 /data/cam44）")
    ap.add_argument("--no-runpath", action="store_true",
                    help="只打字符串补丁，不动 DT_RUNPATH")
    args = ap.parse_args()

    d = os.path.abspath(args.closure)
    if not os.path.isdir(d):
        sys.exit(f"not a directory: {d}")
    if shutil.which("patchelf") is None and not args.no_runpath:
        sys.exit("需要 patchelf")

    libs = sorted(f for f in os.listdir(d) if f.endswith(".so"))
    print(f"closure: {d}  ({len(libs)} 个 .so)")

    for name in PLATFORM_TARGETS:
        p = os.path.join(d, name)
        if not os.path.exists(p):
            print(f"  skip {name} (不存在)")
            continue
        if not os.path.exists(p + ".orig"):
            shutil.copy2(p, p + ".orig")
        ch = patch_platform_path(p, args.libdir)
        print(f"  {'PATCH' if ch else 'kEEP '} {name}: platform 路径 → "
              f"{os.path.join(args.libdir, 'libcam_platform.so')}")

    if not args.no_runpath:
        for name in libs:
            p = os.path.join(d, name)
            if not os.path.exists(p + ".orig"):
                shutil.copy2(p, p + ".orig")
            set_runpath(p)
        print(f"  RUNPATH=$ORIGIN 已设置: {len(libs)} 个 .so")

    # 校验：不再有 /system/lib 的 platform 引用；DT_NEEDED 都在本目录
    bad = []
    for name in libs:
        data = open(os.path.join(d, name), "rb").read()
        if PLATFORM_OLD in data:
            bad.append(name)
    if bad:
        sys.exit(f"仍有未补丁的 platform 路径: {bad}")

    needed_missing = {}
    for name in libs:
        out = subprocess.run(["readelf", "-d", os.path.join(d, name)],
                             capture_output=True, text=True).stdout
        for line in out.splitlines():
            if "Shared library:" in line:
                dep = line.split("[", 1)[1].rstrip("]")
                if dep in ("libc.so", "libm.so", "libdl.so", "liblog.so"):
                    continue  # 系统库，故意留在 /system/lib
                if not os.path.exists(os.path.join(d, dep)):
                    needed_missing.setdefault(name, []).append(dep)
    if needed_missing:
        print("  ⚠ 不在本目录的 DT_NEEDED（会走 /system/lib）:")
        for k, v in needed_missing.items():
            print(f"    {k}: {v}")

    print("done.")


if __name__ == "__main__":
    main()
