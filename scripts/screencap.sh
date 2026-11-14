#!/bin/sh
# B8000 adb 截图
#
# 注意：`WARNING: linker: ... unused DT entry` 是 stderr，来自 4.4
# PowerVR/gralloc blob，本身无害；不要用 `2>&1` 把它并进 PNG。
# 直接 `screencap -p <file>` 或本脚本的“落盘 + pull”即可。
#
# 这台设备的 adbd shell 走 pty，`adb exec-out screencap -p > x.png`
# 会把二进制流按 tty 规则改写，得到的 PNG 是坏的（file 显示 data）。
# 正确做法：在设备上落盘，再 adb pull。
#
# 用法：
#   scripts/screencap.sh [out.png] [serial]
# 例：
#   scripts/screencap.sh /tmp/b8000.png 192.168.10.189:5555

set -e

OUT=${1:-/tmp/screencap-$(date +%Y%m%d-%H%M%S).png}
SERIAL=${2:-}

if [ -z "$SERIAL" ]; then
    SERIAL=$(adb devices | awk '$2 == "device" { print $1; exit }')
fi
if [ -z "$SERIAL" ]; then
    echo "no adb device" >&2
    exit 1
fi

REMOTE=/data/local/tmp/.screencap.png
adb -s "$SERIAL" shell screencap -p "$REMOTE"
adb -s "$SERIAL" pull "$REMOTE" "$OUT" >/dev/null
adb -s "$SERIAL" shell rm -f "$REMOTE"
echo "$OUT"
