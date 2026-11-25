# B8000 Android 8.1 移植 —— 工作区索引

设备：Lenovo YOGA Tablet 10 B8000-F（MT8389/MT6589，blade10 主板）
基线：AOSP 8.1.0_r81 + Android Go

## 当前状态（2026-11-25）

| 子系统 | 状态 |
|---|---|
| 开机 / 显示 / 触摸 | ✅ |
| PowerVR SGX544MP（4.4 blob） | ✅ |
| WiFi（MT6628） | ✅ 固件/连接/DNS/校验/信号格全通；MAC 已固定且每设备唯一（首次开机用 eMMC CID 派生 10 字节 NVRAM，见 `WIFI-PORT.md` §13） |
| WiFi EINT 风暴 / 卡死 | ✅ 检测到假中断后自动降级 polling |
| 蜂窝 / 电话（无 modem） | ✅ 源码级移除 `TeleService`/`MmsService`/`Telecom`，`ro.radio.noril=1`，声明无语音/短信；开机 `TelecomService` ANR 消失（见 `DEVICE-NOTES.md` §8） |
| 图片渲染（Coil/hardware bitmap） | ✅ 已恢复 hardware bitmap；PVR `glTexSubImage2D` 逐行上传绕过 stride bug |
| 内存（1 GB / 无 swap） | ✅ 512 MB zram swap，防 kswapd 卡死 |
| APKPure 导致 system_server abort | ✅ 软件位图取 GraphicBuffer 不再 fatal |
| 低内存回收（LMK） | ✅ 改用内核 LMK，minfree/adj 生效 |
| 竖屏 app 旋转 / 自动旋转 | ✅ 按 BMA056 横竖屏切换，强制切换 + 物理旋转均已验证 |
| 光感（AL3320B） / 自动亮度 | ✅ 内核驱动已补齐（i2c 3-0x1c）；raw 随光照 0（遮挡）→ ~1000（强光）；overlay 已开自动亮度，`screen_brightness_mode=1` 后亮度随光照变化；暗光下限抬到 10 防闪（见 `SENSOR-PORT.md` §7-8） |
| 意外重启 / 关机 | ✅ 内核 PVR ION panic 已修；WSEGL get trampoline 已禁用；电源键 3 分钟强制重启（Qwdt）已定位并在内核配置中关闭 |
| 极端压测下 Watchdog | ⚠ 内存/IO thrash，正常使用未复现 |
| 外置 microSD | ✅ vold 挂载 + 读写（含 superfloppy 卡） |
| USB OTG U 盘 | 🚧 待验证 |
| 关机充电（KPOC） | ✅ 源码已修（`mt_power_off` 用 kpoc reset + 内核导出 `androidboot.mode=charger`），待上机验证 |
| 背光 / USB / adb | ✅ |
| 音频 / 媒体播放 | ✅ 内核 ALSA 驱动 + tiny HAL；`tinyplay`、AudioFlinger、MediaPlayer（铃声/音乐）均已试听正常；蓝牙 A2DP 出声已验证 |
| H.264 硬解（MTK OMX） | ✅ 4.4 `libMtkOmxVdec`/`libvcodecdrv` 全链路；输出端口 ByteBuffer 解耦 + `SoftwareRenderer` UFO->YV12（不再原地改 DPB），1080p 渲染 ~43 fps；Gallery seek / Moonlight / VLC 硬解均正常（见 `VIDEO-DECODE.md` §13） |
| 蓝牙 | ✅ AOSP 8.1 栈 + `libbt-vendor`；BT ON、WiFi+BT 共存、A2DP 出声均已上机验证（见 `BLUETOOTH-PORT.md` §9） |
| 传感器（BMA056 加速度） | ✅ 加速度/磁力/光感已上报；自动旋转可用（见 `SENSOR-PORT.md`、`GPU-ROTATION-RE.md` §9） |
| 振动（MT6320 PMIC） | ✅ 框架 → HIDL `android.hardware.vibrator@1.0` → legacy HAL → `/sys/class/timed_output/vibrator/enable` 全链路；`cmd vibrator` 和应用振动可用（见 `VIBRATOR-PORT.md`） |
| 摄像头（后置 A5142） | 🚧 内核/节点已就绪；4.4 HAL 独立进程 PoC 已通过（`cameras=1`、`open(0)`），待 8.1 HAL1 桥（见 `CAMERA-PORT.md`、`poc/camera44/`） |
| GPS / FM | 未做 |

> **Git 规则**：只允许本地 `commit`；**禁止 `git push` / `repo upload` /
> 任何远端写操作**。需要备份时用本地 branch/tag。

WiFi 最终 `system.img`：md5 `dc6446af92376c28942c239849ef3d3f`。

## 关键文档

| 文档 | 内容 |
|---|---|
| `../device/lenovo/b8000/WIFI.md` | **WiFi 维护手册（最终版，优先看这个）** |
| `../device/lenovo/b8000/STORAGE.md` | 外置 microSD / USB OTG 挂载说明 |
| `WIFI-PORT.md` | WiFi 完整排查过程 + 本次回归/修复记录 |
| `STATUS-PVR-8.1.md` | PVR/显示栈成果固化 |
| `SUCCESS-WINDOW-PATH.md` | PVR 窗口路径长文 |
| `AUDIO-PORT.md` | 音频最终方案：ALSA 驱动 + tiny HAL + legacy policy（含 4.4 实验回顾） |
| `FIRMWARE.md` | **原厂固件索引：4.2.2 工厂包 / 4.4.2 eMMC dump（all1）的偏移、提取记录、md5** |
| `SF-CRASH-PROBE.md` | SurfaceFlinger 崩溃探针（libcrashpc）的构建、安装、日志与恢复 |
| `BLUETOOTH-PORT.md` | MT6628 蓝牙：AOSP 8.1 HAL + `libbt-vendor`(/dev/stpbt, H4) 的移植记录 |
| `BT-INIT-REVERSE.md` | **原厂 4.4.2 `libbluetooth_mtk.so` 逆向：19 条 HCI VS 初始化命令、NVRAM 结构、事件/超时** |
| `SENSOR-PORT.md` | BMA056/BMM056/AL3320x 传感器移植、数据 ABI、HIDL wrapper、旋转崩溃分析 |
| `VIBRATOR-PORT.md` | MT6320 PMIC 振动移植：VibratorService → HIDL → legacy HAL、manifest、SELinux 标签、验证 |
| `CAMERA-PORT.md` | 后置 A5142 移植调查：内核节点、4.4.2 HAL 依赖、8.1 ABI 不兼容、桥接路线 |
| `../device/lenovo/b8000/VIBRATOR.md` | 振动维护手册：部署、标签、验证、回滚 |
| `VIDEO-DECODE.md` | **H.264 硬解：4.4 OMX/VCODEC 栈、M4U/devmap、fd 克隆、v1 native buffer、buffer 数对齐、UFO de-tile** |
| `../device/lenovo/b8000/VIDEO.md` | H.264 硬解维护手册：部署 md5、init service、自测、回退、已知限制 |
| `GPU-ROTATION-RE.md` | **自动旋转崩溃离线逆向：WSEGL 记录/9 重试/Delete-Create 握手、hwui fatal 路径、探针与下一步** |
| `POWERKEY-HANG.md` | 充电/按电源键后 Qwdt 复位：AEE 电源键假死检测误触发与修复 |
| `CHARGER-KPOC.md` | 关机充电（KPOC）：关机后插充电器却启动 Android 的两个断点与修复 |
| `FLASH-RULES.md` | **刷机硬性规则：禁止在 Android 运行时写 p5；大文件只用 MTP** |
| `GPU-PORTING.md` / `GPU-REVERSING.md` | GPU 移植与逆向（在 `../`） |
| `ARCH-CURRENT.md` | 当前显示架构 |
| `PORTING-MATRIX.md` | 功能矩阵 |
| `DEVICE-NOTES.md` | 设备硬件笔记 |
| `REFERENCE-ME173X.md` | 同代 MTK 平板参考 |

## 编译 / 刷机（速查）

```sh
cd ~/source/android-go
source env.sh && source build/envsetup.sh
lunch aosp_b8000-userdebug
m systemimage -j8 WITH_DEXPREOPT=false
```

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
