# 刷机硬性规则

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

1. 把镜像传到设备。**大文件只走 MTP**（VirtualBox 下 USB `adb push`
   在约 5 秒时会断，SD 卡中转也出现过 CRC 损坏）。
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

## 2. 大文件传输只用 MTP

主机 → 设备的大文件（system.img、压缩包、固件）**只用 MTP**：

```sh
mkdir -p /tmp/opencode/mtp
jmtpfs /tmp/opencode/mtp
cp system-capture.img.gz "/tmp/opencode/mtp/Internal shared storage/"
# 校验设备端 md5
adb shell md5sum /sdcard/system-capture.img.gz
fusermount -u /tmp/opencode/mtp
```

不要用 USB `adb push` 传大文件；也不要依赖 microSD 中转（卡可能
出现 FAT I/O 错误或复制损坏）。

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

- `FLASH-GUIDE.md`（仓库根目录）：TWRP 刷机总流程
- `../device/lenovo/b8000/WIFI.md`（合并版，第二部分）：WiFi 镜像刷写记录（历史命令已标注 TWRP）
- `archive/audio/AUDIO-PORT.md`：音频镜像刷写与注意事项
