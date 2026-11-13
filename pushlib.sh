#!/bin/bash
# pushlib.sh <local.so> <device path>
set -e
L="$1"; D="$2"; N=$(basename "$D")
rm -rf /tmp/pl && mkdir -p /tmp/pl
split -b 100000 -d -a 3 "$L" /tmp/pl/c
adb shell "rm -rf /data/local/tmp/pl; mkdir -p /data/local/tmp/pl" >/dev/null
for f in /tmp/pl/*; do
  b=$(basename "$f")
  for t in 1 2 3; do adb push "$f" "/data/local/tmp/pl/$b" >/dev/null 2>&1 && break; sleep 2; done
done
adb shell "cat /data/local/tmp/pl/c* > /data/local/tmp/$N; mount -o rw,remount /system; cp /data/local/tmp/$N $D; chmod 0644 $D; chcon u:object_r:system_file:s0 $D; sync; md5sum $D"
