# 刷机补充说明（MTK 头、fastboot 限制、恢复原厂 boot）

> 本文中的 `$AOSP`/`$DUMP1`/`$WORK` 等变量含义见 [PATHS.md](PATHS.md)。
> 主流程见 `README.md`，硬性规则见 `FLASH-RULES.md`。

## 1. MTK 512 字节头里的名字：boot 用 `ROOTFS`，recovery 用 `RECOVERY`

lk 靠 **MTK 头里的名字**区分 boot / recovery：

| 目标分区 | kernel 头 | ramdisk 头 |
|---|---|---|
| `boot` | `KERNEL` | **`ROOTFS`** |
| `recovery` | `KERNEL` | **`RECOVERY`** |

原厂工厂包里的 `boot.img` ramdisk 头是 `ROOTFS`，`recovery.img` 是 `RECOVERY`。

**名字写错的现象**：lk 把 boot 分区里的镜像当 recovery 处理 →
屏幕停在 Lenovo logo 约 20 秒、然后一闪重启、无限循环，
adb / fastboot 都不出现（看起来像“内核坏了”，其实是头名字错了）。

`b8000-work/scripts/pack-boot.py` 只打 **boot**（固定写 `KERNEL`/`ROOTFS`）；
要打 recovery，用 TWRP 树里的 `twrp/make-mtk-image.sh` 并设
`RAMDISK_NAME=RECOVERY`。

## 2. lk 的 fastboot 很受限

| 操作 | 结果 |
|---|---|
| `fastboot flash recovery <img>` | ❌ `partition 'recovery' not support flash`（raw 类型不让写） |
| `fastboot flash boot <img>` | ❌ 同上 |
| `fastboot flash system <img>` | ✅ 可以（ext4 类型） |
| `fastboot boot <img>` | ❌ 不工作（带/不带 MTK 头都不行） |
| `fastboot reboot recovery` | 等价于普通重启（会回 boot 分区） |

所以 **boot/recovery 只能在 TWRP 里用 `dd` 写裸偏移**（见 `README.md` 的分区表），
或者用 SP Flash Tool。Lenovo 开源包里的 lk 只有 `include/`、`lib/`，
没有 `app/`（fastboot 命令实现不在），改 lk 去支持刷 recovery 不可行。

## 3. 恢复原厂 boot（充电动画 / 自动熄屏）

原厂“充电动画 + 自动熄屏”完全在 **boot 分区**里：
LK 里的静态电池图标 + boot ramdisk 的 `/sbin/healthd`（MTK 定制、静态链接）
与 `/init.charging.rc`。8.1 的 ramdisk 没有 `service charger`，
所以充电模式只有 LK 那个静态图标、不会熄屏。要原厂效果就刷回原厂 boot。

原厂 boot 是工厂包里的 `boot.img`，也可以从 `$DUMP1` 的 `0x2780000`
取 6 MiB（md5 `5bccd01fe54e2aacd430367db27637e1`）。

```sh
# TWRP 里刷原厂 boot（eMMC 物理偏移 0x2180000 / 512 = 68608）
dd if=/sdcard/boot.img of=/dev/block/mmcblk0 bs=512 seek=68608 conv=notrunc
sync
dd if=/dev/block/mmcblk0 bs=512 skip=68608 count=12288 2>/dev/null | md5sum
```

> 原厂 boot + 8.1 system **不能正常开机**（4.4 的 init 会拉起 8.1 的
> `app_process` 导致 bootloop）。它只用来跑充电模式，充完刷回 8.1 的 boot。

## 4. 备份（动手前）

在 TWRP 里把要动的分区原样备份到外置 SD 或 `/data`（注意空间）：

```sh
# recovery（0x2780000 / 512 = 80896，6 MiB）
dd if=/dev/block/mmcblk0 bs=512 skip=80896 count=12288 of=/external_sd/recovery.img
# boot（0x2180000 / 512 = 68608，6 MiB）
dd if=/dev/block/mmcblk0 bs=512 skip=68608 count=12288 of=/external_sd/boot.img
# system（1 GiB）
dd if=/dev/block/mmcblk0p5 of=/external_sd/system.img
```

`/data` 是 FDE 加密分区，raw 备份可原样写回（crypto footer 和密钥都在里面）；
换到 8.1 时 /data 本来就要清空，见 `README.md` §0.2。

## 5. 镜像在哪、和设备的对应关系（2026-12-08 核对）

| 分区 | 本地文件 | 文件大小 | md5（补零/截断到分区大小） | 与设备是否一致 |
|---|---|---|---|---|
| system | `out/target/product/b8000/system.img` | 1 GiB | `fea408185e54bc92289539cc22493ba2` | ✅ 一致（设备 `mmcblk0p5` 回读同 md5） |
| boot | `b8000-work/backups/boot-6M-20261206-gpt-usb.img` | 4,728,832 | `b2119c8b0d4ea76f05ca408acd08508d` | ✅ 一致（`mmcblk0` @ `0x2180000` 回读 6 MiB） |
| recovery | `$SRC/lenovo_b6000-8000_kernel_source/twrp/out/twrp-stockkernel-b8000f.img`（用我们自编译内核 + 最新 TWRP ramdisk 重建；`SLIM=0` + `xz -C crc32`） | 5,795,840 | `5c70d2c06f35bc73c020a6dd2b94dceb` | ✅ 一致（2026-12-08 写入并回读校验） |

说明：

- boot 的 `KERNEL` 段与当前内核 `obj/KERNEL_OBJ/arch/arm/boot/zImage`
  完全一致（`874c2a8e5cacc01e33815e88c5b69c23`）；用当前源码**重新打包**出来的
  `boot.img` 只在 ramdisk 的几个文件上不同：`default.prop`（构建号/日期）、
  `init`、`plat_property_contexts`、`nonplat_property_contexts`、`sbin/charger`。
  也就是说内核与设备树没有变化，差异只是重新编译产生的时间戳/二进制。
- system 是**逐文件一致**：设备 `/system` 与构建目录的 1796 个普通文件
  md5 全部相同。
- 需要让 recovery 也对应一个仓库产物时：用 `$TWRP44`
  （`twrp/build-stockkernel-twrp.sh`）重新构建，按 `README.md` 的 recovery
  偏移写入并回读校验，然后在本文/README 里记录它的 md5。

### 5.1 重建 TWRP（2026-12-08 修正：两个会导致卡 logo 重启的坑）

```sh
cd $SRC/lenovo_b6000-8000_kernel_source
# 内核用自己编的：SRC_ZIMAGE 指向自编译 zImage；不给则从 rec.img 抽原厂内核
SRC_ZIMAGE=$WORK/44/zImage-our4 ./twrp/build-stockkernel-twrp.sh
# 产物：twrp/out/twrp-stockkernel-b8000f.img（脚本现在默认 SLIM=0）
```

两个坑（都表现为“显示第一屏后立刻重启”）：

1. **ramdisk 不能去掉 `/sepolicy`**：原厂内核和自编译内核都开着 SELinux，
   TWRP 的 `init` 加载 policy 失败会执行
   `SELinux: Failed to load policy; rebooting into recovery mode`。
   `SLIM=1` 会删 sepolicy，所以默认已改为 `SLIM=0`。
2. **ramdisk 的 XZ 必须用 CRC32**：`xz` 默认 CRC64，内核的 XZ 解码器不支持，
   解压失败同样重启。脚本固定 `xz -9 -C crc32 -T0`。

写入位置仍是 recovery 的物理偏移 `0x2780000`（`seek=80896`，6 MiB）；
写不满 6 MiB 时要把尾部补零，回读 md5 才能和“镜像补零后的 md5”对上。
