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

主机 → 设备的大文件（system.img、压缩包、固件）**优先 MTP**：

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

### 2.1 本机（VirtualBox）实测：2026-12-07 唯一可用的 1 GB 传输路径

上面几条路在这台虚拟机上**全部不可用**，已逐项实测：

| 方式 | 结果 |
|---|---|
| MTP (`jmtpfs`) | `MtpErrorCantOpenDevice`；`/dev/bus/usb/...` 属 `plugdev` 但被 adb 占用，且无免密 sudo |
| USB `adb push` | >1 MB 就 `failed to read copy response`，4 MB 必断；USB 链路直接重置（dmesg 重新枚举） |
| USB `adb push` 到 SD 卡 | 同上，且中途断开会留下半截文件（552 MB/1 GB，md5 不符） |
| `adb shell 'dd of=...'` 喂二进制 stdin | adbd **强制 pty**，`\n`→`\r\n`、NUL 被改写，0.26 s「写完」实际没写 |
| `adb exec-in` | `error: closed`（该 adbd 不支持） |
| `adb shell -T` | `error: device only supports allocating a pty` |
| `adb forward` + `nc` 流 | 也只到 731 KB 就断 |
| 设备 wget 主机 HTTP | 主机在 NAT 后（`10.0.2.15`），设备不可达 |

**可用路径：Android 运行时开 Wi-Fi adb，64 MB 分块推送 + 逐块 md5 + 设备端
`cat` 追加，再进 TWRP 从 SD `dd` 到 p5。**

```sh
# 0) 设备 Wi-Fi IP
adb shell 'ip addr show wlan0 | grep "inet "'
adb tcpip 5555; adb connect <ip>:5555

# 1) 分块 + 校验 + 追加（SD 卡需 >1.25 GB 余量；1.9 GB 卡够）
split -b 67108864 -d -a 2 system.img /tmp/opencode/p64/p64.
D=<ip>:5555; SD=/storage/F608-9889
for i in 00 01 ... 15; do
  adb -s $D push /tmp/opencode/p64/p64.$i $SD/.p$i
  # 校验 md5 与本地一致后再追加，失败重试
  adb -s $D shell "cat $SD/.p$i >> $SD/system.img"   # i=00 用 >
  adb -s $D shell "rm -f $SD/.p$i"
done
adb -s $D shell "md5sum $SD/system.img"   # 必须等于主机 md5

# 2) TWRP 里整盘写入 + 回读校验
adb reboot recovery
adb shell 'md5sum /external_sd/system.img'
adb shell 'dd if=/external_sd/system.img of=/dev/block/mmcblk0p5 bs=1048576 count=1024; sync'
adb shell 'dd if=/dev/block/mmcblk0p5 bs=1048576 count=1024 2>/dev/null | md5sum'
```

要点：

- 分块不要超过 64 MB（Wi-Fi adb 在旧镜像高负载下偶发断流，块小重试代价低）；
- 每块必须 md5 一致才追加，否则删掉重推；
- 拼接完**整盘** md5 必须等于主机 `system.img` 的 md5，再进 TWRP；
- 若误用 pty 写了几字节，先确认 p5 的 ext4 超级块还在
  （`dd if=/dev/block/mmcblk0p5 bs=1 skip=1080 count=2 | hexdump -C` → `53 ef`），
  再整盘覆盖即可。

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
