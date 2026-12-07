# 刷机手册（规则 · 分区 · 镜像）

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [PATHS.md](PATHS.md)。
> 逐步操作（传输、写入、验证）在 `../README.md` 的「刷机」一节；
> 本文是硬性规则、分区偏移、传输细节、MTK 头和镜像来源。

## 1. 硬性规则

1. **禁止在 Android 运行时写 `/dev/block/mmcblk0p5`（system）或 `mmcblk0`
   的 boot/recovery 区域**。包括 `adb shell dd`、`adb root` 后的
   `su 0 dd`、`b8000_rootcmd`、任何 app/init 服务/脚本。
   原因：运行时 p5 正被挂载为 `/system`，`/system/bin/*`、`.so`、`sh`、
   `adbd` 都在用它；在线覆盖后内存映射与磁盘内容不一致，动态链接器会
   立刻加载失败，`adb shell`、`system_server` 一起崩；写一半掉电/重启会
   留下半截 system，只能进 TWRP 重刷。
   （唯一的例外是 recovery 分区本身已经损坏、TWRP 起不来的救砖场景；
   2026-12-08 用过一次，写完立即回读校验。）
2. **只能进 TWRP 刷**：`adb reboot recovery`；或关机后按住 Vol+（Vol- 也行）
   再按电源键。
3. **每次写完都要回读 md5 校验**；传输阶段也要校验（断流会留下半截文件，
   `adb push` 报成功 ≠ 内容完整）。
4. **刷完清理设备上的临时脚本**，尤其 `/data/local/tmp/rootcmd.sh`：
   `b8000_rootcmd` 每次开机都会执行它一次；不要把 `dd` + `reboot` 留在里面。

> TWRP 里 `adb shell` 有时是 uid 2000(shell) 而不是 root；用 TWRP 的
> **Advanced → Terminal**（一定是 root）执行 `dd`，或确认 `adb shell id`
> 是 `uid=0` 再写。

## 2. 分区与偏移（B8000-F）

| 分区 | 位置 | 备注 |
|---|---|---|
| system | `/dev/block/mmcblk0p5` | 1 GiB ext4，整镜像写 |
| boot | `mmcblk0` @ `0x2180000`（`seek=68608`，512 B 扇区） | 6 MiB 裸区域 |
| recovery | `mmcblk0` @ `0x2780000`（`seek=80896`） | 6 MiB 裸区域；TWRP 装这里 |
| cache | `/dev/block/mmcblk0p6` | 126 MiB |
| data | `/dev/block/mmcblk0p7` | ≈12.8 GiB，`/data` |

要点：

- boot / recovery 是 **scatter 偏移减 6 MiB** 的裸区域，不在 GPT 里；
  GPT 的 p4（`0x2D80000`）是 protect2，不是 recovery。
- 写入范围：boot `68608..80895`、recovery `80896..93183`，两者紧邻、
  互不重叠；system 从 `0x4100000` 开始。
- 镜像不足 6 MiB 时，写完要把分区尾部**补零**，回读 md5 才能和「镜像补零
  到 6 MiB 的 md5」对上。
- 设备侧以 sysfs 为准：`/sys/block/mmcblk0/mmcblk0p5/start` 等。

## 3. 大文件传输与校验

传输完**必须**校验 md5，这是唯一硬性要求。推荐顺序：

1. **MTP**（最省事，不依赖 adb）：

   ```sh
   mkdir -p "$WORK/mtp"
   jmtpfs "$WORK/mtp"
   cp system.img "$WORK/mtp/Internal shared storage/"
   adb shell md5sum /sdcard/system.img    # 必须等于主机 md5
   fusermount -u "$WORK/mtp"
   ```

2. **USB `adb push`**：可用，但大文件可能被截断，推完必须校验 md5。

3. **分块推送 + 逐块校验**（前两种不稳定时用，最稳）：

   ```sh
   split -b 67108864 -d -a 2 system.img "$WORK/p64/p64."
   D=<adb 目标>; SD=/storage/<SD卡卷标>
   for i in 00 01 02 ... ; do
     adb -s "$D" push "$WORK/p64/p64.$i" "$SD/.p$i"
     # 设备端 md5 与本地一致才追加，否则删掉重推
     adb -s "$D" shell "cat $SD/.p$i >> $SD/system.img"   # 第一块用 >
     adb -s "$D" shell "rm -f $SD/.p$i"
   done
   adb -s "$D" shell "md5sum $SD/system.img"   # 必须等于主机 md5
   ```

   分块建议不超过 64 MB；块小重试代价低，每块校验通过再追加。

已知的坑（通用）：

- **`adb shell` 不能用来传二进制**：多数 adbd 强制分配 pty，`\n`→`\r\n`、
  NUL 被改写，`adb shell 'dd of=...' < file` 会「瞬间写完」但内容是错的。
  只能用 `adb push`（sync 协议）。
- `adb exec-in` / `adb shell -T` 依赖 adbd 支持，不是所有版本都有。
- 中途断开会留下半截文件，**校验必须在拼接完成后整盘做一次**。

> 小文件（< 1 MB）直接 `adb push` 即可；写入分区后的整盘回读校验仍要做。

## 4. MTK 512 字节头里的名字：boot 用 `ROOTFS`，recovery 用 `RECOVERY`

lk 靠 **MTK 头里的名字**区分 boot / recovery：

| 目标分区 | kernel 头 | ramdisk 头 |
|---|---|---|
| `boot` | `KERNEL` | **`ROOTFS`** |
| `recovery` | `KERNEL` | **`RECOVERY`** |

原厂工厂包里的 `boot.img` 是 `ROOTFS`，`recovery.img` 是 `RECOVERY`。

**名字写错的现象**：lk 把 boot 分区里的镜像当 recovery 处理——屏幕停在
Lenovo logo 约 20 秒、然后一闪重启、无限循环，adb / fastboot 都不出现
（很容易误判成“内核坏了”）。

`scripts/pack-boot.py` 只打 **boot**（固定写 `KERNEL`/`ROOTFS`）；打 recovery
用 TWRP 树里的 `twrp/make-mtk-image.sh` 并设 `RAMDISK_NAME=RECOVERY`。

## 5. lk 的 fastboot 很受限

| 操作 | 结果 |
|---|---|
| `fastboot flash recovery <img>` | ❌ `partition 'recovery' not support flash`（raw 类型不让写） |
| `fastboot flash boot <img>` | ❌ 同上 |
| `fastboot flash system <img>` | ✅ 可以（ext4 类型） |
| `fastboot boot <img>` | ❌ 不工作（带/不带 MTK 头都不行） |
| `fastboot reboot recovery` | 等价于普通重启（会回 boot 分区） |

所以 boot/recovery 只能在 TWRP 里用 `dd` 写裸偏移，或者用 SP Flash Tool。
Lenovo 开源包里的 lk 只有 `include/`、`lib/`，没有 `app/`（fastboot 命令实现
不在），改 lk 去支持刷 recovery 不可行。

## 6. 恢复原厂 boot 与备份

原厂“充电动画 + 自动熄屏”完全在 **boot 分区**里：LK 的静态电池图标 +
boot ramdisk 的 `/sbin/healthd`（MTK 定制、静态链接）与 `/init.charging.rc`。
8.1 的 ramdisk 没有 `service charger`，所以充电模式只剩 LK 的静态图标、
不会熄屏。要原厂效果就刷回原厂 boot。

原厂 boot 用工厂包里的 `boot.img`，或从 `$DUMP1` 的 `0x2780000` 取 6 MiB
（md5 `5bccd01fe54e2aacd430367db27637e1`）。

```sh
# TWRP 里刷原厂 boot（物理偏移 0x2180000 / 512 = 68608）
dd if=/sdcard/boot.img of=/dev/block/mmcblk0 bs=512 seek=68608
sync
dd if=/dev/block/mmcblk0 bs=512 skip=68608 count=12288 2>/dev/null | md5sum
```

> 原厂 boot + 8.1 system **不能正常开机**（4.4 的 init 会拉起 8.1 的
> `app_process` 导致 bootloop）。它只用来跑充电模式，充完刷回 8.1 的 boot。

**动手前备份**（TWRP 里，写外置 SD）：

```sh
dd if=/dev/block/mmcblk0 bs=512 skip=80896 count=12288 of=/external_sd/recovery.img  # recovery
dd if=/dev/block/mmcblk0 bs=512 skip=68608 count=12288 of=/external_sd/boot.img      # boot
dd if=/dev/block/mmcblk0p5 of=/external_sd/system.img                                # system
```

`/data` 是 FDE 加密分区，raw 备份可原样写回（crypto footer 和密钥都在里面）；
换到 8.1 时 /data 本来就要清空，见 `../README.md` §0.2。

## 7. 镜像在哪、与设备的对应关系（2026-12-08 核对）

| 分区 | 本地文件 | 文件大小 | md5（补零/截断到分区大小） | 与设备是否一致 |
|---|---|---|---|---|
| system | `out/target/product/b8000/system.img` | 1 GiB | `fea408185e54bc92289539cc22493ba2` | ✅ 一致（设备 `mmcblk0p5` 回读同 md5） |
| boot | `b8000-work/backups/boot-6M-20261206-gpt-usb.img` | 4,728,832 | `b2119c8b0d4ea76f05ca408acd08508d` | ✅ 一致（`mmcblk0` @ `0x2180000` 回读 6 MiB） |
| recovery | `$SRC/lenovo_b8000-twrp/out/twrp-stockkernel-b8000f.img`（自编译内核 + 最新 TWRP ramdisk） | 5,795,840 | `5c70d2c06f35bc73c020a6dd2b94dceb` | ✅ 一致（2026-12-08 写入并回读校验） |

说明：

- boot 的 `KERNEL` 段与当前内核 `obj/KERNEL_OBJ/arch/arm/boot/zImage`
  完全一致（`874c2a8e…`）；用当前源码重新打包只在 ramdisk 的
  `default.prop`（构建号/日期）、`init`、property contexts、`sbin/charger`
  上有差异，内核与设备树没有变化。
- system 是**逐文件一致**：设备 `/system` 与构建目录的 1796 个普通文件
  md5 全部相同。

### 7.1 重建内核与 TWRP（两个会导致卡 logo 重启的坑）

内核（3.4.67，`$KERNEL`）用 MTK 自带的 `makeMtk` 编：

```sh
cd $KERNEL
export PATH=$PWD/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.6/bin:$PWD/prebuilts/gcc/linux-x86/arm/arm-eabi-4.6/bin:$PATH
script -qec "./makeMtk -t -o=TARGET_BUILD_VARIANT=user blade10 r k" /dev/null
# 产物：out/target/product/blade10/obj/KERNEL_OBJ/arch/arm/boot/zImage
# （`n k` 是全新编译，另外产出 kernel_blade10.bin，供 README 的 boot 打包用）
```

再用这个 zImage 打 TWRP：

```sh
cd $SRC/lenovo_b8000-twrp
SRC_ZIMAGE=$KERNEL/out/target/product/blade10/obj/KERNEL_OBJ/arch/arm/boot/zImage \
  ./build-stockkernel-twrp.sh
# 产物：out/twrp-stockkernel-b8000f.img（脚本默认 SLIM=0）
```

1. **ramdisk 不能去掉 `/sepolicy`**：原厂内核和自编译内核都开着 SELinux，
   TWRP 的 `init` 加载 policy 失败会执行
   `SELinux: Failed to load policy; rebooting into recovery mode`。
   `SLIM=1` 会删 sepolicy，所以默认已改为 `SLIM=0`。
2. **ramdisk 的 XZ 必须用 CRC32**：`xz` 默认 CRC64，内核的 XZ 解码器不支持，
   解压失败同样卡 logo。脚本固定 `xz -9 -C crc32 -T0`。

## 8. 相关文档

- `../README.md`「刷机」：分区表、首次刷机（装 TWRP + 清 `/data`）、
  传输、写入、验证的完整命令
- `../../device/lenovo/b8000/WIFI.md`（第二部分）：WiFi 镜像刷写记录（历史）
- `archive/audio/AUDIO-PORT.md`：音频镜像刷写与注意事项
