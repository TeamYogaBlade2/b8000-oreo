#!/bin/sh
# 校验影子 liblog（cam44_compat.so）是否覆盖 crash_dump32 需要的全部 liblog 符号。
# 用法: ./check_logshim.sh <AOSP_ROOT> <cam44_compat.so>
set -e
AOSP=${1:-${ANDROID_BUILD_TOP:?请传入 AOSP 根目录，或先在 AOSP 树里 source build/envsetup.sh}}
SHIM=${2:-$AOSP/out/target/product/b8000/system/lib/liblog.so}
NM=$AOSP/prebuilts/gcc/linux-x86/arm/arm-eabi-4.8/bin/arm-eabi-nm
TMP=$(mktemp -d)
trap 'rm -rf $TMP' EXIT

$NM -D --undefined-only "$AOSP/out/target/product/b8000/system/bin/crash_dump32" \
    | awk '{print $2}' | sort -u > $TMP/need
$NM -D --defined-only "$AOSP/out/target/product/b8000/system/lib/liblog.so" \
    | awk '{print $3}' | sort -u > $TMP/provided_by_real
comm -12 $TMP/need $TMP/provided_by_real > $TMP/required
$NM -D --defined-only "$SHIM" | awk '{print $3}' | sort -u > $TMP/have
comm -23 $TMP/required $TMP/have > $TMP/missing

if [ -s $TMP/missing ]; then
    echo "缺符号（会把 crash_dump32 拖进递归风暴）:"
    cat $TMP/missing
    exit 1
fi
echo "OK: crash_dump32 需要的 $(wc -l < $TMP/required) 个 liblog 符号齐全"
