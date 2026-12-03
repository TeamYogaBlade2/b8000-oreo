# b8000_lens —— 直接 I2C 控制 VCM 的内核模块（调试用）

用途：绕过 `/dev/FM50AF`，从 `/proc/b8000_lens` 直接读写镜头驱动 IC，
用来判断“镜头到底动没动”“供电/协议是哪一层的问题”。

不刷机、不改 `/system`：编译成 `.ko`，用自带的 `myinsmod` 加载（SELinux 是
Permissive，root 即可）。

## 编译

```sh
KSRC=~/source/android_kernel_lenovo_b8000-new/kernel
KOBJ=~/source/android_kernel_lenovo_b8000-new/out/target/product/blade10/obj/KERNEL_OBJ
CC=~/source/android_kernel_lenovo_b8000-new/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.7/bin/arm-linux-androideabi-

make -C $KSRC M=$PWD O=$KOBJ ARCH=arm CROSS_COMPILE=$CC \
     TARGET_PRODUCT=blade10 PROJECT=blade10 modules
```

`TARGET_PRODUCT/PROJECT` 必须给，否则 MTK 的 `mediatek/build/Makefile` 直接报错。
产物 `b8000_lens.ko`（vermagic `3.4.67 SMP preempt mod_unload ARMv7`）。

`myinsmod` 用 NDK 工具链编：

```sh
NDK=~/source/android-go/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.9/bin/arm-linux-androideabi-gcc
SYS=~/source/android-go/prebuilts/ndk/r13/platforms/android-24/arch-arm
LIBS=~/source/android-go/out/target/product/b8000/system/lib
$NDK -fPIE -pie -O2 -nostdinc -nostdlib -I. -Wl,--dynamic-linker=/system/bin/linker \
     -o myinsmod myinsmod.c $SYS/usr/lib/crtbegin_dynamic.o -L$LIBS -lc -ldl \
     $SYS/usr/lib/crtend_android.o
```

## 加载 / 卸载

```sh
adb push b8000_lens.ko myinsmod /data/local/tmp/
# root 通道（见 device/lenovo/b8000/rootdir/b8000-rootcmd.sh）：
#   /data/local/tmp/myinsmod /data/local/tmp/b8000_lens.ko
#   chmod 666 /proc/b8000_lens
# 卸载：rmmod b8000_lens
```

注意：8.1 自带的 toybox `insmod` 在这个 3.4 内核上会
`failed to load ...: Bad address`（`copy_from_user` EFAULT），必须用 `myinsmod`。

## 命令

```sh
echo status > /proc/b8000_lens          # 适配器/地址
echo scan > /proc/b8000_lens            # 扫 bus1 0x08..0x77（读）
echo r > /proc/b8000_lens               # 读 0x18（FM50AF 板级地址，实际 NACK）
echo "rd2 12" > /proc/b8000_lens        # 读任意地址（12=0x0c）
echo "w 500" > /proc/b8000_lens         # 写 0x18（老格式，等于源码树 FM50AF 的格式）
echo "w2 12 900 3" > /proc/b8000_lens   # 任意地址 + 老格式 + sr
echo "w4 12 900" > /proc/b8000_lens     # 任意地址 + 原厂 4.4 格式 {0xC4|hi2, lo8}
echo "poll18 5 200" > /proc/b8000_lens  # 连续探测 0x18
echo "hold 900 2000" > /proc/b8000_lens # 写一个位置并保持 ms
echo "sweep 0 1023 64 200" > /proc/b8000_lens
echo "seq 0 1023 10 800" > /proc/b8000_lens
echo "pmic 8 2800" > /proc/b8000_lens   # hwPowerOn(LDO id, mV)  —— 8=VGP3(VCAM_AF)
echo "pmicoff 8" > /proc/b8000_lens     # hwPowerDown
echo "gpio 212 1" > /proc/b8000_lens    # mt_set_gpio_out
cat /proc/b8000_lens                    # 最近操作记录（4KB 环形）
```

LDO id 顺序见 `mach/mt_pm_ldo.h`：0 VIO28, 1 VUSB, 4 VEMC_3V3, 5 VEMC_1V8,
6 VGP1(VCAM_D), 7 VGP2(VCAM_IO), 8 VGP3(VCAM_AF), 9 VGP4, 10 VGP5, 11 VGP6。

## 2026-12-01 测出来的结论

- VCM 在 **I2C bus1 0x0c**（`FM50AF.c` probe 里 `client->addr >>= 1`，0x18→0x0c），
  0x0c ACK 且回显写入字节；0x18 不存在。
- 两种写格式（源码树的 `{d>>4, ...}` 和原厂 4.4 反汇编出来的 `{0xC4|hi, lo}`）
  都能 ACK，但**镜片都不动**（截图逐像素对比，DAC 0/256/512/768/1023 全一样）。
- VGP3 等相机 LDO 寄存器都是开的；断/上电、3.0V、开 VGP4/VGP5/VGP6、
  拉 GPIO94/88/212/211 都不改变画面（211/212 会让 sensor 复位，是 sensor 电源脚）。
- 详细记录见 `../../CAMERA-PORT.md` §10。

## 4.4 上能不能用？（2026-12-01 实测：不能）

原厂 4.4 内核 `vermagic` 和 8.1 完全一致（`3.4.67 SMP preempt mod_unload ARMv7`），
`CONFIG_MODULES=y`、`MODULE_UNLOAD=y`、没有模块签名、`modules_disabled=0`，
iovyroot 拿到的 shell `uid=0`、`CapEff=ffffffffffffffff`，但 `init_module`
仍然返回 `EPERM`（SELinux Permissive，`u:r:shell:s0`），**加载不进去**。
4.4 也没有 `/dev/i2c-*`，没有别的注入点。

所以在 4.4 上只能用 `/dev/FM50AF`（内核驱动）或相机 App 观察，不能直接测 DAC。

> 警告：iovyroot 连续跑会让 adb 掉线，实测两次直接把机器搞重启。
> 用它时把要做的所有事写进一个脚本、一次跑完。
