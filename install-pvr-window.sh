#!/bin/sh
# Install the working PVR window-path stack on the B8000 (Android 8.1).
# Verified working: SurfaceFlinger runs on PowerVR SGX544MP EGL, UI displayed,
# no flicker, no crashes.
#
# 注意：本脚本在 Android 运行时直接改 /system，只作历史参考/临时调试用。
# 正式改动请走 TWRP 或整镜像（见 FLASH-RULES.md §1），并同步进 device 树。
#
#   adb root; adb remount
#   adb push b8000-work/blobs/working/* /data/local/tmp/pvrwin/
#   adb push b8000-work/install-pvr-window.sh /data/local/tmp/
#   adb shell sh /data/local/tmp/install-pvr-window.sh
#   adb reboot
#
set -e
D=/data/local/tmp/pvrwin

mount -o remount,rw /system

# --- AOSP-side fixes -------------------------------------------------------
# libui:  gralloc0 allocator/mapper + registerBuffer + usage mask + no failure cache
cp $D/libui.so   /system/lib/libui.so
# libEGL: self-recursion guard + vendor GL entry points via IMGeglGetProcAddress
cp $D/libEGL.so  /system/lib/libEGL.so

# --- vendor side -----------------------------------------------------------
cp $D/gralloc.mt6589.so           /system/vendor/lib/hw/gralloc.mt6589.so
cp $D/hwcomposer.mt6589.so        /system/vendor/lib/hw/hwcomposer.mt6589.so

# PVR EGL (the A820 4.4 blobs; same versions as the device's own)
cp /data/local/tmp/a820/libEGL_mtk.so       /system/vendor/lib/egl/
cp /data/local/tmp/a820/libGLESv1_CM_mtk.so /system/vendor/lib/egl/
cp /data/local/tmp/a820/libGLESv2_mtk.so    /system/vendor/lib/egl/
rm -f /system/vendor/lib/egl/libEGL_swiftshader.so \
      /system/vendor/lib/egl/libGLESv1_CM_swiftshader.so \
      /system/vendor/lib/egl/libGLESv2_swiftshader.so

chmod 0644 /system/lib/libui.so /system/lib/libEGL.so \
           /system/vendor/lib/hw/gralloc.mt6589.so \
           /system/vendor/lib/hw/hwcomposer.mt6589.so \
           /system/vendor/lib/egl/*.so
chcon u:object_r:system_file:s0 /system/lib/libui.so /system/lib/libEGL.so \
      /system/vendor/lib/hw/gralloc.mt6589.so \
      /system/vendor/lib/hw/hwcomposer.mt6589.so /system/vendor/lib/egl/*.so
chcon u:object_r:surfaceflinger_exec:s0 /system/bin/surfaceflinger

# PVR needs these writable before SurfaceFlinger starts
chmod 0666 /dev/ion /dev/pvrsrvkm /dev/pvr_sync

setprop b8000.hwc.force_overlay 0
stop gralloc-2-0

sync
echo "installed; reboot to apply"
