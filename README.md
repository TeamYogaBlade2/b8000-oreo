# Lenovo YOGA Tablet 10（B8000-F）AOSP 8.1 移植

> [English](README.en.md) | 中文

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [docs/PATHS.md](docs/PATHS.md)；
> 文档里出现的文件名只有两个来源：厂家官方名，或 git 仓库内的文件。

把 **Lenovo YOGA Tablet 10 B8000-F**（MT6589 平台，MT8125T/MT8389 同系列，
1280×800，1 GB RAM）从原厂 Android 4.2.2/4.4.2 升级到 **AOSP 8.1.0_r81
（Android Go）** 的移植工程与文档库。

不是刷个 GSI：这台机器的内核是 3.4.67、vendor 全是 4.4 时代的 MTK blob，
所以 8.1 的显示、视频、相机、音频、WiFi/BT、GPS 都要按 4.4 的 ABI 重新接。

![B8000-F 主界面（AOSP 8.1）](docs/screenshot-home.png)

<sub>实机截图：1280×800 桌面，PowerVR 渲染、Android 8.1 Launcher。</sub>

- 设备代号：`b8000`，产品：`aosp_b8000-userdebug`
- 内核：3.4.67（`$KERNEL`，Lenovo 开源内核树）
- 显示：1280×800 @160dpi，PowerVR SGX544MP
- 当前镜像：`system.img` md5 `fea408185e54bc92289539cc22493ba2`（2026-12-08）

## AI 参与说明

本工程相当一部分工作由 **AI 编码代理（OpenCode）** 参与完成，包括 AOSP /
内核 / 设备树的代码修改、文档整理、逆向分析记录、构建与刷机脚本、bundle
管理；方向、取舍和最终审核由人负责，每个镜像和功能都在实机上刷写验证过
（构建号、md5、日志和复现命令都记录在文档里）。

AI 生成的内容可能有错：代码和文档以仓库里的源码、`blob.md` 登记的 md5 和
实机验证结果为准。发现与实机不符的地方，欢迎提 issue / PR 指出。

## 硬件支持状态

| 子系统 | 状态 | 说明 |
|---|---|---|
| 开机 / 显示 / 触摸 | ✅ | SurfaceFlinger 跑在 PowerVR 上，HWC 为自建 `hwc/hwc.cpp` |
| GPU（PowerVR SGX544MP） | ✅ | 4.4 `libEGL/libGLESv2/libsrv` + gralloc/HWC 桥；逐行 `glTexSubImage2D` 绕过 stride bug |
| 视频硬解（H.264） | ✅ | MTK 4.4 OMX（`OMX.MTK.VIDEO.DECODER.AVC`），1080p 渲染约 43 fps；VLC/Gallery/Moonlight 可用 |
| 视频硬编（H.264） | ✅ | MTK 4.4 `OMX.MTK.VIDEO.ENCODER.AVC`，相机录像 720p 约 22 fps |
| 相机（后置 A5142） | ✅ | 8.1 provider 2.4 + HAL1 桥 + 4.4 HAL 独立进程：预览、2560×1920 拍照、触控对焦、720p 录像；Camera2 legacy（CameraX 预览/扫码）可用 |
| 音频 | ✅ | 内核 ALSA + tiny HAL；播放/录音/耳机/蓝牙 A2DP |
| WiFi（MT6628） | ✅ | 4.4 固件 + 8.1 wificond/HAL；MAC 每设备唯一（由 eMMC CID 派生） |
| 蓝牙 | ✅ | AOSP 8.1 栈 + `libbt-vendor`；与 WiFi 共存 |
| GPS（MT6628） | ✅ | 4.4 `gps.default.so` + `mnld`/`libmnlp` 走 8.1 GNSS passthrough；**AGPS 未做** |
| 传感器 | ✅ | BMA056 加速度/磁力 + AL3320B 光感；自动旋转、自动亮度 |
| 振动 | ✅ | HIDL `android.hardware.vibrator@1.0` → 4.4 HAL → PMIC |
| 存储 | ✅ | 内置存储、外置 microSD（含 superfloppy）、USB OTG HID 与 FAT32/GPT U 盘 |
| 电源 | ✅ | 关机充电（KPOC）、zram swap、内核 LMK |
| 蜂窝 / 电话 | ✅ 移除 | 无 modem：源码级剔除 telephony 包，`ro.radio.noril=1` |
| FM | — | 放弃（内核有驱动但没有 8.1 FM HAL/App） |
| exFAT | ❌ | 内核无驱动，U 盘请用 FAT32 |

各子系统的**实现细节、注意事项与回滚点**都在文档里，见文末「文档索引」。

## 仓库结构

| 位置 | 内容 |
|---|---|
| `$AOSP/device/lenovo/b8000` | 设备树：`device.mk`、overlay、`rootdir/`、`prebuilt/`（厂商 blob）、相机桥、`blob.md` |
| `$AOSP/b8000-work` | 本仓库：移植文档、脚本、探针、bundle |
| `$KERNEL` | 3.4.67 内核源码（camera/lens/alsps/combo/sound/usb 等改动） |
| `$TWRP44` | TWRP 4.4 构建树（本地已清理；需要时按 `lenovo_b8000-twrp/README.md` §6.4 重新 `repo sync`） |

## 编译

### 1. 准备源码树

基线是 `android-8.1.0_r81`：

```sh
mkdir -p $AOSP && cd $AOSP
repo init -u https://android.googlesource.com/platform/manifest -b android-8.1.0_r81
repo sync -j8
```

本工程对 AOSP 的改动（17 个工程 + 设备树）在 `bundles/<日期>/` 里，
按 [「从 bundle 恢复源码」](#从-bundle-恢复源码) 一节取回。

另外两个仓库：

```sh
# 内核（公开仓库；本工程基线 e9ef3bc8b41，2026-12-06）
git clone https://github.com/mark304188/android_kernel_lenovo_b8000-new $KERNEL

# TWRP 移植（bundle 是完整历史）
git clone <bundle-dir>/lenovo_b8000-twrp.bundle $SRC/lenovo_b8000-twrp
```

重建 TWRP 时还需要 4.4 构建树：它的 manifest 也在 `bundles/<日期>/`
（`twrp-4.4-manifest.bundle`，含 3 个本地修正），按
`lenovo_b8000-twrp/README.md` §6.4 重新 `repo sync`。

### 2. 编 system 镜像

```sh
cd $AOSP
export JAVA_HOME=${JAVA_HOME:-/usr/lib/jvm/java-8-openjdk-amd64}
export PATH=$JAVA_HOME/bin:$PATH
# AOSP 8.1 的构建脚本还要求 PATH 里有 python（py2）；只能用 python3 的
# 发行版需要放一个 `python -> python2.7` 的 shim 目录进 PATH：
mkdir -p $AOSP/shim && ln -sf "$(command -v python2.7)" $AOSP/shim/python
export PATH=$AOSP/shim:$PATH
source build/envsetup.sh
lunch aosp_b8000-userdebug
export ANDROID_DATA=$WORK/android-data     # 必须可写，主机 dexpreopt 用
m systemimage -j8
# 产物：out/target/product/b8000/system.img（1 GiB）
```

说明：

- 主机侧 dexpreopt 需要 `art/runtime/mem_map.cc` 的主机分支补丁（`MAP_FIXED`），
  已在 `art` 工程里；不打这个补丁会报
  `Failed to mmap at expected address`，那时只能退回 `WITH_DEXPREOPT=false`。
- 改了 `device.mk` 的包列表后要 `m installclean` 再编，否则
  `out/.../system` 里残留的 APK 会被重新收进镜像
  （`installed-files.txt` 是按目录实际内容生成的）。
- 只改文档/脚本不用重编；只改 `device/lenovo/b8000` 时增量 `m systemimage -j8`
  即可。

### 3. 编 boot 镜像（内核 + ramdisk）

`BoardConfig.mk` 里 `TARGET_NO_KERNEL := true`，AOSP 不产出 `boot.img`，
需要内核树和 ramdisk 单独打包：

```sh
# 3.1 内核（MTK 构建系统，约 15 分钟冷编）
cd $KERNEL
export PATH=$PWD/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.6/bin:$PATH
./makeMtk -t -o=TARGET_BUILD_VARIANT=user blade10 n k
# 产物：out/target/product/blade10/kernel_blade10.bin

# 3.2 ramdisk（AOSP 树）
cd $AOSP
m ramdisk -j8
# 产物：out/target/product/b8000/ramdisk.img

# 3.3 打包成这台机器格式的 boot.img
python3 $AOSP/b8000-work/scripts/pack-boot.py \
    $KERNEL/out/target/product/blade10/kernel_blade10.bin \
    out/target/product/b8000/ramdisk.img \
    boot.img
```

`pack-boot.py` 按原厂 `boot.img` 的布局写 `ANDROID!` 头 + MTK 头
（`0x58881688`，`KERNEL`/`ROOTFS`），kernel/ramdisk 按 2048 字节分页。
**MTK 头的名字写错会导致无限重启**（boot 必须 `ROOTFS`），见 `docs/FLASH-RULES.md` §4。
boot 分区只有 6 MiB，脚本会打印 `image size` / `spare` 并在超限时报错；
2026-12-08 实测（`kernel_blade10.bin` + 当前 `ramdisk.img`）产出
4,728,832 字节、spare 约 1.5 MiB。

只用内核改动时，日常可以只重编 boot，不用动 system。

### 4. 编 TWRP（recovery.img）

TWRP 不在 AOSP 里编，用独立的 `$SRC/lenovo_b8000-twrp`：

1. 4.4 构建树：用 `bundles/<日期>/twrp-4.4-manifest.bundle` 里的
   manifest 按 `lenovo_b8000-twrp/README.md` §6.4 `repo sync`，再跑
   `./apply-twrp44-patches.sh` 打 4 个本地补丁。
2. `./build-recovery.sh` 生成 TWRP ramdisk；
   `./build-stockkernel-twrp.sh` 把 §3 的 zImage
   （`makeMtk ... r k` 产物）和 ramdisk 打成
   `out/twrp-stockkernel-b8000f.img`。

完整命令和两个会导致卡 logo 的问题见 `docs/FLASH-RULES.md` §7.1。

## 刷机

> ⚠ 刷机的硬性规则（禁止在 Android 运行时写分区、只能进 TWRP、
> 每次回读 md5、刷完清理临时脚本）见 `AGENTS.md` 的「刷机铁律」
> 与 `docs/FLASH-RULES.md`（§7 是镜像位置与设备对应关系）。
> 下面只列分区位置和步骤。

分区位置（B8000-F）：

| 分区 | 设备节点 | 备注 |
|---|---|---|
| system | `/dev/block/mmcblk0p5` | 1 GiB ext4，整镜像写 |
| boot | `/dev/block/mmcblk0` 偏移 `0x2180000` | 裸偏移，512 字节扇区 → `seek=68608`，6 MiB |
| recovery | `/dev/block/mmcblk0` 偏移 `0x2780000` | `seek=80896`，6 MiB；TWRP 装在这里 |
| cache | `/dev/block/mmcblk0p6` | 126 MiB |
| data | `/dev/block/mmcblk0p7` | 约 12.8 GiB，`/data` |

### 0.2 首次刷机（原厂 4.4 → 8.1）

1. **装 TWRP**：recovery 分区写 `$SRC/lenovo_b8000-twrp`
   构建出的 TWRP 镜像（`twrp/build-stockkernel-twrp.sh` 产物）：

   ```sh
   # TWRP 里（root）
   dd if=/sdcard/recovery.img of=/dev/block/mmcblk0 bs=512 seek=80896 conv=notrunc
   sync
   dd if=/dev/block/mmcblk0 bs=512 skip=80896 count=12288 2>/dev/null | md5sum
   ```

2. **`/data` 要清空**：原厂 4.4 的 `/data` 是 FDE 加密的，8.1 的 `fs_mgr`
   看到没有有效 ext4 超级块会重新格式化。**先把要留的东西拷出来**，
   刷完后在 TWRP 里 `Wipe → Data`（或 `mkfs.ext4 /dev/block/mmcblk0p7`）。
   不格式化的话可能卡在开机加密界面。

3. 再按下面的步骤刷 `system.img`，最后刷 8.1 的 `boot.img`。

### 1. 把镜像传到设备

传输完**必须**校验 md5。推荐 MTP（不占 adb 带宽）：

```sh
mkdir -p "$WORK/mtp" && jmtpfs "$WORK/mtp"
cp system.img "$WORK/mtp/Internal shared storage/"
adb shell md5sum /sdcard/system.img        # 必须与主机 md5 相同
fusermount -u "$WORK/mtp"
```

其它方式（USB `adb push`、Wi-Fi adb、分块 `cat` 追加）与注意事项见
`docs/FLASH-RULES.md` §3。外置 SD 也可，TWRP 里路径是 `/external_sd`。

### 2. 在 TWRP 里刷 system

```sh
adb reboot recovery
# 确认是 root：输出 uid=0(root)
adb shell id

# 写入（1 GiB = 1024 个 1 MiB 块）
adb shell 'dd if=/sdcard/system.img of=/dev/block/mmcblk0p5 bs=1048576 count=1024'
adb shell sync

# 回读校验，必须与主机 system.img 的 md5 一致
adb shell 'dd if=/dev/block/mmcblk0p5 bs=1048576 count=1024 2>/dev/null | md5sum'
```

> TWRP 自带 adb 时 `adb shell` 有时是 uid 2000；用 TWRP 的
> **Advanced → Terminal**（一定是 root）执行上面的 `dd` 更稳。

### 3. 刷 boot（只在改了内核/ramdisk 时）

```sh
# 传 boot.img 到设备后，在 TWRP 里执行
adb shell 'dd if=/sdcard/boot.img of=/dev/block/mmcblk0 bs=512 seek=68608 conv=notrunc'
adb shell sync

# 回读：boot 占 6 MiB = 12288 个 512 字节扇区
adb shell 'dd if=/dev/block/mmcblk0 bs=512 skip=68608 count=12288 2>/dev/null | md5sum'
```

### 4. 重启与验证

```sh
adb reboot
adb shell getprop sys.boot_completed        # 期望 1
adb shell getprop ro.build.display.id       # 期望是刚编出来的构建号
```

第一次开机已经是预置 odex 的镜像，不需要等 `dex2oat`；如果卡在开机动画，
先看 `adb logcat -b crash` 和 `dmesg`。

### 刷单个文件（不走整镜像）

只改一两个 `.so`/APK 时，可以在 TWRP 里 `mount /system` 后覆盖，
但**必须补 SELinux 标签**：TWRP 的 `cp` 会重建 inode，标签退化成
`u:object_r:system_file:s0`，init 会拒绝启动对应服务（`healthd` 崩过一次整机）。
补标签用 TWRP 的 `/sbin/chcon`（TWRP 的 4.4 linker 跑不了 `/system/bin/toybox`），
正确值用运行时的 `restorecon -n -v <path>` 查。批量核对：

```sh
restorecon -n -v -R /system/bin /system/lib
# 期望 0 条 Relabeling
```

> `/system/vendor` 会报 ~265 条 `vendor_file -> system_file`，属正常：
> 本机 vendor 在 system 分区内、按路径规则该是 `system_file`，
> 且 cmdline 固定 `androidboot.selinux=permissive`，两种标签都能跑。

## 已知限制

- **Camera2 只走 legacy**：Camera1 API 完整；CameraX 预览/扫码可用，
  高级 Camera2 特性不支持。
- **AGPS 暂停**：原厂依赖的 `mtk_agpsd` 私有通道 8.1 没有，室外冷启动搜星较慢。
- **exFAT 不支持**：U 盘用 FAT32。
- **FM 放弃**：没有 8.1 FM HAL/App。
- 1080p 硬解是 `ByteBuffer + SoftwareRenderer` 的 YV12 路径，CPU 参与 de-tile，
  60 fps 片源余量不足。

## 参考项目

| 项目 | 用途 |
|---|---|
| [AOSP `android-8.1.0_r81`](https://android.googlesource.com/platform/manifest) + Android Go（`go_defaults_common.mk`） | 移植目标基线 |
| `android_kernel_lenovo_b8000-new`（3.4.67，公开仓库） | 内核基线（camera/lens/alsps/combo/sound/usb 改动都在此树上） |
| TWRP 4.4 树（`$TWRP44`） | recovery；B8000 的配置/打包脚本在 `$SRC/lenovo_b8000-twrp` |
| ASUS ME173X（MT6589）LineageOS 14.1 设备树 | PowerVR/EGL/窗口路径的公开参考，笔记见 `docs/archive/display-gpu/REFERENCE-ME173X.md` |
| 原厂 4.2.2 工厂包 / 4.4.2 全盘 dump | MTK 4.4 blob 与固件来源，索引见 `docs/FIRMWARE.md`；用到哪些、来自哪里见 `../device/lenovo/b8000/blob.md` |

## 文档索引

### 维护手册

| 文档 | 内容 |
|---|---|
| `AGENTS.md` | 工作规则、当前镜像与硬解基线的 md5 清单 |
| `docs/FLASH-RULES.md` | **刷机手册**：硬性规则、分区偏移、传输与校验、MTK 头名字、fastboot 限制、原厂 boot 恢复、镜像位置与 TWRP 重建 |
| `docs/FIRMWARE.md` | 原厂固件索引（4.2.2 工厂包 / 4.4.2 dump 的偏移、提取、md5） |
| `docs/PATHS.md` | 路径与设备身份约定（`$AOSP`/`$WORK` 等变量） |
| `docs/CAMERA-PORT.md` | 相机整条链（provider/HAL1 桥/4.4 HAL 宿主/硬编码器） |
| `../device/lenovo/b8000/blob.md` | 进镜像的 65 个二进制 blob 及来源 |
| `../device/lenovo/b8000/WIFI.md` | WiFi 维护 + 移植历史（含固定 MAC） |
| `../device/lenovo/b8000/SENSOR.md` | 传感器与自动亮度 |
| `../device/lenovo/b8000/VIBRATOR.md` | 振动链路 |
| `../device/lenovo/b8000/STORAGE.md` | microSD / USB OTG |
| `../device/lenovo/b8000/GPS.md` | GPS 集成与 AGPS 结论 |
| `../device/lenovo/b8000/PERMISSIONS.md` | 相册运行时权限（`default-permissions.xml`）与相机对焦音闪退（已修） |
| `docs/DEVICE-NOTES.md` | 无蜂窝配置、其它设备级注意事项 |
| `docs/B6000_B8000_Blade_MB_H302_20130815-3.pdf`、`docs/B6000_B8000_Blade_MB_h302-Si-20130816.pdf` | B6000/B8000 主板（H302）原理图/位号图 |

### 已结束项目（`docs/archive/`，只作查阅）

| 文档 | 内容 |
|---|---|
| `docs/archive/display-gpu/` | GPU/显示/旋转：`ARCH-CURRENT`、`STATUS-PVR-8.1`、`SUCCESS-WINDOW-PATH`、`GPU-ROTATION-RE`、`REV-WSEGL`、`CRASH-ANALYSIS`、`SF-CRASH-PROBE`、`runbook-window-probe`、`PORTING-MATRIX`（PVR/窗口路径分析）、`GPU-REVERSING`（1.12 blob 逆向手册）、`REFERENCE-ME173X`（同代平板参考） |
| `docs/archive/video/VIDEO.md` | H.264 硬解（维护 + 逆向合并版） |
| `docs/archive/audio/AUDIO-PORT.md` | 音频（ALSA + tiny HAL + legacy policy） |
| `docs/archive/bluetooth/` | 蓝牙 8.1 栈 + 4.4 逆向 |
| `docs/archive/power/` | 电源键卡死、关机充电、内核修复 |
| `docs/archive/misc/PORTING-PLAN.md` | 2026-11 的移植方案与 bring-up 日志（历史；现状看 README） |
| `docs/archive/misc/LENOVO-SOURCE-NOTES.md` | Lenovo 3.4.5 源码包的工作笔记（内核构建、触摸/显示、ramdisk 的注意事项；包已删除） |

## 从 bundle 恢复源码

改过的 AOSP 工程都打了 git bundle，放在 `bundles/<日期>/`
（当前 `bundles/2026-12-08/`），`INDEX.md` 里记录每个工程的基线、HEAD、
提交列表和大小。

基线是 `refs/tags/android-8.1.0_r81`，bundle 只含相对基线的增量，
里面只有 `HEAD` 一个引用（repo 检出是 detached HEAD）。

```sh
# 单个工程
cd $AOSP/frameworks/base
git bundle verify <bundle-dir>/frameworks-base.bundle     # 应输出 "is okay"
git fetch <bundle-dir>/frameworks-base.bundle HEAD
git checkout -b b8000 FETCH_HEAD

# 全部 AOSP 工程（device / twrp / manifest 单独处理）
B=$AOSP/b8000-work/bundles/2026-12-08
for b in "$B"/*.bundle; do
    case "$b" in *device-lenovo*|*lenovo-b8000-twrp*|*twrp-4.4-manifest*) continue ;; esac
    p=$(basename "$b" .bundle | tr '-' '/')
    [ -d "$AOSP/$p" ] || { echo "skip: $p"; continue; }
    ( cd "$AOSP/$p" && git bundle verify "$b" >/dev/null &&
      git fetch "$b" HEAD && git checkout -B b8000 FETCH_HEAD ) || echo "FAIL: $p"
done
```

`device/lenovo/b8000` 不在 repo manifest 里，bundle 是**完整历史**
（含所有提交，不依赖 AOSP 基线）：

```sh
git clone <bundle-dir>/device-lenovo-b8000.bundle $AOSP/device/lenovo/b8000
git -C $AOSP/device/lenovo/b8000 checkout -b b8000   # clone 出来是 detached HEAD
```

`verify` 报「lacks these prerequisite commits」说明接收方不是
`android-8.1.0_r81` 基线，重新 `repo sync` 到该标签再取。

### `lenovo_b8000-twrp`（TWRP 移植，独立仓库）

TWRP 移植（原 Lenovo 开源包的 `twrp/`）已拆成独立仓库，bundle 同样是完整历史：

```sh
git clone <bundle-dir>/lenovo_b8000-twrp.bundle $SRC/lenovo_b8000-twrp
git -C $SRC/lenovo_b8000-twrp checkout -b main
```

构建时需要 `$TWRP44`（TWRP 4.4 源码树）和自编译内核（`SRC_ZIMAGE`），
命令见 `docs/FLASH-RULES.md` §7.1。

### `twrp-4.4-manifest`（TWRP 4.4 的 manifest）

重建 TWRP 4.4 构建树用的 manifest，含 3 个本地修正（AOSP 换 TUNA 镜像、
`bootable/recovery` 改 `android-4.4`、裁掉 15 个不需要的工程）：

```sh
git clone <bundle-dir>/twrp-4.4-manifest.bundle $TWRP_MANIFEST
git -C $TWRP_MANIFEST checkout -b twrp-4.4-deprecated
```

之后按 `lenovo_b8000-twrp/README.md` §6.4 的 `repo init/sync` 流程同步
4.4 树，再用 `apply-twrp44-patches.sh` 打补丁。

## 仓库说明

`b8000-work` 跟踪文档、脚本、补丁和探针源码；`backups/`、`blobs/`、
`logs/`、`rescue/`、`sysroot/` 等大文件/现场数据只留本地（已在 `.gitignore`）。
`bundles/` 是导出的 git bundle（含二进制），随仓库提交，用于离线恢复源码。

截图默认不入库；只有 README 展示用的 `docs/screenshot-*.png` 例外（见 `AGENTS.md`）。

> 提交、备份与远端规则统一见 `AGENTS.md` 的「Git 规则」。
