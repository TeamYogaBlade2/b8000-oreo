#!/bin/sh
# B8000: restore the graphics stack to the pre-experiment baseline.
# Run inside TWRP (adbd is root there) or any root adb shell.
#
# Requires these files pushed to /tmp/restore/ first (设备侧 /tmp，TWRP 的 tmpfs，不是主机路径):
#   libEGL.so                    -> /system/lib/libEGL.so
#   hwcomposer.mt6589.so         -> /system/vendor/lib/hw/hwcomposer.mt6589.so
#   libEGL_swiftshader.so        -> /system/vendor/lib/egl/
#   libGLESv1_CM_swiftshader.so  -> /system/vendor/lib/egl/
#   libGLESv2_swiftshader.so     -> /system/vendor/lib/egl/
#   egl.cfg                      -> /system/vendor/lib/egl/

set -x
SRC=/tmp/restore

# TWRP may not have /system mounted yet
mount /system 2>/dev/null
[ -d /system/lib ] || mount /dev/block/mmcblk0p5 /system 2>/dev/null

mkdir -p /system/lib /system/vendor/lib/egl /system/vendor/lib/hw

# 1) original libEGL (no diagnostics, no loader patch)
cp "$SRC/libEGL.so" /system/lib/libEGL.so
chmod 0644 /system/lib/libEGL.so

# 2) EGL driver dir -> SwiftShader only
rm -f /system/vendor/lib/egl/libEGL_mtk.so \
      /system/vendor/lib/egl/libGLESv1_CM_mtk.so \
      /system/vendor/lib/egl/libGLESv2_mtk.so
cp "$SRC/libEGL_swiftshader.so" \
   "$SRC/libGLESv1_CM_swiftshader.so" \
   "$SRC/libGLESv2_swiftshader.so" \
   "$SRC/egl.cfg" /system/vendor/lib/egl/
chmod 0644 /system/vendor/lib/egl/*.so /system/vendor/lib/egl/egl.cfg

# 3) hw dir: drop MTK gralloc, keep the custom HWC shim
rm -f /system/vendor/lib/hw/gralloc.mt6589.so
cp "$SRC/hwcomposer.mt6589.so" /system/vendor/lib/hw/hwcomposer.mt6589.so
chmod 0644 /system/vendor/lib/hw/hwcomposer.mt6589.so

# 4) SELinux labels (TWRP usually runs with xattrs available)
chcon u:object_r:system_file:s0 /system/lib/libEGL.so 2>/dev/null
chcon u:object_r:system_file:s0 /system/vendor/lib/egl/*.so 2>/dev/null
chcon u:object_r:system_file:s0 /system/vendor/lib/hw/hwcomposer.mt6589.so 2>/dev/null
chcon u:object_r:surfaceflinger_exec:s0 /system/bin/surfaceflinger 2>/dev/null

sync
echo "=== restored ==="
md5sum /system/lib/libEGL.so \
       /system/vendor/lib/hw/hwcomposer.mt6589.so
ls /system/vendor/lib/egl/
ls -Z /system/bin/surfaceflinger 2>/dev/null
echo "expected: libEGL 23f4def263cfad2f5c2ee9d045ee1299 / hwc 0d7bed02bdc41b679dfa631beeca6527"
