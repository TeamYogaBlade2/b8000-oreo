# B8000 Android 8.1 移植 —— 工作区索引

设备：Lenovo YOGA Tablet 10 B8000-F（MT8389/MT6589，blade10 主板）
基线：AOSP 8.1.0_r81 + Android Go

## 当前状态（2026-12-03 实机核对）

| 子系统 | 状态 |
|---|---|
| 开机 / 显示 / 触摸 | ✅ |
| PowerVR SGX544MP（4.4 blob） | ✅ |
| WiFi（MT6628） | ✅ 固件/连接/DNS/校验/信号格全通；MAC 已固定且每设备唯一（首次开机用 eMMC CID 派生 10 字节 NVRAM，见 `../device/lenovo/b8000/WIFI.md` 第二部分 §十三） |
| WiFi EINT 风暴 / 卡死 | ✅ 检测到假中断后自动降级 polling |
| 蜂窝 / 电话（无 modem） | ✅ 源码级移除 `TeleService`/`MmsService`/`Telecom`，`ro.radio.noril=1`，声明无语音/短信；开机 `TelecomService` ANR 消失（见 `DEVICE-NOTES.md` §8） |
| 图片渲染（Coil/hardware bitmap） | ✅ 已恢复 hardware bitmap；PVR `glTexSubImage2D` 逐行上传绕过 stride bug |
| 内存（1 GB / 无 swap） | ✅ 512 MB zram swap，防 kswapd 卡死 |
| APKPure 导致 system_server abort | ✅ 软件位图取 GraphicBuffer 不再 fatal |
| 低内存回收（LMK） | ✅ 改用内核 LMK，minfree/adj 生效 |
| 竖屏 app 旋转 / 自动旋转 | ✅ 按 BMA056 横竖屏切换，强制切换 + 物理旋转均已验证 |
| 光感（AL3320B） / 自动亮度 | ✅ 内核驱动已补齐（i2c 3-0x1c）；raw 随光照 0（遮挡）→ ~1000（强光）；overlay 已开自动亮度，`screen_brightness_mode=1` 后亮度随光照变化；暗光下限抬到 10 防闪（见 `../device/lenovo/b8000/SENSOR.md` 第二部分 §7-8） |
| 意外重启 / 关机 | ✅ 内核 PVR ION panic 已修；WSEGL get trampoline 已禁用；电源键 3 分钟强制重启（Qwdt）已定位并在内核配置中关闭 |
| 极端压测下 Watchdog | ⚠ 内存/IO thrash，正常使用未复现 |
| 外置 microSD | ✅ vold 挂载 + 读写（含 superfloppy 卡） |
| USB OTG | ✅ HID（键盘/鼠标）和 **FAT32 U 盘（GPT）** 可用（2026-12-06）；内核已开 `CONFIG_PARTITION_ADVANCED`/`CONFIG_EFI_PARTITION`，fstab `usbdisk` 用 `mt_usb` DEVPATH。**exFAT 仍不支持**（内核无驱动），见 `../device/lenovo/b8000/STORAGE.md` §6 |
| 关机充电（KPOC） | ✅ 已实测通过（2026-12-06）；内核修复在 `mediatek/custom/blade10/kernel/core/src/board.c` 的 `mt_power_off`（`rtc_mark_kpoc()` + `arch_reset(0,"kpoc")`），关机插充电器停在充电界面（见 `archive/power/CHARGER-KPOC.md`） |
| 背光 / USB / adb | ✅ |
| 音频 / 媒体播放 | ✅ 内核 ALSA 驱动 + tiny HAL；`tinyplay`、AudioFlinger、MediaPlayer（铃声/音乐）均已试听正常；蓝牙 A2DP 出声已验证 |
| H.264 硬解（MTK OMX） | ✅ 4.4 `libMtkOmxVdec`/`libvcodecdrv` 全链路；输出端口 ByteBuffer 解耦 + `SoftwareRenderer` UFO->YV12（不再原地改 DPB），1080p 渲染 ~43 fps；Gallery seek / Moonlight / VLC 硬解均正常（见 `archive/video/VIDEO.md` 第二部分 §13） |
| 蓝牙 | ✅ AOSP 8.1 栈 + `libbt-vendor`；BT ON、WiFi+BT 共存、A2DP 出声均已上机验证（见 `archive/bluetooth/BLUETOOTH-PORT.md` §9） |
| 传感器（BMA056 加速度） | ✅ 加速度/磁力/光感已上报；自动旋转可用（见 `../device/lenovo/b8000/SENSOR.md`、`archive/display-gpu/GPU-ROTATION-RE.md` §9） |
| 振动（MT6320 PMIC） | ✅ 框架 → HIDL `android.hardware.vibrator@1.0` → legacy HAL → `/sys/class/timed_output/vibrator/enable` 全链路；`cmd vibrator` 和应用振动可用（见 `../device/lenovo/b8000/VIBRATOR.md`） |
| 摄像头（后置 A5142） | ✅ 8.1 provider 2.4 + HAL1 桥（4.4 HAL 独立进程）：预览、2560×1920 拍照、触控对焦、720p（1280×720）H.264+AAC 硬编码录像均已实机验证（约 22 fps）；Camera1 + Camera2 legacy（CameraX 预览/扫码已通，见 `CAMERA-PORT.md` §0.2）。录像细节见 §0.1，ION 泄漏修复见 §0.3 |
| GPS（MT6628） | ✅ 4.4 `gps.default.so` + `mnld`/`libmnlp` 走 8.1 gnss passthrough；框架链路验证通过，室外可搜星定位。AGPS 暂停（`../device/lenovo/b8000/GPS.md` §11） |
| FM | 放弃（2026-12-06，不需要）。内核有 `CONFIG_MTK_FM=y`，但没有 `/dev/fm`、8.1 也没有 FM HAL/App |

> **Git 规则**：只允许本地 `commit`；**禁止 `git push` / `repo upload` /
> 任何远端写操作**。需要备份时用本地 branch/tag。

WiFi 最终 `system.img`：md5 `dc6446af92376c28942c239849ef3d3f`。

## 2026-12-01 实机只读核对

设备当前状态（只读 `adb shell` + 主机 `debugfs`，未做任何修改）：

| 项 | 实测 |
|---|---|
| build | `8.1.0`，`Lenovo/aosp_b8000/b8000:8.1.0/OC/aa11251209:userdebug/test-keys` |
| WiFi | `wlan0 00:08:22:77:bd:18`、`Wi-Fi is enabled`、`wlan.driver.status=ok`、HAL `CapEff=0x3000`、`153/190` 在；`ping` 网关/外网 0% 丢包 |
| 硬解库 | 2026-12-07 实机核对：`libstagefright 13a6ec10`、`libstagefright_omx 9b4f29c2`、`media_codecs.xml fa19cfd7`（12-04 相机/MTK 编码器；旧值 8715f604）、`b8000-media.rc 6317faaf`；**`libhwui` 实机 `31db22b3`**（含 9888e851 逐行上传；`f91094bb` 是已废弃的 pbuffer 构建，不是当前源码构建值）。`libui eb7666d1`（CameraX 扫码）、`libandroid_runtime 39a4bbf5`（Camera2 legacy），以 `AGENTS.md` 基线和 `CAMERA-PORT.md` §0.2 为准 |
| 传感器 | AL3320B `3-001c`（`als_raw` 可读）、BMA255 `3-0011`、BMM050 `3-0013`；`/dev/input/event*` 存在 |
| 振动 | `/sys/class/timed_output/vibrator/enable`、HIDL `vibrator-1-0` running |
| 音频 | `/dev/snd/*`、`audio-hal-2-0` / `audioserver` running |
| 蓝牙 | `/dev/stpbt`、`persist.bluetooth.bdaddr=00:08:22:9a:aa:fd` |
| 相机 | `/dev/FM50AF`、`/dev/camera-isp`、`/dev/CAM_CAL_DRV` 权限正常 |
| 存储 | 外置 SD 已挂载（vfat） |

## 关键文档

### 活跃 / 维护手册

| 文档 | 内容 |
|---|---|
| `../device/lenovo/b8000/WIFI.md` | **WiFi 维护手册 + 移植历史（合并版）** |
| `../device/lenovo/b8000/SENSOR.md` | 传感器（BMA056/BMM056/AL3320B）维护 + 移植记录（合并版） |
| `../device/lenovo/b8000/VIBRATOR.md` | 振动（MT6320 PMIC）维护 + 移植记录（合并版） |
| `../device/lenovo/b8000/STORAGE.md` | 外置 microSD / USB OTG 挂载说明 |
| `CAMERA-PORT.md` | 后置 A5142 移植维护手册（**当前状态见 §0**；§7.6/§8.7–§8.9 为 2026-11-25/26 的回滚历史，已被 §9–§15 取代） |
| `FIRMWARE.md` | **原厂固件索引：4.2.2 工厂包 / 4.4.2 eMMC dump（all1）的偏移、提取记录、md5** |
| `FLASH-RULES.md` | **刷机硬性规则：禁止在 Android 运行时写 p5；大文件只用 MTP** |
| `DEVICE-NOTES.md` | 设备操作规则、无蜂窝配置等 |
| `PORTING-MATRIX.md` | PVR/窗口路径的历史分析（2026-11-06，GPU 已打通，见 `archive/display-gpu/`） |
| `REFERENCE-ME173X.md` | 同代 MTK 平板参考 |

### 已结束项目（`archive/`，只作查阅）

| 目录/文档 | 内容 |
|---|---|
| `archive/display-gpu/` | GPU/显示/旋转：`ARCH-CURRENT`、`STATUS-PVR-8.1`、`SUCCESS-WINDOW-PATH`、`GPU-ROTATION-RE`、`REV-WSEGL`、`CRASH-ANALYSIS`、`SF-CRASH-PROBE`、`runbook-window-probe` |
| `archive/video/VIDEO.md` | **H.264 硬解（维护 + 逆向合并版）** |
| `archive/audio/AUDIO-PORT.md` | 音频：ALSA 驱动 + tiny HAL + legacy policy |
| `archive/bluetooth/` | `BLUETOOTH-PORT`（AOSP 8.1 栈 + `libbt-vendor`）、`BT-INIT-REVERSE`（4.4 逆向） |
| `archive/power/` | `POWERKEY-HANG`（Qwdt）、`CHARGER-KPOC`、`KERNEL-FIX-20261106` |
| `archive/misc/NEXT-DEVICE-ROUND.md` | 旧计划 |
| `GPU-PORTING.md` / `GPU-REVERSING.md`（在 `../`） | GPU 移植总结与 blob 逆向（历史记录；现状见 `archive/display-gpu/STATUS-PVR-8.1.md`） |

## 编译 / 刷机（速查）

```sh
cd ~/source/android-go
source env.sh && source build/envsetup.sh
lunch aosp_b8000-userdebug
export ANDROID_DATA=/tmp/opencode/android-data
m systemimage -j8
```

> 2026-12-07 起主机侧 dexpreopt 已打通（`art/runtime/mem_map.cc` 主机侧强制
> `MAP_FIXED` + `ANDROID_DATA` 指向可写目录），不再需要
> `WITH_DEXPREOPT=false`；镜像自带 boot image 和预置 odex。

**设备侧 adb 正常**（`adb shell` / `adb pull` 可用）。大文件传输**只用 MTP**
（VirtualBox 下 USB `adb push` 约 5 秒会断，microSD 中转也出现过损坏）：

```sh
mkdir -p /tmp/opencode/mtp && jmtpfs /tmp/opencode/mtp
cp system.img "/tmp/opencode/mtp/Internal shared storage/"
fusermount -u /tmp/opencode/mtp
```

> ⚠ **绝对禁止在 Android 运行时写 `/dev/block/mmcblk0p5`**（包括 `adb shell`、
> `su 0`、rootcmd）。system.img 只能在 **TWRP** 里刷，详见
> `FLASH-RULES.md`。

TWRP 里刷 system：

```sh
# TWRP Advanced → Terminal（root），或确认 adb shell id 是 uid=0
dd if=/data/local/tmp/system.img of=/dev/block/mmcblk0p5 bs=1048576 count=1024
sync
dd if=/dev/block/mmcblk0p5 bs=1048576 count=1024 2>/dev/null | md5sum
```

详见 `FLASH-RULES.md` 与 `../device/lenovo/b8000/WIFI.md`、`../FLASH-GUIDE.md`。

## 截图

```sh
scripts/screencap.sh /tmp/b8000.png <adb-serial>
```

这台设备的 adbd shell 走 pty，`adb exec-out screencap -p > x.png`
会把 PNG 二进制流改写坏；必须先在设备上落盘再 `adb pull`。
`WARNING: linker: ... unused DT entry` 是 4.4 PowerVR/gralloc blob 打在
stderr 的无害警告，不要用 `2>&1` 把它并进文件。

## 仓库说明

这个仓库只跟踪文档、脚本、补丁和探针源码。
`backups/`、`blobs/`、`sysroot/`、`rescue/`、`ghidra*/`、`logs/`、`tmp/`
等大文件/现场数据留在本地，已在 `.gitignore` 中排除。
