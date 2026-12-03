#!/system/bin/sh
# 手工启动摄像头桥（调试用，绕过 init）。
# 需要 root（Providers 要注册 HIDL 服务；host 要访问 camera 设备节点）。
#
#   su 0 sh /data/local/tmp/cam44-run.sh
#
# 注意：正式部署靠 init（/vendor/etc/init/camera44-host.rc 等）。

set -x
HALDIR=/data/cam44
LOG=/data/local/tmp

killall camera44_host 2>/dev/null
killall android.hardware.camera.provider@2.4-service 2>/dev/null
sleep 1

# /data/cam44 的权限只需要 socket 可写
[ -d $HALDIR ] || { echo "missing $HALDIR"; exit 1; }

cd $HALDIR || exit 1
LD_LIBRARY_PATH=$HALDIR LD_PRELOAD=$HALDIR/cam44_compat.so \
    ./camera44_host > $LOG/host.log 2>&1 &
sleep 2

# provider 自己会注册 android.hardware.camera.provider@2.4::ICameraProvider/legacy/0
/vendor/bin/hw/android.hardware.camera.provider@2.4-service > $LOG/provider.log 2>&1 &
sleep 2

echo "--- host.log"; tail -5 $LOG/host.log
echo "--- provider.log"; tail -10 $LOG/provider.log
echo "--- cameras"; dumpsys media.camera 2>/dev/null | head -20
