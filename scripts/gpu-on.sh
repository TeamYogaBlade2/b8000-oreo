#!/bin/sh
# 历史工具（2026-11）：在设备上切换 GPU 栈（AOSP swiftshader <-> PVR/MTK）。
# 需要先把本仓库 `device/lenovo/b8000/prebuilt/vendor/` 里的 GPU 库推到
# /data/local/tmp/gpu-blobs/，并把切换前的库备份到 /data/local/tmp/gpu-backup/。
# 注意：本脚本在 Android 运行时直接写 /system（已不符合现行规则，见 FLASH-RULES.md §1），
# 仅作历史参考；正式改动走 TWRP 或整镜像。
# adb shell 执行：启用 GPU（PVR/MTK 全套 + B8000 HWC + in-process allocator）
mount -o remount,rw /system
cp /data/local/tmp/gpu-blobs/libEGL_mtk.so /system/vendor/lib/egl/
cp /data/local/tmp/gpu-blobs/libGLESv2_mtk.so /system/vendor/lib/egl/
cp /data/local/tmp/gpu-blobs/libGLESv1_CM_mtk.so /system/vendor/lib/egl/
rm -f /system/vendor/lib/egl/libEGL_swiftshader.so /system/vendor/lib/egl/libGLESv1_CM_swiftshader.so /system/vendor/lib/egl/libGLESv2_swiftshader.so
cp /data/local/tmp/gpu-backup/gralloc.mt6589.so.disabled /system/vendor/lib/hw/gralloc.mt6589.so
cp /data/local/tmp/gpu-backup/hwcomposer.mt6589.so.disabled /system/vendor/lib/hw/hwcomposer.mt6589.so
chmod 0644 /system/vendor/lib/egl/*.so /system/vendor/lib/hw/gralloc.mt6589.so /system/vendor/lib/hw/hwcomposer.mt6589.so
chmod 0666 /dev/ion
stop gralloc-2-0
sync
