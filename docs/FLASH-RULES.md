# 刷机硬性规则

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [PATHS.md](PATHS.md)。

日期：2026-11-16

## 1. 禁止在 Android 运行时写 `/dev/block/mmcblk0p5`

**绝对禁止**在 Android 系统里对 `/dev/block/mmcblk0p5`（system 分区）执行
`dd` 或任何写操作，包括但不限于：

- `adb shell dd ...`
- `su 0 dd ...` / `adb root`
- `b8000_rootcmd` 服务
- 任何 app、init 服务或脚本

**system.img 只能在 TWRP/recovery 里刷。**

### 为什么

- Android 运行时 p5 正被挂载为 `/system`，`/system/bin/*`、`.so`、`sh`、
  `adbd` 都在使用它；
- 在线覆盖后，内存里的文件映射与磁盘内容不一致，动态链接器会立刻
  加载失败，`adb shell`、`rootcmd`、`system_server` 一起崩溃；
- 写到一半掉电或重启会留下半截 system，设备无法启动，只能进 TWRP 重刷；
- 2026-11-15 已经实际踩过一次，2026-11-16 再次确认并写成硬规则。

### 正确流程

1. 把镜像传到设备（传输方式与校验见 §2）。
2. `adb reboot recovery` 进 TWRP。
3. 在 TWRP 里写 p5：

```sh
# TWRP shell（root）
dd if=/data/local/tmp/system.img of=/dev/block/mmcblk0p5 bs=1048576 count=1024
sync
```

4. 校验（至少前 64 MiB，最好整盘）：

```sh
dd if=/dev/block/mmcblk0p5 bs=1048576 count=1024 2>/dev/null | md5sum
```

  与主机 `md5sum system.img` 比较。

5. `reboot system`。

> TWRP 里 `adb shell` 有时是 uid 2000(shell) 而不是 root；
> 用 TWRP 的 **Advanced → Terminal**（一定是 root）执行 dd，
> 或确认 `adb shell id` 是 `uid=0` 再写。

## 2. 大文件传输

主机 → 设备的大文件（system.img、压缩包、固件）**传输完必须校验 md5**，
这是唯一硬性要求。推荐顺序：

1. **MTP**（最省事，不依赖 adb）：

   ```sh
   mkdir -p "$WORK/mtp"
   jmtpfs "$WORK/mtp"
   cp system.img "$WORK/mtp/Internal shared storage/"
   adb shell md5sum /sdcard/system.img    # 必须等于主机 md5
   fusermount -u "$WORK/mtp"
   ```

2. **USB `adb push`**：可用，但大文件可能被截断，推完必须校验 md5。

3. **分块推送 + 逐块校验**（上面两种不稳定时用，最稳）：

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

   分块建议不超过 64 MB，块小重试代价低；每块校验通过再追加。

已知的坑（与主机/设备组合无关，通用）：

- **`adb shell` 不能用来传二进制**：多数 adbd 强制分配 pty，`\n`→`\r\n`、
  NUL 被改写，`adb shell 'dd of=...' < file` 会「瞬间写完」但内容是错的。
  只能用 `adb push`（sync 协议，二进制安全）。
- `adb exec-in` / `adb shell -T` 依赖 adbd 支持，不是所有版本都有；
  不要依赖它们。
- 中途断开会留下半截文件，所以**校验必须在拼接完成后整盘做一次**，
  不能只看「push 报成功」。

> 小文件（< 1 MB）直接 `adb push` 即可；写入分区后 §1 步骤 4 的整盘
> 回读校验仍然要做。

## 3. boot 分区

boot 是裸偏移 `0x2180000`（`seek=68608`，512 字节扇区），
从 Android 运行时写 boot **不违反本规则**，但同样建议在 TWRP 里做：

```sh
dd if=/data/local/tmp/boot.img of=/dev/block/mmcblk0 bs=512 seek=68608
sync
```

## 4. 刷完清理

- 删除 `/data/local/tmp/` 里的刷机脚本，尤其是 `/data/local/tmp/rootcmd.sh`：
  `b8000_rootcmd` 每次开机都会执行它一次。
- 不要把 `dd` + `reboot` 留在 rootcmd 脚本里，否则会变成假 bootloop。

## 5. 相关文档

- `FLASH-NOTES.md`：MTK 头名字（boot=ROOTFS / recovery=RECOVERY）、fastboot 限制、恢复原厂 boot
- `../../device/lenovo/b8000/WIFI.md`（合并版，第二部分）：WiFi 镜像刷写记录（历史命令已标注 TWRP）
- `archive/audio/AUDIO-PORT.md`：音频镜像刷写与注意事项
