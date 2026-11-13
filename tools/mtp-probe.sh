#!/system/bin/sh
# 一次性的 MTP 探测：尝试 acm,mtp,adb，失败就自动退回 acm,adb。
# 全程 detached 运行，所以 adb 掉线也不会中断恢复逻辑。
K=/sys/class/android_usb/android0
L=/cache/mtptest.log
exec >>$L 2>&1
echo "=== $(date) start mtp probe ==="

# 抓内核日志（legacy gadget 的 bind 错误只会打在 kmsg 里）
( timeout 20 cat /proc/kmsg > /cache/kmsg-mtp.log 2>/dev/null ) &

sleep 1
echo 0 > $K/enable
sleep 1
echo adb > $K/f_ffs/aliases
echo "aliases=[$(cat $K/f_ffs/aliases)]"
echo acm,mtp,adb > $K/functions
echo "functions=[$(cat $K/functions)]"
echo 1 > $K/enable

i=0
while [ $i -lt 8 ]; do
    st=$(cat $K/state 2>/dev/null)
    [ "$st" = "CONFIGURED" ] && break
    sleep 1
    i=$((i+1))
done
st=$(cat $K/state 2>/dev/null)
echo "state=[$st] functions=[$(cat $K/functions)]"

if [ "$st" != "CONFIGURED" ]; then
    echo "FAILED -> restore acm,adb"
    echo 0 > $K/enable
    sleep 1
    echo adb > $K/f_ffs/aliases
    echo acm,adb > $K/functions
    echo 1 > $K/enable
    sleep 2
    stop adbd 2>/dev/null
    sleep 1
    start adbd 2>/dev/null
    sleep 3
    echo "restored state=[$(cat $K/state 2>/dev/null)] functions=[$(cat $K/functions 2>/dev/null)] adbd=[$(pidof adbd)]"
fi
echo "=== done ==="
