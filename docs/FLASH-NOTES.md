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
