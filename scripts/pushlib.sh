#!/bin/bash
# pushlib.sh <local.so> <device path>
#
# 分块 push 一个 .so 到 /system 并补 SELinux 标签。
# 注意：本脚本在 Android 运行时直接写 /system，只适合临时调试；
# 正式改动请走 TWRP 或整镜像（见 docs/FLASH-RULES.md §1）。
set -e
L="$1"; D="$2"; N=$(basename "$D")
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
split -b 100000 -d -a 3 "$L" "$TMP/c"
adb shell "rm -rf /data/local/tmp/pl; mkdir -p /data/local/tmp/pl" >/dev/null
for f in "$TMP"/*; do
  b=$(basename "$f")
  for t in 1 2 3; do adb push "$f" "/data/local/tmp/pl/$b" >/dev/null 2>&1 && break; sleep 2; done
done
adb shell "cat /data/local/tmp/pl/c* > /data/local/tmp/$N; mount -o rw,remount /system; cp /data/local/tmp/$N $D; chmod 0644 $D; chcon u:object_r:system_file:s0 $D; sync; md5sum $D"
