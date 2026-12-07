#!/bin/sh
# 构建摄像头桥的三个产物：
#   camera44_host   原厂 4.4.2 HAL 宿主进程（8.1 libc 进程 + 私有 4.4 库）
#   camera.default.so  8.1 HAL1 proxy（被 camera provider 2.4 加载）
#   cam44_compat.so 兼容层（同时复制成 /data/cam44/liblog.so）
#
# 用法: ./build.sh [AOSP_ROOT]   产物写到 ./out
set -e

AOSP=${1:-${ANDROID_BUILD_TOP:?请传入 AOSP 根目录，或先在 AOSP 树里 source build/envsetup.sh}}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$HERE/out
mkdir -p "$OUT"

NDK_GCC=$AOSP/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.9/bin/arm-linux-androideabi-gcc
SYS=$AOSP/prebuilts/ndk/r13/platforms/android-24/arch-arm
LIBS=$AOSP/out/target/product/b8000/system/lib
EABI_GCC=$AOSP/prebuilts/gcc/linux-x86/arm/arm-eabi-4.8/bin/arm-eabi-gcc

[ -x "$NDK_GCC" ] || { echo "missing $NDK_GCC"; exit 1; }
[ -d "$SYS" ] || { echo "missing $SYS"; exit 1; }
[ -f "$LIBS/libc.so" ] || { echo "missing $LIBS/libc.so (build the system image once)"; exit 1; }

# 兼容层：4.4 HAL 缺少的符号 + 预览窗口 + gralloc/mapper 桥
$EABI_GCC -shared -fPIC -nostdlib -o "$OUT/cam44_compat.so" \
    "$HERE/cam44_compat.c" "$HERE/cam44_preview.c" "$HERE/cam44_logshim.c" \
    "$HERE/gralloc_override.c"

# 宿主进程（PIE，跑在 8.1 bionic 上）
$NDK_GCC -fPIE -pie -O2 -nostdinc -nostdlib -I"$HERE" \
    -Wl,--dynamic-linker=/system/bin/linker \
    -o "$OUT/camera44_host" "$HERE/camera44_host.c" \
    "$SYS/usr/lib/crtbegin_dynamic.o" -L"$LIBS" -lc -ldl \
    "$SYS/usr/lib/crtend_android.o"

# 8.1 HAL1 proxy（provider 的 /system/vendor/lib/hw/camera.default.so）
$NDK_GCC -shared -fPIC -O2 -nostdinc -nostdlib -I"$HERE" \
    -o "$OUT/camera.default.so" "$HERE/camera_proxy.c" \
    "$SYS/usr/lib/crtbegin_so.o" -L"$LIBS" -lc -ldl \
    "$SYS/usr/lib/crtend_so.o"

# 测试工具（可选）：RPC client / proxy 直连测试
$NDK_GCC -fPIE -pie -O2 -nostdinc -nostdlib -I"$HERE" \
    -Wl,--dynamic-linker=/system/bin/linker \
    -o "$OUT/proxy_test" "$HERE/proxy_test.c" \
    "$SYS/usr/lib/crtbegin_dynamic.o" -L"$LIBS" -lc -ldl \
    "$SYS/usr/lib/crtend_android.o"
$NDK_GCC -fPIE -pie -O2 -nostdinc -nostdlib -I"$HERE" \
    -Wl,--dynamic-linker=/system/bin/linker \
    -o "$OUT/camera44_client" "$HERE/camera44_client.c" \
    "$SYS/usr/lib/crtbegin_dynamic.o" -L"$LIBS" -lc -ldl \
    "$SYS/usr/lib/crtend_android.o"

$NDK_GCC -fPIE -pie -O2 -nostdinc -nostdlib -I"$HERE" \
    -Wl,--dynamic-linker=/system/bin/linker \
    -o "$OUT/wnd_test" "$HERE/wnd_test.c" \
    "$SYS/usr/lib/crtbegin_dynamic.o" -L"$LIBS" -lc -ldl \
    "$SYS/usr/lib/crtend_android.o"

$NDK_GCC -fPIE -pie -O2 -nostdinc -nostdlib -I"$HERE" \
    -Wl,--dynamic-linker=/system/bin/linker \
    -o "$OUT/mva_probe" "$HERE/mva_probe.c" \
    "$SYS/usr/lib/crtbegin_dynamic.o" -L"$LIBS" -lc -ldl \
    "$SYS/usr/lib/crtend_android.o"

ls -l "$OUT"
