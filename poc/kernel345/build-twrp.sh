#!/bin/bash
#
# 历史脚本（2026-12-08 归档）：只适用于 Lenovo 3.4.5 内核树。
# 设备实际使用的 3.4.67 内核（android_kernel_lenovo_b8000-new）用 makeMtk 编，
# 见 b8000-work/docs/FLASH-RULES.md §7.1。
# 本文件按原样保留；默认路径指向已删除的仓库布局，使用时必须显式给
# KERNEL_TREE、TWRP_OVERLAY，并按需设置 DIAG_FBCON。
#
# Build the kernel with TWRP support enabled (adds devtmpfs/fhandle/configfs).
#
# Design goal: never disturb the stock build.
#
#   * The stock `.config` committed in this repo is used verbatim as the
#     base, so a TWRP kernel differs from the stock kernel only by the
#     entries in ../lenovo_b8000-twrp/kernel/twrp-kconfig-overlay.
#   * MTK's `make mediatek-configs` is NOT used: it rewrites the shared
#     mediatek/config/out/<project>/autoconfig/kconfig and leaves
#     include/config/auto.conf in a state that breaks a following zImage
#     target. Skipping it avoids both problems.
#   * `.config` is backed up and restored on exit, so the next stock
#     build sees exactly the file it expects.
#
# Usage:
#   ./build-twrp.sh [b8000f|b6000] [clean|rebuild]
#
# Output: kernel/arch/arm/boot/zImage
#         (same format as the stock build; loadable by MTK lk/uboot bootm)

set -e

REPO_ROOT=$(cd "$(dirname "$0")" && pwd)
cd "$REPO_ROOT"

TOOLCHAIN=$HOME/android/android-ndk-r9b/toolchains/arm-linux-androideabi-4.6/prebuilt/linux-x86_64/bin
if [ ! -x "$TOOLCHAIN/arm-linux-androideabi-gcc" ]; then
    echo "ERROR: toolchain not found at $TOOLCHAIN"
    exit 1
fi
export PATH=$TOOLCHAIN:$PATH

case "$1" in
    b8000f|b8000) export TARGET_PRODUCT=lenovo89_tb_x10_jb2 ;;
    b6000)         export TARGET_PRODUCT=lenovo89_tb_x8_jb2 ;;
    *) echo "Usage: $0 {b8000f|b6000} [clean|rebuild]"; exit 1 ;;
esac

# KERNEL_TREE selects which source tree to build. The default is this repo's
# kernel/. The 4.4.2 open-source drop ships a substantially newer kernel with
# the same .config (2440 differing source files), and the device in question
# runs a 4.4.2 kernel, so that tree is the right base for it:
#   KERNEL_TREE=$FACTORY_RAW/kernel
KERNEL_TREE=${KERNEL_TREE:-$REPO_ROOT/kernel}
cd "$KERNEL_TREE"
export MTK_ROOT_CUSTOM=../mediatek/custom/

TWRP_OVERLAY=${TWRP_OVERLAY:-$(cd "$REPO_ROOT/.." && pwd)/lenovo_b8000-twrp/kernel/twrp-kconfig-overlay}

if [ ! -f "$TWRP_OVERLAY" ]; then
    echo "ERROR: missing $TWRP_OVERLAY" >&2
    exit 1
fi

# --- snapshot the stock .config so a TWRP build never clobbers it -------
BACKUP=
if [ -f .config ]; then
    BACKUP=.config.twrp-backup
    cp -p .config "$BACKUP"
fi
restore_config() {
    if [ -n "$BACKUP" ] && [ -f "$BACKUP" ]; then
        cp -p "$BACKUP" .config
        rm -f "$BACKUP"
    fi
}
trap restore_config EXIT INT TERM

case "$2" in
    clean)   make distclean; exit 0 ;;
    rebuild) make distclean ;;
esac

# --- optional: put the kernel log on the panel (DIAG_FBCON=1) ----------
# Nothing else works for bring-up on this device: there is no serial header
# in use and ram_console is not readable from a stock Android boot.  With VT
# + framebuffer console and console=tty0 appended to the bootloader command
# line, printk goes straight to the panel.
#
# Two source edits are needed and both are temporary:
#   * MTK's mediatek/kernel/drivers/video/font_8x16.c defines a
#     font_vga_8x16 that collides with the one fbcon pulls in; rename it and
#     its single user, mtkfb_console.c.
#   * MTK widened fb_ops.fb_open/fb_release with a leading struct file *, so
#     the stock fbcon call sites do not compile.
FBCON_FILES="kernel/drivers/video/console/fbcon.c
mediatek/kernel/drivers/video/font_8x16.c
mediatek/kernel/drivers/video/mtkfb_console.c"
restore_patches() {
    for f in $FBCON_FILES; do
        [ -f "$f.twrp-orig" ] && mv -f "$f.twrp-orig" "$f"
    done
}
if [ "$DIAG_FBCON" = "1" ]; then
    for f in $FBCON_FILES; do cp -p "$f" "$f.twrp-orig"; done
    trap 'restore_config; restore_patches' EXIT INT TERM
    sed -i -e 's/info->fbops->fb_open(info, 0)/info->fbops->fb_open(NULL, info, 0)/g' \
           -e 's/oldinfo->fbops->fb_release(oldinfo, 0)/oldinfo->fbops->fb_release(NULL, oldinfo, 0)/g' \
           -e 's/newinfo->fbops->fb_release(newinfo, 0)/newinfo->fbops->fb_release(NULL, newinfo, 0)/g' \
           -e 's/info->fbops->fb_release(info, 0)/info->fbops->fb_release(NULL, info, 0)/g' \
           kernel/drivers/video/console/fbcon.c
    sed -i 's/\bfont_vga_8x16\b/mtk_font_vga_8x16/g' \
           mediatek/kernel/drivers/video/font_8x16.c \
           mediatek/kernel/drivers/video/mtkfb_console.c
    sed -i 's|^#define MFC_FONT .*|extern const struct font_desc mtk_font_vga_8x16;\n#define MFC_FONT            mtk_font_vga_8x16|' \
           mediatek/kernel/drivers/video/mtkfb_console.c
    echo "[TWRP] diagnostic: fbcon patches applied (reverted on exit)"
fi

# --- add the HX8896A01 panel driver to this build ----------------------
# The bootloader passes lcm=1-cm_hx8896a01_dsi_vdo and disp_drv.c resolves
# that with strcmp() against LCM_DRIVER.name, so the kernel needs a driver
# whose .name is exactly that.  This tree only ships NT35521_N070ICN_GB1_V1.
#
# Adding a driver as a new file does not work: the object list for
# mediatek/custom/out/<project>/kernel/lcm/ comes from a cached wildcard in
# mediatek/build/kernel/common.mk (all-modules-src-or-makefile), and the
# directory has no Makefile of its own, so kbuild reports "no rule to make
# target" for anything new.
#
# Instead, reuse the slot the build already compiles: overwrite the generated
# copy of NT35521_N070ICN_GB1_V1.c with our driver, keeping its exported
# symbol name.  Only the .name field and the parameters change, which is all
# the lcm= lookup and the DSI timing need.  The tracked source under
# custom/common/ is left untouched.
LCM_NAME=cm_hx8896a01_dsi_vdo
LCM_COMMON=../mediatek/custom/common/kernel/lcm
LCM_OUT=../mediatek/custom/out/$TARGET_PRODUCT/kernel/lcm
LCM_SLOT=NT35521_N070ICN_GB1_V1
if [ -d "$LCM_OUT" ] && [ -f "$LCM_COMMON/$LCM_NAME/$LCM_NAME.c" ]; then
    sed -e "s/cm_hx8896a01_dsi_vdo_lcm_drv/nt35521_n070icn_gb1_v1_lcm_drv/g" \
        "$LCM_COMMON/$LCM_NAME/$LCM_NAME.c" > "$LCM_OUT/$LCM_SLOT.c"
    cp -f "$LCM_COMMON/mt65xx_lcm_list.c" "$LCM_OUT/mt65xx_lcm_list.c"
    # drop any obj-y line from an earlier run of this script
    sed -i '/^obj-y += .*cm_hx8896a01_dsi_vdo\.o$/d' \
        "$(dirname "$LCM_OUT")/Makefile"
    grep -q "nt35521_n070icn_gb1_v1_lcm_drv" "$LCM_OUT/$LCM_SLOT.c" \
        || { echo "ERROR: panel driver staging failed" >&2; exit 1; }
    echo "[TWRP] panel: $LCM_NAME staged over the $LCM_SLOT slot"
else
    echo "[TWRP] panel: $LCM_NAME not staged (LCM_OUT=$LCM_OUT)"
fi

# --- overlay the TWRP entries onto the stock .config --------------------
# "CONFIG_X=<value>"        -> set it
# "# CONFIG_X is not set"   -> explicitly disable it
# missing                   -> appended at the end
python3 - "$TWRP_OVERLAY" .config <<'PY'
import sys, re

overlay_file, config_file = sys.argv[1], sys.argv[2]

sets, unsets = {}, []
for line in open(overlay_file):
    s = line.strip()
    m = re.match(r'^(CONFIG_[A-Za-z0-9_]+)=(.*)$', s)
    if m:
        sets[m.group(1)] = m.group(2)
        continue
    m = re.match(r'^#\s+(CONFIG_[A-Za-z0-9_]+)\s+is not set$', s)
    if m:
        unsets.append(m.group(1))

lines = open(config_file).read().split("\n")
out, seen = [], set()
for l in lines:
    s = l.strip()
    mc = re.match(r'^#\s+(CONFIG_[A-Za-z0-9_]+)\s+is not set$', s)
    mp = re.match(r'^(CONFIG_[A-Za-z0-9_]+)=(.*)$', s)
    key = mc.group(1) if mc else (mp.group(1) if mp else None)
    if key and key in sets:
        out.append("%s=%s" % (key, sets[key]))
        seen.add(key)
    elif key and key in unsets:
        out.append("# %s is not set" % key)
        seen.add(key)
    else:
        out.append(l)

for k, v in sets.items():
    if k not in seen:
        out.append("%s=%s" % (k, v))
for k in unsets:
    if k not in seen:
        out.append("# %s is not set" % k)

open(config_file, "w").write("\n".join(out))
print("[TWRP] overlaid %d set / %d unset entries onto %s"
      % (len(sets), len(unsets), config_file))
PY

# --- verify the overlay actually took effect ---------------------------
MISSING=0
# Only boolean entries can be checked this way; string/int options such as
# CONFIG_CMDLINE="..." would never match "SYM=y".
while read -r sym; do
    grep -qx "$sym=y" .config || { echo "ERROR: $sym not set" >&2; MISSING=1; }
done < <(grep -oE '^CONFIG_[A-Za-z0-9_]+=y$' "$TWRP_OVERLAY" | sed 's/=y$//')
while read -r sym; do
    grep -qx "# $sym is not set" .config || { echo "ERROR: $sym not disabled" >&2; MISSING=1; }
done < <(grep -oE '^#\s+(CONFIG_[A-Za-z0-9_]+)\s+is not set' "$TWRP_OVERLAY" | grep -oE 'CONFIG_[A-Za-z0-9_]+')
[ "$MISSING" -eq 0 ] || exit 1
echo "[TWRP] overlay verified"

# --- build -------------------------------------------------------------
# NOTE: this 3.4 kconfig requires stdin/stdout/stderr to all be ttys
# (scripts/kconfig/conf.c: check_stdin), otherwise `silentoldconfig` aborts
# whenever .config changed. `script -qec` allocates a pty so the build is
# non-interactive while kconfig is happy; every prompt falls back to its
# default, which is correct here because the overlay already sets the TWRP
# symbols explicitly and everything else keeps the stock value.
script -qec "make -j$(nproc) zImage modules" /dev/null < /dev/null

echo "**** Done: kernel/arch/arm/boot/zImage (TWRP build) ****"
echo "**** Stock .config restored ****"
