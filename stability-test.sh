#!/bin/bash
# B8000 PVR 长时间稳定性监测
# 每分钟记录一次；每 5 分钟做一轮 UI 负载。
# 输出路径可用 OUT 环境变量指定，默认写到临时文件。
OUT=${OUT:-$(mktemp -t stability-XXXXXX).log}
: > "$OUT"

A() { timeout 20 adb shell "$@" 2>/dev/null | tr -d '\r'; }

echo "=== start $(date +%F' '%H:%M:%S) ===" >> "$OUT"
A 'md5sum /system/lib/libui.so /system/lib/libgui.so /system/lib/libEGL.so' >> "$OUT"

for i in $(seq 1 90); do
    TS=$(date +%H:%M:%S)
    UP=$(A 'cut -d" " -f1 /proc/uptime')
    SS=$(A 'pidof system_server')
    SF=$(A 'pidof surfaceflinger')
    L=$(A 'pidof com.android.launcher')
    if [ -n "$SS" ]; then NFD=$(A "ls /proc/$SS/fd 2>/dev/null | wc -l"); else NFD=NA; fi
    if [ -n "$SF" ]; then SFFD=$(A "ls /proc/$SF/fd 2>/dev/null | wc -l"); else SFFD=NA; fi
    AVAIL=$(A 'grep -E "MemFree|MemTotal" /proc/meminfo' | tr "\n" " ")
    HWC=$(A 'getprop b8000.hwc.stat')
    CRASH=$(A "logcat -d -b crash 2>/dev/null | grep -c 'Fatal signal'")
    echo "$TS up=$UP ss=$SS ss_fd=$NFD sf=$SF sf_fd=$SFFD launcher=$L crash=$CRASH | $HWC | $AVAIL" >> "$OUT"

    # 每 5 分钟一轮负载
    if [ $((i % 5)) -eq 0 ]; then
        echo "$TS --- workload ---" >> "$OUT"
        A 'cmd statusbar expand-notifications' >/dev/null
        sleep 3
        A 'cmd statusbar collapse' >/dev/null
        sleep 2
        A 'input swipe 640 600 640 200 300' >/dev/null
        sleep 2
        A 'input swipe 640 200 640 600 300' >/dev/null
        sleep 2
        A 'am start -n com.android.settings/.Settings' >/dev/null
        sleep 8
        A 'input swipe 640 600 640 200 300' >/dev/null
        sleep 2
        A 'input keyevent KEYCODE_BACK' >/dev/null
        sleep 2
        A 'am start -n com.android.deskclock/.DeskClock' >/dev/null
        sleep 6
        A 'input keyevent KEYCODE_HOME' >/dev/null
        sleep 3
        A 'wm dismiss-keyguard' >/dev/null
    fi

    sleep 55
done
echo "=== end $(date +%F' '%H:%M:%S) ===" >> "$OUT"
