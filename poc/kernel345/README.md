# kernel345 —— Lenovo 3.4.5 内核构建脚本（历史）

`build-twrp.sh` 是从已删除的 `lenovo_b6000-8000_kernel_source` 原样搬来的，
只用于 Lenovo 2013 年 3.4.5 开源包里的 `kernel/` 树：

- 用 `script -qec` 给 kconfig 分配 pty（3.4 的 `conf` 要求三个标准流都是 tty）；
- 把 `lenovo_b8000-twrp/kernel/twrp-kconfig-overlay` 覆盖进 `.config` 并校验；
- `DIAG_FBCON=1` 时临时打 fbcon 补丁，退出时还原；
- 3.4.5 树没有 HX8896A01 面板驱动，脚本把驱动塞进 NT35521 的编译槽位。

**设备实际使用的是 3.4.67 内核**（`$KERNEL`，`android_kernel_lenovo_b8000-new`），
它用 MTK 自带的 `makeMtk` 编：

```sh
cd $KERNEL
export PATH=$PWD/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.6/bin:$PWD/prebuilts/gcc/linux-x86/arm/arm-eabi-4.6/bin:$PATH
script -qec "./makeMtk -t -o=TARGET_BUILD_VARIANT=user blade10 r k" /dev/null
# 产物：out/target/product/blade10/obj/KERNEL_OBJ/arch/arm/boot/zImage
```

脚本里的 `KERNEL_TREE` 必须指向 `.../kernel`（与 `../mediatek/custom` 同级），
否则 `MTK_ROOT_CUSTOM` 会指错。背景见
`../../docs/archive/misc/LENOVO-SOURCE-NOTES.md` 的 §2、§6、§7。
