#!/bin/sh
# 历史工具（2026-11）：在设备上切换 GPU 栈（AOSP swiftshader <-> PVR/MTK）。
# 需要先把本仓库 `device/lenovo/b8000/prebuilt/vendor/` 里的 GPU 库推到
# /data/local/tmp/gpu-blobs/，并把切换前的库备份到 /data/local/tmp/gpu-backup/。
# 注意：本脚本在 Android 运行时直接写 /system（已不符合现行规则，见 FLASH-RULES.md §1），
# 仅作历史参考；正式改动走 TWRP 或整镜像。
mount -o remount,rw /system
rm -f /system/vendor/lib/egl/libEGL_mtk.so /system/vendor/lib/egl/libGLESv2_mtk.so /system/vendor/lib/egl/libGLESv1_CM_mtk.so
cp /data/local/tmp/ss-backup/*.so /system/vendor/lib/egl/
mv /system/vendor/lib/hw/gralloc.mt6589.so /data/local/tmp/gpu-backup/gralloc.active 2>/dev/null
mv /system/vendor/lib/hw/hwcomposer.mt6589.so /data/local/tmp/gpu-backup/hwc.active 2>/dev/null
[ -f /system/bin/surfaceflinger.real ] && cp /system/bin/surfaceflinger.real /system/bin/surfaceflinger
chmod 0644 /system/vendor/lib/egl/*.so; chmod 0755 /system/bin/surfaceflinger
sync
