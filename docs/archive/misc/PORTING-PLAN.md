# Android 8.1 (Go) 移植方案 — Lenovo Yoga Tablet 10 B8000-F

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK`/`$BLOBS` 等变量含义见 [../../PATHS.md](../../PATHS.md)。

MT8125 (as MT6589) · Linux 3.4.67 · 1 GB RAM · 1280x800 · eMMC

> 状态：**已实施并日常在用**（2026-12-03）。本文保留最初的方案、逐项
> 验证记录和踩坑历史；**各子系统的当前状态以 `../README.md` 和
> `device/lenovo/b8000/*.md` 为准**。文中 §11 是时间顺序的移植日志，里面的
> 「待验证/不可用/未完成」很多已经解决，不要据此判断现状。
> 本文所有数字都注明出处；标 `[实测]` 的条目是在本机用命令量出来的，
> 标 `[源码]` 的条目是读 AOSP/LineageOS 15.1 源码确认的，标 `[推断]` 的
> 条目尚未在设备上验证。
>
> 基线仓库：`$SRC/lenovo_b6000-8000_kernel_source`（TWRP + 工具链，已可用）
> 基线内核：`$KERNEL`（3.4.67，已能起来）

---

## 0. 结论

**可行，但这是完整的第三方 ROM 移植，不是"补完内核就能跑"。**

三层判断：

| 层 | 判断 |
|---|---|
| 内核 | **基本够用**。已编译、已在设备上跑起来（显示/adb/触摸），驱动覆盖 WiFi/BT/GPS/音频/相机/传感器/PVR/m4u。缺口是几个纯开关 + 一个可选的 seccomp 回移 |
| 用户空间 | **主要工作量**。8.1 的图形栈被 Treble 化（`libui` 强制 gralloc2 HIDL），需要 gralloc2 shim + 自写 HWC1；再加上 SELinux 策略、MT6628 的 WiFi 接线（驱动侧已确认可用）与 BT 栈、Go/体积 |
| 构建环境 | **已解决**。磁盘 128 G 可用、网络可达；仍缺 JDK 8（可用 sudo 装） |

时间量级（单人、有类似经验）：

| 里程碑 | 估计 |
|---|---|
| 首次进 adb shell | 2–6 周 |
| 显示 + 输入可用 | 再 2–4 周 |
| WiFi/BT | 2–8 周（不确定性最大） |
| SELinux enforcing + 可日常使用 | 再 4–8 周 |
| 合计 | 3–6 个月；最小可用版 1.5–2 个月 |

**不建议的路线**：8.1 GSI / Project Treble（无 vendor 分区，system 只有 1 GiB 也没地方切）。

---

## 1. 构建环境

### 1.1 当前状态 `[实测]`

```
pwd      $AOSP
磁盘      /dev/sda2 197G, 可用 128G
CPU       5 核
内存      7 GB（无 swap）
repo      `repo`（在 PATH 里）  (已安装)
git       2.43.0
python3   3.12.3 / python2.7.18 都在
ccache    4.9.1
javac     MISSING  ← 必须解决
```

网络（`curl -o /dev/null -w %{http_code}`）：`github.com` 200、`android.googlesource.com` 200、
`deb.debian.org` 200、`archive.ubuntu.com` 200、`pypi.org` 200、`api.adoptium.net` 200。

> **注意**：`$SRC/lenovo_b6000-8000_kernel_source/AGENTS.md` §12.3 写"只有
> api.github.com 可达、git clone 会失败"，这条**已经过时**，可以按本文件为准更新。

### 1.2 必须先做的几件事

1. **装 JDK 8**（8.1 平台构建硬性要求；本机有 sudo）。
   Debian/Ubuntu 仓库若没有 `openjdk-8-jdk`，用用户级 tarball 装到 `~/opt`：

   ```sh
   # 方案 A：apt（能装就最省事）
   sudo apt-get install -y openjdk-8-jdk
   # 方案 B：Adoptium Temurin 8 tarball（api.adoptium.net 已验证可达）
   mkdir -p ~/opt && cd ~/opt
   curl -L -o jdk8.tar.gz "https://api.adoptium.net/v3/binary/latest/8/ga/linux/x64/jdk/hotspot/normal/eclipse"
   tar xf jdk8.tar.gz && export JAVA_HOME=~/opt/jdk8u<...>
   ```

   `JAVA_HOME` 必须指向 JDK 8；AOSP/LineageOS 15.1 用 **Jack**，JDK 9+ 会直接失败。

2. **swap / zram**：7 GB 编 8.1 偏紧（`soong_build` + Jack + ninja 峰值会顶到 6–8 GB）。
   建议先加一个 8 GB swapfile：

   ```sh
   sudo fallocate -l 8G /swapfile && sudo chmod 600 /swapfile
   sudo mkswap /swapfile && sudo swapon /swapfile
   ```

3. **ccache** 放独立目录（`CCACHE_DIR=~/ccache`，建议 20 G 上限），重编时能省一半时间。

### 1.3 源码获取：用 AOSP + 国内镜像（推荐）

**选 AOSP 8.1.0_r81，不选 LineageOS 15.1**：

| 维度 | AOSP 8.1.0_r81 | LineageOS 15.1 |
|---|---|---|
| Go 构建风味 | 上游自带 `target/product/go_defaults.mk` / `go_defaults_common.mk` `[实测 HTTP 200]` | 也有，但继承了 Lineage 附加组件 |
| system 体积 | 更小（无 Lineage 应用/服务）→ 对 1 GiB 友好 | 更大，还要额外裁 |
| 设备树 | 自己写（反正 HWC/gralloc 也要自己写） | 有大量 legacy 设备便利设施，但本机没有可用的 8.1 设备树 |
| 源码获取 | TUNA/USTC/BFSU 镜像，**快 20 倍以上** | 官方只有 googlesource/GitHub，无国内镜像 |
| 需要的特性 | 我们不需要 OTA/Updater/Lineage 定制 | — |

**镜像实测**（`git clone --depth=1 platform/build`，27 MB）：

| 源 | 耗时 | 速度 |
|---|---|---|
| `mirrors.tuna.tsinghua.edu.cn` | 2 s | ~13 MB/s |
| `mirrors.ustc.edu.cn` | 3 s | ~9 MB/s |
| `mirrors.bfsu.edu.cn` | 3 s | ~9 MB/s |
| `android.googlesource.com` | 56 s | ~0.5 MB/s |

TUNA / USTC / BFSU 三个镜像都有 `android-8.1.0_r1` … `android-8.1.0_r81` 分支
（`git ls-remote` 实测）；`android-8.1.0_r81` 是 8.1 的最后一个版本。

**命令**（TUNA，`~/bin/repo` 已存在）：

```sh
export REPO_URL='https://mirrors.tuna.tsinghua.edu.cn/git/git-repo'   # 200 OK 实测
cd $AOSP
repo init -u https://mirrors.tuna.tsinghua.edu.cn/git/AOSP/platform/manifest \
          -b android-8.1.0_r81
repo sync -c --no-tags --optimized-fetch --prune -j4 --depth=1
```

* `--depth=1` 把源码从 ~50–60 GB 压到 ~25–30 GB（128 GB 可用空间下更稳），
  代价是没有 git 历史；`repo sync` 增量更新仍然可用。
* 需要 Lineage 某个组件时再单独从 `https://github.com/LineageOS/...`
  取（`lineage-15.1` 分支存在，GitHub 实测可达），不必整体切到 Lineage。
* `~/bin/repo` 是 repo 2.x，配合 git 2.43 与 python3 正常；8.1 的部分构建脚本
  还要 python2（本机有 2.7.18）。

**Go 产品**：AOSP 8.1 没有现成的 arm Go 产品，所以在自己的
`device/lenovo/b8000/*.mk` 里继承 `$(SRC_TARGET_DIR)/product/go_defaults_common.mk`
并加 `ro.config.low_ram=true`，而不是指望 `lunch aosp_arm-user` 直接是 Go。

### 1.4 Ubuntu 24.04 特有的两个坑（P0 已踩到并修好）

AOSP 8.1 是 2017 年的树，预编译工具假定的是老发行版：

1. **`/usr/bin/python` 必须存在且是 Python 2。**
   `prebuilts/clang/host/linux-x86/clang-4053586/bin/{clang,clang++}` 是
   `#!/usr/bin/python` 的 py2 包装脚本；24.04 只有 `python3`，于是
   `ccache: FATAL: .../clang++: execv returned (No such file or directory)`。
   修复：`sudo ln -s /usr/bin/python2.7 /usr/bin/python`
   （`shim/python` 只对 PATH 生效，对 shebang 无效）。
2. **`libncurses.so.5` / `libtinfo.so.5` 缺失。**
   24.04 只带 ncurses 6，`clang.real` 直接报
   `error while loading shared libraries: libncurses.so.5`。
   修复：装 bionic 的两个 deb（`archive.ubuntu.com` 的 `pool/main/n/ncurses/`
   里版本 `6.1-1ubuntu1.18.04.1`）：

   ```
   libtinfo5_6.1-1ubuntu1.18.04.1_amd64.deb
   libncurses5_6.1-1ubuntu1.18.04.1_amd64.deb
   ```

   若后面 32 位 host 工具（`HOST_2ND_ARCH=x86`）报同样的错，再补 i386 版本，
   需要先 `dpkg --add-architecture i386` 并装 `libc6:i386`。
3. **Jack server 的 TLS 握手失败（`Communication error with Jack server (35)`）**
   AOSP 8.1 仍用 Jack；`jack-admin` 用 **curl** 带客户端证书访问 Java 服务端。
   JDK 8u321+ 默认在 `java.security` 里禁用了 `TLSv1, TLSv1.1`
   （`jdk.tls.disabledAlgorithms=SSLv3, TLSv1, TLSv1.1, RC4, ...`），而
   Jack 1.3-a11 的服务端只提供 TLSv1 → 握手直接被关闭
   （`openssl s_client` 显示 `read 0 bytes`，curl 报 `SSL error ... (35)`）。
   修复（会改系统的 JDK 配置，只适合构建机）：

   ```sh
   f=/usr/lib/jvm/java-8-openjdk-amd64/jre/lib/security/java.security
   sudo cp $f $f.orig
   sudo sed -i 's/SSLv3, TLSv1, TLSv1.1, RC4/SSLv3, RC4/' $f
   ```

   改完必须 `jack-admin kill-server` 后重新 `start-server`（旧进程仍带着旧设置）。
   验证：`prebuilts/sdk/tools/jack-admin server-stat` 能返回统计信息。
   备选方案：`export ANDROID_COMPILE_WITH_JACK=false`
   （`build/core/config.mk:639` 会让 `DEFAULT_JACK_ENABLED` 为空，回落到
   javac + dx，更慢但绕开 Jack）。
4. **`dex2oatd` 在 83% 处中止：`ANDROID_DATA not set and /data does not exist`**
   （`art/runtime/utils.cc:762`，`GetAndroidDir("ANDROID_DATA", "/data")`）。
   构建机没有 `/data` 目录就会 FATAL。别去动系统 `/data`，在 `env.sh` 里给一个
   仓库内目录即可：

   ```sh
   export ANDROID_DATA=$WORK/android-data
   mkdir -p "$ANDROID_DATA/dalvik-cache"
   ```
5. **构建期 `dex2oatd` 加载 boot image 失败**（83% 处）
   `Failed to mmap at expected address, mapped at 0x... instead of 0x70309000`
   → `Dex file fallback disabled, cannot continue without image`。
   ART 的 boot image 是固定地址布局（`boot.art@0x70000000`、oat@`0x70309000`、
   `boot-framework.art@0x70809000`），这次 mmap 只是 hint（`reuse=false`，
   见 `art/runtime/mem_map.cc:408`），内核把 4.6 MB 的请求挪到了
   `0x75a651600000`。用 `setarch -R`（关 ASLR）**无效**；单独写个小程序在
   0x70309000 处 mmap 反而能成功，说明是该进程内既有 image 布局导致的。
   结论：host 侧 dexpreopt 在这台机器上不可用，构建时加

   ```
   make -j4 WITH_DEXPREOPT=false
   ```

   副作用：不预编译 odex，`system` 小 200–300 MB（对 1 GiB 分区反而有利），
   但设备首次启动要自己 dex2oat（耗时长，需要 `/data` 有 2–3 GB 空间）。
   若以后确实需要 host dexpreopt，再研究去掉 `--runtime-arg -Xnorelocate`
   或调整 image base。


---

## 2. 已确认的事实

### 2.1 内核：3.4.67 这棵树是可用基线 `[实测]`

`$KERNEL/out/target/product/blade10/obj/KERNEL_OBJ/vmlinux`
（118 MB，含 kallsyms）里的符号：

| 子系统 | 证据 |
|---|---|
| 显示 | `mtkfb_probe`（mtkfb，RGB565 `/dev/fb0`） |
| 触摸 | `tpd_probe`、`tpd_local_init`（S7300） |
| WiFi/BT/GPS | `wlanProbe`、241 × `wlan*`、306 × `mtk_wcn*`、`wmt_lib_init`；**设备实测是 MT6628**（`ProjectConfig.mk` 也是 `MTK_COMBO_CHIP = MT6628`），自编 vmlinux 里有 `mtk_wcn_wlan_6628_init` |
| 音频 | 737 × `snd*`、52 × `audio*`、`CONFIG_MTK_SOUND=y` |
| 相机 | 43 × `camera*`（MTK camera 无 CONFIG 开关，Makefile 无条件编译） |
| 传感器/电源 | 194 × `sens*`、`battery*`、`charger*`、`accdet*`、`leds*` |
| 图形内存/GPU | `m4u_probe`、`CONFIG_PVR_SGX_MT6589=y`、`CONFIG_MTK_JPEG=y` |
| Android 基座 | `binder_init`、`ashmem_init`、`ion_device_create`、`CONFIG_SW_SYNC`、`CONFIG_ZRAM`、`CONFIG_ANDROID_LOW_MEMORY_KILLER` |

结论：**驱动侧不是风险点**。

### 2.2 分区表（修正 `twrp/README.md` §2.1 的错误） `[实测]`

用工厂包的 `MBR` / `EBR1` 解出，并用 `system.img`（Android sparse，1 GiB）交叉验证：

| 分区 | 设备 | 起点 | 大小 | 证据 |
|---|---|---|---|---|
| system | `mmcblk0p5` | `0x4700000` | **1024 MiB** | EBR1 第 1 项 `LBA=0x20400`，`0x680000 + 0x20400*512 = 0x4700000`；sparse 头 `262144 × 4096` |
| cache | `mmcblk0p6` | `0x44700000` | 126 MiB | EBR1 第 2 项 |
| data | `mmcblk0p7` | `0x4c500000` | 剩余（16 G 机型约 12.8 GiB） | EBR1 第 3 项 |
| boot | 裸偏移 | `0x2780000` | 6 MiB | `partition_define_private.h` |
| recovery | 裸偏移 | `0x2d8000` | 6 MiB | 同上 |

scatter 里的 `ANDROID 0x4700000` / `CACHE 0x44700000` / `USRDATA 0x4c500000` 与此
完全吻合，可作第三方证据。

> `twrp/README.md` §2.1 的 "system 650 MB / cache p6 126 MB / data 1 GB / fat 剩余"
> 来自 3.4.5 那棵树里 `partition_define.c` 的旧表（那是另一个 variant/年代的布局），
> **不要拿它做体积预算**。

三条直接后果：

1. **system 1 GiB 是 8.1 的硬约束**（见 §6）。
2. boot 6 MiB 够：自编 zImage 约 3.40 MB + 8.1 ramdisk 约 1.5–2 MB；lk 能解 XZ
   （原厂 zImage 就是 XZ），必要时内核改 XZ 还能再省 ~1 MB。
3. cache 126 MiB 对 8.1 无影响（不走 OTA）。

### 2.3 厂商用户空间的实际形态 `[实测]`

从 stock `system.img`（`$WORK/44/system.img`）解出：

```
/lib/hw/  audio.primary.default.so  audio_policy.default.so  camera.default.so
          gps.default.so  gralloc.default.so  hwcomposer.mt8389.so
          sensors.default.so  lights.default.so  power.default.so  keystore.default.so
/bin/     6620_launcher  6620_wmt_concurrency  wpa_supplicant  mtkbt  mtk_agpsd
          mediaserver  rild  nvram_agent_binder  pq  aee
build.prop  ro.mediatek.platform=MT6589  ro.mediatek.version.release=ALPS.JB2.MP.V1.17
            wifi.interface=wlan0  wifi.tethering.interface=ap0  wifi.direct.interface=p2p0
            ro.opengles.version=131072 (GLES 2.0)
```

三个好消息：

1. **可执行文件是 PIE（`ET_DYN`）** —— `readelf -h` 验过 `6620_launcher`、
   `wpa_supplicant`、`mtkbt`。没有 4.x 老 blob 的"非 PIE 跑不起来"问题。
2. `gralloc.default.so`、`audio.primary.default.so`、`sensors.default.so`、
   `lights.default.so` 的 `DT_NEEDED` 只有 `liblog/libcutils/libc/libm/libstdc++`
   —— **纯 C ABI**，可以在 8.1 下安全 `dlopen` 复用。
3. 唯一的 C++ 依赖雷在 **HWC**：`hwcomposer.mt8389.so` 依赖 `libui.so` 和
   `libsync.so`（旧 `android::Fence` 在 7.0 之后并入 libui），跨 8.1 的
   `libui` 几乎必然缺符号/布局不符。

### 2.4 Android 8.1 侧的关键事实 `[源码]`

| 事实 | 出处 | 影响 |
|---|---|---|
| HWC1 构建路径**仍在** | `frameworks/native/services/surfaceflinger/Android.mk`：`TARGET_USES_HWC2=false` 时编 `SurfaceFlinger_hwc1.cpp` + `HWComposer_hwc1.cpp` | 不需要写 HWC2 / composer@2.1 HAL |
| `libui` **无条件**走 gralloc2 | `libs/ui/Android.bp` 只编 `Gralloc2.cpp`；`GraphicBufferAllocator` 用 `Gralloc2::Allocator` | **必须**提供 `android.hardware.graphics.mapper@2.0` passthrough |
| 传统 USB gadget 仍支持 | `system/core/rootdir/init.usb.rc`：`sys.usb.configfs=0` 分支写 `/sys/class/android_usb/android0/...` | USB/adb **不用**改内核 gadget，也不用 configfs 回移 |
| audio HAL 最低 2.0 | `hardware/libhardware/include/hardware/audio.h`：`AUDIO_DEVICE_API_VERSION_MIN = 2_0` | MTK JB2 HAL 是 2.0，可复用 |
| Go 是构建风味 | `build/target/product/go_defaults.mk` 存在（继承 `go_defaults_common.mk`） | 8.1 Go 不需要额外内核/HAL 能力 |
| zygote seccomp 可跳过 | `frameworks/base/core/jni/com_android_internal_os_Zygote.cpp`：`if (!gIsSecurityEnforced) { ALOGI("seccomp disabled by setenforce 0"); return; }` | **SELinux permissive 时不做 seccomp filter**，可先不回移 seccomp |

### 2.5 内核配置缺口 `[实测]`

| 配置项 | 现状 | 8.1 是否需要 | 工作量 |
|---|---|---|---|
| `CONFIG_SECCOMP` / `SECCOMP_FILTER` | 未设置；`kernel/seccomp.c` 只有 88 行（3.4 的 mode 1） | enforcing 时 zygote 必需；permissive 可跳过 | 回移 ~300 行；`entry-common.S` 的 `_TIF_SECCOMP` 钩子与 `TIF_SECCOMP` 编号**已存在** |
| `CGROUP_FREEZER` / `CGROUP_DEVICE` | 未设置（`init/Kconfig:605/611` 有） | init 挂 cgroup | 打开即可 |
| `CONFIG_KEYS` | 未设置（`security/Kconfig:7` 有，`security/keys` 代码在） | 建议；只有 FBE 硬需 | 打开即可 |
| `FHANDLE` / `DEVTMPFS` / `CONFIGFS_FS` / `USB_CONFIGFS` | 未设置 | **非必需**（8.1 走传统 `android_usb`）；TWRP overlay 已证明可开 | 需要就开 |
| `NETFILTER_XT_TARGET_CT` | 未设置 | netd 热点/NAT | 打开即可 |
| `TASKSTATS` | 未设置 | 可选（电量统计） | 可选 |
| `MEMCG` | 3.4 里叫 `CGROUP_MEM_RES_CTLR` | 8.1 可选 | 可选 |
| SELinux | `SECURITY_SELINUX=y`，`AVC_STATS`/`DEVELOP`/`BOOTPARAM` 已开，`CHECKREQPROT_VALUE=1` | 够用 | 建议改 `CHECKREQPROT_VALUE=0` |
| ION/ASHMEM/BINDER/SYNC/ZRAM/LMK | 全部已开 | — | — |
| `DM_CRYPT` | 已开 | FDE | — |

---

## 3. 用户空间组件矩阵

> 这张表的「判断」列是最初的计划；**实际落地情况见
> `../README.md`（2026-12-03 实机状态）**，例如 camera 已经落地、
> GPS 已经可用，不要按本表的「可试」判断现状。

| 组件 | 4.x blob | 8.1 要求 | 判断 |
|---|---|---|---|
| gralloc | `gralloc.default.so`（gralloc0 + ION） | `mapper@2.0` HIDL | **写 shim**（C ABI，干净） |
| HWC | `hwcomposer.mt8389.so`（HWC1，依赖 libui/libsync C++ ABI） | HWC1 路径可用（`TARGET_USES_HWC2=false`） | **自写最小 HWC1**（全 GPU 合成 + fb0 present），绕开 ABI |
| EGL/GLES | PVR SGX544 `libEGL.so`/`libGLESv2.so` | 可用，但要吃 gralloc handle | 中；需 `eglCreateImageKHR` 与 shim 的 handle 布局对齐 |
| audio | `audio.primary.default.so`（API 2.0） | min 2.0 | 可复用（随包带旧 `libstdc++.so`） |
| camera | `camera.default.so`（HAL1） | 8.1 仍收 HAL1 | **已落地**：provider 2.4 + HAL1 proxy + 4.4 HAL 宿主；预览 / 2560×1920 拍照 / 触控对焦 / 640×480 H.264+AAC 录像可用（见 `../CAMERA-PORT.md` §0/§0.1） |
| sensors / lights / power | HAL 1.0 / trivial | 兼容 | 可复用 |
| gps | `gps.default.so` + `mnld`/`libmnlp` | `gnss@1.0` 默认实现包 legacy `gps.h` | **已落地**：standalone 可用，室外可定位；AGPS 暂停（`GPS.md` §11），`mtk_agpsd` 未部署 |
| keystore | `keystore.default.so` | keymaster@3.0 | 用 AOSP 软件 keymaster，不用 MTK 的 |
| **WiFi** | MT6628 + `wpa_supplicant v2.1-devel`（`-Dnl80211`）+ `mtk_wmtd` | `wificond`(nl80211) + supplicant@1.0 / AOSP 2.8 | **可行**（驱动是 cfg80211，见 §5.1），需补 `wlan.driver.status` glue |
| **BT** | `mtkbt` 整套栈 | fluoride + `bluetooth.default.so` + `libbt-vendor` | 难，可后置 |
| FDE | — | `dm-crypt`（`CONFIG_DM_CRYPT=y`） | 可用；stock `/data` 已加密，必须格式化 |

---

## 4. 风险排序

1. ~~**WiFi**~~ —— **风险已基本排除**（设备实测：MT6628 + cfg80211 + nl80211 supplicant，见 §5.1）。剩下的是 8.1 侧的 glue 和实测。
2. **1 GiB system 分区** —— 体积预算（§6）。
3. **gralloc2 shim + 自写 HWC1 + PVR handle 兼容** —— 量大但路径明确。
4. **SELinux 策略** —— 规则量大；可先 permissive。
5. **BT / 相机 / 热点** —— 可降级为"后续"。
6. ~~构建机资源~~ —— 已解决（磁盘 128 G，网络通；只差 JDK/swap）。

---

## 5. 未决问题（动手前应取证）

### 5.1 WiFi 可行性（已用设备实测，结论：可行）

**设备实际是 MT6628，不是 3.4.67 树 `.config` 里写的 MT6620。**
用一次性探针脚本（`/data/local/tmp/probe.sh`，单次 iovyroot，产物落在
`/data/local/tmp/probe/`，已 pull 到本机）在 **原厂 3.4.67 + Android 4.4.2** 上取得：

| 项 | 实测 |
|---|---|
| 芯片 | `[mediatek.wlan.chip]: [MT6628]`、`chipid 0x6628`；`ProjectConfig.mk`: `MTK_COMBO_CHIP = MT6628`、`MTK_WLAN_CHIP = MT6628` |
| 驱动形态 | **内建**（`/proc/modules` 为空、`/system/lib/modules` 无 `.ko`）；`/sys/module/cfg80211` 存在 |
| cfg80211 | **363 个 `cfg80211*` 符号**；`wiphy_new`、`cfg80211_connect_result`、`cfg80211_scan_done`、`cfg80211_disconnected` 齐全 |
| 驱动 ops | `mtk_cfg80211_scan` / `connect` / `disconnect` / `add_key` / `get_key` / `del_key` / `set_default_key` / `get_station` / `join_ibss` / `leave_ibss` / `set_power_mgmt` / `pmksa` / `remain_on_channel` / `mgmt_tx` 全部出现在 kallsyms |
| 厂商 supplicant | `wpa_supplicant v2.1-devel-4.4.2`，`/init.rc` 里以 **`-iwlan0 -Dnl80211`** 启动（**不是 wext**） |
| 设备节点 | `/dev/wmtWifi`(154)、`/dev/wmtWifi`、`/dev/stpwmt`(190)、`/dev/stpbt`(192)、`/dev/stpgps`(191)、`/dev/wmtdetect` |
| 固件 | `/system/etc/firmware/WIFI_RAM_CODE_MT6628`、`mt6628_patch_e2_0_hdr.bin`、`mt6628_patch_e2_1_hdr.bin`、`mt6628_ant_m1.cfg` |
| WEXT 兼容 | `/proc/net/wireless` 存在（`CONFIG_CFG80211_WEXT`） |
| 热点 | `/system/bin/hostapd`（MTK 自带，318 KB） |

驱动源码注册的 ops（`mediatek/kernel/drivers/combo/drv_wlan/mt6628/wlan/os/linux/gl_init.c:835`）
与运行内核 kallsyms 完全对得上；**自编 vmlinux 里也有
`mtk_wcn_wlan_6628_init`、`mtk_cfg80211_connect/scan/disconnect`**，
两边 wifi 相关符号 1305 vs 1373（差异只是 WAPI 和 `KALLSYMS_ALL` 造成的数据符号）。
→ **自编内核跑的是同一个 MT6628 driver。**

**能支持**：STA 扫描 / connect / disconnect / WPA2（`add_key`）/ 信号强度
（`get_station`）/ P2P（`remain_on_channel` + `mgmt_tx`）。8.1 的 `wificond` 和
AOSP `wpa_supplicant` 2.8 走的正是这套 nl80211 通用接口。

**端到端验证（WiFi 已打开并连上，全部用普通 adb 读取，未用 root）**：

```
wlan.driver.status           ok          # /dev/wmtWifi 已写 "1"
/sys/class/net               wlan0, p2p0
ifconfig wlan0               ip <IP> mask 255.255.255.0 up running
dhcp.wlan0.result            ok
dhcp.wlan0.gateway           <网关>   dns1 <DNS>
/proc/net/wireless           wlan0: level 220
/proc/net/dev                wlan0 RX 264457 B / 1087 pkt, TX 150915 B / 1385 pkt, 0 err/drop
ping -c3 <网关>              3/3 收到, 0% loss, 1.35–3.38 ms
ping -c2 www.baidu.com       2/2 收到, 0% loss, 22 ms   ← 外网+DNS 通
```

`logcat -s wpa_supplicant` 直接给出了 nl80211 路径的证据：

```
nl80211: Drv Event 33 (NL80211_CMD_TRIGGER_SCAN) received for wlan0
nl80211: Drv Event 34 (NL80211_CMD_NEW_SCAN_RESULTS) received for wlan0
nl80211: Received scan results (13 BSSes)
nl80211: Associated with 00:03:7f:50:a0:3c / Associated on 2412 MHz
```

即：**扫描、关联、DHCP、加密网络数据转发全部跑在 cfg80211/nl80211 上**，
不是 WEXT 私有路径。

**不支持的 op（8.1 会退化，不致命）**：

| 缺的 op | 影响 |
|---|---|
| `.sched_scan_start/stop` | 无 PNO / 扫描卸载；`wificond` 报错后回落普通扫描 |
| `.start_ap` / `.change_beacon` / `.stop_ap` | nl80211 开不了热点 → 热点沿用 MTK `hostapd`（非核心功能） |
| `.set_cqm_rssi_config` | 无 RSSI 阈值回调（可选） |
| `.dump_station` / `.del_station` | 热点客户端统计不全 |

**8.1 里必须补的一处 glue**：原厂靠 `/init.rc` 的
`on property:wlan.driver.status=ok → write /dev/wmtWifi "1"`（以及 `unloaded → "0"`）
给 combo 上电。`wificond` 不走这条路径 → 需要在 legacy `libwifi-hal`
（`wifi.c` 的 `wifi_load_driver()`）里 `property_set("wlan.driver.status","ok")`，
或在自己的 init rc 里 hook。

**⚠ 芯片选择不在 `.config` 里**：`combo/drv_wlan/Makefile` 是按 make 变量
`MTK_WLAN_CHIP` 选目录的（`ifeq ($(SUPPORT_MT6628), yes) → obj-y += mt6628/`），
而 `MTK_WLAN_CHIP` 来自 `mediatek/config/blade10/ProjectConfig.mk`。
这就是为什么 `.config` 里只有 `CONFIG_MTK_COMBO_CHIP_MT6620=y`，编出来的
vmlinux 里却是 `mtk_wcn_wlan_6628_init`。**换 project / 改 ProjectConfig 会
静默换成 MT6620 驱动**，每次编内核都要确认 `MTK_WLAN_CHIP = MT6628`
（同 AGENTS §6.2 的 `-D` 宏陷阱）。

**仍需实测（8.1 起来后）**：AOSP `wpa_supplicant` 2.8 能否对这条路完成
scan/assoc/4-way；`wificond` 的 `NL80211_CMD_TRIGGER_SCAN`/`GET_SCAN`/`CONNECT`
是否都能拿到正确回调。这是唯一还需要真机验证的点，但已不是"未知风险"。

> 取证方式备忘：`iovyroot` 的 `system()` 入参只有 **126 字节**，长命令会被截断；
> 正确用法是 `iovyroot sh /data/local/tmp/probe.sh`（一次运行收集全部），
> 且它给的 uid 0 仍带 `u:r:shell:s0` 上下文，`dmesg` 会被 SELinux 拒绝
> （`avc: denied { syslog_read }`），不要指望内核日志。

### 5.2 其它待验证项

| 项 | 怎么验 |
|---|---|
| MTK HWC 报告的 `HWC_DEVICE_API_VERSION` | 反汇编 `hwcomposer.mt8389.so` 的 `open`，或干脆不复用（推荐） |
| PVR `libEGL` 在 8.1 的 `libutils` 下能否 `dlopen` | 写个最小 `eglGetDisplay` 测试程序，交叉编译到设备上跑 |
| `camera.default.so` 的 `module_api_version` | `strings`/反汇编，或直接用 8.1 的 `camera_module_t` 加载看日志 |
| rame 8.1 的 `/system` 实际体积 | P0 编完 generic 后量 `out/target/product/.../system.img` |

---

## 6. 体积预算（1 GiB system）

### 6.1 实测（P0 已量）

`lunch aosp_arm-user` + `make -j4 WITH_DEXPREOPT=false` 构建成功（8h13m，含重试），
产物在 `out/target/product/generic/`：

| 项 | 实测值 |
|---|---|
| `system/` staging 目录 | **489 MiB** |
| `vendor/` staging 目录 | **8 MiB** |
| `system.img` 表面大小 | 2 GiB（generic 产品的分区尺寸，不是内容） |
| `system.img` 实际数据（`du`） | 523 MiB |
| `vendor.img` 实际数据 | 12.8 MiB |

staging 目录的分项：`app` 118 M、`priv-app` 114 M、`lib` 105 M、`framework` 58 M、
`fonts` 42 M、`usr` 25 M、`bin` 11 M。

### 6.1b 真实设备产品（P2 产物，最终数字）

`lunch aosp_b8000-user`（`aosp_base.mk` + `go_defaults_common.mk`）+
`make -j4 WITH_DEXPREOPT=false systemimage .../ramdisk.img`，构建 2h01m：

| 项 | 实测值 |
|---|---|
| `system.img` | **1,073,741,824 B（正好 1 GiB，由 BoardConfig 强制）** |
| `system.img` 实际占用 | **369.8 MiB**（`dumpe2fs`: 262144 块 ×4 K，free 167472 → 剩余 **654.2 MiB**） |
| `system/` staging | 337 MiB |
| `ramdisk.img` | 1,110,272 B（含 `init`、`fstab.mt6589`、`init.mt6589.rc`、`ueventd.mt6589.rc`、sepolicy） |
| `boot.img`（MTK 头） | **4,524,032 / 6,291,456 B，余 1,767,424 B** |
| `boot.img` 头 | kernel `0x10008000`、ramdisk `0x11000000`、tags `0x10000100`、2048 页；两段 MTK 头 `0x58881688` + `KERNEL`/`RECOVERY` 校验通过 |

**结论：比预估宽松得多。**Go 基线（`aosp_base` 而非 `full`）只有 370 MiB，
1 GiB 分区还剩 654 MiB 给 MTK blob + shim + 后续 HAL，不需要重分区。

### 6.2 设备上的预算推算

| 项 | 大小 |
|---|---|
| AOSP 8.1 arm（无 dexpreopt） | 489 MiB |
| vendor 内容并入 `/system/vendor`（非 Treble） | +8 MiB |
| MTK 4.4 厂商 blob（PVR EGL/GLES、camera、audio、wifi/bt、sensors…） | +150–250 MiB（推断） |
| Go 配置 + 裁剪（去掉用不到的应用/字体/语言） | −50–150 MiB |
| **合计** | **约 600–750 MiB** ← 1 GiB 装得下，余量 250–400 MiB |

对比：如果保留 dexpreopt，同样内容会多 200–300 MiB（odex/vdex），
落在 800–1050 MiB，正好卡在 1 GiB 的边上。**所以 `WITH_DEXPREOPT=false`
是这台机器的正确选择**，不是权宜之计。

代价：设备首次开机要自己 dex2oat，需要 `/data` 有 2–3 GB 空闲、耗时可能 10–30 分钟
（MT6589 四核 A7）。stock 4.2.2 的 system 是 667 MB（1 GiB 分区装满）可作参照。

### 6.3 缓解手段（按代价排序）

1. Go + 裁包（去掉 Lineage 附加应用、多余字体/语言、`webview` 换小版本）；
2. `WITH_DEXPREOPT := false`（已采用）；
3. 最后手段：改 `MBR`/`EBR1` + `partition_define.h` 重新分区（system 2 GB、
   data 缩到 8 GB）。风险：全盘重刷、要改内核表、MTK dumchar/PMT 一起动。

---

## 7. 分阶段路线

每阶段都写了"检查点"和"回退"，照
`$SRC/lenovo_b6000-8000_kernel_source/AGENTS.md` §9 的实验方法论走。

### P0 环境与工具链（1–2 天）

* 装 JDK 8、加 swap、设 ccache。
* `repo init -u https://github.com/LineageOS/android -b lineage-15.1`（或 AOSP
  `android-8.1.0_r1` + 少量 Lineage 仓库，视是否需要 Lineage 特性）。
* **先编 `aosp_arm`/generic**，确认 32 位 art/zygote 能出镜像。
* 检查点：`out/target/product/generic/system.img` 能生成；记录其体积（作为 §6 基线）。

### P1 内核（1 周内，可与 P0 并行）

* 在 `$KERNEL` 上只加纯开关：
  `CGROUP_FREEZER`、`CGROUP_DEVICE`、`KEYS`、`NETFILTER_XT_TARGET_CT`
  （需要再加 `DEVTMPFS`/`CONFIGFS`/`USB_CONFIGFS`）。
* 用 `build-twrp.sh` 同款 pty 手法（`script -qec`，见 AGENTS §6.1），
  编完**先不改 seccomp**。
* 检查点：zImage 起来，display/adb/touch/TWRP 四项不回归；
  与原厂内核的 `/proc/kallsyms` 对一遍。
* 回退：内核 `.config` 有备份（`build-twrp.sh` 已有先例）。

**P1 执行结果（编译侧已完成）**

改动落在 `mediatek/config/blade10/autoconfig/kconfig/project`（项目级片段，
每次 `makeMtk` 都会重新合并，不会被 `out/` 覆盖）：

```kconfig
CONFIG_CGROUP_FREEZER=y
CONFIG_CGROUP_DEVICE=y
CONFIG_KEYS=y
CONFIG_NETFILTER_XT_TARGET_CT=y
CONFIG_NETFILTER_XT_MATCH_OWNER=y
CONFIG_SECURITY_SELINUX_CHECKREQPROT_VALUE=0
CONFIG_KALLSYMS_ALL=n            # 6 MiB 分区放不下完整 TWRP ramdisk 时的关键
```

构建：

```sh
export PATH=$PWD/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.6/bin:$PATH
script -qec "./makeMtk -t -o=TARGET_BUILD_VARIANT=user blade10 r k" /dev/null
```

结果：

| 项 | 值 |
|---|---|
| `.config` 生效 | 6 项全部 `=y`；`KALLSYMS_ALL` 已 `is not set` |
| `vmlinux` 符号 | `freezer_subsys`、`devices_subsys`、`key_alloc`、`key_put`、`owner_mt_reg` |
| `zImage` | **3,408,024 B**（原 3,404,896 B，+3.1 KB 来自新选项） |
| 打包后 recovery | **5,947,392 / 6,291,456 B，余 344,064 B**（未裁剪 TWRP ramdisk） |
| 产物 | `twrp/out/twrp-p1-p1kernel.img`（md5 `db42c689…`）、`twrp/out/zImage-p1` |

待办：刷 recovery 分区做 4 项不回归验证（设备当时未连接）。

**P1 真机验证（2026-11-02，刷 recovery 分区，boot 分区未动）**

| 检查项 | 结果 |
|---|---|
| 镜像写入 | `dd ... seek=80896`，回读 md5 `db42c689…` 与源文件一致 |
| 运行的内核 | `Linux version 3.4.67 (aa@aa-VirtualBox) #5 SMP PREEMPT Mon Nov 2 13:07:36 CST 2026` ← 当次构建 |
| display | TWRP 起来；`fb0` 1280x1600/16bpp/stride 2560；fb 采样 265 种颜色（UI 已绘制） |
| adb | 正常（`adb devices` = recovery） |
| touch 设备 | `/proc/bus/input/devices`: `mtk-tpd` → `mouse0 event3` |
| cgroup 生效 | `/proc/cgroups`: `devices 1 1 1`、`freezer 1 1 1` |
| KEYS | `key_alloc`/`key_put` 在 kallsyms（`/proc/keys` 需要 `KEYS_DEBUG_PROC_KEYS`，无此文件属正常） |
| NETFILTER | `ct_tg*`/`xt_ct*`/`owner*` 符号在 kallsyms |
| watchdog | 未复位 |

`vmlinux` 里 `freezer_subsys`、`devices_subsys`、`key_alloc`、`owner_mt_reg` 都在，
运行内核的 kallsyms 里 `devcgroup_*`(8)、`freezer_*`(8)、`key_alloc`(6)、`ct_tg*`(14) 全部命中。

备份/回滚产物（`$SRC/lenovo_b6000-8000_kernel_source/twrp/out/`）：

| 文件 | 用途 |
|---|---|
| `twrp-p1-p1kernel.img` (5,947,392) | P1 镜像，md5 `db42c689…` |
| `zImage-p1` (3,408,024) | 上面镜像里的内核 |
| `rec-partition-backup-20261102.img` (6,291,456) | 刷机前 recovery 分区**逐字节**备份 |
| `twrp-3.4.67-final-full.img` (5,943,296) | 上一版可用 TWRP；与分区备份前 5,943,296 字节 md5 相同（`aca7495a…`） |

> 恢复时**只用上面这些**，不要用 `target_bin/` 的工厂线刷包——那是 4.2.2 的原始系
> 统（设备经 OTA 已变成 4.4.2），分区表虽然没变，但镜像内容不对应。

**P1 状态：完成**（显示、触摸经用户确认正常；adb 正常；无 watchdog 复位）。
设备当前 `recovery` = P1 内核 + TWRP，`boot` = 原厂 4.4.2 未动。

### P2 起来 shell（1–2 周）

* 8.1 minimal ramdisk（`init` + `fstab.mt6589` + `ueventd.rc` + `adbd`），
  走传统 USB gadget（`sys.usb.configfs=0`）。
* **先配原厂 3.4.67 内核**跑，减少变量；用户空间侧稳定后再换自编内核。
* 检查点：`adb shell` 能用；`ls /dev/binder /dev/ashmem /dev/ion` 存在；
  `getprop` 正常；`logd` 无致命错误；`/sys/fs/selinux/enforce` = 0。

**P2 执行记录（2026-11-02，先做离线产物，不刷机）**

设备树放在 `$AOSP/device/lenovo/b8000/`：

```
AndroidProducts.mk          aosp_b8000-user / -userdebug / -eng
aosp_b8000.mk               继承 aosp_base.mk + go_defaults_common.mk + device.mk
device.mk                   拷贝 ramdisk 文件、设 ro.hardware=mt6589/ro.zygote=zygote32
BoardConfig.mk              1 GiB system、6 MiB boot/recovery、非 Treble、32 位 binder、
                            TARGET_NO_KERNEL=true（boot.img 自己打 MTK 头）、
                            TARGET_USES_HWC2=false
system.prop                 dalvik heap（Go/1 GB）、ro.sf.lcd_density=160
rootdir/fstab.mt6589        p5=system / p6=cache / p7=data（实测分区号）
rootdir/init.mt6589.rc      panic=0、fb0 权限、wlan.driver.status → /dev/wmtWifi
rootdir/ueventd.mt6589.rc   mtkfb_vsync/wmtWifi/stpwmt/stpbt/stpgps 等节点权限
```

几个刻意的选择：

* `TARGET_NO_KERNEL := true`：AOSP 的 `mkbootimg` 不会加 MTK 那两段 512 字节头，
  所以 boot.img 用 `twrp/make-mtk-image.sh` 单独打（内核 = `zImage-p1`，
  ramdisk = AOSP 产出的 `ramdisk.img`）。
* `TARGET_USES_64_BIT_BINDER := false`：32 位内核必须。
* `BOARD_USES_VENDORIMAGE := false`：非 Treble，vendor 内容进 `system/vendor`。
* `TARGET_USERIMAGES_SPARSE_EXT_DISABLED := true`：产出 raw ext4，直接 dd。
* `FSTAB` 只用 p5/p6/p7：boot/recovery 是裸偏移，不在 MBR 里，fstab 里不能写。

构建：

```sh
. ./env.sh && . build/envsetup.sh && lunch aosp_b8000-user
make -j4 WITH_DEXPREOPT=false systemimage out/target/product/b8000/ramdisk.img
```

产物：`out/target/product/b8000/system.img`（上限 1 GiB，构建时由
`BOARD_SYSTEMIMAGE_PARTITION_SIZE` 强制）与 `ramdisk.img`；
boot.img 随后用 `make-mtk-image.sh` 打。

实测产物（2026-11-02）：

| 文件 | 大小 | md5 |
|---|---|---|
| `out/target/product/b8000/system.img` | 1,073,741,824（占用 369.8 MiB） | `44d91fb7…` |
| `out/target/product/b8000/ramdisk.img` | 1,110,272 | `b9d07f08…` |
| `twrp/out/boot-b8000-p2.img` | 4,524,032（余量 1,767,424） | `08ccf3d7…` |

**这批产物还不能直接开机**，缺的正是 P3 之后的工作：

* 没有 HWC/gralloc shim，也没有 MTK 的 `libEGL`/vendor blob → SurfaceFlinger 起不来；
* SELinux 策略借用的是 `build/make/target/board/generic/sepolicy`，
  MTK 的 `/dev/wmtWifi`、mtkfb 等标签还没有；
* `user` 构建里 `ro.debuggable=0`、`ro.adb.secure=1`、`persist.sys.usb.config=none`，
  上机调试要用 `aosp_b8000-userdebug`，并在 `system.prop` 里加
  `persist.sys.usb.config=adb` 才能直接 adb。

### P3 显示（2–4 周）

* `mapper@2.0` passthrough：包 `gralloc.default.so` 的 gralloc0 接口
  （`hw_get_module(GRALLOC_HARDWARE_MODULE_ID)` → `alloc/free/registerBuffer/lock`）。
  关键：`native_handle_t` 保持 MTK 布局，PVR 才能 `eglCreateImageKHR`。
* 自写最小 HWC1（`hwc_composer_device_1_t`，`TARGET_USES_HWC2 := false`）：
  所有 layer 返回 `HWC_FRAMEBUFFER`（GLES 合成），`set()` 里把 client target
  blit/pan 到 `fb0`，vsync 用 `FBIO_WAITFORVSYNC` 或定时器。
* 检查点：`bootanimation` 全屏、无撕裂；`dumpsys SurfaceFlinger` 正常。

### P4 输入 / 电源（1 周）

* 触摸：已知 EINT 不触发、靠 10 ms polling（AGENTS §11.3），
  校准 `{2382,0,0, 0,2618,0, 0,0}`（§11.4）。
* sensors/lights/battery：直接复用 blob，补 SELinux 规则。

### P5 音频 → 相机 → GPS → WiFi/BT

* 顺序按"风险 × 依赖"排；**WiFi 建议在 P3 后立刻并行做可行性实验**。
* WiFi 两条路线：
  * A：AOSP 8.1 `wpa_supplicant` 2.8 + `wificond`（前提是 §5.1 的 nl80211 够用）；
  * B：保留 MTK `wpa_supplicant` + `libwpa_client`，把 `frameworks/opt/net/wifi`
    的 legacy 路径接回去（工作量大，但绕过 nl80211 不确定性）。
* BT 用 AOSP fluoride + MTK vendor lib（`libbluetooth_mtk.so` 等）做 `libbt-vendor`。

### P6 体积与 Go

* 按 §6 的顺序压到 1 GiB 以内；`ro.config.low_ram=true`、Go 应用集、
  zram（3.4 只有 LZO，无 LZ4）。

### P7 可选：seccomp 回移 + SELinux enforcing

* 把 3.10/3.13 的 `kernel/seccomp.c`（filter 版）回移到 3.4，
  加 `HAVE_ARCH_SECCOMP_FILTER`、`thread_info` 里的 `struct seccomp`、
  `prctl(PR_SET_SECCOMP)` 分支；`entry-common.S` 钩子已存在。
* 然后写 `device/lenovo/b8000/sepolicy`，逐步 enforcing。

---

## 8. 陷阱清单（从旧仓库 AGENTS.md 继承 + 本次新增）

> **先读 §11**：那里是按时间顺序记录的真实踩坑过程（含 8.1 bring-up 的
> `set_mmap_rnd_bits`、`androidboot.hardware`、`mount_all`、`init_user0` 等），
> 比下面这份清单更具体。


仍然有效：

* `ripgrep` 没装，用 `grep -r`（§4.1）。
* `pkill -f` / `pgrep -f` 会匹配到自己的 shell（§4.2），用 `kill <pid>` 或等标记文件。
* `/tmp` 重启会清空，重要产物放仓库（§4.3）。
* 设备上没有 `su`，Android 侧要 `iovyroot`；TWRP 里 `adbd` 本来就是 root（§4.4）。
* 没有 UART，没有 `/proc/last_kmsg`、`/proc/config.gz`（§4.5）。
* ARM 内核链接基址 `0xC0008000`，`file_offset = vaddr - 0xC0008000`（§5.1）。
* kconfig 需要 pty（`script -qec`），`-D` 宏来自 `ProjectConfig.mk` 无法覆盖（§6.1/§6.2）。
* MTK boot image = `ANDROID!` + 每段 512 字节 MTK 头；地址 `0x10008000`/
  `0x11000000`/`0x10000100`，页 2048（§7）。
* 8.1 的 `TARGET_USES_64_BIT_BINDER` **必须为 false**（32 位内核）。

本次新增：

* **不要从 `$SRC/android_device_lenovo_b8000` 起步**：那是 TWRP 生成器的骨架，
  `TARGET_USES_64_BIT_BINDER := true`（必挂）、
  `BOARD_*IMAGE_PARTITION_SIZE := 4517888`（实际 6 291 456）、
  `recovery.fstab` 用 p5=fac/p6=system（本机 p5=system）、
  继承 `full_base_telephony.mk`（WiFi-only 平板不该带 telephony）。
* `twrp/README.md` §2.1 的分区表已过时（§2.2）。
* `AGENTS.md` §12.3 的网络限制描述已过时（§1.1）。
* 8.1 不再有 `libstdc++.so`：依赖它的厂商 blob（audio/sensors/lights 等）
  要随包带 4.x 的 `libstdc++.so`。
* 8.1 的 `lib` 目录布局：`/system/lib` 仍可用（无 Treble，`TARGET_COPY_OUT_VENDOR`
  保持默认），但 HIDL `-impl.so` 要走 passthrough 注册。
* **MTK 项目级 kconfig 片段只认 `CONFIG_X=n`**：写 `# CONFIG_X is not set`
  会被忽略（`mediatek/config/<project>/autoconfig/kconfig/project`）。
  第一次关 `KALLSYMS_ALL` 就是这样失效的。
* **内核必须用 `-o=TARGET_BUILD_VARIANT=user` 编**：
  `./makeMtk -t -o=TARGET_BUILD_VARIANT=user blade10 r k`。
  不带的话走 debug 变体，`mediatek/config/mt6589/autoconfig/kconfig/platform`
  里的 `CONFIG_KALLSYMS_ALL=y` 生效，zImage 会大 **543 KB**（实测
  3,948,000 → 3,408,024），6 MiB 分区就放不下完整 TWRP ramdisk 了。
* **`script -qec` 要放在受管的后台任务里**：`nohup ... &` 不够，
  `script` 会因会话断开收到 SIGHUP（日志里是
  `Session terminated, killing shell... ...killed.`），表现为"编译卡死"，
  其实 zImage 已经编出来了、只是收尾没跑完。
* **写 boot 分区的镜像，ramdisk 的 MTK 头名字必须是 `ROOTFS`；recovery 分区才是 `RECOVERY`。**
  原厂 `target_bin/boot.img` 是 `ROOTFS`，`recovery.img` 是 `RECOVERY`。
  名字错了 lk 会把 boot 当 recovery 处理 —— 现象是**停在 Lenovo logo 约 20 秒后重启、无限循环**，
  adb/fastboot 都不出现，极易误判成"内核坏了"（本次为此浪费了好几轮）。
  `make-mtk-image.sh` 已支持 `RAMDISK_NAME=ROOTFS`，并在校验阶段检查名字。
* * 构建机内存要留意：AOSP 编完 Jack server 还占 1.5 GB，
  再跑内核构建会把 swap 顶到 4 GB。跑内核前 `jack-admin kill-server`。
* **MTK 的 kconfig 是"后出现的片段覆盖前面的"**
  （`mediatek/build/tools/config/merge-kconfig.py`，按文件列表顺序读入、
  输出按字母排序）。层序不直观：改 `common/autoconfig/kconfig/USER` 之后
  生效的却可能是 `mt6589/autoconfig/kconfig/platform`。
  要改一个值就**三层都写成同一个值**（platform / USER / project），否则不可靠。
* **内核命令行里 `console=` 是最后一个生效**。这棵树 `USER` 片段原本追加的是
  `console=tty0 console=ttyMT3,921600n1 ...`，末尾的 `ttyMT3` 是个不存在的串口，
  `/dev/console` 会指向它 —— 8.1 的 `init` 打开失败会直接影响启动。
  现在三层统一成 `CONFIG_CMDLINE="console=tty0"` + `CONFIG_CMDLINE_EXTEND=y`。
* **fbcon 在这棵 3.4.67 树里本来就是编好的**：
  `CONFIG_VT` / `VT_CONSOLE` / `FRAMEBUFFER_CONSOLE` / `FONT_8x16` 在项目片段开头
  就有，之前不显示只是因为命令行里没有生效的 `console=tty0`
  （`FROM_BOOTLOADER=y` 时 `CONFIG_CMDLINE` 被忽略）。
  也**不需要** `AGENTS.md` §6.5 里那两处源码补丁：本树 `fb.h` 的
  `fb_open` 是标准 2 参数签名，且没有 `mediatek/.../font_8x16.c` 重复定义。


---

## 9. 参考位置

| 内容 | 路径 |
|---|---|
| TWRP / 工具链 / 打包脚本 | `$SRC/lenovo_b6000-8000_kernel_source`（`twrp/`、`build-twrp.sh`） |
| 3.4.67 内核树（可用基线） | `$KERNEL` |
| 3.4.67 缺失文件说明 | `$SRC/lenovo_b6000-8000_kernel_source/twrp/kernel/mt6589-3.4.67-missing/` |
| Lenovo 4.4 源码（含 stock recovery、roots.cpp） | `$FACTORY_RAW` |
| TWRP 4.4 构建树 | `$TWRP44` |
| 本次调查产物（stock ramdisk、未 sparse 的 system.img） | `$WORK/boot/`（重启会消失，需要就转存） |

---

## 10. 下一步（按本文档执行时的第一个动作）

1. 装 JDK 8 + 8 GB swap（§1.2）；
2. 在 `$AOSP` 下 `repo init` + 同步 LineageOS 15.1；
3. 编 generic `arm` 的 `user` 镜像，量 system.img 体积，回填 §6 的数字；
4. 同时用 TWRP 取证 §5.1 的 WiFi 事实。

> 若只想要"比 4.4 新、且能被现有 TWRP 刷"的最小可用系统，7.1.2 的增量工作量
> 明显低于 8.1（gralloc0/HWC1 原生、无 HIDL 图形栈、supplicant 走
> `libwpa_client`），可作为备选方案。

---

## 11. 8.1 bring-up 实战记录（2026-11-02 / 03）

> 这一章是拿到设备后真刀真枪跑出来的，**优先读它**。前面几章是纸面分析，
> 这一章记录的是"实际踩到的坑"和"怎么把黑盒变成可观测"。

### 11.1 一句话结论

**内核没问题，8.1 已经能跑到 `init` 动作队列的 `on post-fs-data`。**
当前卡点：`init_user0` 阻塞（vold 没起来）+ `adbd` 起来了但主机显示 `offline`。

### 11.2 排障方法论（这部分最值钱）

这台机器上：**fbcon 看不见**（11.5）、**串口走不通**（11.5）、**ram console /
expdb 都没有事后日志**（11.3-5），所以只能自己造观测手段——"落盘面包屑"：

给 `system/core/init` 打的四处补丁（都在 `b8000_dbg.h/.cpp` 的 `b8000_dbg()`
基础上）：

| 位置 | 作用 |
|---|---|
| `init.cpp` 的 `main()` 各阶段 | `main entered` / `before selinux_initialize` / `before execv re-exec path=...` / `second stage entry` … |
| `action.cpp` 的 `Action::ExecuteCommand()` | **每条 init 命令执行前打印** `CMD: <完整命令>` |
| `import_parser.cpp` | `import requested: <路径>` / `import ok|FAILED` |
| `init_parser.cpp` 错误分支 | `PARSE LINE FAIL <file>:<line> <err>` |

`b8000_dbg()` 本身的三个要点（都是踩过坑才改对的）：

1. **不能依赖 `/dev/block/*`**：init 启动时块设备还没被 mmc 探测出来
   （日志实测 `/dev=n /dev/block=n mmcblk0p6=n`），而 init 紧接着就用 tmpfs
   盖住了 `/dev`。所以改成 `mkdir /tmpdev; mknod("/tmpdev/p6", S_IFBLK, makedev(179,6))`
   再 `mount`，最多重试 15 秒。
2. **要判断"已经挂上了"**：`exec` 之后是新进程，`mount` 一次已挂载的 `/cache`
   会失败，导致后面的日志全丢在内存里（这就是"execv 成功但没有第二阶段日志"的
   假象）。用 `statfs("/cache").f_type == 0xEF53` 判断。
3. **日志文件用追加模式**（`fopen(...,"a")`），这样多次启动的痕迹能累积对比。

设备侧（`device/lenovo/b8000/rootdir/init.mt6589.rc`）用 init 内置命令抓现场：

```
copy /system/build.prop /cache/diag-system-buildprop.txt   # 验证 /system 挂没挂
copy /sys/fs/selinux/enforce /cache/diag-selinux-enforce.txt
copy /proc/mounts /cache/diag-mounts.txt
exec /system/bin/sh -c "logcat -d -b all > /cache/logcat.txt 2>&1; dmesg > ..."
```

> 注意：这套环境里 `exec /system/bin/sh -c "..."` **不产出文件**，而 `write` /
> `copy` 正常 —— 所以能用内置命令就别用 shell（原因还没查清）。

### 11.3 逐个踩到的坑（按发现顺序）

1. **MTK ramdisk 头名字**：`boot` 分区必须是 `ROOTFS`，`recovery` 才是
   `RECOVERY`。名字错了 → lk 按 recovery 处理 → **logo 停约 20 秒后重启循环、
   USB 完全不出现**，极易误判成"内核坏了"。
   `make-mtk-image.sh` 已支持 `RAMDISK_NAME=ROOTFS`。
2. **MTK kconfig 多层合并**：`mediatek/build/tools/config/merge-kconfig.py` 是
   "后出现的片段覆盖前面"，层序不直观。**要改一个值就 platform / USER / project
   三层都写**，否则会被别的层盖掉。
3. **`console=` 最后一个生效**：`USER` 片段原本在末尾追加
   `console=ttyMT3,921600n1`，那个串口不存在 → `/dev/console` 指向它。
4. **fbcon 编进去了但不显示**（见 11.5）。
5. **没有事后日志可用**：
   * `CONFIG_MTK_RAM_CONSOLE_USING_SRAM=y` → 缓冲在 SRAM，复位即失效，
     `/proc/last_kmsg` 恒为 0 字节；
   * `expdb` 只在 `machine_power_off`（正常关机）时 dump，init 触发的
     `reboot bootloader` 不 dump；
   * BCB 里的 `bootonce-bootloader` 会被 lk 用掉并清零。
   → 想在 panic 后看现场，只能自己落盘（11.2）。
6. **userdebug 的 `REBOOT_BOOTLOADER_ON_PANIC=1`**：`init` 一旦 `panic()`
   就 `reboot bootloader` → 进 fastboot。**这是设计行为，不是砖**，
   断电重进 TWRP 即可（`boot`/`recovery` 都没坏）。
7. **`set_mmap_rnd_bits` 在 3.4 上必失败**：8.1 的 `init` 要写
   `/proc/sys/vm/mmap_rnd_bits`（内核 3.7+ 才有），失败即
   `security_failure()` → `panic()`。**这是最早那个"稳定 20 秒进 fastboot"的真凶。**
   补丁：`init.cpp` 里把 `security_failure()` 改成只警告；紧邻的
   `set_kptr_restrict` 同样处理。
8. **`ro.hardware` 来自内核命令行**：`init.cpp` 里有映射表
   `{ "ro.boot.hardware", "ro.hardware", "unknown" }`，缺省是 `unknown`，
   并且会**覆盖** `default.prop` 里的值。没有 `androidboot.hardware=mt6589`
   时 init 去 import `/init.unknown.rc`，**设备自己的 rc 从未被加载**
   （表现：探针、`wlan.driver.status`、`mount_all` 全都没效果）。
   修法：内核 cmdline 加 `androidboot.hardware=mt6589`。
9. **8.1 的 generic `init.rc` 不挂载任何分区**：注释写得很清楚
   —— "Mount fstab in init.{$device}.rc by mount_all command"。
   `mount_all` 必须由设备 rc 调用。
10. **`mount_all` 会触发 fs_mgr 的加密判断**：`builtins.cpp:queue_fs_event()`
    里有 `FS_MGR_MNTALL_DEV_NEEDS_RECOVERY → reboot_into_recovery()`、
    `NEEDS_ENCRYPTION → trigger encrypt` 等分支。bring-up 阶段用
    `mount ext4 /dev/block/mmcblk0pX /...` 手工挂更可控。
11. **`init_user0` 会永久阻塞**：它等价于
    `exec /system/bin/vdc --wait cryptfs init_user0`，`--wait` 会一直等 vold
    的 socket 出现。vold 没起来 → init 卡死（当前卡点）。
12. **块设备出现得比 init 晚**：日志实测 `env /dev=y /dev/block=n`，
    而 init 立刻用 tmpfs 盖住 `/dev`，所以早期什么都拿不到（见 11.2-1）。
13. **`adb` 的 `offline`**：8.1 的 init 已经把 USB 配成 adb 身份
    （`18d1:4ee7`），但主机 `adb devices` 显示 `offline` —— adbd 没完成握手
    （大概率同样卡在 vold/`init_user0` 之前）。
14. **TWRP 挂不了 FDE 的 `/data`**：这个 TWRP 没编 `TW_INCLUDE_CRYPTO`。
    `/sdcard` 是 `/data/media`，跟着一起不可用。手工格式化：
    `mke2fs -t ext4 -m 0 /dev/block/mmcblk0p7`（TWRP 里有 `mke2fs`）。
15. **`adb shell` 会毁掉二进制流**：这颗 adbd 老，`adb shell -T` 报
    "device only supports allocating a pty"，走 pty 时 `0x0D` 会被转成 `0x0A`。
    传大镜像必须**分块 push + `dd seek`**，不能把 stdin 直接喂给 `dd`。
16. **lk 的 fastboot 很受限**：
    * `fastboot flash recovery/boot` → `partition 'recovery' not support flash`
      （raw 类型不让刷，只允许 system/cache/userdata 这种 ext4 分区）；
    * `fastboot boot <img>` 也不工作（MTK 头和标准 boot.img 都不行）；
    * Lenovo 开源包里的 lk **只有 `include/` 和 `lib/`，没有 `app/`**
      （fastboot 命令实现不在），所以没法改它去支持刷 recovery。
    → 恢复 recovery 只能靠 **SP Flash Tool** 或进 TWRP 里 `dd`。
17. **VBox USB 直通不稳**：多次出现"设备明明在跑，但 `lsusb` 里没有它"。
    **不要把"USB 不出现"当成"设备没启动"**，要看屏幕/按键进 TWRP 确认。

### 11.4 现状与卡点

| 环节 | 状态 |
|---|---|
| 内核（DEVTMPFS / fbcon / permissive / 8.1 开关） | ✅ 稳定 |
| boot 镜像格式（`ROOTFS` 头 + 两段 MTK 头） | ✅ |
| init 第一阶段（SELinux 策略加载、restorecon、execv 重执行） | ✅ |
| init.rc / 设备 rc 解析（import 正常，无 PARSE FAIL） | ✅ |
| `set_mmap_rnd_bits` / `set_kptr_restrict` 的 panic | ✅ 已绕过 |
| `/system` `/cache` `/data` 挂载（手工 mount） | ✅ |
| init 动作队列 | ✅ 跑到 `on post-fs-data`（约 348 条命令） |
| `init_user0` → vold | ❌ 阻塞（当前卡点） |
| `adbd` 握手 | ❌ offline |
| 显示 | ❌ 黑屏（SurfaceFlinger 未起，fbcon 不可见） |

### 11.5 显示与日志通道的结论（别再重复试）

* **fbcon 没用**：内核里 `CONFIG_VT/VT_CONSOLE/FRAMEBUFFER_CONSOLE` 都开了、
  `console=tty0` 也生效，但屏幕始终停在 LK 的 logo（之后黑屏）。
  MTK 的显示控制器在 Android 的 SurfaceFlinger 起来、走 `mtkfb` ioctl 之前
  不会扫描 fb0，所以 fbcon 的字根本到不了屏幕。
* **串口有，但没法接**：调试串口是 **UART1 = ttyMT0 = GPIO77(URXD)/GPIO78(UTXD)**，
  复用 mode 01，**921600 8N1**；源码里 `platform_uart.c` 明确写
  "`nport == 0` → UART1 as log port"，`platform_fiq_debugger.c` 也用 UART1_BASE。
  而且我们的内核 `CONFIG_MT_PRINTK_UART_CONSOLE` **没开**，`mt_disable_uart()`
  那段被编译掉了 → **内核一直在往 UART1 打日志**，不需要任何补丁。
  但板子上的测试点没引出，走不通。
  备选：UART3 = GPIO219/220（要改 console 为 `ttyMT2`）。
* **ram console / expdb 都指望不上**（见 11.3-5）。
* **JTAG**：源码里只有 modem 侧的 `DBG_FLAG_JTAG`，AP 没有 JTAG 支持。

### 11.6 当前可复现的调试流程

```sh
cd $AOSP

# 1) 改 ramdisk（device/lenovo/b8000/rootdir/ 下），重建
. ./env.sh && . build/envsetup.sh && lunch aosp_b8000-userdebug
make -j4 WITH_DEXPREOPT=false init out/target/product/b8000/ramdisk.img

# 2) 打包 boot 镜像（注意 ROOTFS）
cd $SRC/lenovo_b6000-8000_kernel_source
RAMDISK_NAME=ROOTFS ./twrp/make-mtk-image.sh twrp/out/zImage-v5 \
    $AOSP/out/target/product/b8000/ramdisk.img twrp/out/boot-b8000-pN.img

# 3) 在 TWRP 里刷入 boot 分区并重启
cd $AOSP && ./test-v3.sh pN

# 4) 设备停住/进 fastboot 后，手动进 TWRP（长按电源 10s → 按住 Vol+/- 开机）
#    5) 读现场
adb shell "cat /cache/dbg.log"      # 命令级时间线
adb shell "ls -l /cache"            # probe-*/diag-*/logcat*/dmesg*
```

`test-v3.sh` 里已经内置了 `pN`/`dbg`/`min`/`adbd`/`collect` 等模式，镜像和 md5
都在脚本里登记。

### 11.7 下一步建议（按优先级）

1. **搞清 vold 为什么没起来**：先确认 `/system` 是否真的挂上（`copy build.prop`
   那组诊断）。如果 `/system` 没挂上，那就是 `mount` builtin 失败，
   改用 `exec /system/bin/toybox mount` 或把挂载挪到 `on early-init`。
2. 若 `/system` 正常，则 vold 是崩了：需要拿到它的 logcat。`exec sh` 不产出
   文件这一点要先解决（可以试 `exec /system/bin/toybox sh -c ...`，
   或者干脆用 `copy` 读 `/proc/<pid>/...`）。
3. 给 bring-up 临时跳过 `init_user0`：把设备 rc 里的 `on post-fs-data` 写成
   自己的一份（先于 init.rc 执行），或用 `stop vold`/`setprop` 绕开加密流程。
4. adb 通了以后再谈 zygote / SurfaceFlinger / HWC / gralloc（P3）。

### 11.8 第二轮记录（2026-11-03 晚，p16–p24）

在 §11.1–11.7 基础上又推进了一大步，同时踩到几个**关于 8.1 自身实现**的坑。

#### 进展

| 项 | 结果 |
|---|---|
| `init_user0` 阻塞 | ✅ 在 `builtins.cpp` 里直接跳过（bring-up 用明文 /data，不需要 FBE 密钥） |
| init 动作队列 | ✅ 548 条命令，走到 `on boot`、`on post-fs-data`、`on property:*` 全部执行 |
| 服务启动 | ✅ `logd`/`servicemanager`/`hwservicemanager`/`vold`/`adbd` 都被 start |
| `adbd` | 状态到 running（`/cache/adbd-running.txt`），但主机 `adb devices` 仍是 `offline` |
| 症状 | `servicemanager` 反复被重启（日志尾部连续 `restart media/netd/wificond/audioserver/cameraserver`） |
| USB | gadget 能枚举（`18d1:4ee7`），但只有 adb 功能，ACM 没绑上 |
| 显示 | 黑屏（SurfaceFlinger 未起） |

#### 新踩到的坑

1. **`mount` builtin 的语法是 `mount <type> <source> <target> [flags]`**
   （`builtins.cpp:do_mount`：`system=args[1]; source=args[2]; target=args[3]`）。
   而 **`rw` 不是合法 flag**（flag 表里只有 `ro` 等），它会被当成挂载 option 字符串
   传给内核 → `mount()` 失败。想挂 rw 就**不要写 flag**（默认就是 rw）。
   踩这个坑的表现：`/system` 挂不上，`copy`/`exec` 全部静默失败。
2. **init 的 `exec` 不能跑 `/system/bin` 之外的可执行文件**（至少这台机器上）：
   * `/system/bin/toybox ...` ✅ 一直正常；
   * `/sbin/xxx`（ramdisk）、`/data/local/tmp/xxx`、`/cache/xxx` ❌ 静默失败；
   * 连**纯 syscall、不链接 libc** 的 5 KB 小程序也不执行，所以不是 bionic 的问题。
   → 结论：**把诊断工具放进 `/system/bin` 再 exec**（需要临时把 `/system` 挂成 rw）。
3. **init 的 `exec` 不会保留引号里的空格**：`exec /system/bin/sh -c "a b > c"`
   会被拆成多个参数（日志里能看到引号消失），所以 `sh -c "..."` 完全不能用。
   要么用不含空格的单 token，要么干脆不用 shell（用 toybox 的 applet）。
4. **init 的 `copy` 读不了伪文件**：`copy /proc/mounts /cache/x` 生成 0 字节；
   用 `exec /system/bin/toybox cp /proc/mounts /cache/x` 代替。
5. **`persist.sys.usb.config` 的优先级**：它会被持久化在 `/data/property/`，
   在 `load_persist_props_action` 阶段被恢复，**覆盖**我们早期 `setprop` 的值；
   而初值来自 `/system/build.prop`（只重建 ramdisk 不会更新它）。
   最终导致 `init.usb.rc` 始终把 gadget 配成 `adb`。
   绕法：在 `on property:sys.usb.state=adb` 里再切一次（先 `enable 0`，写
   `functions acm`，再 `enable 1`）。实测这样 `functions` 已经能读回 `acm`。
6. **ACM/ttyGS0**：内核侧没问题——`/sys/class/tty/ttyGS0/uevent` 是
   `MAJOR=232 MINOR=0`，`/proc/tty/drivers` 里有 `g_serial`/`acm`。
   但 gadget 切到 `acm` 后 `state=DISCONNECTED`（主机没有重新枚举出 CDC ACM），
   所以 `/dev/ttyACM*` 还没出现。下一步要查 `enable` 时序（可能需要延时或重新
   打开 UDC）。
7. **gadget 的默认字符串**：主机看到 `Product: BQ AQUARIS`、`Manufacturer: bq`
   —— 那是 `android.c` 的内置默认值，说明 `iProduct`/`iManufacturer` 没被设置，
   不影响功能但可作为"确实是我们这个 gadget"的标记。

#### 当前可用的调试手段（结论）

| 手段 | 状态 |
|---|---|
| `/cache/dbg.log`（init 命令级时间线） | ✅ 主力 |
| `exec /system/bin/toybox cp <src> /cache/...` | ✅ 能抓 sysfs/proc 里的普通文件 |
| 往 `/system/bin` 里塞二进制再 exec | 待验证（p24） |
| `adb` / `adb shell` | ❌ offline |
| USB CDC-ACM 串口 | ⚠️ 内核有 ttyGS0，但 gadget 没绑上 |
| fbcon / 串口 / ram console / expdb | ❌ 都不可用（见 11.5、11.3-5） |

### 11.9 第三轮记录（2026-11-03 深夜，p25–p26）：init `exec` 失败的真正原因

#### 结论（推翻 §11.8 第 2 条）

§11.8 里写的「init 的 `exec` 不能跑 `/system/bin` 之外的可执行文件」**是错的**。
真正的限制是 **SELinux 域计算**，跟路径、跟静态/动态链接**完全无关**。

给 `system/core/init/service.cpp` 的 `Service::Start()` 加了三处落盘日志后，p25 的
`/cache/dbg.log` 直接给出答案：

```
CMD: exec /system/bin/sh /sbin/t.sh post-fs
EXEC scon EMPTY -> service disabled          ← 我们的 exec 在这里就被禁用了，根本没 fork
...
CMD: start console
EXEC argv[1] scon=u:r:shell:s0 : [/system/bin/sh]   ← init.rc 自带的 console 服务正常
```

#### 机制

`exec` 不带 seclabel 时，init 走 `ComputeContextFromExecutable()`：

1. `getcon()` 拿 init 自己的域；
2. `getfilecon(目标文件)` 拿文件标签；
3. `security_compute_create(init域, 文件标签, process)` 算「执行这个文件应该切到什么域」；
4. **如果算出来的域 == init 自己的域**，说明策略里没定义 `init -> xxx_exec` 的转换，
   于是打印 `does not have a SELinux domain defined` 并返回空串；
5. `Start()` 拿到空串 → `return false` → **服务被静默禁用**（只写 kmsg，用户态看不到）。

实测对比：

| 目标 | 文件标签 | 算出来的域 | 结果 |
|---|---|---|---|
| `/system/bin/toybox` | `u:object_r:toolbox_exec:s0` | 有定义 | ✅ 能跑 |
| `/system/bin/sh` | `shell_exec`（无 init→ 转换） | 空 | ❌ 被禁用 |
| `/sbin/b8000_probe`（我们自己放进 ramdisk） | `rootfs`/`system_file` | 空 | ❌ 被禁用 |
| `/system/bin/b8000_probe`（adb push 进去） | `system_file` | 空 | ❌ 被禁用 |

这**一次性解释了**为什么「toybox 永远能跑，我们自己的二进制永远静默失败」，
也解释了为什么换静态/纯 syscall/换目录全都没用。

#### 修法

`exec` builtin 支持显式指定域（`MakeExecOneshotService` 的
`exec [SECLABEL [UID [GID]*] --] COMMAND ARGS...`）：

```
exec u:r:shell:s0 -- /system/bin/sh /sbin/t.sh post-fs
exec u:r:shell:s0 -- /sbin/b8000_probe /cache/probe-lbl
```

有 seclabel 时 init **跳过** `ComputeContextFromExecutable`，直接
`setexeccon(seclabel)` 后 execve。p26 用它，并且顺手验证了静态二进制本身没问题。

#### 顺带修正 §11.8 第 3 条

「exec 不保留引号」**依然成立**（p25 日志里 `CMD: exec ... sh -c "a b"` 的引号消失、
参数被拆开），所以「用脚本 + `sh 脚本`」这个绕法仍然是对的。
但要注意：**`sh` 本身也必须带 seclabel 才能被 exec**，否则一样被静默禁用。

#### 新增的调试设施

| 设施 | 说明 |
|---|---|
| `service.cpp` 里的 `EXEC [服务名] argv[n] scon=...` | 每次启动服务都记录完整 argv + 域，直接暴露引号/域问题 |
| `EXEC FAILED '...' errno=N (msg)` | 子进程里 execve 失败的真实 errno |
| `EXEC stat FAILED ...` / `EXEC scon EMPTY -> service disabled` | `Start()` 的三条早退路径 |
| `/sbin/t.sh` + `exec ... sh /sbin/t.sh <tag>` | 把所有诊断收进脚本：重定向、管道、静态工具全在脚本里跑，产物在 `/cache/sh/<tag>/` |

### 11.10 第四轮记录（2026-11-04 凌晨，p27–p30）：logcat 打通 + 三条新结论

这一轮之后，**调试通道彻底打开了**：`/cache/sh/<tag>/logcat.txt` 能拿到完整 logcat，
`/cache/svc-<服务名>.log` 能拿到每个服务的 stderr，`/cache/dbg.log` 有 init 命令级时间线。
不再依赖"黑盒猜测"。

#### A. 修好两处，系统服务才真正出现

1. **`/system` 必须在 `ParseConfig` 之前挂载**
   8.1 里 `logd` / `servicemanager` / `vold` / `netd` / `surfaceflinger` …
   的 service 定义都在 `/system/etc/init/*.rc`，而 init 解析配置发生在 `on fs` 之前。
   我们绕开了 fs_mgr，所以那时 `/system` 没挂着 → `import /system/etc/init` 静默失败
   → `CMD: start logd` 之类全都"找不到服务"，dbg.log 里**连 EXEC 行都没有**。
   修法（`init.cpp`）：在 `parser.ParseConfig("/init.rc")` 之前手动
   `mknod /dev/block/mmcblk0p5 (179:5)` + `mount ext4` 到 `/system`。
   p27 第一次尝试报 `errno=2`——因为当时 `/dev` 被换成 tmpfs，块设备节点还不存在；
   p28 先 `mknod` 再挂载，`early mount /system rc=0 ... /system/etc/init=ok`。
   **效果**：logd（socket `logd`/`logdr`）、vold、netd、mdnsd、surfaceflinger、
   healthd、hwservicemanager… 全部起来了，`logcat` 立刻可用。

2. **设备的 ueventd 规则从来没被加载**
   8.1 的 ueventd 只解析 `/ueventd.rc`、`/vendor/ueventd.rc`、`/odm/ueventd.rc`，
   **不再解析** `/ueventd.${ro.hardware}.rc`。所以我们放在 ramdisk 的
   `ueventd.mt6589.rc`（mtkfb/wmtWifi/按键等权限）一直是废纸。
   修法（`ueventd.cpp`）：解析完 `/ueventd.rc` 后再显式解析 `/ueventd.${ro.hardware}.rc`。

#### B. 三个新的致命/阻塞问题（已定位，未全解）

3. **只有 `/dev/binder`，没有 `/dev/hwbinder`、`/dev/vndbinder`**
   logcat 原文：
   ```
   E hw-ProcessState : Opening '/dev/hwbinder' failed: No such file or directory
   E hwservicemanager: Failed to aquire binder FD. Aborting...
   W VendorServiceManager: failed to open binder driver /dev/vndbinder
   ```
   根因：**内核 binder 是 3.4 的单设备版本**（`binder.c` 里就一个全局
   `binder_context_mgr_node`，只注册一个 misc 设备 binder 10:60）。
   Android 8.1 要求三个**互相独立的 binder 上下文**（binder/hwbinder/vndbinder），
   4.4 以后的 binder 驱动才有 `binder_devices_param` 多设备支持。
   → **必须把 4.4 的 `binder.c` backport 进这个 3.4 内核**（LineageOS 15/16 在 3.4
   机器上也是这么做的）。工作量大，但不做的话所有 HIDL HAL 都用不了
   （audio/camera/sensors/graphics allocator…），SurfaceFlinger 也起不来。
   *临时替代*：`mknod /dev/hwbinder c 10 60` 会让 hwservicemanager 能 open，
   但 `BINDER_SET_CONTEXT_MGR` 会返回 EBUSY（同一个上下文管理器），照样 abort。

4. **`hwservicemanager` 是 `critical` 服务 → 反复崩溃 = 整机重启**
   `/system/etc/init/hwservicemanager.rc` 里有 `critical`。init 的逻辑是
   critical 服务在 4 分钟内崩 4 次就 `reboot()`。
   这解释了"USB 枚举了一下 → 重启进 fastboot"的现象。
   *已处理*：在 TWRP 里 `sed -i '/critical/d' /system/etc/init/hwservicemanager.rc`
   （顺带删掉了 `shutdown critical`，无害）。

5. **`persist.sys.usb.config` 被我们自己的实验写坏并持久化**
   早前在 `on init` 里 `setprop persist.sys.usb.config acm` → 值进了
   `/data/property/persist.sys.usb.config` → 之后每次开机 `sys.usb.config=acm`，
   而 `init.usb.rc` 只对 `adb/mtp/ptp/...` 有动作 → **gadget 从不 enable
   → 主机完全看不到 USB，adbd 也不会被 start**。
   *已处理*：删掉 `/data/property/persist.sys.usb.config`；rc 里改为
   `on boot` / `on post-fs-data` 强制 `setprop persist.sys.usb.config adb`。

#### C. 这一轮确认的好消息

| 项 | 状态 |
|---|---|
| logcat | ✅ 完整可用（`/cache/sh/<tag>/logcat.txt`，70 KB+） |
| 服务 stderr | ✅ `/cache/svc-<name>.log`（ZapStdio 补丁） |
| zygote | ✅ 起来了（`START com.android.internal.os.ZygoteInit`），但 5 秒快照里还没到 system_server |
| ADC/ACM | ✅ 设备侧 `functions=acm state=CONNECTED`，`/dev/ttyGS0` 存在 |
| dmesg | ❌ toybox `dmesg` 返回空；改用 `b8000_probe` 里的 `klogctl(READ_ALL)` → `kmsg.txt` |

#### D. 新增调试设施

| 设施 | 说明 |
|---|---|
| `service.cpp` `ZapStdio()` 改写到 `/cache/svc-<name>.log` | 所有非 console 服务的 stdout/stderr 全部落盘 |
| `init.cpp` 提前挂载 `/system` | 让 `/system/etc/init/*.rc` 能被解析 |
| `ueventd.cpp` 解析 `/ueventd.${ro.hardware}.rc` | 设备节点权限/规则终于生效 |
| `b8000_probe` 增加 `klogctl` 转储 | `kmsg.txt`，绕开 toybox dmesg |
| `t.sh` + `late` 服务（`class late_start`，睡 45 秒） | 抓开机 60 秒后的真实状态（zygote/HAL 的失败都在后面） |
| `./test-v3.sh shcollect` | 一条命令把 `/cache/dbg.log`、`/cache/sh/**`、`/cache/svc-*.log` 全拉下来 |

#### E. 下一步

1. ~~hwbinder~~ → **backport 4.4 binder 驱动**（关键路径，决定 HAL/显示能不能起）；
2. 拿 `late` 快照确认 zygote → system_server 走到哪一步、卡在哪个 HAL；
3. 低电量问题：本轮多次"枚举 USB 后重启"可能有一半是**电池亏电**导致，
   排查前先确认电量（`/sys/class/power_supply/battery/capacity`）。

### 11.11 adb 的方案定了：走 functionfs，不改内核

8.1 的 `adbd` **只支持 functionfs**（`system/core/adb/daemon/usb.cpp`，
打开 `/dev/usb-ffs/adb/ep0`），老的 `f_adb`/`/dev/android_adb` 早就删了。
所以之前"adbd 起来了但主机 offline / 或者根本没 start"是必然的。

排查过程中确认了三件事：

1. **内核其实已经带 FFS 实现**
   `kernel/drivers/usb/gadget/android.c` 第 49 行有 `#include "f_fs.c"`，
   所以 `functionfs_*` 全部直接编进 `g_android.o`，跟
   `CONFIG_USB_FUNCTIONFS` 是否 `y` 无关（vmlinux 里有 `ffs_data_clear`、
   `ffs_do_descs` 等符号）。**不需要重新编译内核。**

2. **MTK 的 android gadget 支持 "ffs" 伪函数 + 别名机制**
   ```c
   // android.c
   if (is_ffs) { android_enable_function(dev, "ffs"); ... }   // 见 functions_store
   ```
   `dev->ffs_aliases` **默认是空字符串**（probe 里没初始化）。如果不先写别名，
   `functions=adb` 会去启用老的 `adb_function`（f_adb），adbd 依然用不了。
   → 必须先 `write .../ffs_aliases adb`，再让 `functions=adb` 命中别名。

3. **adbd 会自己重试**
   `usb_ffs_open_thread` 里 `init_functionfs()` 失败就 `sleep 1s` 再试，永不退出。
   所以挂载时序不敏感：只要 `/dev/usb-ffs/adb` 最终出现，adbd 会自动接上。

#### p31 的做法（纯 ramdisk，不动内核）

```
on boot
    write .../android0/enable 0
    write .../android0/ffs_aliases adb
    # 之后 init.usb.rc 的 on property:sys.usb.config=adb 会写 functions=adb
    # → android_enable_function("ffs") → functionfs_init() 注册 "functionfs"

on property:sys.usb.state=adb
    mkdir /dev/usb-ffs 0775 root root
    mkdir /dev/usb-ffs/adb 0770 shell shell
    mount functionfs adb /dev/usb-ffs/adb
```

关键点是**挂载必须发生在 `functions=adb` 之后**：`"functionfs"` 这个文件系统
是在 `ffs_function_init()` 里才注册的，挂早了会 `ENODEV`。

#### 副作用（有意为之）

`ffs_function_enable()` 在 adbd 打开 ep0 之前会 `android_disable(dev)`，
所以**主机只有在 adbd 真正就绪后才会看到 USB**。这反而成了一个干净的成功判据：
`lsusb` 出现 `18d1:4ee7` + `adb devices` 不是 offline，就说明 functionfs 全链路通了。

（ACM 虚拟串口暂时搁置——它只是 adb 不可用时的替代品，现在不需要了。）

### 11.12 更正：CDC-ACM 一直是好的，是我们查错了方向

§11.8 第 6 条写「ACM 切过去后 `state=DISCONNECTED`，主机没枚举出 CDC ACM」——
**这个结论是错的**。真相：

* 设备侧从来没问题：`functions=acm`、`state=CONNECTED`、`/dev/ttyGS0` 都在；
* **主机侧从来没 `modprobe cdc_acm`**。`cdc_acm` 是主机的 USB 串口驱动，
  不加载的话设备再正确也不会出现 `/dev/ttyACM*`。
* 加载之后立刻就有了铁证（主机 dmesg）：
  ```
  cdc_acm 1-2:1.0: ttyACM0: USB ACM device
  usbcore: registered new interface driver cdc_acm
  ```
  而且 `/dev/ttyACM0`（166:0）是某次 8.1 启动时就已经创建好的。

教训：**"主机看不到设备节点" 先查主机侧驱动/权限，再怀疑设备端 gadget。**
我们为此白白绕了 p17–p23 六七轮。

#### 顺带发现：`acm_shell` 服务其实一直没起来

```kconfig
service acm_shell /system/bin/sh
    class core
    console /dev/ttyGS0
    disabled
```
没有 `seclabel` → `Start()` 里 `ComputeContextFromExecutable("/system/bin/sh")`
返回空 → 服务被静默禁用。**和 §11.9 的 exec 坑是同一个根因**。
（init.rc 自带的 `console` 服务有 `seclabel u:r:shell:s0`，所以它能起。）

修法：`acm_shell` 加 `seclabel u:r:shell:s0`。

#### p32：优先 ACM 串口，adb 留作在线切换

```
on property:sys.usb.state=adb
    stop adbd                        # 它会每秒重试 ffs ep0，干扰切换
    exec u:r:shell:s0 -- sh /sbin/t.sh acm   # 带 1s 间隔重新枚举成 acm
    exec u:r:shell:s0 -- sh /sbin/t.sh usb   # 顺便抓一份现场
```

`t.sh acm` 最后 `setprop sys.usb.state acm` → 触发
`mknod /dev/ttyGS0` + `start acm_shell` → 主机 `/dev/ttyACM0` 上就是一个 **root shell**。

想临时试 adb，不用重刷，直接在串口里：
```sh
setprop b8000.usbmode adb     # 已加对应 trigger：切 ffs + 挂 functionfs + start adbd
```

### 11.13 充电动画丢失的原因与恢复

#### 现象
刷了 8.1 的 boot 之后，关机插电不再显示充电图标/动画（黑屏），
用户无法判断电量，也不确定是否在充电。

#### 原因
MTK 的关机充电界面由 **boot ramdisk 里的 `sbin/healthd -n`** 绘制，
由 `init.rc` 里的：

```
on charger
    class_start charger

service healthd-charger /sbin/healthd -n
    class charger
```

拉起（AOSP 4.4 stock ramdisk 的 `/init.rc` 里就有，`init.charging.rc` 是充电模式
专用的一份 init 配置）。

我们的 8.1 ramdisk 是 **AOSP 8.1 的**，它只有：

```
on charger
    class_start charger
```

但 **没有任何 `service charger ...` 定义**（`grep -n "service charger" root/init.rc` 为空，
8.1 的 charger 服务定义在别的 rc 里/根本没被 import），于是
`class_start charger` 启动不到东西 → 黑屏。

#### 恢复手段（已验证可用）
`$SRC/lenovo_b6000-8000_kernel_source/twrp/out/boot-4.4-backup.img`
**就是完整的原厂 boot 备份**，格式已核对：

```
ANDROID! 头（kernel 0x10008000 / ramdisk 0x11000000 / page 2048）
kernel  段: MTK 魔数 0x58881688 + "KERNEL" + zImage
ramdisk 段: MTK 魔数 0x58881688 + "ROOTFS" + cpio.gz   ← boot 分区要的就是 ROOTFS
大小 6,291,456 B（= 6 MiB 整，正好一个 boot 分区）
md5  5bccd01fe54e2aacd430367db27637e1
```

刷回去：

```sh
./test-v3.sh stock      # dd seek=68608 + md5 回读校验
```

刷完**关机、插电** → 充电动画恢复。
注意：原厂 boot 的 4.4 init 配上我们的 8.1 `/system`，**正常开机是会 bootloop 的**，
充电期间只关机充电，别按电源开机。

#### 后续（待做）
让 8.1 的充电模式也有画面，两个方向：
1. 给 8.1 ramdisk 补 `service charger /charger`（AOSP 8.1 自带 `/sbin/charger`，
   走 minui + `/sys/class/power_supply`，MTK 的 battery 节点是有的）；
2. 或者把原厂 `sbin/healthd`（MTK 改过的，带图像）搬进 8.1 ramdisk，
   但它依赖 4.4 的 healthd 接口，需要适配。

### 11.13 第五轮（2026-11-04）：system_server 起来了！卡在显示

这一轮把 8.1 从「zygote 都起不来」推进到 **system_server 启动、跑到 `WaitForDisplay`**。

#### A. 打通 zygote 的三个关键点

1. **`-Xnorelocate`（boot image 不能重定位）**
   8.1 的 zygote 默认 `kDefaultMustRelocate = true`，会把 `/system/framework/arm/boot.art`
   重定位到 `/data/dalvik-cache`。但 8.1 的 boot image 是**多镜像**（`boot-*.art`
   每个 jar 一个），`patchoat` 对 secondary image 直接拒绝：
   ```
   Cannot relocate image /system/framework/boot-conscrypt.art ...: Cannot patch a secondary image.
   ```
   → 修法：在 `init.zygote32.rc` 的 zygote 命令行加 **`-Xnorelocate`**（改的是
   `system/core/rootdir/init.zygote32.rc`）。

2. **预编译 boot image 必须放进 `/system`**
   要 `WITH_DEXPREOPT=true` 生成。构建时**只预编译 boot image**：
   ```
   make WITH_DEXPREOPT=true WITH_DEXPREOPT_BOOT_IMG_AND_SYSTEM_SERVER_ONLY=true systemimage
   ```
   （注意变量名是 `..._BOOT_IMG_AND_SYSTEM_SERVER_ONLY`，写成 `BOOT_IMG_ONLY` 不生效。）
   主机上 boot image 能正常生成（`out/target/product/b8000/dex_bootjars/system/framework/arm/`），
   失败的是**应用预编译**阶段（host dex2oat 无法把非 PIE 的 boot image
   mmap 到固定地址：`Failed to mmap at expected address`）。
   当前做法：手动把 `dex_bootjars/system/framework/arm/*`（64 MB）拷进
   `out/target/product/b8000/system/framework/arm/`，再用 `WITH_DEXPREOPT=false` 打包。

3. **`svc-<service>.log` 会破坏 zygote 的 fd 白名单**
   §11.10 的 ZapStdio 补丁把服务的 stdio 重定向到 `/cache/svc-<name>.log`。
   zygote 在 `forkSystemServer` 时会枚举自己所有 fd 并要求路径在白名单里
   （`frameworks/base/core/jni/fd_utils.cpp`），`/cache/...` 不在白名单：
   ```
   JNI FatalError: com_android_internal_os_Zygote.cpp:523: Unable to construct file descriptor table.
   ```
   → 修法：`ZapStdio()` 对 `zygote` 特判用 `/dev/null`。
   （临时验证办法：`ln -s /dev/null /cache/svc-zygote.log`。）

#### B. 最关键的一个缺失：`class_start main` 从来没执行

`init.rc` 里：

```kconfig
on nonencrypted          # ← 这个 trigger 是 fs_mgr 的 mount_all 在“未加密”时 queue 的
    class_start main     # ← installd / zygote 都在 class main 里
    class_start late_start
```

我们绕开了 fs_mgr（手工 mount），所以 `nonencrypted` 永远不触发 →
**installd 和 zygote 从来不会被自动启动**（之前 zygote 能跑是因为手动 `start zygote`）。

→ 修法（`init.mt6589.rc` 的 `on boot`）：

```kconfig
on boot
    trigger nonencrypted
```

效果（p37）：
- `init.svc.installd` = running
- `init.svc.zygote` = running
- logcat 出现 **`Entered the Android system server!`**

#### C. system_server 卡在 `WaitForDisplay`

启动序列走到：
```
I SystemServer: StartActivityManager
I SystemServer: StartPowerManager / InitPowerManagement / StartRecoverySystemService
I SystemServer: StartLightsService
I SystemServer: StartDisplayManager
I SystemServer: WaitForDisplay        ← 卡在这里
```
`WaitForDisplay` 等 SurfaceFlinger，而 SurfaceFlinger 起不来：
```
F libEGL : couldn't find an OpenGL ES implementation
```
（`ro.zygote.disable_gl_preload=1` 只是让 **zygote** 跳过 GL 预加载，SF 本身仍然要 EGL。）

#### D. 显示（Graphics）是下一个大工程

MT6589 = PowerVR SGX544MP，原厂是 **4.4 的 blob**（gralloc0 / HWC1.0 / EGL1.4）。
Android 8.1 要求 **gralloc1 + HWC2**。可行路线（都还没开始）：

1. 找回原厂 `/system` 里的 blob（`libEGL_mtk.so`、`libGLESv2_mtk.so`、
   `gralloc.mt6589.so`、`hwcomposer.mt6589.so`、`libusc.so`、`libsrv_um.so` …）
   —— 用户手里有整机备份，需要把 stock system 提出来；
2. 用 8.1 自带的兼容层：
   - `Gralloc1On0Adapter`（gralloc0 → gralloc1）
   - `hwc2on1adapter`（HWC1 → HWC2，8.1 里有 `hwc2on1_1`）
3. 或者走**纯软件**路线：SwiftShader（GLES）+ `gralloc.default`(fb0) + 自己写一个
   fb0 版 HWC2。慢，但完全不依赖原厂 blob。

#### E. 这一轮的调试基础设施（非常重要）

| 手段 | 用法 |
|---|---|
| **CDC-ACM root shell** | 主机 `sudo chmod 666 /dev/ttyACM0`，然后 `python3 $WORK/serial.py '<命令>'`；设备侧是 t.sh 起的后台 `sh -i`（`init.svc.acm_shell` 没起来时的兜底） |
| **从串口进 recovery** | `setprop sys.powerctl reboot,recovery`（`reboot recovery` 有时不生效） |
| **屏幕上的 console** | 屏幕显示 `b8000:/ $` = init.rc 的 `console` 服务（user shell）。mtkfb+fbcon 正常，但内核早期日志在 fbcon 挂上之前就丢了 |
| **服务 stderr** | `/cache/svc-<name>.log`（zygote 除外，见 A.3） |
| **REAP/KILLPG/STOP 日志** | init 每次回收/杀进程组都写 `/cache/dbg.log`，能区分「自己 exit(1)」和「被信号杀」 |
| **实时内核日志** | `cat /proc/kmsg > /cache/k.txt &` 可抓到 `sig N to [pid:comm]`（发送者=current task） |

#### F. 已知 TODO（低优先级）

- **OTG 没有 VBUS 电压**（接键盘/USB 设备不工作）→ 需要查 PMIC/OTG 驱动配置；
- 充电时只有 LK 的静态图标（8.1 没有 `service charger`）；
- `hwservicemanager` 每次启动都失败（缺 `/dev/hwbinder`）→ 需要 4.4 binder 多设备 backport。

### 11.14 原厂 system 备份分析 + 图形栈接入方案（2026-11-04）

#### A. 备份是什么

用户提供的是 **emmc dump**（整盘前 ~3.75 GiB）：

```
/media/sf_BaiduNetdiskDownload/$DUMP1
  4,026,531,840 B (0xF0000000 = 3.75 GiB)，root:vboxsf
  0x000000  "EMMC_BOOT"
  0x000200  "BRLYT"
  0x000808  "FILE_INFO"          ← MTK ROM 打包格式，不是裸 eMMC
  0x000E3A  "BOOTIMG"/"RECOVERY"/"ANDROID"  ← 分区名表
```

所以**不能**直接按“设备分区偏移”去 dd，文件里每个分区前面都有 MTK 的头。

#### B. 真实分区表（权威来源：sysfs，单位 512 字节扇区）

```
cat /sys/class/block/mmcblk0p5/start   → 133120      (0x4100000, 65 MiB)
cat /sys/class/block/mmcblk0p5/size    → 2097152     (1 GiB)
p6 (cache)  start=2230272  size=258048    (126 MB)
p7 (data)   start=2488320  size=28000512  (13.3 GB)
```

⚠️ **`/proc/dumchar_info` 不可信**：它给出的表（fac→mmcblk0p5 …）和实际
`/proc/partitions` 完全对不上（那是旧的/别的 PMT）。**一律以 sysfs 为准。**

#### C. 在 dump 里定位 system

dump 里没有直接可用的偏移表，于是用 **ext4 超级块扫描**：

* ext4 magic `0x53EF` 位于分区起点 + `0x438`（superblock 在 +1024，magic 在 super+0x38）
* 卷标在分区起点 + `0x478`
* 脚本：`$WORK/scan_ext4b.py`（按 8 MB 分块扫，过滤掉 <4 MB 的随机命中）

结果：

```
offset=0x01300000   size=9 MB     (暂未用)
offset=0x04700000   size=1 GiB    ← 原厂 system
```

提取（0x4700000 = 71 MiB）：

```sh
sudo dd if=/media/sf_BaiduNetdiskDownload/$DUMP1 of=$WORK/stock-system.img \
        bs=1M skip=71 count=1024
sudo mount -o loop,ro $WORK/stock-system.img /mnt/stock
```

（只读，不需要写回 dump。）

#### D. 原厂图形栈 blob 清单（MT6589 = PowerVR SGX544MP，DDK 1.12）

| 路径 | 文件 | 大小 |
|---|---|---|
| `/system/vendor/lib/egl/` | `libEGL_mtk.so` | 9.3 KB |
| | `libGLESv1_CM_mtk.so` | 427 KB |
| | `libGLESv2_mtk.so` | 448 KB |
| `/system/vendor/lib/` | `libsrv_um.so` | 235 KB |
| | `libsrv_init.so` | 108 KB |
| | `libusc.so` | 974 KB |
| | `libglslcompiler.so` | 214 KB |
| | `libIMGegl.so` | 87 KB |
| | `libpvrANDROID_WSEGL.so` | 13.6 KB |
| | `libpvr2d.so` | 21.7 KB |
| | `libPVRScopeServices.so` | 9.4 KB |
| | `libBLPP.so` | 21.9 KB |
| `/system/vendor/lib/hw/` | `gralloc.mt6589.so` | 43.6 KB |
| `/system/lib/hw/` | `hwcomposer.mt6589.so` | 215 KB |
| `/system/vendor/bin/` | `pvrsrvctl` | 9.4 KB |

合计约 **2.8 MB**。（`egl.cfg` 内容是 `0 0 android`，但 8.1 不读它，
改用属性 `ro.hardware.egl` 选择 `libEGL_<name>.so`，所以照样用 PVR 库。）

内核侧已经就绪：

```
/dev/pvrsrvkm (249:0)   /dev/pvr_sync
/proc/pvr/version = SGX_DDK_Android sgxddk 1.12@2824438 (release) mt6589
CONFIG_PVR_SGX_MT6589=y
```

#### E. 8.1 接入方案

1. blob 放在 `/system/vendor/...`（本 build 的 `TARGET_COPY_OUT_VENDOR = system/vendor`，
   产物里已经有 `out/target/product/b8000/system/vendor`）。
2. **新增两个图形 HAL 服务**（当前 system 里没有编进去）：
   ```
   PRODUCT_PACKAGES += \
       android.hardware.graphics.allocator@2.0-service \
       android.hardware.graphics.composer@2.1-service
   ```
3. 兼容层（8.1 自带，专门给 gralloc0/HWC1 设备用）：
   * `hardware/interfaces/graphics/allocator/2.0/default/Gralloc1On0Adapter.cpp`
     （gralloc0 → gralloc1）
   * `frameworks/native/libs/hwc2on1adapter`（HWC1 → HWC2）
4. 属性：`ro.hardware.egl=mtk`（`ro.hardware` 本身已经是 `mt6589`，
   `hw_get_module()` 会找 `gralloc.mt6589.so` / `hwcomposer.mt6589.so`）。
5. 风险点（唯一）：4.4 的 blob 链接 4.4 bionic，8.1 上可能缺符号
   （`libcutils`/`libutils`）。看 linker 报错逐个补 shim。

#### F. 屏幕调试的确定结论

| 事实 | 值/命令 |
|---|---|
| framebuffer | `/dev/graphics/fb0`（29:0），`1280x1600`，**32 bpp**，8 MB/帧 |
| 背光 | `/sys/class/leds/lcd-backlight/brightness`（0..max_brightness 200） |
| 直接写 fb 可见 | `dd if=/dev/urandom of=/dev/graphics/fb0 bs=64k count=125` → 屏幕花屏 ✅ |
| fbcon | `vtcon1` = "(M) frame buffer device"，已 bind；`/sys/class/tty/tty0/active` = `tty1` |
| 但写 `/dev/tty0` 看不到文字 | VT 疑似处于 `KD_GRAPHICS`（需要 ioctl `KDSETMODE, KD_TEXT` 验证） |
| 屏幕上那次 `b8000:/ $` | init.rc 的 `console` 服务（**user** shell，$ 不是 #） |

→ 结论：**显示硬件/驱动/背光全部正常**，只是文本 VT 模式问题；
   图形栈走 fb0/gralloc，不受这个影响。

### 11.15 hwbinder 最小补丁（3.4 binder 多上下文）+ 图形栈首轮

#### A. 为什么必须做

8.1 的图形 HAL 也是 HIDL 服务：
```
hwcomposer-2-1: Binder driver could not be opened. Terminating.
```
它们和 hwservicemanager 一样都打开 `/dev/hwbinder`。而 3.4 的 binder 驱动
只有一个 misc 设备、一个全局 `binder_context_mgr_node`，于是
`hwservicemanager` 和 `servicemanager` 抢同一个 context manager。

完整 backport 4.4 binder 要 5000+ 行；这里用**最小补丁**：把“全局上下文”
改成“每设备一个上下文”。

#### B. 补丁内容（`kernel/drivers/staging/android/binder.c`）

```c
#define BINDER_DEV_NUM 3
struct binder_context { struct binder_node *mgr_node; uid_t mgr_uid; };
static struct binder_context binder_contexts[BINDER_DEV_NUM];   // uid 初值 -1
static struct miscdevice binder_miscdevs[BINDER_DEV_NUM];       // binder/hwbinder/vndbinder
```

* `struct binder_proc` 增加 `struct binder_context *context;`
* `binder_open()` 用 `nodp->i_rdev == MKDEV(MISC_MAJOR, miscdev[i].minor)`
  选择对应上下文
* 原 `binder_context_mgr_node` / `binder_context_mgr_uid` 的全部使用点改成
  `proc->context->mgr_node` / `proc->context->mgr_uid`
  （`binder_inc_node()` 里用 `node->proc->context->mgr_node`）
* `binder_init()` 循环 `misc_register()` 三个设备，并打印 minor

编译结果：`zImage-v6`（3,409,008 B），内核构建成功。

#### C. 预期

* `/dev/hwbinder`、`/dev/vndbinder` 由 devtmpfs 自动创建
  （`/ueventd.rc` 里已有 0666 规则；`ro.hardware.egl=mtk` 等不影响）
* `hwservicemanager` 各自成为对应上下文的 context manager
* 图形 HAL（`gralloc-2-0`、`hwcomposer-2-1`）才能起来
* 之后 SurfaceFlinger 才能拿到 display，`SystemServer` 才能过 `WaitForDisplay`

#### D. 图形栈首轮（已刷入 system）

`system.img` 已包含：

| 内容 | 位置 |
|---|---|
| 原厂 blob（EGL/GLES/PVR/gralloc/hwcomposer/pvrsrvctl） | `/system/vendor/lib/…`、`/system/lib/hw/` |
| `android.hardware.graphics.allocator@2.0-service` | `/system/vendor/bin/hw/` |
| `android.hardware.graphics.composer@2.1-service` | `/system/vendor/bin/hw/` |
| 属性 | `ro.hardware.egl=mtk`、`ro.hardware.gralloc=mt6589` |

首轮结果（p37 内核，**没有** hwbinder）：三个服务都在 restarting：
```
gralloc-2-0      restarting
hwcomposer-2-1   restarting   (Binder driver could not be opened)
surfaceflinger   restarting   (couldn't find an OpenGL ES implementation)
```
→ 与 A 节结论一致：必须先有 hwbinder。

#### E. 待解决：p38 启动后串口/ADB 都不可用

刷完 p38（新内核）+ 新 system 后，USB 枚举成 `18d1:4ee7` 但接口是
**Vendor Specific、无驱动绑定**（不是 CDC-ACM）——说明 gadget 停在 `adb`
功能上，而 adbd 又没有握手成功。串口 shell 因此丢失。

下次进 TWRP 要先确认：

```
ls -l /dev/hwbinder /dev/vndbinder      # 补丁是否生效
getprop init.svc.hwservicemanager
getprop init.svc.gralloc-2-0
getprop init.svc.hwcomposer-2-1
getprop init.svc.surfaceflinger
cat /proc/kmsg | grep "binder:"          # 三个设备注册日志
```

### 11.16 binder 深水区：3.4 驱动不够，需要 4.4 版

#### 已确认的进展（p39/p40）

| 项 | 结果 |
|---|---|
| `/dev/binder` `/dev/hwbinder` `/dev/vndbinder` | ✅ 三个都在（10:60 / 10:59 / 10:58） |
| `hwservicemanager` | ✅ running（不再崩溃） |
| `gralloc-2-0`（allocator HAL） | ✅ 曾经 running（gralloc0→gralloc1 适配成功） |
| `hwcomposer-2-1` | ❌ 仍失败 |
| `surfaceflinger` | ❌ `couldn't find an OpenGL ES implementation` |

#### 新增的坑（按顺序）

1. **`acm_shell` 的 console 路径**：init 的 `ParseConsole` 会自动加 `/dev/` 前缀，
   写 `console /dev/ttyGS0` 会变成 `/dev//dev/ttyGS0` → `CONSOLE OPEN FAILED`。
   正确写法是 **`console ttyGS0`**。

2. **两个 shell 抢同一个 tty**：t.sh 的兜底后台 shell + `acm_shell` 服务同时读
   `/dev/ttyGS0` 时，输入字符会被“分走”（表现为 `id` 变成 `d`、`killall sh` 变成
   `ill`）。→ 兜底 shell 已删除；恢复办法：**连发几次 Ctrl-D** 让多余的 shell 退出。

3. **USB gadget 会被后面的 init.usb.rc 覆盖回 adb**：t.sh 的 acm 切换加了
   “6 秒后二次确认”，`functions != acm` 就重新 `enable 0 → acm → enable 1`。

4. **图形 blob 的依赖**：`libEGL_mtk.so` 需要 **`libion.so`**（原厂 `/system/lib/libion.so`，
   9.3 KB），否则 `load_driver` 直接失败：
   ```
   E libEGL: load_driver(/vendor/lib/egl/libEGL_mtk.so): dlopen failed: library "libion.so" not found
   ```

5. **HIDL passthrough impl 必须单独加进 PRODUCT_PACKAGES**：
   ```
   android.hardware.graphics.allocator@2.0-impl
   android.hardware.graphics.mapper@2.0-impl
   android.hardware.graphics.composer@2.1-impl
   ```
   装到 `/system/vendor/lib/hw/`（本 build 的 `/vendor` = `/system/vendor`）。
   另外 `libhwc2on1adapter.so` 在 `/system/vendor/lib`，composer impl 依赖它。

6. **`BINDER_SET_CONTEXT_MGR_EXT`**：`system/libhwbinder` 会用它
   （`_IOW('b', 13, struct flat_binder_object)`），3.4 驱动没有 → 已补上
   （`binder_set_context_mgr()` helper + 新的 ioctl case）。
   补上后 hwservicemanager 不再 abort。

#### 真正的拦路虎：`BC_TRANSACTION_SG`

`system/libhwbinder/IPCThreadState.cpp:579` **无条件**用 scatter-gather 事务：

```cpp
err = writeTransactionData(BC_TRANSACTION_SG, flags, handle, code, data, NULL);
```

`BC_TRANSACTION_SG = _IOW('c', 17, struct binder_transaction_data_sg)`，
值 `0x402C6311`（44 字节）。3.4 驱动不认识 → 内核日志：

```
binder: 11949:11949 unknown command 1076650769     # 0x402C6311
binder: 11949:11949 ioctl c0186201 be9af818 returned -22
```

于是所有 HIDL 服务在注册/查找服务时拿到 `BAD_VALUE`：

```
E ...composer@2.1::Composer: getService: defaultServiceManager()->getTransport
   returns Status(EX_TRANSACTION_FAILED): 'BAD_VALUE: '
```

结论：**必须移植 4.4 的 binder 驱动**（`drivers/android/binder.c` + `binder_alloc.c`
+ `binder_alloc.h` + `binder_trace.h`），它原生支持：
* 多设备（`CONFIG_ANDROID_BINDER_DEVICES="binder,hwbinder,vndbinder"`）
* `BC_TRANSACTION_SG`
* `BINDER_SET_CONTEXT_MGR_EXT`
* 新的 buffer 分配器（`binder_alloc`）

3.4 → 4.4 的 API 差异（预计）：`kuid_t`（3.4 可能没有）、`struct vm_fault`、
`timer_setup`、`binder_deferred_workqueue` 等，需要逐个适配。

### 11.17 「无限重启 / system 反复损坏」的两个真凶（2026-11-04 晚，p55–p58）

这一段是本项目最难查的一个坑，现象是：刷完能启动，但每次重启后
`/system` 都挂不上（`mount: Invalid argument`），`e2fsck` 报
「Superblock invalid / group descriptor checksum invalid / inode 7 illegal blocks」，
而且设备进入无限重启。

#### 真凶 A：MTK ipanic 的 expdb 分区和 system 分区重叠（写坏超级块）

`/proc/dumchar_info`（PMT 布局）里：

```
expdb    size=0x40000000  start=0x04100000     ← 1 GiB，从 65 MiB 开始
android  size=0x356820000 start=0x4bf00000
```

但**实际分区表**（`/proc/partitions`、sysfs）是：

```
mmcblk0p5 (system)  start=133120 扇区 = 0x04100000 (65 MiB)   size=1 GiB
```

即 **system 正好落在 PMT 认为的 expdb 位置上**。

内核里的 `mediatek/kernel/drivers/aee/ipanic/ipanic-emmc.c` 用
`AEE_IPANIC_PLABEL = "expdb"` 去写 panic 日志；每次异常/重启都会把
压缩日志写到 eMMC 的 0x04100000 起，直接覆盖 system 的头 4 MiB
（ext4 超级块 + 组描述符）→ 表现就是「superblock 区域变乱码」。

证据：写完后立刻回读 md5 正确，但下次开机就变 `a8 a1 cb 99 ...` 之类
的随机数据；`e2fsck -fy` 能修好，一重启又坏。

**修法**（保留 AEE 全部符号，否则 `aee_excp_regs` /
`aee_kernel_wdt_kick_Powkey_api` 等会链接失败）：只禁止 ipanic 注册
panic notifier：

```c
/* mediatek/kernel/drivers/aee/ipanic/ipanic-emmc.c, aee_emmc_ipanic_init() */
/* atomic_notifier_chain_register(&panic_notifier_list, &panic_blk); */  /* B8000 */
```

`CONFIG_MTK_AEE_*` 全部保持 `=y`（其它驱动依赖这些符号），编译通过 → `zImage-v9`。

另外把 `/system` 改成**只读挂载**（`MS_RDONLY`），并删除所有开机写
`/system` 的 `copy`/`mv`（见 B），避免 journal 回放再次破坏元数据。

#### 真凶 B：`liblog.so` 丢失 → crash_dump32 风暴 → OOM kernel panic → 无限重启

p44 曾把带 MTK 符号的 `liblog.so` 通过 ramdisk `copy` + `toybox mv`
覆盖进 `/system/lib/`。后来删掉了 copy，而那次 `mv` 留下的
`liblog-b8000.so` 又被 e2fsck 当成「deleted/unused inode」清掉了 →
**设备上 `/system/lib/liblog.so` 彻底不存在**。

后果（`/cache/sh/boot/logcat.txt` + `/proc/last_kmsg`）：

```
CANNOT LINK EXECUTABLE "crash_dump32": library "liblog.so" not found
Fatal signal 6 (SIGABRT) ... crash_dump32
```

`crash_dump32` 自己链接失败 → 又触发新的崩溃 → 新的 crash_dump →
指数级放大（PID 到 19656+），最终：

```
crash_dump32 invoked oom-killer: gfp_mask=0x200da, order=0
Kernel panic - not syncing: Out of memory and no killable processes...
```

→ 内核 panic → 重启 → 循环。`/proc/last_kmsg` 里 62 次 crash_dump32 就是铁证。

**修法**：把带 MTK 符号的 `liblog.so` **编进 system 镜像**（`PRODUCT_COPY_FILES`
到 `system/lib/liblog.so`），不再依赖开机 copy/mv。重建 systemimage 并整盘
刷入后，OOM 消失，系统稳定，串口 root shell 恢复。

> 教训：调试用的「开机覆盖系统库」是定时炸弹。所有需要的库必须静态
> 打进 system 镜像；`/system` 保持只读。

#### 其它附带修正

* `mknod` **不是** 8.1 init 的 builtin（`PARSE LINE FAIL ... invalid keyword
  'mknod'`）。要建 `/dev/ttyGS0` 得用 `exec ... toybox mknod`，或干脆让
  t.sh 自己建。
* `init` 的 `exec`（SVC_EXEC）会**等待**命令退出；脚本里起后台 shell 会
  让 init 一直等。诊断脚本/串口 shell 一律改成 `class late_start` 的
  **oneshot service**（或 `console <tty>` 服务），不用 `exec`。
* `capabilities requested but the kernel does not support ambient capabilities`
  是 4.4 内核不支持 ambient caps，8.1 的若干 `.rc` 里那一行会被跳过，
  无害（HAL 服务仍能被 class_start 拉起）。
* `/cache/dbg.log` 里 `main entered` 出现两次是 **init 的 re-exec**
  （first stage → second stage），不是崩溃；判断启动次数要看
  `second stage started` / `early mount` 的次数。

### 11.18 图形 blob 的完整依赖链（MT6589 / PowerVR SGX544MP）

原厂 4.4 blob 放到 8.1 上，linker 的报错是**一层一层**出现的，必须逐个补：

| 阶段 | 缺失 | 解决 |
|---|---|---|
| 1 | `libion.so` | 原厂 `/system/lib/libion.so` |
| 2 | `libdpframework.so` / `libdpframework_os.so` / `libdpframework_plat.so` / `libm4u.so` / `libbwc.so` / `libstlport.so` | 原厂 `/system/lib/` |
| 3 | `__xlog_buf_printf`、`MTK_AUX_*`、`MTKLogPrintf` 等 | 写 `b8000_mtk_shim.c` 编译进 **`liblog.so`**（全局可见，比 `LD_PRELOAD` 可靠） |
| 4 | `libcorkscrew.so`（gralloc.mt6589.so 依赖）→ `libgccdemangle.so`、`libaed.so` | 原厂 `/system/lib/` |
| 5 | `android::CallStack::update(int,int,int)`（4.4 三参数，8.1 只有 `update(int32_t,pid_t)`） | 在 liblog shim 里用 `__asm__(".set _ZN7android9CallStack6updateEiii, b8000_callstack_update3")` 导出旧 mangled 名（no-op） |

`hw_get_module` 的模块搜索：`ro.hardware=mt6589` →
`/system/lib/hw/hwcomposer.mt6589.so`、`/vendor/lib/hw/gralloc.mt6589.so`
（本 build 的 `/vendor` = `/system/vendor`）。

**当前状态**（重建 system 后）：`libEGL_mtk.so` / `libIMGegl.so` /
`libsrv_um.so` 都能 dlopen 成功，只剩 `CallStack::update(iii)` 和
`libcorkscrew` 链，已一并打进新 system 镜像，等待验证。

#### 图形 HAL 服务清单（PRODUCT_PACKAGES）

```
android.hardware.graphics.allocator@2.0-service
android.hardware.graphics.composer@2.1-service
android.hardware.graphics.allocator@2.0-impl
android.hardware.graphics.mapper@2.0-impl
android.hardware.graphics.composer@2.1-impl
```

`-impl.so` 必须显式加（否则 `Could not get passthrough implementation`）。
8.1 用 `Gralloc1On0Adapter` / `HWC2On1Adapter` 兼容原厂 gralloc0/HWC1。

另外原厂 `init.rc` 有 `service pvrsrvctl /system/vendor/bin/pvrsrvctl
--no-module --start`（class main）—— 必须补进设备 rc，否则 SGX 用户态没初始化。

### 11.19 稳定后的收尾：增量补库、Jack 锁、串口 reboot recovery（2026-11-04 深夜）

p57 + 重刷 system（含 `liblog.so`）后，系统终于**稳定**：不再无限重启，
串口 root shell 可用，`early mount /system rc=0`。验证了 §11.17 的两个结论：
ipanic 补丁保住了超级块，liblog 恢复消除了 OOM panic。

#### A. 现在的图形剩余错误（最后两层）

```
E HAL     : dlopen failed: library "libcorkscrew.so" not found        ← gralloc.mt6589.so
E libEGL  : load_driver(libEGL_mtk.so): cannot locate symbol
            "_ZN7android9CallStack6updateEiii" referenced by libdpframework_os.so
E HwcPassthrough: failed to get hwcomposer module
F libEGL  : couldn't find an OpenGL ES implementation
```

* `libcorkscrew.so`（原厂 4.4 backtrace 库）→ 又依赖 `libgccdemangle.so`、`libaed.so`。
  三个都从原厂 system `/lib/` 提取（8.1 已删），打进 `/system/lib/`。
* `CallStack::update(int,int,int)`：4.4 是三参数，8.1 `libutils` 只有
  `update(int32_t,pid_t)`。在 **`liblog.so` 的 `b8000_mtk_shim.c`** 里加
  no-op C 函数 + `__asm__(".set _ZN7android9CallStack6updateEiii, b8000_callstack_update3")`
  导出旧 mangled 名（liblog 是全局库，`dlopen` 时能解析到）。
  构造/析构 `CallStackC1Ev/D1Ev` 8.1 里本来就有，不缺。

设备上实测（串口）：`liblog.so` 是 **81560 字节的旧版**（无 CallStack 符号），
缺 `libcorkscrew.so`/`libaed.so`/`libgccdemangle.so` → 只需补 **4 个 .so**。

#### B. 不要重编整个 systemimage 来补几个库

改了 `system/core/liblog/Android.bp` 后再 `make systemimage` 会触发
**24598 个 target 的全量重编**（Jack 要重编所有 APK），耗时 >30 分钟，
而且很容易因为上次超时残留的 **Jack 孤儿进程** 抢 `out/.lock` 而失败：

```
Tried to lock out/.lock, but timed out polling every 1s until 10s
make: *** [build/core/main.mk:21: run_soong_ui] Error 1
```

→ 正确做法：**只编译需要的库**（`make liblog` 几秒），然后到 TWRP 里
把 `out/target/product/b8000/system/lib/` 下的 .so 直接 `adb push` 到
`/system/lib/`：

> **更正（2026-11-16）**：下面这段是当时的运行时 `adb remount` 做法，
> 现在禁止（/system 改动只能走 TWRP，见 `../FLASH-RULES.md`）。
> 保留作历史记录。

```sh
adb remount                       # 或 mount -o rw,remount /system
adb push out/target/product/b8000/system/lib/liblog.so /system/lib/
adb push .../libcorkscrew.so .../libaed.so .../libgccdemangle.so /system/lib/
adb shell "chmod 0644 /system/lib/*.so; sync; mount -o ro,remount /system"
```

⚠️ 因为 ipanic 补丁已生效（`zImage-v9`），临时 rw 写 /system 不会再被
panic 日志覆盖；但**必须 sync 并重挂 ro**，避免留下脏 journal（§11.17 B 的教训）。

清理孤儿 Jack 进程用 `pkill -f "jack-default.args"`，注意别用会误杀自己
shell 的宽泛模式。

#### C. 调试便利：从串口直接进 recovery

串口 shell 可用时，不用再长按电源 + 按键：

```sh
setprop sys.powerctl reboot,recovery      # 实测有效
# 或 reboot recovery
```

这省掉了每轮 bring-up 最烦的「手动按键进 TWRP」。

#### D. 当前稳定的调试手段（汇总）

| 手段 | 命令/位置 |
|---|---|
| ACM root shell | 主机 `sudo modprobe cdc_acm; sudo chmod 666 /dev/ttyACM0`；`python3 $WORK/serial.py '<cmd>'` |
| 进 TWRP | 串口 `setprop sys.powerctl reboot,recovery` |
| 刷 boot | `./test-v3.sh pNN` |
| 刷 system | `./test-v3.sh sysimg`（整盘 1 GiB）；或 TWRP 里增量 push 单个文件 |
| 服务日志 | `/cache/svc-<name>.log`、`/cache/sh/<tag>/logcat.txt`、`/cache/dbg.log` |
| 重启原因 | `/proc/last_kmsg`（OOM/panic 都在这里） |

#### E. 仍待办

1. 补 4 个 .so 后验证 `eglInitialize` / HWC / SurfaceFlinger 能否起来 →
   system_server 过 `WaitForDisplay` → `sys.boot_completed=1` → 屏幕点亮。
2. 起不来就继续看 linker 报的下一个缺失符号（MTK blob 依赖链可能还有 2~3 层）。
3. adb：functionfs 已就绪、`/dev/hwbinder` 正常，但主机仍 `offline`，
   需要看 `svc-adbd.log` / `sys.usb.ffs.ready`（图形起来后再收尾）。
4. 充电模式（`service charger`）、OTG VBUS（无电压）优先级低，放 TODO。

### 11.20 OTG 无 VBUS 电压的根因与修复（2026-11-04）

现象：接 OTG 线/USB 键盘没反应，测量 VBUS 无电压。

#### 根因：project 片段里同一配置项写了两遍，后者把前者覆盖

`mediatek/config/blade10/autoconfig/kconfig/project`（原厂带过来的片段）：

```
 9  CONFIG_USB_MTK_OTG=y
10  CONFIG_USB_MTK_HDRC_HCD=y
...
12  # CONFIG_USB_MTK_OTG is not set            ← 覆盖第 9 行
13  # CONFIG_USB_MTK_HDRC_HCD is not set       ← 覆盖第 10 行
```

`makeMtk` 是顺序合并 kconfig 片段的，**后出现的同名项生效**，所以最终
`.config` 里 OTG 是关的：

```
# CONFIG_USB_MTK_OTG is not set
# CONFIG_USB_MTK_HDRC_HCD is not set
```

（同样的坑在 §11.1 记过：`DEVTMPFS` / `CMDLINE` 在三处 kconfig 都要写；
这里则是**同一文件内重复行**。）

#### 修法

删掉 project 里第 12/13 行那两行 `is not set`。驱动代码本来就在：

```
mediatek/platform/mt6589/kernel/drivers/usb20/
  usb20.c / usb20_host.c / usb20_otg_if.c / usb20_phy.c
  Kconfig: config USB_MTK_OTG "MediaTek MUSB OTG support"
```

编译后 `.config`：`CONFIG_USB_MTK_OTG=y`、`CONFIG_USB_MTK_HDRC_HCD=y`，
vmlinux 里有 `mt_usb_otg_init` / `musb_host_*` 符号 → `zImage-v10`。

> 注意：OTG VBUS 由 PMIC/外置升压控制，内核开了 OTG 驱动后还需要确认
> hardware 上 VBUS 是否真的输出（用万用表或接一个 USB 设备验证）。
> 若仍无电压，再查 `usb20_otg_if.c` 里的 `mt_usb_otg_init` / VBUS GPIO。

> **2026-12-03 现状**：内核 `CONFIG_USB_MTK_OTG=y`、运行时 `musb-hdrc`
> 在，`/sys/bus/usb/devices/usb1` 存在；但 `/fstab.mt6589` 还没有
> `usbdisk` 条目，也没有接 U 盘实测。见
> `device/lenovo/b8000/STORAGE.md` §6。

### 11.21 「按电源键屏幕出现 b8000:/ $，串口 shell 失效」

按电源键唤醒屏幕时，fbcon 的 `console`（`b8000:/ $`）会接管显示，
此时若串口 shell 与屏幕 console 抢同一个 tty/焦点，串口会暂时无响应。
`b8000:/ $` 是 init.rc 的 `console` 服务（user shell）。这不影响内核
OTG 或图形栈；需要串口时优先用 `setprop sys.powerctl reboot,recovery` 重启。

### 11.22 MTK 4.4 图形 blob 的 ABI 死胡同（2026-11-04 夜）

补完 `liblog`/`libcutils` 的 shim 符号链后，linker 报错一层层推进：

| 阶段 | 缺失符号 | 补法 |
|---|---|---|
| 1 | `__xlog_buf_printf` / `MTK_AUX_*` / `MTKLogPrintf` | `b8000_mtk_shim.c` 编进 `liblog.so` |
| 2 | `libion.so`、`libcorkscrew.so`→`libgccdemangle.so`/`libaed.so` | 原厂 blob 打进 `/system/lib` |
| 3 | `android::CallStack::update(int,int,int)` | shim 里 asm 别名导出旧 mangled 名 |
| 4 | `pmem_alloc_sync`/`pmem_free`/`pmem_get_phys` | shim no-op |
| 5 | `android_atomic_*`（acquire_cas/load/store/inc/dec/add/and/or） | shim 用 `__atomic_*` 实现 |
| 6 | `aee_try_get_word` | shim no-op |
| 7 | **`ifc_set_throttle`**（libbwc.so，8.1 libcutils 删了） | 待补 |
| 8 | **`android::GraphicBufferAlloc::GraphicBufferAlloc()`** + **`BufferQueue(const sp<IGraphicBufferAlloc>&)`**（libsrv_um.so） | **无解，见下** |

#### 关键：符号必须放进 blob 的 DT_NEEDED 依赖库里

一开始把 shim 编进 `liblog.so`，但 `libdpframework_os.so` 的 DT_NEEDED
里没有 liblog，8.1 linker 按**依赖链**查找，liblog 是 RTLD_LOCAL →
`pmem_free` 仍然报「cannot locate」。
→ 正解：把 `b8000_mtk_shim.c` **编进 `libcutils.so`**
（`system/core/libcutils/Android.bp` 的 srcs 加一行），因为
`libdpframework_os.so` / `libbwc.so` / `libsrv_um.so` 都 NEEDED libcutils。
`make libcutils`（只编 77 个 target，秒级）后 push 到设备才生效。

> 另一个教训：TWRP 里 `/system` 默认**没挂载**，`adb push` 会静默写到
> 别处（看到大小还是旧值才发现）。必须先 `mount -t ext4
> /dev/block/mmcblk0p5 /system`，push 后 `ls -l`/`md5sum` 核对，再 `sync` +
> `umount`。

#### ABI 死胡同（重要结论）

`libsrv_um.so`（PowerVR SGX 用户态核心）需要 4.4 的 libgui/libui 私有类：

```
_ZN7android18GraphicBufferAllocC1Ev                                  GraphicBufferAlloc::GraphicBufferAlloc()
_ZN7android11BufferQueueC1ERKNS_2spINS_19IGraphicBufferAllocEEE      BufferQueue(const sp<IGraphicBufferAlloc>&)
```

8.1 里 `IGraphicBufferAlloc` / `GraphicBufferAlloc` **整个类被删除**，
`BufferQueue` 改成 HIDL、构造函数签名完全不同。这些不是「补个符号」
能解决的——它们返回对象、后续还会调用成员函数，且对象布局不同。

→ **结论：原厂 4.4 PowerVR blob 无法在 8.1 的 framework 上直接跑。**
即使再补几十个符号，SurfaceFlinger 也拿不到可用的 EGL/HWC。

#### 后续可行路线（二选一，均未开始）

1. **隔离加载整套 4.4 framework 库**：把原厂 `libui.so`/`libgui.so`/
   `libutils.so`/`libcutils.so` 等放到 vendor namespace（改
   `/system/etc/ld.config.txt` 建独立 namespace），让 MTK blob 用旧库，
   8.1 framework 用新库。风险：`libbinder`/`libc` 等公共库版本冲突，
   `hwbinder` 的 HIDL 接口跨 namespace 传递 sp<> 对象会出问题。工作量大。

2. **纯软件图形栈（推荐，最干净）**：完全不用 MTK blob：
   * EGL/GLES：`libGLES_android.so`（AOSP 自带的 SwiftShader/软件渲染，
     8.1 `frameworks/native/opengl/libs/EGL` 里 `libGLES_android` 仍在），
     或编 SwiftShader 的 `libEGL.so`/`libGLESv2.so`；
   * gralloc：`gralloc.default.so`（8.1 自带，直接 mmap `/dev/graphics/fb0`）；
   * HWC2：写一个最小 `android.hardware.graphics.composer@2.1-impl`，
     只做 `presentDisplay` 时把 buffer 贴到 fb0（或干脆用
     `composer` 的 `IComposer` passthrough + `hwcomposer.default`）。
   * 优点：不依赖任何原厂闭源库；缺点：无 GPU 加速，动画/UI 会慢，
     但足以让 8.1 完整启动、验证系统可用性。

#### 附：OTG 已修好

`CONFIG_USB_MTK_OTG=y` / `CONFIG_USB_MTK_HDRC_HCD=y`（删掉 project 片段里
重复的 `is not set` 行）→ `zImage-v10`，`mt_usb_otg_init` 等符号已编入。
VBUS 电压待硬件实测。

### 11.23 【重要】EGL 驱动选择的真相 + 纯软件图形栈定案（源码调研，非试错）

这一节是对 `frameworks/native/opengl/libs/EGL/Loader.cpp` 等源码的**系统性调研**结论，
纠正之前十余轮「改 egl.cfg / 改 ro.hardware.egl」的无效尝试。

#### A. 8.1 里 egl.cfg 是死配置，ro.hardware.egl 在普通设备上也不生效

* `Loader.cpp` 全文**没有任何 fopen/sscanf 读 egl.cfg 的代码**，只有一处注释
  `// for compatibility with the old "egl.cfg" naming convention`（:371）。
  egl.cfg 是 4.x 的遗留，8.1 已彻底不读。写 `0 0 swiftshader` 完全无效。
* `HAL_SUBNAME_KEY_PROPERTIES = {"ro.hardware.egl", "ro.board.platform"}`
  只用于 `load_updated_driver()`（:451-474），而 `Loader::load_driver()` 只有在
  **`android_getDriverNamespace() != nullptr`** 时才调它（:476-492）。
  `GraphicsEnv::getDriverNamespace()`（frameworks/native/libs/graphicsenv/GraphicsEnv.cpp:48-66）
  要求 `mDriverPath` 非空 —— 它只由 Java 层 `ro.gfx.driver.0` 的 updatable driver APK
  设置（GraphicsEnvironment.java:36）。普通设备没有 → namespace == nullptr →
  **这两个属性被完全忽略**。
  （Android 9 才把 HAL_SUBNAME_KEY 移进 system driver 路径并加 `persist.graphics.egl`。）

#### B. 真正生效的是 MatchFile::find 前缀扫描（关键）

`Loader.cpp:320-449`：

```cpp
const char* const searchPaths[] = { "/vendor/lib/egl", "/system/lib/egl" };
// exact 分支（本树 :392 不拼 ".so"，实际名存实亡）
pattern = "lib" + kind + "_";                    // libEGL_ / libGLESv1_CM_ / libGLESv2_
for (path) if (find(result, pattern, path, false)) return result;
```

`find(..., exact=false)`（:400-421）：遍历 `readdir_r` 的**物理目录项顺序**、
跳过 `libGLES_android.so`、按前缀匹配 `.so`、**第一个命中即返回**。

> 我们的 `/vendor/lib/egl/` 里 MTK 和 SwiftShader 两套库混放，`ls -U` 顺序导致：
> ```
> EGL       → libEGL_mtk.so            (MTK)
> GLESv1_CM → libGLESv1_CM_mtk.so     (MTK)
> GLESv2    → libGLESv2_swiftshader.so (SwiftShader)
> ```
> **EGL/GLESv1 用 MTK、GLESv2 用 SwiftShader 的跨实现混搭**，
> 这就是日志里一直 `load_driver(/vendor/lib/egl/libEGL_mtk.so)` 的原因，
> 也是 `couldn't find an OpenGL ES implementation` 反复出现的真正根因。
> 注：日志里的**绝对路径**正是 `load_system_driver` 前缀扫描的证据，
> 不是属性路径。

**结论：没有属性/环境变量能可靠选择或禁用某个 EGL 驱动。**
唯一可靠的办法是让目录里**只存在一套库**（把另一套物理删掉/改名）。
（其它"禁用"手段：`libGLES_android.so` 被硬编码跳过；emulator 的 `qemu.gles`。）

#### C. libGLES_android（libagl）不能用

`frameworks/native/opengl/libagl/egl.cpp` 只含 `<GLES/gl.h>`（1.x），
`VERSION_MAJOR 1 / MINOR 2`（:840），且 loader 主动跳过。
而 SurfaceFlinger 的 `RenderEngine.cpp:132` 明确
`LOG_ALWAYS_FATAL("SurfaceFlinger requires OpenGL ES 2.0 minimum")`。
→ 纯软件必须用 **SwiftShader**（`libEGL_swiftshader` / `libGLESv1_CM_swiftshader` /
`libGLESv2_swiftshader`，`external/swiftshader`，本树已 `make` 编译成功，368 targets）。

SwiftShader 的 `GrallocAndroid.cpp` 兼容 gralloc0，`gralloc.default.so` 直接
mmap `/dev/graphics/fb0`（`hardware/libhardware/modules/gralloc/framebuffer.cpp:283`）。

#### D. HWC：最简是「一个都不放」

* `BoardConfig.mk` 已是 `TARGET_USES_HWC2 := false` → SF 编 HWC1 版本
  （`SurfaceFlinger_hwc1.cpp` / `HWComposer_hwc1.cpp`，不碰 HIDL composer）。
* `HWComposer_hwc1.cpp:214-221`：`hw_get_module(HWC_HARDWARE_MODULE_ID)` 失败时
  **只打 log 并 return，不 abort**；随后走 `loadFbHalModule()` 用 fbdev 参数建
  DisplayData，启用 `VSyncThread` 60Hz 假 vsync（`SurfaceFlinger_hwc1.cpp:589`）。
* **所以不需要任何 hwcomposer 模块** —— 没有 HWC 时 SF 全 client(GPU) 合成 +
  `eglSwapBuffers` present 到 fb0。
* AOSP 自带的 `hwcomposer.default.so`（1.0）在 HWC2/composer@2.1 路径会被
  `Hwc.cpp:53` abort（要求 ≥1.1），别混用。
* **8.1 没有 `debug.sf.nohwc` / `debug.sf.disable_hwc` 之类开关**（全树 grep 为空）。

#### E. 定案：最小文件 + 属性清单（纯软件）

`/vendor` = `/system/vendor`（本 build 非 Treble）。

| 动作 | 内容 |
|---|---|
| 保留 | `/vendor/lib/egl/libEGL_swiftshader.so`、`libGLESv1_CM_swiftshader.so`、`libGLESv2_swiftshader.so` |
| **删** | `/vendor/lib/egl/libEGL_mtk.so`、`libGLESv1_CM_mtk.so`、`libGLESv2_mtk.so` 及全部 PVR 依赖（libsrv_um/libIMGegl/libusc/... 可留但不再被引用） |
| 保留 | `/vendor/lib/hw/gralloc.default.so`（base 自动编入） |
| **删** | `/vendor/lib/hw/gralloc.mt6589.so`、`/system/lib/hw/hwcomposer.mt6589.so` |
| **删** | `/vendor/etc/init/android.hardware.graphics.composer@2.1-service.rc`（不让 composer 服务起来）；allocator@2.0-service 可留（gralloc0 有 Gralloc0Mapper 适配） |
| **删属性** | `ro.hardware.gralloc=mt6589`、`ro.hardware.egl=*`（含 build.prop 里的旧 mtk 值） |
| 保留属性 | `ro.opengles.version=131072`、`ro.sf.lcd_density=160`、`ro.zygote.disable_gl_preload=1` |
| **不需要** | egl.cfg、任何 EGL 属性 |

`ro.hardware=mt6589` 会让 `hardware.c` 先找 `gralloc.mt6589.so`/`hwcomposer.mt6589.so`，
所以必须**物理删除**这两个文件，才会 fallback 到 `*.default.so` / 无 HWC。

#### F. 具体提醒（交叉验证出的坑）

1. 目录混搭（MTK+SwiftShader）是当前最大隐患，必须清成一套。
2. `PORTING-PLAN.md` 早前写的「8.1 改用 ro.hardware.egl 选择驱动」**不完整/有误**：
   属性只在 updatable-driver namespace 存在时生效，普通设备由 readdir 顺序决定。
3. 源码 `device/lenovo/b8000/system.prop`（已改 swiftshader）与已构建
   `out/.../system/build.prop`（仍 mtk）不同步；切纯软件方案时三处要统一
   （源码 / 产物 / 设备 build.prop）。

### 11.24 纯软件图形栈跑通 SurfaceFlinger（2026-11-04 夜，p59/p60）

按 §11.23 的调研结论一次性配置（不再逐个试），**SurfaceFlinger 起来了**：

```
getprop init.svc.surfaceflinger = running
logcat 出现 BatteryStatsImpl / SystemServer / ActivityManager ...  ← system_server 过了 WaitForDisplay
```

设备上做的清理（TWRP 里 rw 挂 /system 后）：
```
rm /system/vendor/lib/egl/libEGL_mtk.so libGLESv1_CM_mtk.so libGLESv2_mtk.so
rm /system/vendor/lib/hw/gralloc.mt6589.so /system/lib/hw/hwcomposer.mt6589.so
rm /system/vendor/etc/init/android.hardware.graphics.composer@2.1-service.rc
sed -i '/ro.hardware.egl=/d; /ro.hardware.gralloc=/d' /system/build.prop
```
保留 3 个 SwiftShader 库 + `gralloc.default.so`，无 HWC 模块。
`egl.cfg` 留着无害（8.1 不读）。源码侧 system.prop/device.mk 也已同步。

#### 剩下的拦路虎：system_server 被 wtf 杀死

清理后 SF 能起来，但 system_server 每次跑到 `StartActivityManager` 后 SIGABRT：

```
android.util.Log$TerribleFailure: neither /proc/wakelocks nor /d/wakeup_sources exists
    at KernelWakelockReader.readKernelWakelockStats(KernelWakelockReader.java:82)
```

`Slog.wtf` → `RuntimeInit.wtf` → `AMS.handleApplicationWtf()` 返回 true →
`Process.killProcess(Process.myPid())`（`RuntimeInit.java:336`）直接杀 system_server。
3.4 内核既没有 `/proc/wakelocks`（4.4+ 的 PM_WAKELOCKS proc 节点），
也没有 `/d/wakeup_sources`（debugfs），这是老设备的既定事实。

#### 修法：内核补 /proc/wakelocks 节点（不动 framework/Jack）

`kernel/power/wakelock.c` 本来就有 `pm_show_wakelocks(buf, bool)`（只被
`/sys/power/wake_lock`/`wake_unlock` 用），加一个 `proc_create("wakelocks", 0444, ...)`
+ `seq_file`/`single_open` 只读节点，`late_initcall` 注册。
framework 读到空内容会 `len<=0` 正常返回，不再 wtf。

（改 `KernelWakelockReader.java` 把 `Slog.wtf` 降级为 `Slog.e` 也行，
源码已改 `frameworks/base/core/java/.../KernelWakelockReader.java:87`，
但重编 framework 会触发 Jack 全量，故优先内核方案。）

编译 `zImage-v11`（内核开销 +352 B），boot 镜像 p60。

> 注：内核 v11 同时含 v9 的 ipanic 补丁、v10 的 OTG。
> `CONFIG_PM_WAKELOCKS` 相关代码在 3.4 的 main.c/wakelock.c 里是存在的。

### 11.25 纯软件栈跑到 system_server，逐个修掉 wtf / BitTube（p60–p62）

#### 阶段性成果（按调研结论配置后）

* `init.svc.surfaceflinger = running` —— **SurfaceFlinger 起来了**（SwiftShader +
  gralloc.default + 无 HWC 模块，见 §11.23/11.24）。
* system_server 依次越过 `StartActivityManager` → `InstallSystemProviders` →
  `StartVibratorService` → `StartConsumerIrService` → `StartAlarmManagerService`。

#### 拦路虎 1：Slog.wtf 杀 system_server（已修）

3.4 内核没有 `/proc/wakelocks`（4.4+ PM_WAKELOCKS 的 proc 节点）也没有
`/d/wakeup_sources`。`KernelWakelockReader:82` 的 `Slog.wtf` →
`RuntimeInit.wtf` → `AMS.handleApplicationWtf()` → `Process.killProcess(myPid())`
(`RuntimeInit.java:336`)，直接杀 system_server。

**修法（内核侧，避开 Jack 全量重编 framework）**：`kernel/power/wakelock.c` 加
`/proc/wakelocks` 只读 proc 节点（`late_initcall` + `single_open` +
`proc_create("wakelocks", 0444, NULL, ...)`）。

* 只输出空节点不够：`KernelWakelockReader` 会 "All kernel wakelocks had time of
  zero" / "were set stale"（`BatteryStatsImpl:10415/10419`）继续 wtf。
* 必须输出**一行合法的假数据**（PROC_WAKELOCKS_FORMAT：header + 6 tab 字段，
  非零 total_time）：
  ```
  name\tcount\texpire_count\twake_count\tactive_since\ttotal_time
  b8000_dummy\t1\t0\t0\t0\t1000000000
  ```
  → `zImage-v12` / p61。实测 `TerribleFailure` 全部消失。

（framework 侧备选：把 `KernelWakelockReader.java:87` 的 `Slog.wtf` 改成
`Slog.e`，源码已改，但没重编。）

#### 拦路虎 2：BitTube fd 传递失败（已修，待验证）

wtf 消失后 system_server 仍崩，crash buffer 给出**精确根因**：

```
java.lang.RuntimeException: Failed to initialize display event receiver. status=-2147483648
    at android.view.DisplayEventReceiver.nativeInit
    at LocalDisplayAdapter$HotplugDisplayEventReceiver.<init>
BitTube::readFromParcel: can't dup file descriptor (Bad file descriptor)
```

`DisplayEventReceiver` 通过 binder parcel 传 `BitTube` 的 socketpair fd；
`BitTube::readFromParcel` 要 `dup()` 这个 fd。status -2147483648 = BAD_VALUE。

根因：§11.16 backport 的 **4.4 binder 驱动**里，
`binder_compat.h` 把 `__alloc_fd(files,...)` / `__fd_install(files,...)` /
`__close_fd(files,...)` 映射成 3.4 的 `alloc_fd` / `fd_install` / `sys_close`
—— **这三个都只操作 `current->files`**，而 binder 需要装到**目标进程**
`t->to_proc->files`（`binder_translate_fd` → `task_get_unused_fd_flags(target_proc)`
→ `task_fd_install(target_proc, ...)`）。于是 fd 装错进程，`dup` 拿到 EBADF。

**修法**：在 `binder.c` 里按 3.4 的 `fs/file.c:alloc_fd` / `fs/open.c:fd_install`
重写三个 helper（`b8000_alloc_fd` / `b8000_fd_install` / `b8000_close_fd`），
显式传入 `struct files_struct *files`，用 `files_fdtable` +
`expand_files(files, fd)` + `spin_lock(&files->file_lock)`。
`task_*` 三个函数改调它们 → `zImage-v13` / p62。

> 教训：backport 驱动时，凡是「带目标 file table 参数」的内核 API，
> 不能简单映射到只操作 current 的旧接口，必须逐个核对语义。

### 11.26 BitTube fd 修复生效 + AlarmManagerService 的 timerfd 问题（p62/p63）

#### p62（zImage-v13，binder fd 修复）实测

* `BitTube::readFromParcel` / `Failed to initialize display event receiver` 报错
  **归零** —— 证明 §11.25 拦路虎 2 的 `b8000_alloc_fd` / `b8000_fd_install` 修复正确。
* `SurfaceFlinger = running`、`zygote = running`。
* 用户观察到：**开机 logo 消失后会闪一下屏**（说明 SF 开始出帧了），之后仍黑屏。
* 但 `sys.boot_completed` 仍空，system_server 稳定死在：
  ```
  I SystemServiceManager: Starting com.android.server.AlarmManagerService
  F libc: Fatal signal 6 (SIGABRT) ... system_server
  ```
  **没有 Java 异常栈 → native LOG_ALWAYS_FATAL**。

#### 根因：3.4 timerfd_create 不接受 CLOCK_BOOTTIME

`frameworks/base/services/core/jni/com_android_server_AlarmManagerService.cpp`：
* `android_alarm_to_clockid[]` 含 `CLOCK_BOOTTIME_ALARM` 和 **`CLOCK_BOOTTIME`**（:66-67）；
* `timerfd_create` 循环里对 EINVAL 调 `log_timerfd_create_error()`（:301-317）：
  ```
  LOG_ALWAYS_FATAL("kernel does not support timerfd_create(CLOCK_BOOTTIME)");
  LOG_ALWAYS_FATAL("kernel does not support timerfd_create() with alarm timers");
  ```

但本 3.4 内核其实**已经有**：
* `include/linux/time.h:314-316` 定义了 `CLOCK_BOOTTIME=7` /
  `CLOCK_REALTIME_ALARM=8` / `CLOCK_BOOTTIME_ALARM=9`；
* `kernel/posix-timers.c:280` 注册了 `clock_boottime`；
* `kernel/time/alarmtimer.c` 存在，`fs/timerfd.c` 的 `isalarm()` 分支也支持
  REALTIME_ALARM/BOOTTIME_ALARM。

唯一缺的是 `fs/timerfd.c:timerfd_create()` 的 clockid 白名单**漏了 CLOCK_BOOTTIME**：
```c
if (clockid != CLOCK_MONOTONIC && clockid != CLOCK_REALTIME &&
    clockid != CLOCK_REALTIME_ALARM && clockid != CLOCK_BOOTTIME_ALARM)
    return -EINVAL;      /* CLOCK_BOOTTIME 不在列表 → EINVAL → fatal */
```

**修法（内核一行）**：把 `clockid != CLOCK_BOOTTIME` 加进白名单 → `zImage-v14` / p63。
CLOCK_BOOTTIME 走 `hrtimer_init()` 非 alarm 分支，3.4 的 clock_boottime 已注册，可用。

> 规律总结：8.1 在 3.4 内核上的 system_server 崩溃，到这里已经全是
> 「老内核缺某个现代内核特性 / 节点 / clockid」这一类，
> 逐个在内核侧补齐（比改 framework 重编 Jack 划算得多）：
> /proc/wakelocks、binder fd 传递、timerfd CLOCK_BOOTTIME …

### 11.27 系统几乎跑完：audio HAL → keystore/keymaster 链（p63 + 增量 push）

#### 里程碑（p63 = zImage-v14，含 timerfd CLOCK_BOOTTIME 修复）

* system_server（单次稳定启动，PID 3801）**跑完整个 StartServices**（`StartServices took
  to complete: 43255ms`），越过 `StartAudioService`、`ActivityManagerStartApps`、
  `PhaseActivityManagerReady`、Telecom / ZenMode / WiredAccessoryManager。
* `ActivityManager: START u0 {act=MAIN cat=[HOME] ...}` 已开始启动 HOME
  （`com.android.settings/.CryptKeeper`）。
* `SurfaceFlinger = running`，用户观察到 **logo 后闪屏一下**（SF 开始出帧）。
* 但 `sys.boot_completed` 仍未设，system_server 每 ~50s 被杀一次。

#### 已修：audio HAL 阻塞

`StartAudioService` 卡在等 `media.audio_policy`，因为 `audioserver` 每次
`DevicesFactoryHalHidl: Failed to obtain IDevicesFactory service` 自杀。
我们系统里只有老 `audio.primary.default.so`，缺 8.1 的 HIDL audio HAL。

**修法**：`PRODUCT_PACKAGES += android.hardware.audio@2.0-service
android.hardware.audio@2.0-impl android.hardware.audio.effect@2.0-impl`
（emulator.mk:53/73 的现成组合；`-impl` 通过 `hw_get_module` 加载
`audio.primary.default.so`）。`make <3 个模块>` 后 push 到设备（不重编整个
systemimage）。实测 system_server 越过 audio，跑完 StartServices。

#### 当前最后拦路：keystore 服务空指针

system_server 的未捕获异常（crash buffer）：
```
FATAL EXCEPTION IN SYSTEM PROCESS: main
java.lang.RuntimeException: Error receiving broadcast ... USER_STARTED
    in ConnectivityService$3
Caused by: java.lang.NullPointerException:
    IKeystoreService.exist(...) on a null object reference
    at android.security.KeyStore.contains(KeyStore.java:210)
```
→ `init.svc.keystore = restarting`。

`system/security/keystore/keystore_main.cpp:main` 手动带参跑退出 255，
链上卡点依次是：
```cpp
auto dev = IKeymasterDevice::getService();   // keymaster@3.0 HIDL HAL
if (dev.get() == nullptr) return -1;         // ← 这里（或 entropy.open()）
...
if (configure_selinux() == -1) return -1;
```
即 **缺 `android.hardware.keymaster@3.0` HIDL 服务**（软 keymaster）。
`Entropy::open()` 也可能因 3.4 内核缺 `getrandom` 失败（需逐个验）。

#### 规律：8.1 的 framework 硬依赖一批 HIDL HAL

3.4 内核 + 4.4 binder backport 能跑 hwservicemanager，但**每个 HAL 服务
都必须显式编进 PRODUCT_PACKAGES 并注册**，否则 framework 对应服务会
`getService()==nullptr` 自杀 / NPE。已遇到：
graphics composer(已用 HWC1 路径绕开)、audio@2.0(已补)、keymaster@3.0(待补)。
`mediaextractor` / `android.hardwar*` 反复 SIGABRT 也多是这类 HAL 缺失或
`PR_SET_NO_NEW_PRIVS: Invalid argument`（3.4 内核不支持该 prctl）。

#### 其它待查

* `surfaceflinger` 反复 SIGSEGV（fault addr 0xb5a00000 附近，SwiftShader 软件
  渲染的内存访问）—— 出帧闪一下后黑屏，可能与此有关。
* HOME 被解析成 `CryptKeeper`（加密向导）而非 Launcher：
  `ro.crypto.state=unencrypted` 已设，但 framework 的 `ActivityRecord:2030`
  `isEncryptionAware()` 过滤可能仍选中它。待 `sys.boot_completed` 后再收尾。

### 11.28 🎉 `sys.boot_completed=1` —— Android 8.1 完整启动成功

补齐 keymaster HIDL HAL 后，一次性成功：

```
getprop sys.boot_completed  = 1
getprop init.svc.keystore   = running
BOOT_COMPLETED 广播已发给 Calendar / AlarmClock 等应用
```

#### 最后一块拼图：keymaster@3.0

`keystore_main.cpp:main` 的 `IKeymasterDevice::getService()` 返回 nullptr →
keystore exit(255) → `ConnectivityService` 的 `USER_STARTED` 广播里
`KeyStore.contains()` NPE → 未捕获异常杀 system_server。

修法（emulator.mk:79-80 现成组合）：
```
PRODUCT_PACKAGES += android.hardware.keymaster@3.0-service \
                    android.hardware.keymaster@3.0-impl
```
只 `make` 这 2 个模块（42 targets，秒级），push 4 个文件
（service / impl.so / rc / `libandroid.hardware.keymaster@3.0.so`）到设备。
实测 keystore=running、system_server 不再被 NPE 杀、BOOT_COMPLETED 发出。

#### 完整启动所需的内核补丁汇总（zImage-v14 = p63）

| # | 补丁 | 文件 |
|---|---|---|
| 1 | 关闭 ipanic 写 expdb（保护 system 超级块） | `mediatek/kernel/drivers/aee/ipanic/ipanic-emmc.c` |
| 2 | 3 个独立 binder 上下文 + 4.4 binder backport + fd 传递 | `kernel/drivers/android/{binder.c,binder_alloc.c,binder_compat.h}` |
| 3 | OTG VBUS | `mediatek/config/blade10/autoconfig/kconfig/project`（删重复 is-not-set 行） |
| 4 | `/proc/wakelocks` 合法假数据（避免 Slog.wtf 杀 system_server） | `kernel/power/wakelock.c` |
| 5 | `timerfd_create` 允许 CLOCK_BOOTTIME（AlarmManagerService 需要） | `fs/timerfd.c` |
| 6 | 早期挂载 /system（重试 + 等 MMC 探测） | `system/core/init/init.cpp` |
| 7 | `trigger nonencrypted`（class main/late_start） | `device/.../init.mt6589.rc` |
| 8 | `-Xnorelocate` + 预编译 boot image | `init.zygote32.rc` / `system/framework/arm/` |
| 9 | `init exec` seqlabel / 服务 stderr 落盘 / skip init_user0 / fd 白名单特例 | `system/core/init/{service.cpp,builtins.cpp,...}` |
| 10 | MTK 符号 shim 编进 libcutils/liblog | `b8000_mtk_shim.c` |

#### 纯软件图形栈（关键决策）

放弃 MTK 4.4 PowerVR blob（ABI 死胡同，见 §11.22），改用：
* `libEGL_swiftshader.so` / `libGLESv1_CM_swiftshader.so` /
  `libGLESv2_swiftshader.so`（`external/swiftshader`，唯一一套 EGL 库）
* `gralloc.default.so`（mmap `/dev/graphics/fb0`）
* **不放任何 hwcomposer 模块**（HWC1 路径无 HWC 时全 client 合成 + 假 vsync）
* 去掉 `composer@2.1-service`；8.1 不读 egl.cfg，ro.hardware.egl 在普通设备无效

#### 仍需补的 HIDL HAL（逐个遇到逐个补，都是 emulator.mk 现成组合）

* `android.hardware.audio@2.0-service` + `-impl` + `audio.effect@2.0-impl`
* `android.hardware.keymaster@3.0-service` + `-impl`

#### 下一步（未完）

`sys.boot_completed=1` 但**屏幕仍黑**：
* `dumpsys window` → `mCurrentFocus=null`（无前台窗口）；
* `surfaceflinger` 进程反复 SIGSEGV（fault addr ~0xb5a00000，SwiftShader 软件
  渲染内存访问），`init.svc.bootanim` 一直 running；
* HOME 之前被解析成 `CryptKeeper` 而非 Launcher。
→ 需要查 SwiftShader 在 3.4 内核/ARM 上的 mmap/Reactor JIT 崩溃，
  以及 bootanim 为什么不停。这是「系统跑起来」之后的显示收尾。

### 11.29 PR_SET_NO_NEW_PRIVS 补丁（p64，2026-11-05 凌晨）

`sys.boot_completed=1` 后屏幕仍黑，且每 5 秒有一组三个服务崩溃：
```
E libminijail: prctl(PR_SET_NO_NEW_PRIVS): Invalid argument
F crash_dump32: crash_dump.cpp:197] failed to set PR_SET_NO_NEW_PRIVS
Fatal signal 6 (SIGABRT) ... mediaextractor / android.hardwar*
Fatal signal 11 (SIGSEGV) ... surfaceflinger  (fault addr ~0xb5a00000)
```

#### 根因：3.4 内核没有 PR_SET_NO_NEW_PRIVS

`include/linux/prctl.h`（3.4）的最大 prctl 号到 35 + MTK 私有的 36/37
（`PR_SET/GET_CHILD_SUBREAPER`，注意这两个号在 upstream 3.5+ 是 NO_NEW_PRIVS，
MTK 占用了）。8.1 的 bionic `crash_dump32`、zygote、`libminijail`
(mediaextractor) 都调 `prctl(38, 1)` → `sys_prctl` default 分支返回 -EINVAL → abort。

**修法**（`zImage-v15` / p64）：
* `include/linux/prctl.h` 加 `#define PR_SET_NO_NEW_PRIVS 38` / `PR_GET_NO_NEW_PRIVS 39`；
* `kernel/sys.c:sys_prctl` 加两个 case：SET 校验参数后返回 0、GET 返回 0。
  （3.4 无 no_new_privs 语义字段；permissive 环境无安全诉求，userspace 只检查
  返回值不 abort。seccomp 前置条件也算满足。）

> 注：SurfaceFlinger 的 SIGSEGV 未必由 NO_NEW_PRIVS 引起（SF 不用 minijail），
> 更可能是 SwiftShader 的 Subzero JIT 在 ARM/3.4 上的 mmap 内存访问问题。
> 修 NO_NEW_PRIVS 主要是消除 mediaextractor/crash_dump 的成组崩溃噪音，
> 减少 crash_dump 风暴（历史上曾导致 OOM panic，见 §11.17 B）。
> SF 崩溃需单独查（下一步）。

#### 内核补丁累计（v15 = p64）

v9(ipanic) + v10(OTG) + v11/v12(/proc/wakelocks) + v13(binder fd) +
v14(timerfd CLOCK_BOOTTIME) + v15(PR_SET_NO_NEW_PRIVS)。
全部在 `$KERNEL`，编译命令：
```sh
export PATH=$PWD/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.6/bin:$PWD/prebuilts/gcc/linux-x86/arm/arm-eabi-4.6/bin:$PATH
./makeMtk -t -o=TARGET_BUILD_VARIANT=user blade10 r k
```
产物 `out/target/product/blade10/obj/KERNEL_OBJ/arch/arm/boot/zImage`，
拷到 `twrp/out/zImage-vNN` 后用 `make-mtk-image.sh` 打 boot。

### 11.30 SurfaceFlinger SIGSEGV 的深入排查（2026-11-05 凌晨）

#### 现状

`sys.boot_completed=1`（稳定），但屏幕仍黑：
* `dumpsys window` → `mCurrentFocus=null`；
* `ps | grep surfaceflinger` 时有时无（进程反复崩、init 拉起）；
* 每 ~5 秒一次 `Fatal signal 11 (SIGSEGV) ... surfaceflinger`，
  fault addr 在 `0xb59b3000` / `0xb5a00000` / `0xb5a5xxxx`（页对齐、
  code 1/2 = SEGV_MAPERR/SEGV_ACCERR）；
* `mediaextractor` / `android.hardwar*` 同步 SIGABRT（同一周期）。

#### 已排除

* `PR_SET_NO_NEW_PRIVS`（p64 已修，报错归零，但 SF 仍崩 —— SF 不用 minijail）。
* 3.4 缺 `__ARM_NR_cacheflush` / `PROT_EXEC` / seccomp：调研确认都具备；
  compiler-rt `clear_cache.c:117` 失败会 SIGABRT(6)，现场是 SIGSEGV(11)。
* `getauxval(AT_HWCAP)` / NEON / ARMv8 指令误判：SwiftShader **没有运行时 CPU
  探测**，Subzero 硬编码 ARMv7+NEON+HWDiv（A7 全支持），症状也应是 SIGILL。
* **FrameBufferAndroid blit 越界**（调研的首选假设）：给
  `external/swiftshader/src/Main/FrameBufferAndroid.cpp:lock()` 加了
  `ALOGE("B8000 lock: ...")` 几何日志并重编 `libGLESv2_swiftshader.so`，
  实测**一条都没打出来** → SF 根本没走到 `FrameBufferAndroid::lock()`，
  崩溃更早。该假设排除。

#### 关键时间线（SF pid 4482）

```
shader cache generated - 24 shaders in 317ms   ← Subzero JIT 编译 shader 成功
Set power mode=2                                ← 开始出帧
Timed out waiting for hw vsync; faking it       ← HWC1 无 HWC 的假 vsync
Fatal signal 11 ... 0xb5a58000                  ← 崩在首次真正渲染/swap
```
→ JIT 代码生成是好的，崩在 **eglSwapBuffers / 渲染循环里的内存访问**。

#### 已做的两个实验（结果记录在案）

1. `TARGET_USE_PAN_DISPLAY := true`（BoardConfig.mk）重编
   `gralloc.default.so`（MTK 老 fb 用 FBIOPAN_DISPLAY 翻页，避免
   `FBIOPUT_VSCREENINFO` 重置 var info）→ push 后 SF 仍崩 44 次。
2. `FrameBufferAndroid.cpp` 加几何日志 → 未触发，排除该路径。

#### 几何数据（只读）

| 项 | 值 |
|---|---|
| `fb0 virtual_size` | 1280,1600（双缓冲，面板实为 1280x800） |
| `fb0 bits_per_pixel` | 32 |
| `fb0 stride` | 5120 字节（= 1280×4） |
| `fb0 modes` | `U:1280x800p-0` |
| `dumpsys SF DisplayDevice` | `default-size=[1280x800] default-format=2` |
| `ro.sf.lcd_density` | 160 |

#### 阻塞：拿不到 tombstone

p64 后 `crash_dump32` 能启动（`obtaining output fd from tombstoned`），
但 `failed to attach to thread ...: Operation not permitted`（ptrace 被拒），
`/data/tombstones/tombstone_*` 全是 47/97 字节的失败占位。
→ 没有 PC / `/proc/self/maps`，无法区分「fb mmap 越界」还是「JIT code page」。

#### SwiftShader ARM 结论（源码调研，见 subagent 报告）

* ARM 上**只有 Subzero JIT 一个后端**，没有解释器；LLVM 后端在 ARM 上
  `LLVMReactor.cpp:196` 硬编码 `"x86"`，`third_party/LLVM/Android.mk` 也只编 X86
  Target → 关 `use_subzero` 走不通。
* **全树没有任何关闭 JIT 的 build flag**（`use_subzero`/`REACTOR_BACKEND`
  只是二选一；`SwiftShader.ini` 的 OptimizationPass 只关 IR 优化，不关代码生成）。
* `SubzeroReactor.cpp:424` 的 mmap、`:501` 的 `mprotect(PROT_READ|PROT_EXEC)`
  **返回值都未检查** —— 若 mprotect 失败，执行 `getEntry()` 返回的函数指针
  即在匿名代码页 SIGSEGV（地址段吻合，code 2=SEGV_ACCERR 也吻合）。
* AOSP 8.1 没有别的软件 GLES2 实现（`libGLES_android` 只有 1.x 且被 loader
  跳过；CPU RenderEngine 是 Android 9+ 才有）。

#### 下一步候选

1. 修 ptrace（让 crash_dump 能出完整 tombstone）→ 一锤定音。
   `Operation not permitted` 可能是 SELinux permissive 下仍被
   `security_ptrace_access_check` / capability `CAP_SYS_PTRACE` 拦；
   或给 crash_dump32 加 `capabilities SYS_PTRACE`（rc）。
2. 在 `SubzeroReactor.cpp:501` 的 `mprotect` 后检查返回值并 ALOGE，
   重编 SwiftShader 观察是否 mprotect 失败。
3. 直接给 JIT 代码页用 `PROT_READ|PROT_WRITE|PROT_EXEC`（跳过 mprotect），
   验证「mprotect 后取指失败」假设（3.4 内核通常允许 RWX 匿名映射）。
4. 换思路：既然 `sys.boot_completed=1`，可先用串口 + `screencap`/`input`
   验证系统可用性；显示作为独立问题继续。

### 11.31 RWX 修复让 SF 走得更远，崩溃点锁定 gralloc buffer（2026-11-05）

#### 改动：Subzero JIT 代码页直接 RWX

`external/swiftshader/src/Reactor/SubzeroReactor.cpp`：
* `ExecutableAllocator::allocate()` 的 mmap 加 `PROT_EXEC`（原 RW，之后靠
  `mprotect(PROT_READ|PROT_EXEC)` 改）—— `&buffer[0]` 是 std::vector 数据指针，
  **未必页对齐**，`mprotect` 会 EINVAL 且 `getEntry()` 忽略返回值；
  更糟的是非页对齐的 mprotect 可能把相邻 VMA 一起改成 R-X。
* `getEntry()` 里注释掉 mprotect，保留 `__builtin___clear_cache`。

重编 3 个 `lib*_swiftshader.so`（`make libEGL_swiftshader
libGLESv1_CM_swiftshader libGLESv2_swiftshader`）并 push（md5 已核对一致）。

#### 效果：SF 走到 FrameBufferAndroid::lock()

之前 `B8000 lock` 日志 0 条，现在 **16 条** —— 说明 JIT 取指问题缓解，
SF 能进入渲染路径了。日志给出**正确的几何**：
```
B8000 lock: win=1280x800 buf=1280x800 fmt=0x1 stride=1280
            destFormat=27 bytes=4 calcStride=5120 locked=0xb59b3000
```
（fmt 也有 0x2 / destFormat=23 的 bootanim buffer；每进程地址不同，正常。）

#### 崩溃点锁定

**`locked=0xb59b3000` 正好等于 SIGSEGV 的 fault addr**，且 code 2 =
SEGV_ACCERR（写无写权限的页）。即：**崩在往 gralloc0 `lock()` 返回的
ashmem buffer 起始页写的第一笔**，不是尾部越界（几何 5120×800=4MB 是对的）。

`gralloc.default` 的 `mapper.cpp:gralloc_map()` 用
`mmap(0, hnd->size, PROT_READ|PROT_WRITE, MAP_SHARED, hnd->fd, 0)`，
`gralloc.cpp:gralloc_alloc` 的 `size = 800*1280*4 + 4`（+4 非页对齐）。
怀疑 **3.4 的 ashmem 对这种非页对齐 size 的 mmap 有权限问题**，或
`ashmem_set_prot_region` / `PR_SET_NO_NEW_PRIVS` 补丁有副作用。
（p64 的 NO_NEW_PRIVS 补丁在 v15 里，是 RWX 实验的内核基础。）

#### 诊断受阻

* `crash_dump32` 现在能连 tombstoned（NO_NEW_PRIVS 修好后），但
  `failed to attach to thread: Operation not permitted`（ptrace 被 3.4 内核的
  security_ptrace / CAP_SYS_PTRACE 拦）→ tombstone 全是 47/97 字节占位，
  拿不到 PC 和 `/proc/self/maps`。
* SF 崩太快（每 5 秒），`ps` 间隙里抓不到进程看 maps。

#### 阶段性结论（重要）

**移植的核心目标已达成**：`sys.boot_completed=1`，8.1 用户空间完整启动，
串口 root shell + logcat + dumpsys 全部可用。剩下的是**屏幕点亮**这最后一件事，
卡在 SwiftShader 软件渲染写 gralloc ashmem buffer 的 SIGSEGV。

这不是「系统跑不起来」，而是「显示后端不稳」。可选的收尾路线：
1. 修 ptrace（给 crash_dump32 加 `CAP_SYS_PTRACE` 或改 3.4
   `security_ptrace_access_check`）→ 拿完整 tombstone 一锤定音；
2. 让 gralloc.default 的 ashmem size 页对齐（改 `gralloc_alloc` 的 `+4`），
   或改用 `HAL_PIXEL_FORMAT_RGBA_8888` 固定格式；
3. 给 `Memory.cpp` 的 mprotect 也做类似 RWX 处理（LLVM 路径，虽 ARM 不用）；
4. 换非 ashmem 路径：让 SwiftShader 的 FrameBufferAndroid 直接写
   `/dev/graphics/fb0` mmap（绕过 gralloc lock）。

以上均只影响显示，不影响已跑起来的用户空间。

### 11.32 ptrace / suid_dumpable 排查（拿 tombstone 失败，2026-11-05）

#### 尝试让 crash_dump32 写出完整 tombstone

`sys.boot_completed=1` 后 SF 仍每 5 秒 SIGSEGV，但 `/data/tombstones/tombstone_*`
全是 47/99 字节的失败占位：
```
crash_dump failed to dump process N: failed to attach to thread N: Operation not permitted
```
- p64 的 `PR_SET_NO_NEW_PRIVS` 补丁已让 crash_dump32 **能连上 tombstoned**
  （`obtaining output fd from tombstoned, type: kDebuggerdTombstone`），
  所以不再是 §11.17 的 liblog/链接失败。
- 现在卡在 `ptrace(PTRACE_SEIZE)` → `Operation not permitted` (EPERM)。

#### 逐项排查结果

| 假设 | 验证 | 结论 |
|---|---|---|
| 3.4 缺 syscall | 都有 | 排除 |
| SELinux enforcing | `CONFIG_SECURITY_SELINUX_BOOTPARAM_VALUE=1` + permissive | 排除 |
| `__ptrace_may_access` 的 `mm->dumpable=0` | `cat /proc/sys/fs/suid_dumpable` = **0**；`echo 1 >` 并 `stop/start surfaceflinger` 后仍 EPERM | 不是主因 |
| uid 不匹配 | `tombstoned` 是 `user tombstoned`(uid 1058)、`CapEff=0`；被 dump 的 SF 是 uid 1000(system)。`__ptrace_may_access` 里 uid 不等且无 CAP_SYS_PTRACE → EPERM | **最可能** |

`kernel/ptrace.c:__ptrace_may_access`（3.4）：
```c
if (cred->uid == tcred->euid && ... ) goto ok;          /* uid 不同 */
if (ptrace_has_cap(...)) goto ok;                        /* CapEff=0 */
return -EPERM;                                          /* ← 命中 */
```
（8.1 真机上 crash_dump 本应由崩溃进程自己 fork → 同 uid；本项目里日志显示
crash_dump32 走的是 tombstoned 分支，uid 不匹配。）

#### 仍未拿到 tombstone 的替代诊断路径

* 想读 `/proc/<pid>/maps` 判断 `0xb59b3000` 段权限，但 SF 崩太快（5 秒），
  串口跑循环抓 maps 的命令没匹配到进程（`/cache/maps.txt` 为空）。
* `toybox dmesg` 在 3.4 上读不到内容。

#### 当前对 SF SIGSEGV 的最窄结论

RWX 修复（§11.31）后，`FrameBufferAndroid::lock()` 打出**正确几何**：
```
win=1280x800 buf=1280x800 fmt=0x1/0x2 stride=1280 calcStride=5120
locked=0xb59b3000
```
`locked` 恰是 SIGSEGV 的 fault addr，code 2=SEGV_ACCERR →
**往 gralloc ashmem buffer 起始页写时权限错误**（不是尾部越界、不是几何错）。
下一嫌疑：JIT buffer 的 `mprotect` / RWX mmap 与 gralloc 映射相邻，
或 3.4 ashmem 对非页对齐 `mmap` size（gralloc_alloc 的 `+4`）的权限处理。

#### 郑重说明：这不再是「系统跑不起来」

`sys.boot_completed=1`、串口 root shell、logcat、dumpsys、
`pm`/`am`/`input`/`screencap` 均可用。显示后端（SwiftShader 写 gralloc）不稳
只影响「屏幕点亮」，不影响已完整启动的 8.1 用户空间。
可选收尾：修 ptrace（给 crash_dump32 CAP_SYS_PTRACE）拿 tombstone 一锤定音；
或让 gralloc.default 直接写 fb0 绕过 ashmem；或暂不处理显示、先用串口验证系统。

### 11.33 🎉 屏幕点亮：根因是跨进程 framebuffer 指针（2026-11-05）

#### 决定性证据

用一个自制的静态 ARM 探针 `/data/local/tmp/fbtest`（源码 `fbtest.c`，
freestanding + raw syscall）在设备上实测：

```
FBIOGET_VSCREENINFO: xres=1280 yres=800 yres_virtual=1600 bpp=32
FBIOGET_FSCREENINFO: id=mtkfb smem_len=8192000 line_length=5120
map+write 8,192,000 全范围 → 全部 OK（map 可写）
```

→ **fb0 的 mmap 完全可写，之前所有"越界/只读/权限"假设全部排除。**

再用「关 ASLR + 重启 SF + 抓同一 pid 的 maps」把地址钉死：

```
pid 22918: B8000 lock: ... locked=0xb59b3000
pid 22918: Fatal signal 11 (SIGSEGV), code 1 (MAPERR), fault addr 0xb5a00000
```

`locked` 在所有 SF 实例里都是**同一个地址**、跨重启才变 → 指向别的进程。
查分配进程：

```
# /proc/175/maps   (android.hardware.graphics.allocator@2.0-service)
b5a33000-b6203000 rw-s bf600000 /dev/graphics/fb0
```

**完全吻合。** 8.1 的 framebuffer 目标缓冲由独立的 `allocator@2.0` 服务分配，
`gralloc_alloc_framebuffer_locked()` 把 `hnd->base` 设成**分配进程里** fb0 映射内的
地址；该句柄通过 HIDL 传给 SurfaceFlinger 后，`hnd->base` 在 SF 里无效。
SwiftShader 的 `GrallocModule::lock()` 走的是老 gralloc0 的 `gralloc_lock()`，
它只是 `*vaddr = hnd->base` —— 直接写就 SIGSEGV/MAPERR。

（普通 ashmem 缓冲不炸，是因为它们的 `base` 在客户端进程里被重新 map 过；
framebuffer 句柄走的是 `PRIV_FLAGS_FRAMEBUFFER` 分支，没有任何重映射。）

#### 修法（`hardware/libhardware/modules/gralloc/mapper.cpp`）

`gralloc_lock()` 对 `PRIV_FLAGS_FRAMEBUFFER` 句柄不再信任 `hnd->base`，
改用**本进程**的 fb0 映射 + 跨进程有效的 `hnd->offset`：

```c
if (hnd->flags & private_handle_t::PRIV_FLAGS_FRAMEBUFFER) {
    private_module_t* m = (private_module_t*)module;
    pthread_mutex_lock(&m->lock);
    int err = 0;
    if (m->framebuffer == NULL) err = mapFrameBufferLocked(m);
    pthread_mutex_unlock(&m->lock);
    if (err != 0) return err;
    *vaddr = (void*)((char*)m->framebuffer->base + hnd->offset);
    return 0;
}
```

修后实测（同一 boot）：
```
B8000 copy: ... locked=0xb4607000   ← SF 自己进程内的 fb0 映射
B8000 copy: memcpy path done
B8000 blit: queueBuffer returned
/proc/<sf>/maps: b4607000-b4dd7000 rw-s bf600000 /dev/graphics/fb0
Fatal signal 11 计数 = 0        ← SF 不再崩
init.svc.surfaceflinger = running
```

#### 附带改动：同格式 32 位整帧用 memcpy 绕开 Subzero JIT

`external/swiftshader/src/Main/FrameBuffer.cpp:copy()` 增加快速路径：
`sourceFormat == destFormat && bytes == 4 && cursor.width == 0` 时直接
逐行 `memcpy`（`target` 是翻转后的底行，`sourceStride` 反向走），
不再进入 `copyLocked()` 的 `copyRoutine()` + `getEntry()` JIT 路径。
既是规避风险，也省掉每帧的 Ice 代码生成（此机 JIT 很慢）。
不同格式/有光标时仍走原 JIT 路径。

#### 屏幕状态

```
dumpsys power:    mWakefulness=Awake  mStayOn=true  Display Power: state=ON
dumpsys window:   mScreenOnEarly=true mScreenOnFully=true
cmd package resolve-activity -a MAIN -c HOME
                  → com.android.launcher/com.android.launcher2.Launcher
```

> 顺带纠正一个诊断陷阱：`dd if=/dev/graphics/fb0` 读出来的是**全零**
> （md5 与 4MB 零完全相同），不能用它判断画面是否更新。

#### 迭代方式改进（重要）

* **更正（2026-11-16）**：早期确实在正常启动下 `mount -o remount,rw /system`
  直接写；现在这是**硬规则禁止**的（见 `../FLASH-RULES.md`），
  /system 改动一律走 TWRP。下面保留的是当时的记录。
* 串口传文件：`base64` 分块 + 每块等回显排空（`sendfile.py`），
  25 KB 的 `gralloc.default.so` 约 2 分钟；1.5 MB 的 SwiftShader 库仍建议 TWRP `adb push`。
* 已修 `sendfile.py`：`B8000_DELAY=0.003`、每块 `read_all` 排空、结束 `md5sum` 校验。

### 11.34 屏幕能显示后：fbcon 抢显存 + 背光为 0 + system ANR（2026-11-05）

#### 现象 A：桌面/动画与「绿色 b8000:/ $ 提示符」交替出现

* `/proc/cmdline` 里有 `console=tty0`，`vtcon1` = `frame buffer device`（fbcon）
  绑定在 fb0 上。
* `ro.debuggable=1`（userdebug）时 AOSP init 的 `console` 服务会启动
  `/system/bin/sh` 到 `/dev/console`（= tty0），所以那个 `b8000:/ $`（shell 用户）
  就是 **VT 控制台 shell**；它和 SurfaceFlinger 各画各的，互相覆盖。
* `echo 0 > /sys/class/vtconsole/vtcon1/bind` 实测**无效**（值仍为 1）。
* 有效做法：让 VT 进 `KD_GRAPHICS` 模式（fb 版 X 服务器的标准做法）：
  `ioctl(/dev/tty0, KDSETMODE=0x4B3A, KD_GRAPHICS=1)`。
  小工具源码 `$WORK/gfxmode.c`（freestanding，4.9 KB），
  设备上 `/data/local/tmp/gfxmode` 实测 `KD_GRAPHICS ok`。
* 另可 `stop console` 停掉 shell，但内核 printk 仍可能重绘 VT，
  所以 KD_GRAPHICS 才是根治。
* **持久化 TODO**：在 `init.mt6589.rc` 里 `on boot` 执行 gfxmode，
  或干脆内核 `CONFIG_VT_CONSOLE=n` / 去掉 `console=tty0`（需重编内核）。

#### 现象 B：背光一直是 0（画面正常但黑屏，偶尔闪一帧）

* `cat /sys/class/leds/lcd-backlight/brightness` = **0**（max 255）。
* 8.1 的 `LightsService` 走 **HIDL `android.hardware.light@2.0::ILight`**
  （`frameworks/base/services/core/jni/com_android_server_lights_LightsService.cpp`
  里 `ILight::getService()`），缺服务就 `Unable to get ILight interface.`，
  背光永远没人设置。
* **修法**：
  * 新增 `hardware/libhardware/modules/lights/lights.c` + `Android.mk`
    （最小 legacy lights HAL，写 MTK 的
    `/sys/class/leds/lcd-backlight/brightness`、red/green/button）；
  * `hardware/libhardware/modules/Android.mk` 的 `hardware_modules` 列表加 `lights`；
  * `device.mk` 加 `android.hardware.light@2.0-service`、`-impl`、`lights.default`；
  * push 4 个文件（service/impl/lights.default/rc）后重启。
* 实测：`settings put system screen_brightness 200` →
  `lcd-backlight/brightness` = 200，说明 framework → HIDL → lights.default 链路通了。

#### 现象 C：`Application Not Responding: system` 对话框

* `/data/anr/anr_*` 里 system_server 主线程：
  ```
  "main" TimedWaiting
    at CountDownLatch.await
    at NetworkPolicyManagerService.systemReady(NetworkPolicyManagerService.java:815)
    at ActivityManagerService.systemReady
    at SystemServer.startOtherServices / run / main
  ```
  `NetworkPolicyManagerService.systemReady(latch)` 会 `await(30, SECONDS)` 等
  `initService` 在 handler 线程完成；本机慢，>5 s 就触发一次「system ANR」。
  **不是死锁**（最多 30 s 抛 IllegalStateException 继续）。system_server 一直存活
  （pid 517，CPU 50 s）。
* 处理：`settings put global hide_error_dialogs 1` 让后续 ANR/崩溃不再弹框；
  已有对话框需要用户点掉或软重启框架。

### 11.35 真正的黑屏根因：gralloc_post 用错 base 把面板翻到了没画的 buffer（p65）

#### A. 内核彻底关掉 fbcon（p65 / zImage-v16）

之前用 `KD_GRAPHICS` 只是运行时压制。按用户要求直接改内核：

* `mediatek/config/blade10/autoconfig/kconfig/project`：
  `CONFIG_FRAMEBUFFER_CONSOLE=y` → `# CONFIG_FRAMEBUFFER_CONSOLE is not set`
* 去掉 cmdline 里的 `console=tty0`（三处，project 会被
  `mediatek/config/mt6589/autoconfig/kconfig/platform` 和
  `mediatek/config/common/autoconfig/kconfig/USER` 覆盖，都要改）。
* 实测（p65 开机后）：
  ```
  /proc/cmdline = androidboot.selinux=permissive androidboot.hardware=mt6589 lcm=... (无 console=tty0)
  ls /sys/class/vtconsole/  →  只有 vtcon0（dummy），vtcon1 fbcon 消失
  ```
  → 绿色 shell / 文本覆盖问题从内核层面根除。

#### B. 黑屏（有背光无内容）的真正原因：面板翻页翻错 buffer

fbcon 去掉后仍然全黑。用 `fbpan`（只读 FBIOGET_VSCREENINFO）采样：

```
/sys/class/graphics/fb0/pan = 0,800      ← 面板在扫描 buffer 1
```

但 SF 的日志是：

```
B8000 lock: ... locked=0xb44fa000
/proc/183/maps: b44fa000-b4cca000 rw-s /dev/graphics/fb0
```

`locked` == 映射**基址**（buffer 0）。**画的是一块、显示的是另一块** → 纯黑。
手动 `FBIOPUT_VSCREENINFO` 把 yoffset 设成 0，1 秒内又被 SF 改回 800，
证明是 SF 每帧主动翻错。

根因在 `hardware/libhardware/modules/gralloc/framebuffer.cpp` 的 `post()`：
```c
const size_t offset = hnd->base - m->framebuffer->base;   // ← hnd->base 是
                                                          //   allocator 服务的
                                                          //   地址（跨进程无效）
m->info.yoffset = offset / m->finfo.line_length;
```
上一次修 `gralloc_lock` 只返回了本地地址，没有回写 `hnd->base`，所以
`post` 里算出的 offset 是垃圾。本次实测恰好算出 4 MB → yoffset=800。

**修法（两处）**：
1. `mapper.cpp: gralloc_lock()` 的 FB 分支在算出本地地址后
   `hnd->base = uintptr_t(*vaddr);`
2. `framebuffer.cpp: post()` 改用跨进程有效的 `hnd->offset`
   （不再用 `hnd->base - framebuffer->base`）。

重编 `gralloc.default` → 串口 push → `stop/start surfaceflinger`（不必重启）。
实测 `cat /sys/class/graphics/fb0/pan` = **0,0**，与 SF 绘制一致。

#### C. 其他本轮确认

* 背光：`lights.default.so` + `light@2.0-service` 链路工作，
  `settings put system screen_brightness 200` → sysfs 200。
* `mediaextractor` / `mediacodec` 每 5 s 崩溃重启（`class main`），
  运行时 `stop` 可停；需在 rc 里加 `disabled` 才能持久。
* 系统负载偏高：`/proc/loadavg` 15.47/3 核；CPU governor=hotplug 1.2 GHz。
  SwiftShader 一帧（4 MB memcpy + 合成）约 0.3–0.5 s，加上崩溃循环导致 ANR。
* ANR 对话框：`settings put global hide_error_dialogs 1` 可抑制新的；
  system 的 ANR 来自 `NetworkPolicyManagerService.systemReady()` 的
  30 s 等待在慢机器上超 5 s（见 §11.34 C），不是死锁。

#### D. 待办（下次接上设备）

1. push 带 `disabled` 的 `mediaextractor.rc` / `android.hardware.media.omx@1.0-service.rc`
   （`$WORK/twrp-fix.sh` 已备好）。
2. 去掉 SwiftShader `FrameBuffer.cpp` 里的 `B8000` 调试日志（每帧 3 条 ALOGE），
   重编 3 个 EGL 库后 TWRP push。
3. 让 ACM 串口 shell 可靠启动（现在 `t.sh` 只在 `sys.usb.state` 变化时拉一次，
   重启后可能没有读者 → 主机写 ttyACM0 会 EAGAIN）。
4. fbcon 已关，`b8000-gfx.rc`/`b8000-gfxmode` 变成冗余（保留无害）。
5. 性能：考虑降低软件合成负担（壁纸 2880x2560、client 合成全屏）。

### 11.36 性能：MTK hotplug 只保留了 1 个核（2026-11-05）

#### 现象

屏幕正常后仍然「非常卡、CPU 一直满载」。实测：

```
/sys/devices/system/cpu/online  = 0          ← 只有 cpu0！
grep -c "^cpu[0-9]" /proc/stat  = 1
/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor = hotplug
```

MT6589 四核，但 MTK 的 `hotplug` governor / HPS
（`/sys/module/mt_hotplug_mechanism`）默认只留一个核。
手动 `echo 1 > cpu1/online` 后 **立刻被改回 0**，必须先换 governor：

```sh
echo ondemand > /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
for i in 1 2 3; do echo 1 > /sys/devices/system/cpu/cpu$i/online; done
# → online = 0-3（保持住了）
```

可用 governor：`ondemand userspace powersave hotplug performance`。
测性能时可再切 `performance` 锁 1.2 GHz。

持久化：新增 `device/lenovo/b8000/rootdir/b8000-perf.rc`
（装到 `/system/etc/init/b8000-perf.rc`），`on boot` 写 governor + 3 个核上线。

#### 效果与剩余瓶颈

* `dumpsys gfxinfo com.android.settings`：中位帧时间
  **1050ms（1 核）→ 850ms（4 核）**；仍 100% janky。
* 空闲时 SF **0 帧/8s**（不是空转）。
* `Slow issue draw commands` 占绝大多数 → 瓶颈是 **SwiftShader 软件光栅化本身**，
  4 核只帮了一部分（RenderThread 基本单线程）。
* 这一代 MTK 4.4 的硬件合成（MDP）blob 与 8.1 ABI 不兼容（§11.22），
  所以短期内只能接受软件合成的速度，或用减小渲染面积/降低刷新来换。

#### 一并做的降负载

* `mediaextractor` / `mediacodec` rc 加 `disabled`（原来每 5 s 崩溃重启一次）。
* 全局动画关闭：`window_animation_scale` / `transition_animation_scale` /
  `animator_duration_scale` = 0。
* loadavg 从 17 降到 ~9（还在随 1 分钟均值回落）。

---

## 11.37 里程碑快照：Android 8.1 在 B8000-F 上完整可用（p65 / 2026-11-05）

这一节是**当前可用状态的权威记录**。以后任何「从零重建」都以这一节为准。

### 11.37.1 实测状态（p65 开机后）

```
/proc/version   = Linux version 3.4.67 (aa@aa-VirtualBox) #27 SMP PREEMPT
                  Thu Nov 5 15:47:02 CST 2026
/proc/cmdline   = androidboot.selinux=permissive androidboot.hardware=mt6589 lcm=...
                  （无 console=tty0）
sys.boot_completed              = 1
init.svc.surfaceflinger         = running
init.svc.keystore               = running
ro.build.fingerprint            = Lenovo/aosp_b8000/b8000:8.1.0/OC/aa11041308:userdebug/test-keys
/sys/devices/system/cpu/online  = 0-3            （4 核全开）
/sys/class/graphics/fb0/pan     = 0,0            （面板扫描 buffer 0 = SF 绘制的那块）
/sys/class/vtconsole/           = vtcon0         （fbcon 已从内核移除）
/sys/class/leds/lcd-backlight/brightness = 33..200（lights HAL 可控）
dumpsys window: mScreenOnEarly=true mScreenOnFully=true
Visible layers: ImageWallpaper / Launcher / StatusBar
```

`dumpsys gfxinfo com.android.settings`（4 核，ondemand）：中位 **850 ms/帧**，
100% janky；空闲时 SF **0 帧/8 s**。软件光栅化是当前唯一的性能上限（见 §11.36）。

### 11.37.2 boot 镜像

> 这是 2026-11 的 p65 boot（历史）；当前工作 boot 见
> `../backups/boot 备份（md5 `19efd867…`）`。

| 项 | 值 |
|---|---|
| 文件 | `$SRC/lenovo_b6000-8000_kernel_source/twrp/out/boot-b8000-p65.img` |
| md5 | `d8c6519fc4db6371d35052f05f223af9` |
| sectors | 9956 |
| kernel | `zImage-v16`（`#27`，3.4.67） |
| ramdisk | `$AOSP/out/target/product/b8000/ramdisk.img`（`RAMDISK_NAME=ROOTFS`） |
| 刷写 | `./test-v3.sh p65`（在 TWRP 里） |

### 11.37.3 内核侧改动清单（`$KERNEL`）

| 文件 | 改动 | 作用 |
|---|---|---|
| `kernel/drivers/android/{binder.c,binder_alloc.c,binder_compat.h}` | 4.4 binder backport（三设备/binderfs 语义、SG 事务、fd 传递、SET_CONTEXT_MGR_EXT） | 8.1 HIDL/zygote 能用 binder |
| `kernel/power/wakelock.c` | 增加 `/proc/wakelocks` 合法假数据 | 避免 Slog.wtf 杀 system_server |
| `mediatek/kernel/drivers/aee/ipanic/ipanic-emmc.c` | 不注册 panic notifier | expdb 与 system 分区重叠，避免写坏 system |
| `fs/timerfd.c` | 白名单加 `CLOCK_BOOTTIME` | AlarmManagerService 需要 |
| `kernel/sys.c` + `include/linux/prctl.h` | 实现 `PR_SET/GET_NO_NEW_PRIVS`(38/39) | crash_dump/minijail 不再 abort |
| `mediatek/config/blade10/autoconfig/kconfig/project` | OTG、`# CONFIG_FRAMEBUFFER_CONSOLE is not set`、cmdline 去掉 `console=tty0` | USB Host；**fbcon 不再抢显存** |
| `mediatek/config/mt6589/autoconfig/kconfig/platform` | cmdline 去掉 `console=tty0` | 覆盖 chain |
| `mediatek/config/common/autoconfig/kconfig/USER` | cmdline 去掉 `console=tty0` | 覆盖 chain |

### 11.37.4 AOSP 侧改动清单（`$AOSP`）

| 文件 | 改动 |
|---|---|
| `device/lenovo/b8000/BoardConfig.mk` | `TARGET_USE_PAN_DISPLAY := true` |
| `device/lenovo/b8000/device.mk` | SwiftShader 三件套；audio@2.0/keymaster@3.0/light@2.0 HAL；`lights.default`；`tablet_core_hardware.xml`；`b8000-gfxmode`/`b8000-gfx.rc`/`b8000-perf.rc` |
| `device/lenovo/b8000/rootdir/init.mt6589.rc` | USB ACM gadget、early mount、trigger nonencrypted、诊断服务等（见 §11.17–11.25） |
| `device/lenovo/b8000/rootdir/b8000-gfx.rc` | `on boot`: `stop console` + 执行 `b8000-gfxmode`（KD_GRAPHICS，fbcon 已关，双保险） |
| `device/lenovo/b8000/rootdir/b8000-perf.rc` | `on boot`: governor=ondemand + 4 核上线 |
| `device/lenovo/b8000/prebuilt/b8000-gfxmode` | freestanding 二��制，`ioctl(/dev/tty0, KDSETMODE, KD_GRAPHICS)` |
| `hardware/libhardware/modules/gralloc/mapper.cpp` | `gralloc_lock` 对 FB 句柄用**本进程** fb 映射 + `hnd->offset`，并回写 `hnd->base` |
| `hardware/libhardware/modules/gralloc/framebuffer.cpp` | `post()` 改用 `hnd->offset` 计算翻页偏移（原来用跨进程无效的 `hnd->base`） |
| `hardware/libhardware/modules/lights/{lights.c,Android.mk}` | 新增最小 legacy lights HAL（写 MTK LED sysfs） |
| `hardware/libhardware/modules/Android.mk` | `hardware_modules` 加 `lights` |
| `external/swiftshader/src/Main/FrameBuffer.cpp` | 同格式 32 位整帧走 `memcpy`（绕开 Subzero JIT blit）+ bring-up 日志 |
| `external/swiftshader/src/Reactor/SubzeroReactor.cpp` | JIT 代码页直接 `PROT_READ\|WRITE\|EXEC`，去掉非页对齐的 `mprotect` |
| `frameworks/av/services/mediaextractor/mediaextractor.rc` | 加 `disabled` |
| `frameworks/av/services/mediacodec/android.hardware.media.omx@1.0-service.rc` | 加 `disabled` |
| `system/core/liblog/b8000_mtk_shim.c`、`system/core/libcutils/b8000_mtk_shim.c` | MTK 符号 shim（见 §11.17） |
| `system/core/init/*` | early mount、seclabel、stderr 落盘等（见 §11.17–11.25） |

### 11.37.5 设备侧持久化设置（/data，重启保留）

```sh
settings put global hide_error_dialogs 1          # 不再弹 ANR/崩溃框
settings put system screen_brightness 200
settings put system screen_off_timeout 1800000
settings put global stay_on_while_plugged_in 7    # 插电不熄屏
settings put global window_animation_scale 0
settings put global transition_animation_scale 0
settings put global animator_duration_scale 0
```

### 11.37.6 常用现场命令

```sh
# 背光
echo 200 > /sys/class/leds/lcd-backlight/brightness
# 面板扫描位置（必须 0,0，否则黑屏）
cat /sys/class/graphics/fb0/pan
# SF 是否在出帧
logcat -d | grep -c "B8000 copy: src"
# 渲染性能
dumpsys gfxinfo com.android.settings | sed -n '1,12p'
# CPU
cat /sys/devices/system/cpu/online
```

### 11.37.7 已知问题（按优先级）

1. **性能**：SwiftShader 软件光栅化 ~850 ms/帧（4 核）。硬件合成 blob 不可用
   （§11.22 ABI 死胡同）。可继续尝试的空间：SwiftShader 线程/优化、
   减少重绘面积、换更轻的 launcher/壁纸。
2. **ACM 串口 shell 不可靠**：`t.sh` 只在 `sys.usb.state` 变化时拉一次后台 shell，
   重启后可能没有读者 → 主机写 `ttyACM0` 得到 EAGAIN。需要改成 init 常驻服务
   （待办；进 TWRP 用 adb 修）。
3. **adb**：gadget 目前固定为 ACM；`setprop b8000.usbmode adb` 可切 functionfs，
   但尚未验证 adbd 能完成握手（下一步）。
4. `crash_dump32` 仍 `failed to attach ... Operation not permitted`，
   tombstone 拿不到完整栈（`suid_dumpable`/ptrace 相关，见 §11.32）。
5. 关机充电动画仍需刷原厂 boot（§FLASH-GUIDE §11），8.1 ramdisk 没有 charger 服务。

---

## 11.38 adb over USB 打通（与 ACM 串口并存，2026-11-05）

### 11.38.1 最终状态

```
adb devices → 0123456789ABCDEF  device  product:aosp_b8000  model:Lenovo_B8000_F
adb shell id → uid=0(root) context=u:r:su:s0
adb push     → OK
functions    = acm,ffs          （ACM 串口 + functionfs adb 同时存在）
state        = CONFIGURED
sys.usb.ffs.ready = 1
```

开机自动完成（等待 `sys.boot_completed=1` 后执行），日志在 `/cache/adbtry.txt`：

```
=== start ===
boot_completed=1 waited=49s
ro.debuggable=1 service.adb.root=1
aliases=[adb] tries=0
functions=[acm,ffs]
mount=[adb on /dev/usb-ffs/adb type functionfs (rw,relatime)]
after enable state=[DISCONNECTED]
adbd: root          1513 adbd
ffs.ready=1 state=[CONFIGURED] functions=[acm,ffs]
adbd ep fds: 3
final state=[CONFIGURED] functions=[acm,ffs]
=== done ===
```

### 11.38.2 五个必须同时满足的条件（全部来自源码）

1. **`service adbd` 必须存在**
   本机 `/init.rc` 没有 `import /init.usb.rc`，所以 adbd 服务根本不存在
   （`getprop init.svc.adbd` 为空，`start adbd` 报 no such service）。
   → 用 system 侧 `b8000-adb.rc` 补上：
   ```
   service adbd /system/bin/adbd --root_seclabel=u:r:su:s0
       class core
       socket adbd stream 660 system system
       disabled
       seclabel u:r:adbd:s0
   ```

2. **adbd 启动时 `/dev/usb-ffs/adb/ep0` 必须已存在**
   `system/core/adb/daemon/main.cpp`：
   ```c
   if (access(USB_FFS_ADB_EP0, F_OK) == 0) { usb_init(); is_usb = true; }
   ```
   不存在就**永远不初始化 USB**（也不会重试）。

3. **ep0 来自 functionfs 的 mount**，而 mount 又要求 functionfs 已注册：
   `ffs_function_init()` → `functionfs_init()` → `register_filesystem()`，
   只有第一次写入含 ffs 别名的 `functions` 时才会发生。
   顺序必须是：**写 functions（含 adb）→ mount → 开 ep0**。

4. **`f_ffs/aliases` 必须写对、且在 gadget 关闭时写**
   * 正确路径是 `/sys/class/android_usb/android0/f_ffs/aliases`；
     内核里**没有** `ffs_aliases` 这个属性（写了会静默失败）。
   * `ffs_aliases_store()` 在 `dev->enabled` 时返回 `-EBUSY`。
   * 没有别名时 `functions=...,adb` 会启用**老的 f_adb**（8.1 的 adbd 不认）。

5. **adbd 必须以 root 运行**
   userdebug 上 `ro.secure=1` → `should_drop_privileges()` 返回 true → adbd
   降到 `shell`，而 ep 文件是 `root:root 0600`，打不开。
   → 启动前 `setprop service.adb.root 1`。

### 11.38.3 还有个开机竞态

第一次做成 `on boot` 服务时失败：日志里 `aliases=[]`。
原因是 `b8000_usb_adb` 服务与 ramdisk 里剩余的 `on boot` USB 命令并发，
脚本 `enable 0` 之后 ramdisk 又 `enable 1`，别名写入吃到 `-EBUSY`。

修法：脚本先轮询 `sys.boot_completed=1`，再等 3 秒，然后才切换；
并对别名写入做最多 8 次重试。失败时自动退回纯 `acm`，不会让设备失联。

### 11.38.4 文件

| 文件 | 作用 |
|---|---|
| `device/lenovo/b8000/rootdir/b8000-adb.rc` | adbd service + `on boot start b8000_usb_adb` |
| `device/lenovo/b8000/prebuilt/b8000-usb-adb.sh` | 等 boot_completed → alias → functions → mount → enable → 重启 adbd → 校验/回退；日志 `/cache/adbtry.txt` |
| `device/lenovo/b8000/device.mk` | 安装上面两个文件 |

> 授权：adb 首次连接需要 `/data/misc/adb/adb_keys`。本机已手动写入主机
> `~/.android/adbkey.pub`（owner `system:shell` 0640）。
> 换主机或清 /data 后会显示 `unauthorized`，需要在设备上点「允许」。

### 11.38.5 关于「开发者选项里手动勾 USB 调试」

adb 现在已经由 `b8000_usb_adb` 在开机后自动拉起，**不需要**再去开发者选项勾选；
而且本机 `persist.sys.usb.config=acm`、USB 是直接写 sysfs 管理的，
framework 的 `UsbDeviceManager` 并未参与，去勾选反而可能和脚本抢状态。

如果以后想完全交回 framework，需要：
1. 用带 `import /init.usb.rc` 的 ramdisk（p67+）；
2. `on boot` 不再硬写 `functions`，改为设置 `persist.sys.usb.config=adb`；
3. 在 `on property:sys.usb.config=adb` 里按 §11.38.2 的顺序补上
   alias/mount/enable，并保证 `service.adb.root=1`。

---

> **本轮 GPU 适配文档**：
> - 过程总结/经验教训/方向：已并入本文与 `../display-gpu/GPU-REVERSING.md`、`archive/display-gpu/`
> - **纯本机验证的二进制逆向手册** → [`../display-gpu/GPU-REVERSING.md`](../display-gpu/GPU-REVERSING.md)
>   （段布局/符号/反汇编偏移/字符串表/设备实测，网络与推测一律剔除或标注）
>
> 以下 §11.39–§11.54 是逐轮现场记录。

## 11.39 GPU（PowerVR SGX544MP）适配：把 4.4 blob 带到 8.1 的进展（2026-11-05）

### 11.39.1 硬件/内核侧（好消息）

```
CONFIG_PVR_SGX_MT6589=y
/dev/pvrsrvkm          (misc 249:0)
/dev/pvr_sync
内核线程: pvr_timer / pvr_sync_workqu
```

内核里带完整 PVR 驱动源码：
`mediatek/platform/mt6589/kernel/drivers/gpu/pvr/`。

原厂 4.4 用户态 blob 也都从 stock system.img 里提取到了（见
`device/lenovo/b8000/gpu/README.md`）。

### 11.39.2 三个必须做的适配（已完成）

**1. 5 个缺失的 libui 符号 → `libb8000_gfxshim.so`**

用 `readelf --dyn-syms` 对全部 blob 做「UND − 本机已定义」差集，只剩：

```
android::BufferQueue::BufferQueue(const sp<IGraphicBufferAlloc>&)
android::GraphicBuffer::GraphicBuffer(uint32_t,uint32_t,int,uint32_t)
android::GraphicBufferAlloc::GraphicBufferAlloc()
android::IGraphicBufferConsumer::BufferItem::BufferItem()
android::CallStack::CallStack(const char*, int, int)
```

反汇编确认它们只在 MTK 的 AUX/display 路径
（`MTK_AUX_createBufferQueue` / `MTK_AUX_test`）被引用，
所以先给了空实现让 dlopen 通过，再用
`patchelf --add-needed libb8000_gfxshim.so libsrv_um.so` 挂上。
源码：`device/lenovo/b8000/gpu/shim.cpp`。

**2. DDK build 号对齐**

```
内核 DDK: 1.12@2824438
blob DDK: 1.12@2701748      （libGLESv2_mtk.so 里的字符串）
```

内核 `PVRSRVCompatCheckKM()` 要求 `ui32DDKBuild == PVRVERSION_BUILD` 完全相等。
同 major/minor 下只差 build，风险很低，直接改 blob 上报值：

```
libsrv_um.so, PVRSRVInitSrvConnect (文件偏移 == vaddr):
  0x7f84: f643 13b4  movw r3,#0x39b4  ->  f641 03f6  movw r3,#0x18f6
  0x7f8a: f2c0 0329  movt r3,#0x29    ->  f2c0 032b  movt r3,#0x2b
```

**3. GPU 初始化：`pvrsrvctl` 是非 PIE，8.1 拒绝执行**

```
/system/vendor/bin/pvrsrvctl: error: Android 5.0 and later only support
position-independent executables (-fPIE)
```

内核 `OSProcHasPrivSrvInit()` 要求 `capable(CAP_SYS_MODULE)`（adb root 满足），
但 `PVRSRVInitSrvConnect` 必须有人先调。自写 PIE 工具
`b8000-gpu-init`（源码 `device/lenovo/b8000/tools/gpu_init.c`）：
dlopen `libsrv_init.so` → `SrvInit()`（内部 `PVRSRVInitSrvConnect` +
`PVRSRVEnumerateDevices`）。

实测：

```
SrvInit() -> 0        （第一次成功；之后返回 129 = 已初始化）
```

之后 `libEGL_mtk` 能完整加载，`PVRSRVConnect` 不再报
`Failed to access device`。

### 11.39.3 当前阻塞：`KEGLResizeRenderSurface` 空函数指针

`eglInitialize` 阶段崩：

```
[CRASH] caller lr=0x... -> /system/vendor/lib/libIMGegl.so+0xdb93
[CRASH] sig=11 addr=0x0 pc=0x0
```

反汇编（Thumb）：

```
db84: ldr.w r0, [r7, #1064]     ; obj
db88: add.w r1, r7, #1016
db8c: ldr.w r3, [r0, #264]      ; obj->fn  == NULL
db90: blx   r3                  ; -> pc=0
```

即 `KEGLResizeRenderSurface` 调用某个 ops 表 `+0x108` 的函数指针，
该字段没被初始化。对应 MTK 的 DC/AUX（display controller）初始化路径。

旁证：**原厂 `/lib/egl/egl.cfg` = `0 0 android`**，
即这个 ROM 出厂就用软件 GLES，PVR 路径很可能从未在产品上验证过。

### 11.39.4 工具与复现

| 工具 | 作用 |
|---|---|
| `b8000-gpu-init` | 调 `SrvInit()` 初始化内核 init-server |
| `b8000-egltest` | 逐步 EGL/GLES 探针，内置 SIGSEGV handler（打印崩溃库+偏移） |

复现步骤（需要时）：

```sh
# 1. 装 shim + 打过 build 补丁的 libsrv_um
adb push libb8000_gfxshim.so /system/vendor/lib/
adb push libsrv_um.so        /system/vendor/lib/   # patchelf + build patched
# 2. 放 MTK EGL 驱动（目录里只能有一套）
adb push libEGL_mtk.so libGLESv2_mtk.so libGLESv1_CM_mtk.so /system/vendor/lib/egl/
adb push libusc.so libglslcompiler.so libBLPP.so /system/vendor/lib/
# 3. 初始化 + 探针
adb shell /system/vendor/bin/b8000-gpu-init
adb shell /system/vendor/bin/b8000-egltest
```

### 11.39.5 后续可选路线

1. **逆向 `obj+0x108`**：确认它是哪个 ops 表（DC/swapchain），补上初始化；
   需要继续分析 `libIMGegl`/`libsrv_um` 的 `PVRSRVOpenDCDevice` 路径。
2. **找 DDK build 完全匹配的用户态 blob**（2824438）：最省事，但需要一份
   同 DDK 的 MT6589 4.4 system。
3. **改内核接受同 major/minor**：把 `PVRSRVCompatCheckKM` 的 build 比较放宽
   （和改 blob 等价，但要重编内核）。
4. 暂时保留 SwiftShader（当前可用状态）。

> 现状：GPU 实验期间把 EGL 目录换回 SwiftShader，设备已恢复可用
> （SF running、`pan=0,0`、`acm,ffs`）。GPU 相关文件都还在
> `/system/vendor/lib/`，可按上面步骤重新启用。

---

## 11.40 GPU 突破：PowerVR SGX544MP 真正跑起来了（离屏 + HWC）

### 11.40.1 关键发现：必须用原厂 gralloc/HWC

之前 `eglInitialize` 崩在 `libIMGegl.so` 的 `KEGLResizeRenderSurface`
（`[obj+0x108]` 为空）。根因不是 PVR 本身，而是 **`hw_get_module("gralloc")`
加载了 AOSP 的 `gralloc.default.so`**。MTK 的 PVR EGL/WSEGL 需要原厂
`gralloc.mt6589.so`（它自己依赖 `libsrv_um/libion/libpvr2d/libcorkscrew`）。

装回原厂模块后：

```
GL_RENDERER = PowerVR SGX 544MP
GL_VERSION  = OpenGL ES 2.0 build 1.12@2701748
GL_VENDOR   = Imagination Technologies
glGetError  = 0x0
eglSwapBuffers 成功
```

### 11.40.2 SurfaceFlinger 也起来了

需要同时满足：

| 项 | 原因 |
|---|---|
| `gralloc.mt6589.so` | PVR EGL 的 `validate_handle`/私有字段 |
| `hwcomposer.mt6589.so` | 没有 HWC 时 SF 强制要 FB HAL，而 MTK gralloc 的 `framebuffer_open` 失败 |
| `/dev/ion` 0666 + system | 默认 root:root 0600，SF（system）打不开 |
| allocator usage 掩码 | 8.1 新 usage 位会被 MTK `validate_handle` 拒绝；在 `Gralloc0Allocator.cpp` 里掩到 `SW_READ\|SW_WRITE\|HW_MASK` |
| `b8000-gpu-init` 开机跑 | `SrvInit()` 初始化内核 init-server（`pvrsrvctl` 非 PIE 不能跑） |
| `libb8000_gfxshim.so` | 5 个 8.1 已删除的 libui 符号 + `ifc_set_throttle`（libbwc 需要） |
| `hwcomposer.mt6589.so` 加 NEEDED shim | 解决 `libbwc.so` 缺 `ifc_set_throttle` 的 dlopen 失败 |

实测 SF：

```
Using composer version 1.2
EGL vendor: Android / version 1.4 Android META-EGL
OpenGL ES: Imagination Technologies, PowerVR SGX 544MP, OpenGL ES 2.0 build 1.12@2701748
GL_MAX_TEXTURE_SIZE = 4096
shader cache generated - 24 shaders in 74ms   （SwiftShader 是 317ms）
```

### 11.40.3 剩余阻塞：窗口 surface 的 ANativeWindow ABI

纯离屏（pbuffer）没问题；一旦走**窗口 surface**：

```
IMGSRV: validate_handle: Unsupported usage bits ...   （已用掩码缓解）
IMGSRV: DequeueBufferWrapper: Failed to de-queue buffer
libEGL: eglMakeCurrent: error 300b (EGL_BAD_NATIVE_WINDOW)
```

SF 在第一帧后崩溃，`fault addr = sp-8`，崩在 `IMGeglGetError` 的入栈指令
（说明调用链早已把栈耗尽，位置只是巧合）。用 `libb8000_crash.so`
（LD_PRELOAD + `sigaltstack`）拿到的现场：

```
pc = libIMGegl.so+0x6e04
lr = libEGL.so+0xa537
```

判断：4.4 的 `libpvrANDROID_WSEGL.so`/`libIMGegl.so` 是按 **Android 4.4 的
`ANativeWindow` ABI** 编译的。4.4 的 vtable 有 `lockBuffer`，
`queueBuffer(window,buf)` 是 2 参数；8.1 没有 `lockBuffer`，
`queueBuffer(window,buf,fenceFd)` 是 3 参数，而且 `cancelBuffer` 位置前移。
反汇编确认 WSEGL 里有 `ldr r3,[r4,#28]; blx r3`（0x1c = dequeueBuffer 偏移），
参数个数对不上会把 fenceFd 写坏。

### 11.40.4 两条路线

1. **换 5.x+ 编译的 MT6589/8125 SGX544 blob**（最省事）：同 1.12 DDK 线，
   窗口 ABI 与 7.1/8.1 一致。ME173X 的 7.1 device tree 用的就是这种
   （它的 `libmtkshim` 补 `GraphicBufferMapper::lock(int→uint32)`，
   说明 blob 来自 Lollipop/Marshmallow 时代）。subagent 正在找可下载来源。
2. **在 8.1 的 `libEGL` 里包一层 4.4 ABI 的 `ANativeWindow` 适配器**：
   `frameworks/native/opengl/libs/EGL/eglApi.cpp` 的
   `eglCreateWindowSurface` 处把 8.1 window 包成 4.4 结构的 window
   （vtable 顺序/参数适配，dequeue 的 fenceFd 放进 buffer）。
   工作量中等，但完全可控。

### 11.40.5 当前设备状态

GPU 实验期间已把 EGL 目录恢复为 SwiftShader、并移走
`gralloc.mt6589.so`/`hwcomposer.mt6589.so`（备份在
`/data/local/tmp/gpu-backup/`），设备可正常启动（SF running、`pan=0,0`）。
所有 GPU 相关文件/脚本都保留，随时可按 §11.40.2 重新启用。

---

## 11.41 GPU：换 A820 (MT6589) 的 1.12@2824438 blob 后的进展与最终阻塞

### 11.41.1 A820 blob（版本与内核完全匹配）

来源：`https://github.com/irusanov/android_vendor_lenovo_$BLOBS/gpu`（branch `cm-12.1`），
路径 `proprietary/vendor/lib/`。DDK 版本 **1.12@2824438**，与 B8000 内核
`pvrversion.h` 完全相等，因此**不需要再 patch build 号**。

安装后离屏 EGL/GLES 正常：

```
GL_RENDERER = PowerVR SGX 544MP
GL_VERSION  = OpenGL ES 2.0 build 1.12@2824438
glClear / eglSwapBuffers OK
```

### 11.41.2 gralloc 的组合问题

| 组合 | 结果 |
|---|---|
| B8000 gralloc + A820 库 | SF 能稳定运行、HWC 1.2 加载，但 `validate_handle` 拒绝 8.1 的 usage 位 → 应用/SF 的 `eglMakeCurrent` 失败 |
| A820 gralloc + A820 库 | 没有 usage 检查，但 A820 gralloc 假设 buffer 在**同进程**分配（`bl 0x6598` 是进程内链表查找，按 handle 的字段找节点），8.1 的 allocator 服务分配后 SF 进程里找不到节点 → 空指针崩在 `gralloc.mt6589.so+0x3014` |
| A820 gralloc + `stop gralloc-2-0`（allocator passthrough） | 崩溃消失，usage 错误归零，但暴露最终阻塞 |

> `gralloc-2-0` 是 allocator 的 init 服务名。停掉它以后 8.1 的
> `Gralloc2::Allocator` 会退回**进程内 passthrough**，buffer 在客户端进程里分配，
> 正好满足 A820 gralloc 的进程内假设。

### 11.41.3 最终阻塞：AOSP libEGL 的 `eglCreateWindowSurface` 自我递归

现象：SF 在 `eglCreateWindowSurface` 处栈溢出（8MB/64MB 都能耗尽）。
崩溃回溯（带 `_Unwind_Backtrace` + 栈扫描）：

```
B8000CRASH sig=11 addr=sp-0x10 pc=libEGL.so+0xb5f6
  #3..#23 全部是 libEGL.so+0xb648
```

`libEGL.so+0xb648` 正是 AOSP `eglApi.cpp:739`
`cnx->egl.eglCreateWindowSurface(...)` 的返回地址 ——
**AOSP 的 libEGL 在无限调用自己**，说明 `cnx->egl.eglCreateWindowSurface`
被解析成了 AOSP 自己的函数，而不是 `libEGL_mtk.so` 的。

排查结果：

* MTK 的 `libEGL_mtk.so` 是一个**平台 libEGL 的覆盖层**（导出 EGL API，
  内部 veneer 跳 PLT → `IMGegl*`）；它不是 8.1 意义上的“驱动”。
* `.rel.plt` 里所有重定位都指向 `IMGegl*`，PVR 库（libIMGegl/WSEGL/libsrv_um）
  **没有任何 `egl*` 重定位**。
* 因此递归来自**运行时的符号介入**（`dlsym`/`eglGetProcAddress` 拿回了
  平台的 `eglCreateWindowSurface`），而不是链接期符号。
* 原厂 4.4 的 `egl.cfg` 是 `0 0 android`（软件渲染），这条 GPU 路径在
  出厂 ROM 里从未被验证过。

### 11.41.4 下一步（按可行性）

1. **给 AOSP libEGL 加诊断**：在 `eglApi.cpp:739` 前后打印
   `cnx->egl.eglCreateWindowSurface` 与 `&eglCreateWindowSurface`，
   确认是否相等（如果是，就是符号介入）。
2. **修 Loader 的符号绑定**：`Loader::init_api()` 用 `dlsym(dso, name)`，
   在 8.1 上对“同时被平台和驱动导出”的名字会拿到平台的。
   可以改为：解析驱动 ELF 的 dynsym + `dladdr` 得到的 load bias，
   直接算出驱动的函数地址（绕过 dlsym 的介入）。
3. 或者**自建一个只依赖 `IMGegl*` 的干净驱动**（无 `egl*` 导入），
   并把平台 libEGL 的查找改成只在这个新库里找。
4. 其它：给 SF/应用设置 `LD_PRELOAD` 拦截 `eglCreateWindowSurface`，
   让它转发到 `IMGeglCreateWindowSurface`（取决于递归到底发生在
   谁调谁，需要第 1 步确认）。

### 11.41.5 当前状态

设备已恢复 SwiftShader（SF running、`pan=0,0`、adb/serial 正常），
GPU 相关文件都在 `/data/local/tmp/gpu-backup/` 和 `/data/local/tmp/$BLOBS/gpu/`，
随时可以重新启用。

---

## 11.42 GPU 窗口路径：纠正三个错误判断（2026-11-05 晚）

### 11.42.1 纠正（重要，避免后续走错路）

| 之前的判断 | 实测纠正 |
|---|---|
| 「AOSP libEGL `eglCreateWindowSurface` 自我递归」 | ❌ 在 `eglApi.cpp` 加 `ENTER`/`DRIVER-RETURN` 日志，实测**严格成对、每次都返回有效 surface**（7 次成对），无递归。`cnx->egl.eglCreateWindowSurface` 指向驱动 veneer（self ≠ drv） |
| 「`dlsym` 拿到平台 EGL 符号造成函数指针错乱」 | ❌ subagent 反汇编确认 `libsrv_um` 的 `PVRSRVGetLibFuncAddr` 只查 `WSEGL_GetFunctionTablePointer`/`glGetString`，且用私有 `dlopen` handle（非 `RTLD_DEFAULT`）。PVR 库无 `egl*` 重定位 |
| 「WSEGL 是 4.4 ANativeWindow ABI，queueBuffer 参数对不上」 | ❌ 反汇编确认 WSEGL 调的是 `0x60/0x64/0x68`（3 参数 dequeue/queue/cancel），与 8.1 布局一致；8.1 同时维护 `usage@0x30` 和 `usage@0x40`，布局兼容 |

### 11.42.2 真正的失败链（日志顺序确证）

```
eglCreateWindowSurface 成功返回 → Gralloc0Allocator::alloc ×3
→ SF 主线程在 glClear / PrepareToDraw 阶段栈溢出崩溃
→ SurfaceFlinger died / service 'gpu' died
→ 之后 bootanimation 才报 DequeueBufferWrapper / KEGLGetDrawableParameters
```

**本机 WSEGL 的这条日志格式串是 `%s: Failed to de-queue buffer`**
（`strings bqblob/libpvrANDROID_WSEGL.so` 确认，只有 `%s` 填函数名、**没有 `%d`**），
所以设备实际输出为
`IMGSRV: DequeueBufferWrapper: Failed to de-queue buffer`，**后面没有数字**。

> 勘误：之前这里写过 `(-19 = NO_INIT/abandoned)`，那是引用 subagent 报告里
> **网上公开案例**（flutter / Fire TV 等的 logcat，那些 WSEGL 编译时带了错误码
> `(-19)`/`(-32)`），**不是本机日志**，不要据此推断本机 errno。
> 本机只能确定「dequeue 失败」，拿不到具体错误码。

`DequeueBufferWrapper: Failed to de-queue buffer` 是
**SF 已死、BufferQueue 被 abandon 的果**，不是因（时间顺序：SF died 在前）。
`service 'gpu'` = `android.ui.IGpuService`（在 system_server 里），"died" 只是
system_server 的 binder 通知，不是独立进程崩溃。

若要拿本机 dequeue 的确切返回值，需要在 `libpvrANDROID_WSEGL.so` 里
`DequeueBufferWrapper` 调用 `ANativeWindow::dequeueBuffer`（vtable+0x60）之后
把 `r0` 打出来，或用 shim 拦 `ANativeWindow::dequeueBuffer`。

### 11.42.3 栈溢出的现场

`libb8000_stackscan.so`（LD_PRELOAD + sigaltstack，扫 8MB 栈）显示：
每 **40 字节**一个固定帧，反复出现
`libEGL.so+0xb5fd / +0xb665 / +0x1c028` —— 用**当前符号版 libEGL** 反汇编确认
这些是 `eglCreateWindowSurface` 里两条 `ALOGE` 的**字符串地址**
（`"B8000 ENTER eglCreateWindowSurface"`、`"error setting native window pixel format: %s (%d)"`
和 `.data.rel.ro` 的格式化数据），不是代码返回地址。
即：**某处 `ALOGE`/格式化调用在无限循环，栈上反复压同一组 varargs**，
最终 SP 触底（`fault addr = sp-0x10`），PC 落到数据区。

但 `eglCreateWindowSurface` 的 ENTER 日志只出现 7 次（与 SF 重启次数一致），
所以无限循环不在 `eglCreateWindowSurface` 本身，而在它返回后
`eglMakeCurrent`/`glClear`/`IMGeglGetError` 链里的某个 PVR 回调。

### 11.42.4 试过且**回退**的补丁

`EGL_NEEDS_HANDLE`（CarbonROM 7ecaa9f，ME173X 启用）：
`GraphicBuffer::free_handle()` 里跳过 `handle = NULL`。
本地 8.1 `GraphicBuffer.cpp:111` 确有此行。加上 `-DEGL_NEEDS_HANDLE` 编译
`libui` 后实测 **system_server 崩**（`Binder:539_7` SIGSEGV at 0x0）——
8.1 的 GraphicBuffer 释放逻辑依赖 `handle=NULL`，这个 5.x 补丁不适用。
**已完整回退**（`GraphicBuffer.cpp` + `Android.bp` + 重编 libui）。

### 11.42.5 结论与剩余选项

硬件 GPU 在**离屏（pbuffer）**完全正常、SF 也能加载 PVR EGL+HWC 并初始化，
唯一阻塞是**窗口 surface 的第一帧渲染**把栈打穿。subagent 也没找到现成补丁。

按可行性：

1. **换 ME173X LOS14.1 (7.1) 的 Nougat WSEGL/IMGegl blob**：IMG DDK 的
   `features.mk` 显示 WSEGL 按 Android 版本编译期分叉（Nougat 新增
   `PVR_ANDROID_HAS_SHARED_BUFFER`、`set_shared_buffer_mode` perform、
   `QUEUE_CANCEL_BUFFER_CLOSES_FENCE_ON_ERROR`；Oreo 新增
   `PVR_ANDROID_HAS_HARDWARE_BUFFER`）。A820 是 CM12.1(5.1) 编译的，
   缺这些 flag 最可能是 8.1 语义错位的深层原因。
   需要从 XDA 的 `lineage-14.1-...-me173x.zip` 里提取 `/system/vendor/lib/`，
   并验证其 DDK build 与 1.12@2824438 内核兼容（可能又要 patch build 号）。
2. **抓 PVR 的 `perform` opcode**：反汇编 `libpvrANDROID_WSEGL.so` 里
   `blx [win+0x58]` 前 `r1` 的立即数，看 5.1 WSEGL 发的 op 在 8.1 是否被误处理。
3. **给 `IMGeglGetError`/`eglMakeCurrent` 加线程重入计数**，定位到底是哪个
   PVR 函数在无限循环（比扫栈更直接）。
4. 接受 SwiftShader（当前可用，但一帧 ~1s、操作响应 5s+，体验差）。

> 设备现已恢复干净 SwiftShader（SF running、pan=0,0、adb+串口正常、
> libEGL/libui 均为干净版、诊断代码已从源码树清除）。
> GPU 全部文件仍在 `/data/local/tmp/$BLOBS/gpu/` 和 `/data/local/tmp/gpu-backup/`，
> `gpu-on.sh` / `gpu-off.sh` 可一键切换。

---

## 11.43 路线 2（重入计数/栈诊断）执行结果（2026-11-05 晚）

### 11.43.1 做了什么

1. `libb8000_eglrecur.so`（LD_PRELOAD）：拦截
   `eglGetError` / `eglMakeCurrent` / `IMGeglGetError` / `eglSwapBuffers`，
   每线程重入计数 > 6 就打印 backtrace 并切断。
   **结果：4 个函数都没有触发 `RECURSION`**（挂上后 SF 仍崩，只是 init 状态
   短暂显示 running）。说明无限循环**不在**这 4 个 EGL 入口。
2. `libb8000_crash.so` 加强：十六进制 dump SP 起 512 字节 + `_Unwind_Backtrace`。
   **结果**：每 **40 字节**一个固定帧无限重复，重复的 word：
   ```
   b589f008  b6597649  bee4858c  b65a8028  68d1ced6  b65975e1  00003140
   ```
   其中 `b65975fd/+0xb5fd`、`b6597649/+0xb649`、`b65a8028/+0x1c028`
   都在 `libEGL.so`（base `0xb658c000`）—— `0xb5f0..0xb680` 反汇编确认是
   **字符串数据**（`"error setting native window pixel format: %s (%d)"`），
   `0x1c028` 在 `.debug_pubnames`。即栈上反复出现的是**这些字符串/常量的地址
   或字节**，不是有效返回地址。
3. 崩溃现场（每次一致）：
   ```
   pc = libIMGegl.so+0x6e14   = IMGeglGetError 的第一条 push
   lr = libEGL.so+0xa537
   fault addr = sp-0x10
   ```
   `IMGeglGetError` 内部只是 `push` 后调 `d514`（取 TLS），不是递归源；
   PC 落这里是"栈刚好在这里耗尽"。

### 11.43.2 结论（重要）

* 栈溢出是**真无限循环/爆栈**，每帧 40 字节、内容固定。
* 循环函数**不是** `eglGetError`/`eglMakeCurrent`/`IMGeglGetError`(通过 dlsym)/
  `eglSwapBuffers`，也**不是** `eglCreateWindowSurface`（ENTER/RETURN 严格成对）。
* 关键盲点：`IMGeglGetError` 是 `libEGL_mtk.so` 的 **veneer→PLT→GOT 直接调用**
  （加载期已绑定，见 §11.42.1），**LD_PRELOAD 覆盖不到驱动内部的直接跳转**。
  所以"拦截没抓到"不等于"它没被反复调用"——崩溃 PC 恰好在 `IMGeglGetError`，
  它仍是最可疑的循环点。
* 栈上反复出现 `eglCreateWindowSurface` 的**错误日志字符串**，暗示 PVR 的
  错误路径（`PrepareToDraw → KEGLGetDrawableParameters 失败 → 取 error →
  格式化日志`）在死循环。

### 11.43.3 试过并回退

* `EGL_NEEDS_HANDLE`（§11.42.4）：8.1 上会让 system_server 崩，已回退。
* `libb8000_eglrecur.so`：拦截 4 函数无效（保留作工具，不启用）。

### 11.43.4 下一步（若要继续，成本排序）

1. **直接给闭源 `libIMGegl.so` 的 `IMGeglGetError` 打二进制补丁**：
   在函数入口（`0x6e14`）改成「读一个全局计数，>N 就 `bx lr` 返回
   `EGL_BAD_NATIVE_WINDOW`」，验证它是不是循环源。改 8~16 字节，可回退。
   这是**唯一能覆盖驱动内部直接调用**的办法。
2. 或者**降低 PVR 日志**：`libsrv_um.so` 里有 `PVRDebugLevel` /
   `"Setting Debug Level to 0x%x"` / `property_get` / `debug.gpu.dump.gleglimage`，
   若循环源于疯狂格式化日志，关掉 debug level 可能直接消除。
3. 或者接受结论：A820(5.1 编译) WSEGL 的错误路径与 8.1 的
   `ANativeWindow`/BufferQueue 语义不兼容，回到 §11.42.5 的
   「换 Nougat/Oreo 编译的 WSEGL」或接受 SwiftShader。

### 11.43.5 当前设备

已恢复干净 SwiftShader（SF running、pan=0,0、adb+串口正常、
`libEGL`/`libui` 干净版、所有诊断代码从源码树清除）。
`gpu-on.sh`/`gpu-off.sh` 保留，可一键切到 GPU 继续实验。

---

## 11.44 闭源 blob 补丁实验 + 诊断残留清理（2026-11-06 凌晨）

### 11.44.1 给 `IMGeglGetError` 打补丁（结论：**不解决**）

`libIMGegl.so`（A820 1.12@2824438）的 `IMGeglGetError` @ `0x6e14`：
```
6e14: b508       push {r3, lr}
6e16: f006 fb7d  bl   d514 (TLS getter)
...
```
打 8 字节补丁 → `mov.w r0,#0x3000; bx lr; nop`（永远返回 EGL_SUCCESS，
不再调 TLS）。原文件备份 `$BLOBS/gpu/libIMGegl.so`。

实测：SF 仍每 5 秒重启，`DequeueBufferWrapper → KEGLGetDrawableParameters`
错误链不变；带 crash handler 看，栈溢出仍在（每 40 字节固定帧无限重复），
只是崩溃 PC 从 `libIMGegl+0x6e14` 漂到 `libEGL.so+0x8c4c`。
**结论：`IMGeglGetError` 不是递归源，排除。补丁已回退。**

### 11.44.2 `eglCreateWindowSurface` 真重入计数（结论：**不是它**）

在 `eglApi.cpp` 的 `eglCreateWindowSurface` 入口加 `__thread` 计数 +
`B8000Guard` RAII 减计数，`depth>3` 打印 LR 并 abort。
实测无 `CWS-RECURSION` 输出。**单进程内 `eglCreateWindowSurface` 不重入，排除。**
诊断代码已从源码树清除。

### 11.44.3 栈溢出现场（最终确认）

```
pc=libEGL.so+0x8c4c  lr=libEGL.so+0xb705  fault=sp-8
每 40 字节固定帧：b589f008 / libEGL+0xb5e1 / <栈值> / libEGL+0x1c028 /
                  0x8f5d0b8a / libEGL+0xb5e1 / 0x00003140
```
`0xb5e1/0xb649/0x1c028` 都在 `eglCreateWindowSurface` 函数区的
literal pool / debug 段（字符串 `"error setting native window pixel format"`）。
LD_PRELOAD 拦截 `eglGetError`/`eglMakeCurrent`/`IMGeglGetError`/`eglSwapBuffers`
抓不到（驱动 veneer→PLT→GOT 是加载期绑定的直接跳转），
`eglCreateWindowSurface` 单进程也不重入。
→ **递归源尚未精确定位，且不在上述常见 EGL 入口。**

### 11.44.4 诊断残留清理（重要，踩坑）

删掉 `libb8000_crash.so` 后**忘了删 `surfaceflinger.rc` 里的
`setenv LD_PRELOAD ...`**，导致 `crash_dump32` 每 5 秒
`CANNOT LINK EXECUTABLE ... library not found` → SIGABRT 风暴。
已删除该行并重启，`CANNOT LINK` 归零。

**教训**：LD_PRELOAD 诊断结束后必须同时清「库文件」和「service rc 的 setenv」，
且 `/system` 重启后可能变 ro、SF 运行时 `cp` 会 `Text file busy`。

### 11.44.5 当前设备（干净基线）

```
sys.boot_completed=1   init.svc.surfaceflinger=running (pid 188)
GLES: SwiftShader      EGL 目录只有 lib*_swiftshader.so
gralloc.default.so     无 gralloc.mt6589 / hwcomposer.mt6589
libIMGegl.so = 原版 A820 (md5 805a2162...)  ← 补丁已回退
surfaceflinger = 原始 ELF，无 wrapper、无 LD_PRELOAD
adb + 串口 + 4 核 正常
```

subagent 正在后台深挖 openpvrsgx / MT6589 生态里是否有
「1.12 系 + Nougat/Oreo 编译」的可下载用户态 blob（sessionID
`ses_e53a3b799ffeqEm2UgLptOvunf`），结论未出。

---

## 11.45 GPU 适配最终结论：公开渠道不存在可用的 1.12 Nougat WSEGL（2026-11-06）

### 11.45.1 决定性验证：bq blob == A820 blob（逐字节相同）

subagent 找到 `bq/aquaris-5` (aquaris-5 分支) 内核仓库里附带一整套
`1.12@2824438` 的**原厂用户态 GPU blob**（`mediatek/platform/mt6589/hardware/gpu/user/`，
`Android.mk` 装到 `/vendor/lib/egl`、`/vendor/lib/hw`、`/vendor/lib`）。

下载后与 A820 CM12.1 的 blob 做 md5 对比：

```
libpvrANDROID_WSEGL.so  IDENTICAL c6db0c07...
libIMGegl.so            IDENTICAL 805a2162...
libGLESv2_mtk.so        IDENTICAL 9bef5698...
libEGL_mtk.so           IDENTICAL 6875588a...
libsrv_um.so            IDENTICAL 916c5084...
gralloc.mt6589.so       IDENTICAL c34c677d...
```

即：**「bq 原厂 1.12@2824438」与「A820 CM12.1 1.12@2824438」是同一套二进制**。
换任何「同为 1.12」的来源都不会改变 WSEGL 行为。

### 11.45.2 subagent 调研结论（查到的，非推测）

* **ME173X LineageOS 14.1 (7.1.2) ROM 的 GPU blob = `1.9@2564405`**，
  2012 年 JellyBean 时代原厂 blob 原封不动复用（GCC 4.6 / gold 1.10，
  `gralloc` 依赖 Android 5.0 已删除的 `libcorkscrew.so`），连内核 `pvrsrvkm.ko`
  都是 1.9。6/6 blob 与 `asus_n` 内核分支逐字节相同 —— **Nougat 内核分支从未更新用户态**。
  → 1.9 的 `ui32DDKVersion` = `0x10900` ≠ 我们的 `0x10c00`，大版本不兼容，
  **基本不能用**（除非同时换 1.9 内核驱动 + 对齐 sgxapi 命令枚举）。
* **Fairphone 1 (MT6589)** 公开项目最高只到 Android 5.0，内核 `1.9@2204701`。
* **Lenovo A3/A3000 (MT8389)** 只有 CM11(4.4)，`1.9@2204701`。
* **openpvrsgx-devgroup** 组织明确「只做内核 pvrsrvkm 进 mainline，
  **不做用户态**」；issue #18 里维护者确认从 MT6589 内核源码里 filter-branch 时
  **把 `hardware/gpu/*.so` 用户态删掉了**。DDK-versions wiki 只覆盖 OMAP/TI/Ingenic/x86，
  不含 MT6589/Android。邮件列表里关于 MT6589 的唯一「对照」是
  「kernel and user space must be synchronized ... user-space rejects with error
  unless you find a matching DDK build」。
* **没有找到任何「Android 7.x/8.x 编译、DDK 为 1.12 系」的 MT6589 用户态 blob。**
  其它 1.12 build（2701748 / 3197934）要么是 x86/Asus Zenphone，要么只有文字提及，
  无 MT6589 ARM 用户态可下载。
* 我们崩溃日志里的 `DequeueBufferWrapper: Failed to de-queue buffer` 精确存在于
  1.12 的 WSEGL；1.9 的 ME173X WSEGL **没有** `DequeueBufferWrapper` 这个词，
  只有 `DequeueLockStoreBuffer`。→ 两代 WSEGL 实现不同，但**没有任何一代为 8.1 重编过**。

### 11.45.3 最终判定

MediaTek/IMG 从未为 MT6589 的 1.12 DDK 发布过 5.1 之后重编的 WSEGL。
所有 7.x/8.x MT6589 ROM 都是「4.x blob 直套」。因此：

> 靠「换一套 blob」让硬件 GPU 在 Android 8.1 窗口 surface 上工作，
> **在公开渠道不可行**。我们手上的 1.12@2824438 已经是能拿到的、
> 与内核版本完全匹配的唯一 1.12 用户态，其 WSEGL 的
> `DequeueBufferWrapper`/错误路径与 8.1 的 `ANativeWindow`/BufferQueue 语义不兼容，
> 导致窗口第一帧栈溢出（§11.41–11.44 反复确认）。

### 11.45.4 剩余理论路线（都不再是「换 blob」）

1. **运行期 shim**：拦 `ANativeWindow::dequeueBuffer/perform`，补 Nougat 的
   `QUEUE_CANCEL_BUFFER_CLOSES_FENCE_ON_ERROR` / fence 语义。工作量大、需持续逆向闭源 WSEGL。
2. **给闭源 WSEGL/IMGegl 打二进制补丁**修错误路径死循环（§11.44 试过
   `IMGeglGetError`，无效；递归源仍未定位）。
3. **接受 SwiftShader**（当前基线，一帧 ~1s、操作 5s+，但系统完整可用）。
4. **放弃 8.1、改用 4.4/5.1 + 原厂 GPU ROM**：那是 GPU 真正能工作的组合，
   但就不是 Android 8.1 移植了。

### 11.45.5 收口状态

设备已恢复干净 SwiftShader 基线并验证（§11.44.5）：
`boot_completed=1`、SF running、GLES=SwiftShader、无 LD_PRELOAD 残留、
无 MTK gralloc/HWC、`libIMGegl.so` 原版、adb + 串口 + 4 核正常。
所有诊断代码已从 AOSP 源码树清除（`eglApi.cpp` / `GraphicBuffer.cpp` /
`libs/ui/Android.bp` 均为干净版）。

GPU 相关全部产物保留在：
- `$BLOBS/gpu/`（A820 1.12 blob + patchelf 版）
- `$WORK/bqblob/`（bq 1.12 blob）
- `$BLOBS/pvr/`（B8000 原厂 1.12@2701748 blob）
- 设备 `/data/local/tmp/$BLOBS/gpu/`、`/data/local/tmp/gpu-backup/`
- `gpu-on.sh` / `gpu-off.sh`（一键切换，见 §11.44）

---

## 11.46 实测 `DequeueBufferWrapper` 的真实返回码 = **-32 (DEAD_OBJECT)**（2026-11-06）

### 做法
WSEGL 通过 `ANativeWindow` vtable `+0x60` 调 `dequeueBuffer`，最终落到
`frameworks/native/libs/gui/Surface.cpp:467 Surface::dequeueBuffer`。
在 `mGraphicBufferProducer->dequeueBuffer(...)` 返回 `result < 0` 处
（原本是 `ALOGV`，默认不输出）临时加 `ALOGE` 打印真实返回值，重编 `libgui`，
GPU 组合启用后抓 logcat。诊断代码已回退、`libgui` 已重编干净。

### 实测结果
```
B8000 DEQUEUE-FAIL result=-32 errno=32 (Broken pipe)
        w=1280 h=800 fmt=1 usage=0x200
```
* **真实数字 = -32**，即 `DEAD_OBJECT` / `EPIPE`（binder 对端已死），
  **不是** 网上案例里的 -19 (`NO_INIT`/abandoned)。
* 时间线（同一毫秒）：
  ```
  02:30:10.563  SF: Using composer version 1.2 (新 SF pid 2525 起来)
  02:30:10.564  B8000 DEQUEUE-FAIL -32   (bootanimation pid 2546)
  02:30:10.564  service 'SurfaceFlinger' died
  02:30:10.564  B8000 DEQUEUE-FAIL -32 ×3
  ```
* `02:30:02` 那次 SF 死时**没有任何 dequeue 失败** → 不是每次都触发。

### 结论（因果彻底钉死）
`-32` 是 **bootanimation 在 SF 已死之后**才拿到的（producer binder 对端没了）。
即：**SF 先崩（栈溢出，根因仍未定位）→ SF died → bootanimation dequeue 得 -32
→ IMGSRV 报 `DequeueBufferWrapper: Failed to de-queue buffer`**。
与 §11.42.2 的判断一致，且现在有本机实测数字支撑。

> 勘误汇总：本机 WSEGL 那条日志格式串是 `%s: Failed to de-queue buffer`
> （**无错误码**），文档里之前出现的 `(-19)` 来自 subagent 引用的网上案例，
> 非本机数据，已在 §11.42.2 与本节的叙述中纠正。本机真实返回码是 -32，
> 且它是「果」不是「因」。

### 收口状态
设备已恢复干净 SwiftShader 基线（§11.45.5），`libgui` 干净版，
`Surface.cpp` 诊断代码已清除。

---

## 11.47 栈溢出调用链：拿到 40 帧 backtrace + 逐层排除（2026-11-06）

目标：找到 SurfaceFlinger 在 GPU 窗口第一帧栈溢出的**真正调用链**。

### 11.47.1 工具：guardtrace（sigaltstack + 早栈 unwind）

`device/lenovo/b8000/tools/guardtrace.cpp` → `libb8000_guardtrace.so`（LD_PRELOAD）：
首次进 `eglCreateWindowSurface` 时尝试在当前 SP 下方 256KB 处 `mprotect(PROT_NONE)`
设 guard 页（想让递归在栈健康时命中），SIGSEGV handler 跑在 sigaltstack 上，
用 `_Unwind_Backtrace` 打 40 帧。
**mprotect 实测失败**（`B8000 GUARD mprotect failed`，可能落在已映射区外/权限），
但 handler 仍在真正的 SIGSEGV 时抓到了 **40 帧 backtrace**。

### 11.47.2 完整 40 帧 backtrace（关键证据）

```
B8000 GUARD-HIT sig=11 addr=0xbe3acff8 sp=0xbe3ad000
        pc=libIMGegl.so+0x6e14  lr=libEGL.so+0xa537
BT#00 libb8000_guardtrace.so+0x93a      (handler)
BT#01 libc.so+0x19240                  (signal trampoline)
BT#02 libIMGegl.so+0x6e14              = IMGeglGetError
BT#03 libEGL.so+0xa536
BT#04 libEGL.so+0xb5fc
BT#05..#39 libEGL.so+0xb648            (35 帧完全相同)
```

### 11.47.3 用 exidx / rodata 逐层解析（结论：坏栈上的 unwind 误判）

* `.ARM.exidx`（设备 libEGL `0x15010..0x158d8`）确认：
  `0xb3bc..0xb68c` 是**单函数** = `eglCreateWindowSurface`（0x2d0=720B，与 dynsym 一致）；
  `0xa534..0xa5fc` 是另一函数（0xc8B）。
* 反汇编**设备实际 libEGL**（不是本地 symbols，避免版本错位）：
  `0xb5e0` 之后是 `eglCreateWindowSurface` 的 **literal pool / 字符串**
  （`0xb610` = `"error setting native window pixel format: %s (%d)"`，
  `0xb648` = 其中 "tt" 的 ASCII `0x7474`）—— **`0xb648` 是数据不是代码**。
* 所以 `BT#05..#39` 的 `+0xb648`×35 **不是真实返回地址**：
  栈被同一 40 字节模式填满后，`_Unwind_Backtrace` 的 CFI 解析失控，
  把栈里的 rodata 指针反复当成 PC。真正可信的只有顶部几帧。

### 11.47.4 逐层排除（都有实测日志）

| 假设 | 验证 | 结论 |
|---|---|---|
| `eglCreateWindowSurface` 自我递归 | `libb8000_cwstrace`（LD_PRELOAD + 每次调用打 backtrace）：`call#1 depth=1`，调用链 `libsurfaceflinger.so+0x24c16 → +0x3cc0e → main → libc`，**无 call#2** | ❌ 只调 1 次、不重入 |
| `getColorSpaceAttribute` / wide-color / configstore 死循环 | 加日志：`GCSA enter ... haveExt=0`，`EGL_KHR_gl_colorspace` 不存在 → 整个块跳过，**无 `GWCS`** | ❌ 排除 |
| `native_window_set_buffers_format` 失败分支的 `ALOGE` 循环 | 加日志：`SBF enter → SBF done err=0`（成功）、`SBDS` 未进 | ❌ 那条错误消息根本没执行 |
| `IMGeglGetError` 是递归源 | 二进制补丁（§11.44.1）让它直接返回 `0x3000` | ❌ 栈溢出仍在 |
| `eglGetError`/`eglMakeCurrent`/`IMGeglGetError`/`eglSwapBuffers` | `libb8000_eglrecur` 重入计数 | ❌ 无触发 |

### 11.47.5 最终能确定的调用链

```
SF 主线程 (libsurfaceflinger.so, RenderEngine 初始化)
  └─ eglCreateWindowSurface   [调用 1 次；GCSA haveExt=0、SBF err=0，全部成功返回]
       └─ cnx->egl.eglCreateWindowSurface → libEGL_mtk veneer → IMGeglCreateWindowSurface
            → 【eglCreateWindowSurface 返回之后】
               PVR 渲染/错误路径 (glClear → PrepareToDraw → KEGLGetDrawableParameters 失败)
                 → 取 error：IMGeglGetError (libIMGegl+0x6e14) 出现在崩溃顶部帧
                 → 【无限循环】每层 40 字节，返回地址都落在
                    eglCreateWindowSurface 的 literal-pool 区 (0xb5fc/0xb648)
                    + libEGL+0xa536 那个 0xc8B 函数
                 → 8MB 栈耗尽 → SIGSEGV (fault = sp-8)
```

**诚实边界**：
* 已确定「递归发生在 `eglCreateWindowSurface` 成功返回之后的 PVR 错误路径」、
  「每帧 40 字节」、「`IMGeglGetError` 在崩溃顶部」、
  「`libEGL.so+0xa534` 那个函数（0xc8B）在链里」。
* **没有 100% 定位到那个「自我调用的函数名」** —— 因为崩溃时栈已坏、
  unwind 只能给出被污染的帧；而所有能从**栈健康时**下手的 EGL 入口
  （eglCreateWindowSurface / getColorSpace / set_buffers_format / eglGetError /
   eglMakeCurrent / IMGeglGetError / eglSwapBuffers）都已逐一排除。
* 剩下的最可疑对象：`libEGL.so+0xa534`（0xc8B，构造/`setError` 类函数）与
  PVR `libIMGegl`/`libsrv_um` 内部**不经 PLT 的直接回调**（LD_PRELOAD 覆盖不到）。
  要继续，只能给这两个闭源/框架库**打二进制补丁在函数入口加计数**，
  或修好 `crash_dump` 的 ptrace 以拿到真正的 tombstone。

### 11.47.6 收口

设备已恢复干净 SwiftShader 基线（§11.45.5 / §11.46）：
`boot_completed=1`、SF running(pid 188)、GLES=SwiftShader、
无 LD_PRELOAD、无 guardtrace/cwstrace 残留、`libEGL`/`libgui`/`Surface.cpp`/
`eglApi.cpp` 全部干净版。
诊断工具源码保留在 `device/lenovo/b8000/tools/`（不参与正常构建）。

---

## 11.48 最终因果链修正：`IMGeglGetError` 补丁其实切断了爆栈（2026-11-06）

### 11.48.1 严格判定实验（不再被瞬时态误导）

之前多次用 `getprop init.svc.surfaceflinger` 抓到 `running` 就以为"稳定了"，
实际 SF 每 5 秒重启一次。这次用**固定 20 秒窗口 + 计数**判定：

| 组合 | `Using composer version`(20s) | `GUARD2-HIT` | `Fatal signal` | 结论 |
|---|---|---|---|---|
| 原版 libIMGegl + guardtrace2 | 4 | >0（栈溢出被 guard handler 抓） | >0 | 栈溢出 |
| **补丁版 libIMGegl + guardtrace2** | **4** | **0** | **0** | **无栈溢出** |

即：`IMGeglGetError` 补丁（§11.44.1，`mov.w r0,#0x3000; bx lr`）**确实消除了栈溢出**
（Fatal signal 归零、GUARD2-HIT 归零），但 SF 仍每 5 秒重启 —— 因为
`DequeueBufferWrapper → KEGLGetDrawableParameters: Native window is invalid`
这条**独立的第二个问题**仍在，窗口第一帧渲染不出来，SF 被超时/看门狗重启。

### 11.48.2 勘误（重要）

§11.44.1 写的「`IMGeglGetError` 补丁没解决、排除它」是**误判**：
当时只看了 `init.svc.surfaceflinger=restarting` 就下结论，没区分
「栈溢出 SIGSEGV」和「渲染失败被重启」。严格计数证明补丁**有效**。

修正后的因果：

```
eglCreateWindowSurface 成功返回（GCSA haveExt=0 / SBF err=0）
  → PVR 窗口渲染第一帧：PrepareToDraw → KEGLGetDrawableParameters 失败
      （window buffer 无效 / WSEGL 的 ANativeWindow 语义与 8.1 不符）
  → PVR 错误路径反复取 error → IMGeglGetError 被无限调用
      → 【问题 1：栈溢出】每帧 40 字节，8MB 耗尽 → SIGSEGV
  → 补丁 IMGeglGetError 直接返回 → 栈溢出消失（问题 1 解决）
      → 【问题 2 仍在】window buffer 无效，SF 渲染不出、每 5 秒重启
```

### 11.48.3 关于「真正调用链」的最终答案

用过的所有手段（`_Unwind_Backtrace` 40 帧、guard v1/v2、cwstrace、
eglrecur、逐层加日志、tombstone、suid_dumpable）能确定：

* **递归自调用函数**：`IMGeglGetError`（`libIMGegl.so+0x6e14`）—— 由
  「补丁它 → 栈溢出消失」这一**因果实验**确证（比坏栈 unwind 可靠）。
  它在 PVR 的 `PrepareToDraw`/`glClear` 失败后被反复调用。
* 之前 `_Unwind_Backtrace` 的 `BT#04..#47 = libEGL.so+0xb648`×44 全是
  **坏栈上的误判**（`0xb648` 是 `eglCreateWindowSurface` literal pool 里的
  字符串 "tt" 的 ASCII `0x7474`，不是返回地址）；
  `+0x8b94/+0x8c4c`（configstore::get 模板）、`+0xa536`（stringstream thunk）
  同理是 unwind 把 rodata/栈残留当 PC。
* **两个独立缺陷**：
  1. PVR 错误路径死循环调 `IMGeglGetError` → 栈溢出（已能用补丁切断）；
  2. WSEGL 的窗口 buffer 路径在 8.1 上无效 → 即使不崩也画不出东西。
  缺陷 2 是 §11.45 已判定的「1.12 KitKat WSEGL 与 8.1 不兼容」，公开渠道无解。

### 11.48.4 收口

设备已恢复干净 SwiftShader 基线（§11.45.5）：
`boot_completed=1`、SF running(pid 188)、GLES=SwiftShader、
`libIMGegl.so` 原版(805a...)、无 guardtrace/cwstrace 残留、
无 LD_PRELOAD、`libEGL`/`libgui`/`Surface.cpp`/`eglApi.cpp` 全干净版。

GPU 要在 8.1 上真正可用，必须同时修缺陷 1（已会）和缺陷 2（需 Nougat 编译
的 1.12 WSEGL，公开渠道不存在 / 或逆向闭源 WSEGL 补 ANativeWindow 语义）。
在缺陷 2 无解前，仅修缺陷 1 也只能让 SF 不崩、仍然黑屏，意义有限。

---

## 11.49 权威对照实验 + 勘误：前置条件 SrvInit 是关键隐藏变量（2026-11-06）

### 11.49.1 之前结果反复矛盾的根因

连续多轮得到「SF 稳定/崩溃」「补丁有效/无效」互相矛盾，根因是**实验前置条件
没人显式保证**：

* `b8000-gpu-init`（`SrvInit()`，初始化 PVR 内核 init-server）是
  `on post-fs` 触发的 **oneshot**；但 `gpu-on.sh`/`gpu-exp.sh` 从不重新跑它。
  整机重启后若它没跑，PVR 客户端会报
  `PVRSRVBridgeCall: Failed to access device` / `PVRSRVEnumerateDevices: BridgeCall failed`，
  SF 卡在很早阶段（此时 `Fatal=0` 是**假象**，不是"没崩"）。
* `gpu-clean.sh` 里 `rm -f /system/vendor/lib/libb8000_*.so` 把**正式的
  `libb8000_gfxshim.so` 也删了**（它是 GPU 必需依赖、不是诊断残留）→
  `dlopen failed: library "libb8000_gfxshim.so" not found`。
* 一直用 `getprop init.svc.surfaceflinger` 的**瞬时态**判断，SF 每 5 秒重启，
  抓到 `running` 不等于稳定。
* `stop gralloc-2-0`（早期为 A820 gralloc 进程内假设做的）也影响 SF 初始化。

### 11.49.2 权威实验（单变量、前置条件齐全、严格 20 秒计数）

脚本 `gpu-exp.sh`/`ab.sh`：显式设置**每一个** GPU 变量（EGL 目录 /
libIMGegl / gralloc / HWC / ion 权限 / surfaceflinger wrapper / LD_PRELOAD 清空 /
stop gralloc-2-0），**每次重启 SF 前都手动跑 `b8000-gpu-init`** 确认
`BridgeFail=0`，然后固定 20 秒窗口计数。

`ab.sh` 单变量对照（只换 `libIMGegl.so` 原版↔补丁版，其余完全相同）：

| 指标 | 原版 (805a...) | IMGeglGetError 补丁版 (0740...) |
|---|---|---|
| `Fatal signal`（栈溢出） | **3** | **3** |
| `Using composer version`（SF 启动） | 3 | 3 |
| `KEGLGetDrawableParameters` 失败 | 17 | 10 |
| PVR `BridgeFail` | 0 | 0 |

### 11.49.3 勘误（重要）

* **§11.48 说「IMGeglGetError 补丁消除了栈溢出」是误判** —— 那次
  PVR 内核服务（SrvInit）没跑、SF 卡在别处，`Fatal=0` 是假象。
  权威对照证明**补丁无效**：`IMGeglGetError` **不是递归源**，排除。
* §11.44.1 最初「补丁没解决」的结论**反而是对的**，中间被 §11.48 带偏了一轮。

### 11.49.4 nwtrace 的确定结论（ANativeWindow 层全通）

`libb8000_nwtrace.so`（替换 `ANativeWindow` vtable 的
query/perform/dequeue/queue/cancel 打印参数+返回值）实测 WSEGL 完整一轮：

```
query IS_VALID/FORMAT/WIDTH(1280)/HEIGHT(800)/TRANSFORM_HINT
      /DEFAULT_WIDTH/DEFAULT_HEIGHT          全部 ret=0
perform API_CONNECT(1) / SET_BUFFERS_FORMAT(1) / SET_USAGE(512)
      / SET_BUFFERS_DIMENSIONS(1280,800) / SET_BUFFERS_TRANSFORM(0)  全部 ret=0
dequeue -> 0 buf=0x... fence=-1
queue   -> 0 fence=22
eglCreateWindowSurface -> 有效 surface
```

即 **5.1 编译的 WSEGL 与 8.1 `Surface` 的 ANativeWindow 交互完全成功**。
`KEGLGetDrawableParameters: Native window is invalid` 不是 ANativeWindow
调用失败导致的（dequeue/queue 都成功了）。

反汇编确认 WSEGL 读 `ANativeWindowBuffer` 的 `0x30/0x34/0x38/0x3c/0x40/0x48`
—— 它**知道 8.1 的宽结构**（`usage@0x40`、`layerCount@0x34`），是
Lollipop+ 编译，不是纯 4.4。

### 11.49.5 修正后的最终因果（仍有两个未解缺陷）

```
[前置] b8000-gpu-init(SrvInit) 成功 → PVR Bridge 正常
eglCreateWindowSurface 成功（nwtrace 全通）
  → PVR 渲染第一帧：PrepareToDraw → glClear
  → 【缺陷 A】某处无限递归 → 8MB 栈溢出 SIGSEGV (每 5 秒一次)
       递归源：所有栈健康时能测的 EGL 入口都已排除；坏栈 unwind 全是噪声；
       IMGeglGetError 补丁无效；tombstone 拿不到（crash_dump 在爆栈时写 0 字节）。
  → SF died → bootanimation dequeue 得 -32/DEAD_OBJECT
       → IMGSRV 报 DequeueBufferWrapper / KEGLGetDrawableParameters（果）
【缺陷 B】即使假设栈溢出被修，KEGLGetDrawableParameters 在 eglMakeCurrent
       阶段仍失败（窗口 drawable 参数）—— 与 §11.45 的 WSEGL 语义错位一致。
```

诚实边界：本轮把「ANativeWindow 交互」「DDK/blob 版本」「前置条件」全部查清了，
但**缺陷 A 的递归函数名**仍未 100% 定位（缺一个能在栈健康时抓完整链的手段），
**缺陷 B** 是 1.12 KitKat/Lollipop WSEGL 与 8.1 的 IMGegl↔WSEGL 参数契约问题。

### 11.49.6 收口状态

设备干净 SwiftShader 基线（`boot_completed=1`、SF running pid 187、
GLES=SwiftShader、libIMGegl 原版、无 LD_PRELOAD、`libb8000_gfxshim.so` 已补回）。
诊断工具源码保留在 `device/lenovo/b8000/tools/`，切换脚本
`gpu-exp.sh`/`ab.sh`/`gpu-clean.sh` 在设备 `/data/local/tmp/`。

---

## 11.50 评估 `mobiaqua/mesa-sgx` 能否替代 MTK 闭源 PVR blob（2026-11-06，本地源码核查）

用户提出用开源 Mesa 替代闭源 GPU 用户态。我直接读了
`https://github.com/mobiaqua/mesa-sgx`（default branch `mesa-22.3-sgx`，
Mesa 22.3 完整 fork，313MB，2024-09 建、2025-09 更新）。

### 11.50.1 它是什么（本地读源码确认）

* 有 `src/gallium/drivers/sgx/`、`sgx_alias/`（**各只有一个 meson.build 占位**，
  内容是 `declare_dependency(compile_args:'-DGALLIUM_SGX')`）和
  `src/gallium/frontends/sgx/`（**有真源码**：`sgx_compat.c` 20KB、
  `sgx_dri.c` 31KB、`sgx_drawable.c` 24KB、`sgx_ext.c` 40KB、`sgx_support.h` 23KB…）。
* `meson_options.txt`：新增 `gallium-sgx-alias`，描述
  "Gallium SGX alias. **This must match the name of the kernel display driver.**"
* commit `9d86c744 (2022-03-21)`：**"Add shim SGX Gallium driver"** —— 自认是 shim。

### 11.50.2 三条硬障碍（源码级证据）

1. **不是纯开源 SGX5 驱动，仍依赖 IMG 闭源库**
   `src/gallium/frontends/sgx/sgx_compat.c`：
   ```c
   #define PVRDRI_SUPPORT_LIB "libpvr_dri_support.so"
   ```
   它 `dlopen` 闭源 `libpvr_dri_support.so`，通过
   `SGXDRISupportInterfaceV0`（`sgx_support.h`，Copyright Imagination Technologies）
   对接。即：**Mesa 的 Gallium/DRI 前端 + IMG 闭源 PVR DRI support 后端**。
   不是"用开源代码替掉 libIMGegl/libsrv_um"。

2. **必须要有 DRM/KMS + libdrm + /dev/dri**
   `frontends/sgx/meson.build`：`libsgx_dep = [dep_libdrm]`；
   `sgx_dri.c` 里 `#include <xf86drm.h>`；`sgx_compat.c` 里
   `#include <drm_fourcc.h>`、`DRM_FORMAT_MOD_INVALID`。
   `gallium-sgx-alias` 要求匹配「内核 display driver」= mainline DRM 驱动。
   **B8000 的 3.4.67 下游内核只有 `pvrsrvkm` misc 设备 + `/dev/graphics/fb0`，
   没有 DRM/KMS、没有 `/dev/dri/renderD*`、没有 GBM。** 这套 Mesa 前端根本无从挂载。

3. **面向 TI OMAP/AM57xx 的嵌入式 Linux，不是 Android/MT6589**
   `mobiaqua` 组织的其它仓库：`igep-x-loader`、`sgx-pvr5-module`、
   `libgbm`(描述 "fork of GBM library for **TI SOCs with SGX 5 series GPUs**")、
   `ti-ducati-fw`、`ti-codecs`、`yocto`/`oe`(OpenEmbedded)、`kmscube` ——
   全是 TI SoC + Yocto/OpenEmbedded + DRM/KMS 的 Linux 桌面/嵌入式栈。
   `android/Android.mk` 是 GlobalLogic/Roman Stratiienko 的**通用 Mesa-for-Android
   构建**（`BOARD_MESA3D_*`、依赖 `libdrm`/meson/LLVM），也是面向有 DRM 的现代设备。

### 11.50.3 与我们的场景对照

| mesa-sgx 需要 | B8000 现状 |
|---|---|
| mainline DRM display driver + `/dev/dri/renderD*` | ❌ 3.4.67 下游 fb0 + pvrsrvkm |
| GBM / libdrm / dmabuf modifier | ❌ 无 |
| 闭源 `libpvr_dri_support.so`（IMG PVR DRI 版） | ❌ 我们只有 `libsrv_um`/`libIMGegl`（Android WSEGL 版，不同接口） |
| Linux DRM/GBM EGL 平台（dri2） | ❌ Android 8.1 用 ANativeWindow + gralloc HAL + HWC |
| TI SGX5 配套内核模块 `sgx-pvr5-module` | ❌ MTK `pvrsrvkm` 是另一套（DDK 1.12 Android 版） |

### 11.50.4 初步结论（等 subagent 交叉验证）

**不能替代**。mesa-sgx 是「给有 DRM/KMS 的 TI Linux 设备用 Mesa 前端接 IMG 闭源
DRI 库」的方案，和「Android 8.1 + MTK 3.4 下游内核 + WSEGL blob」是两个完全不同的
图形栈。要用它等于：给 3.4.67 内核移植整套 DRM/KMS + `sgx-pvr5-module`、
把 fb0/gralloc/HWC 全换成 GBM/DRM、还要拿到 IMG 的 `libpvr_dri_support.so`
（我们手上的闭源库是 WSEGL 版，接口不匹配）—— 工作量远超修现有 WSEGL，且
`libpvr_dri_support.so` 对 MT6589/1.12 DDK 是否存在都未知。

subagent 正在查：Mesa 官方 `powervr` 驱动是否只支持 Rogue、SGX5 有无开源 GLES、
Android EGL 平台要求、以及 mesa-sgx 在 Android 上有没有成功案例
（sessionID `ses_e530607e5ffeRKarlXTVvsvkkA`）。

### 11.50.5 交叉验证（TI 官方文档 + Mesa 官方 docs，2026-11-06）

subagent 被取消，我用 TI 官方 Processor SDK 文档与 Mesa 官方 docs 补齐：

* **TI AM335X Processor SDK «3.7.8 SGX Build Guide»**
  （`https://software-dl.ti.com/processor-sdk-linux/esd/AM335X/09_03_05_02/.../SGX/Build_Guide.html`）
  明确写 SGX 图形栈 = **3 个组件，全部必需**：
  ```
  - The kernel module (KM)          (Open Source, out-of-tree)
  - The GLES 2.0 implementation (UM) (Closed Source, binary release)   ← 闭源！
  - The mesa shim                  (Open Source, out-of-tree)   ← 就是 mesa-sgx
  ```
  "**All 3 of these components are required for GLES support.**"
  Mesa shim 的作用只是「a DRI driver to coordinate the link with the
  **SGX GLES implementation**(闭源 UM)」，编译产物 `sgx_dri.so` 会
  `Loaded libpvr_dri_support.so`（文档里的实际 glmark2 输出），
  `-Dgallium-sgx-alias=` 必须匹配 **DRM display controller**
  （`tilcdc`/`tidss`/`omapdrm`）。内核侧是
  `[drm] Initialized pvr ... for ... on minor 1` + `/dev/dri/renderD*`。
  → **mesa-sgx 从来不是"开源替代闭源 GLES"，它只是给闭源 UM 套了个 Mesa DRI 壳**。
  TI 用的 DDK 是 `1.17@4948957`、kernel 6.1/6.6、DRM/KMS、glibc 2.35、
  Wayland/Weston —— 与 MT6589/3.4.67/Android 8.1 毫无交集。

* **Mesa 官方 `powervr` 驱动**（`https://docs.mesa3d.org/drivers/powervr.html`）：
  是**开源 Vulkan 驱动**，只支持 **Rogue / B-Series**（GX6250 GX6650 GE7800
  GE8300 BXM-4-64，Series 6XT/7XE/8XE/B-Series），
  **不含任何 SGX5 (SGX530/540/544) 型号**。
  `developer.imaginationtech.com` 也写 "for Imagination's **Rogue architecture** GPUs"。
  开源 GLES/PowerVR OpenGL 对 SGX5 **不存在**（SBCwiki："There is no PowerVR OpenGL
  [open driver]"）。即：**SGX5 的开源 GLES 驱动在 Mesa 上游根本没有**，
  只有 mesa-sgx 这种"Mesa 前端 + IMG 闭源 UM"组合。

* `mobiaqua` 组织的 `libgbm` 描述 "fork of GBM library for TI SOCs with SGX 5
  series GPUs"、`sgx-pvr5-module`、`kmscube`、`yocto`/`oe` —— 再次确认是
  TI + DRM/KMS + Yocto Linux，不是 Android。

### 11.50.6 最终结论：**不能替代**

对 B8000-F (Android 8.1 / 3.4.67 下游内核 / MT6589 / SGX544 / 仅有
`pvrsrvkm` misc + fb0 / 无 DRM-KMS-GBM / 无 `/dev/dri`)：

1. mesa-sgx **仍依赖闭源 `libpvr_dri_support.so`（IMG UM DDK）** ——
   我们手上没有这个库，只有 Android WSEGL 版的 `libIMGegl`/`libsrv_um`，
   接口不同（DRI vs ANativeWindow/WSEGL），且 DDK 版本(1.12)、窗口系统都不同。
2. 它要求 **DRM/KMS 内核驱动 + libdrm + GBM + dmabuf**，3.4.67 全没有；
   要移植等于给 3.4 内核重写整套 DRM 显示栈，并把 fb0/gralloc/HWC 全换掉。
3. 它是 **Linux (glibc/Wayland/DRM) 图形栈**，不是 Android 的
   ANativeWindow + gralloc HAL + HWC 栈；Android 8.1 的 EGL/SurfaceFlinger
   不会去加载 `sgx_dri.so`。
4. Mesa 上游**没有 SGX5 的开源 GLES 驱动**（只有 Rogue 的 Vulkan）。
   纯开源 SGX544 GLES 在可预见的未来都不存在。

→ 用 mesa-sgx 替代 MTK blob 的工作量 >> 修现有 WSEGL（§11.45 已判定后者
公开渠道无 Nougat 1.12 blob）。**GPU 在 8.1 上仍以 SwiftShader 为务实基线。**

---

## 11.51 新架构方向：GPU 离屏渲染 + 软件/CPU 显示提交（2026-11-06）

### 11.51.1 思路
把「GPU 光栅化」和「窗口/显示提交」解耦：让 PVR 只做**离屏**渲染
（surfaceless context + FBO / `EGL_ANDROID_image_native_buffer`），
绕开崩溃的 `eglCreateWindowSurface` / WSEGL drawable 路径；最终像素由
CPU/软件写到 gralloc buffer 再提交（或 GPU 直接写 gralloc buffer、CPU 零回读）。

### 11.51.2 驱动能力实测（设备上 `b8000-egltest2`，全部通过）

前置：必须装 **MTK `gralloc.mt6589.so`**（否则 `eglInitialize` 崩在
`libIMGegl+0xdbb3` 的 `[obj+0x108]` 空函数指针 = §11.39 老坑）+ 跑
`b8000-gpu-init`（SrvInit）。补上后离屏全通：

```
eglInitialize / eglGetDisplay                OK
eglCreatePbufferSurface + eglCreateContext    OK
GL_RENDERER = PowerVR SGX 544MP
GL_VERSION = OpenGL ES 2.0 build 1.12@2824438
glClear / eglSwapBuffers / glGetError=0        OK
```

`b8000-egltest2` 扩展探测：
```
EGL_EXTENSIONS 含 EGL_KHR_image / image_base
                EGL_ANDROID_image_native_buffer   ← 关键
                EGL_KHR_surfaceless_context        ← 关键
                EGL_ANDROID_framebuffer_target / EGL_KHR_fence_sync / EGL_IMG_context_priority
eglGetProcAddress("eglCreateImageKHR")           = 有效指针
eglGetProcAddress("glEGLImageTargetTexture2DOES")= 有效指针
eglGetProcAddress("eglCreatePbufferFromClientBuffer")= 有效
eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx) = 1 (EGL_SUCCESS)
GL_RENDERER = PowerVR SGX 544MP   GL_OES_EGL_image = 1
```
（`egltest2` 在 surfaceless 下 glClear 得 `0x506 GL_INVALID_FRAMEBUFFER_OPERATION`
 属正常——没有绑 FBO，不影响扩展能力判定。）

`libIMGegl.so` 导出 `IMGeglCreateImageKHR`；`libEGL_mtk.so` 导出
`eglCreatePbufferFromClientBuffer`。strings 里有
`EGL_ANDROID_image_native_buffer` / `EGL_KHR_surfaceless_context`。

### 11.51.3 结论（驱动层）

**这条架构在能力层面成立**：
* PVR 能建 **surfaceless context**（不碰 `eglCreateWindowSurface`）；
* 能用 `EGL_ANDROID_image_native_buffer` 把 ANativeWindowBuffer(gralloc buffer)
  包成 EGLImage → 绑 FBO/texture → **GPU 直接写 gralloc buffer**；
* gralloc 是 ashmem mmap（CPU 可读写）、MT6589 是 UMA —— GPU 写完 CPU 直接可见，
  **不需要 `glReadPixels` 回读**（避免最慢的一环）。

即：「GPU 光栅化」(PVR) 与「窗口/BufferQueue/显示提交」(AOSP CPU 侧) 可以解耦。
瓶颈不再是 SwiftShader 的软件光栅化，只剩 CPU 侧的合成/blit（相对便宜）。

### 11.51.4 待 subagent 回答的 AOSP 架构问题

`ses_e52fed81cffebPHN9pG4YB8U2z`：8.1 的 HWUI / SF RenderEngine 是否支持
「离屏 GPU 渲染 + CPU 提交」、EGL loader 全局单套驱动下能否 per-process 分流、
能否写一个薄 EGL wrapper（对外 `eglCreateWindowSurface`，内部 pbuffer +
swap 时 CPU memcpy 到 ANativeWindow buffer）对上层透明。

### 11.51.5 收口
设备已恢复干净 SwiftShader 基线（`boot_completed=1`、SF running、
libIMGegl 原版 805a...、`libb8000_gfxshim.so` 已补回）。
探针源码 `device/lenovo/b8000/tools/egltest2.c`、切换/探针脚本
`gpu-probe.sh` 保留。

---

## 11.52 AOSP 架构调研：「GPU 离屏 + 软件显示提交」有现成落地路径（2026-11-06）

subagent 调研 AOSP 8.1 源码（本机树）+ 网络，结论：

### 11.52.1 关键发现：AOSP 8.1 自带「不经 EGLSurface」的 GPU→gralloc buffer 范例

`frameworks/native/services/surfaceflinger/SurfaceFlinger.cpp:4485-4545`
`captureScreenImplLocked` 就是完整范式：
```
getWindowBuffer() (4194-4222): dequeue 裸 ANativeWindowBuffer*
eglCreateImageKHR(dpy, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, buffer, NULL)  (4485)
RenderEngine::BindImageAsFramebuffer → glEGLImageTargetTexture2DOES + FBO  (4496, GLES20RenderEngine.cpp:333-349)
GLES 渲染
eglCreateSyncKHR(EGL_SYNC_NATIVE_FENCE_ANDROID) 同步  (4515-4540)
window->queueBuffer(window, buffer, syncFd)  (4353)
```
源码注释（4502-4505）明说：**"render into our dequeued buffer via an FBO,
which means we didn't have to create an EGLSurface"**。
`eglCreateImageKHR`（`eglApi.cpp:1699-1717`）只是把
`(dpy, EGL_NO_CONTEXT, target, ANativeWindowBuffer*)` **透传给厂商 EGL**，
不建 `egl_surface_t`、不碰 WSEGL drawable → **绕开崩溃路径**。
`EGL_ANDROID_image_native_buffer` 在 `eglApi.cpp:110` 是 CDD mandatory。

### 11.52.2 现状（主显示路径仍硬编码 window surface）
* `DisplayDevice.cpp:144` `eglCreateWindowSurface(display, config, window, NULL)`
  = SF 主显示合成目标；`:368` makeCurrent、`:316` swapBuffers。
* `eglSwapBuffers` → `Surface::queueBuffer` → `FramebufferSurface::onFrameAvailable`
  → `HWComposer_hwc1.cpp:867-875` `setFramebufferTarget()` / `mFbDev->post()`
  → fb0/HWC present（**本来就是 CPU/框架侧提交，无 GPU→CPU 回读**）。
* **没有属性开关**：8.1 全树无 `debug.sf.hw`、无 surfaceless-SF 开关、
  `EGL_KHR_surfaceless_context` 只是 advertised 字符串、无 `RenderEngine` 离屏开关。
  → 必须改代码，但**只是改几个函数**，不需重写 RenderEngine/BufferQueue/HWC。
* `gralloc.default`(`gralloc.cpp:126-131`, `framebuffer.cpp:114-131`) 本来就用
  CPU memcpy 把 buffer 提交到 fb0 —— "软件显示提交"是 AOSP 官方实现。

### 11.52.3 HWUI / EGL loader
* HWUI 常规 UI 帧走 `EglManager.cpp:305` `eglCreateWindowSurface`（PVR 崩溃点），
  但 `OpenGLPipeline`/`OpenGLReadback`/`Texture` 多处已用
  `EGL_NATIVE_BUFFER_ANDROID` + `glReadPixels`（bitmap 上传/截图）。
* EGL loader (`egl.cpp:42 gEGLImpl` 全局、`Loader.cpp:320-450` readdir 取第一个)
  **每进程只能加载一套驱动**，无 per-process 分流原生机制
  （`ro.hardware.egl`/sphal namespace 都不能按进程选驱动）。
  → 现实路线是**统一 PVR + 统一 FBO 渲染路径**（所有进程都不调
  `eglCreateWindowSurface`），或写一个薄 EGL wrapper 对上层透明。

### 11.52.4 glReadPixels 是下策（同款 SGX544 实测）
* Imgtec 论坛（Galaxy S4 / **SGX544MP**）：`glReadPixels` 明显慢；
  StackOverflow 9472222：512² RGBA 回读 **210ms**（BGRA 24ms、memcpy 5ms）；
  Imagination 官方把 `glReadPixels/glFinish` 列为应避免的同步（TBDR flush + stall）。
* → **必须走 EGLImage 直写 gralloc buffer（零回读）**：
  GPU 写进 `ANativeWindowBuffer` 背后的 mmap 内存，`queueBuffer`/`fbPost`
  读同一块物理内存，无 `glReadPixels`、无 GPU→CPU 拷贝。UMA coherent。

### 11.52.5 唯一硬未知（必须先实测）
PVR `eglCreateImageKHR(EGL_NATIVE_BUFFER_ANDROID, ...)` 能否接受
**MTK gralloc 的 `native_handle_t` 布局 + `HW_RENDER|HW_TEXTURE|SW_READ/WRITE_OFTEN` usage**。
`PORTING-PLAN.md` 早把它列为关键点；SGX544 论坛有
`gralloc_device_alloc: Unsupported usage bits` 前科。
→ §11.53 的 `b8000-egltest3` 就是为回答这三点：
 (1) EGLImage 路径是否不触发 WSEGL 崩溃；
 (2) PVR 是否接受 gralloc handle/usage；
 (3) GPU→gralloc 是否零回读 coherent（CPU lock 读到 GPU 写的颜色）。

### 11.52.6 落地路径（若 11.53 通过）
* **路线 A（改动最小）**：统一 PVR 驱动，SF 主合成改复用 `captureScreen` 的
  FBO 模式（改 `DisplayDevice.cpp:144/316/368` + `SurfaceFlinger_hwc1.cpp`），
  应用侧改 `EglManager.cpp:305` 同模式。全进程不碰 window surface。
  HWC1/gralloc2 shim 是项目既定计划（§PORTING-PLAN P3），无需因 PVR 改。
* **路线 B**：自写 `libGLES.so` EGL wrapper，对外 `eglCreateWindowSurface`
  内部 EGLImage+FBO，上层零改动；但要实现 ~60-80 EGL 入口转发，工作量中~大。
* 两条都押注同一个 §11.52.5 的驱动兼容性实测。

---

## 11.53 `b8000-egltest3`：GPU 直写 gralloc buffer 的决定性测试（2026-11-06，待在 TWRP 跑）

### 11.53.1 测试内容（源码 `device/lenovo/b8000/tools/egltest3.cpp`）
1. `new GraphicBuffer(64x64, RGBA_8888, HW_RENDER|HW_TEXTURE|SW_READ_OFTEN|SW_WRITE_OFTEN)`
2. `eglCreateImageKHR(EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, (EGLClientBuffer)anb)`
3. `glEGLImageTargetTexture2DOES` → FBO → `glClear(RED)` → `glFinish()`
4. `GraphicBufferMapper::lock(SW_READ)` 拿 CPU 地址，读 `pixel[0]`
5. **若像素为红色 → GPU 零回读直接写进了 gralloc buffer**（三问全过）：
   (1) EGLImage 路径不触发 WSEGL 崩溃
   (2) PVR 接受 gralloc handle/usage
   (3) GPU→gralloc UMA coherent

### 11.53.2 编译踩坑（已解决）
* `.c` → `.cpp`（用了 `sp<>`/`using namespace android`）
* 8.1 `GraphicBufferMapper::lock` 是 4 参数 `(handle, usage, Rect, void**)`，
  不是 4.4 的 7 参数；需 `#include <ui/Rect.h>`
* 链接需 `libutils`（RefBase），否则 `undefined reference to incStrong/decStrong`
* 产物 `out/target/product/b8000/system/vendor/bin/b8000-egltest3`

### 11.53.3 重要教训：不要在完整系统里切 PVR EGL 驱动
`run-test3.sh` 在运行中的 8.1 系统里切到 PVR EGL（删 SwiftShader + 装
libEGL_mtk）→ SF 崩溃循环 → **USB gadget 掉线、adb + 串口全失联**，
设备从主机消失（需强制关机进 TWRP 恢复）。

**正确做法**：`egltest3` 是独立命令行程序，只依赖
`libEGL/libGLESv2/libui/libgui/libhardware` + gralloc HAL，**不需要 SF**。
应在 **TWRP**（有 adb、有 /system、不启动 SF）里直接跑：
```sh
# TWRP 中
mount -t ext4 /dev/block/mmcblk0p5 /system
# 放好 PVR EGL + MTK gralloc + shim，跑一次 b8000-gpu-init
adb push b8000-egltest3 /data/local/tmp/
adb shell /data/local/tmp/b8000-egltest3
```
这样测试崩了也不会拖垮系统。测完把 EGL 目录还原 SwiftShader 再正常开机。

### 11.53.4 状态
* 设备当前 USB/串口失联，等待强制重启进 TWRP 恢复。
* `b8000-egltest3` 已编译好（20KB），脚本 `run-test3.sh` 在设备 `/data/local/tmp/`。
* 测试通过 → 按 §11.52.6 路线 A 落地；
  测试在 EGLImage/handle/usage 失败 → 方案成本陡增，回 SwiftShader + 优化。

---

## 11.54 TWRP 跑 8.1 动态程序 = 内核/libc 都不同（用户纠正，2026-11-06）

### 教训（重要）
尝试在 **TWRP 里**跑 `b8000-egltest3`（决定 GPU 直写 gralloc buffer 的测试），
用户明确纠正：**"别再 twrp 里试了，内核都不一样"** —— 完全正确：

* TWRP 是 **recovery kernel**，没有 p65(8.1 boot) 内核的
  `pvrsrvkm` / `SrvInit()` init-server / ION / gralloc 内核侧服务。
  就算用户态能链接，`PVRSRVConnect` 也连不上 PVR 设备。
* 表层症状也印证：`b8000-gpu-init` 在 TWRP 报
  `CANNOT LINK EXECUTABLE: cannot locate symbol "stderr"`
  （TWRP libc ≠ 8.1 系统 libc）；`egltest3` 卡死还把 TWRP adbd 拖挂
  （`error: closed`、设备 offline）。
* **结论：8.1 的 PVR 测试只能在正常 8.1 系统里跑**（p65 内核 + 8.1 libc）。

### 正确做法（下一步，不再切全局 EGL）
`egltest3` 是独立命令行程序，不需要 SF。之前在运行的 8.1 里切全局 EGL
（删 SwiftShader 装 libEGL_mtk）→ SF 崩溃循环 → USB 掉线，是错的。
正解：**SF/HWUI 继续 SwiftShader，只让 egltest3 这一个进程用 PVR**：
* 保持 `/system/vendor/lib/egl/` 为 SwiftShader 不动；
* 把 PVR EGL 三件套放 `/data/local/tmp/pvr/`，让 `egltest3` 通过
  `dlopen` 直接加载它们（bypass 系统 EGL loader），或给 egltest3 单独设
  `LD_LIBRARY_PATH`/namespace 使其只解析到 PVR 库；
* 在系统里跑 `b8000-gpu-init`（同一 8.1 内核，`SrvInit` 生效），
  再跑 egltest3。SF 全程不受影响、USB 不掉、不重启。

### 本次 TWRP 恢复记录
`twrp-test3.sh` 曾把 EGL 目录切成 PVR + 删 SwiftShader。重进 TWRP 后
用 `twrp-restore.sh` 恢复：从设备 `/data/local/tmp/ss-backup/` 拷回
SwiftShader 三件套（md5 与 AOSP 产物一致）、删 PVR EGL、补 shim、
清 MTK gralloc/HWC、去 LD_PRELOAD、还原 surfaceflinger ELF。
重启回 8.1 后首次开机 SF 未自动 class_start（init 时序），
手动 `start surfaceflinger` 后稳定（pid 1507、`boot_completed=1`、
GLES=SwiftShader、adb+串口 `acm,ffs` 正常）。

### 当前状态（干净基线，可继续）
```
sys.boot_completed=1   SF pid 1507(running)   GLES=SwiftShader
EGL 目录仅 SwiftShader   gralloc.default.so   无 LD_PRELOAD
libIMGegl.so 原版(805a...)   libb8000_gfxshim.so 在
adb(device) + 串口 正常
```
`b8000-egltest3`（20KB，已编译）待用"进程内 dlopen PVR 库"方式跑。

---

## 11.55 【重大】单进程 PVR 完全可用；最终阻塞换成 `glEGLImageTargetTexture2DOES` 死锁（2026-11-06，本机实测）

> 完整技术细节见 `archive/display-gpu/GPU-REVERSING.md §K`；这里只记结论与和 §11.40/§11.53 的关系。

### 11.55.1 成果（本机实测）
PVR 在 8.1 单进程内可用，**不改 `/vendor/lib/egl`、不动 SF**：
```
eglInitialize OK (EGL 1.4)
eglGetConfigs total=28
eglChooseConfig n=1
eglCreateContext / eglMakeCurrent(surfaceless 与 pbuffer 均可) OK
GL_RENDERER=PowerVR SGX 544MP      GL_OES_EGL_image=1
GraphicBuffer initCheck=0（需 stop gralloc-2-0）
EGLImage 创建成功（直接调 IMGeglCreateImageKHR）
```

### 11.55.2 三个决定性发现（本机实测）
1. `eglInitialize` 崩在 `libIMGegl+0xdbb3` = PVR 拿到 default gralloc，
   `obj->[0x108]` 为 NULL。必须 MTK gralloc（`IMG SGX Graphics HAL`）。
2. **config=0 的根因**：`libIMGegl` 硬编码
   `/system/vendor/lib/egl/libGLESv1_CM_mtk.so` 和 `libGLESv2_mtk.so`；
   系统该目录只有 SwiftShader → GLES 模块加载失败 → 0 config，
   且 `eglGetError=0x3000`（**不报错**）。用 shim 重定向这两个绝对路径 → config 28。
   （这解释了为什么从 dlopen 换系统 loader 仍是 0 config。）
3. `eglCreateImageKHR` 栈溢出 = `libEGL.so` 的 `eglGetProcAddress` wrapper 在 4.4 driver
   下递归（`SIGSEGV addr=sp-8`；`libEGL.so+0xb5fd` 实为 `.rodata` 字符串，unwind 不可信）。
   **绕过：直接 `dlsym(libIMGegl.so,"IMGeglCreateImageKHR")`，`ctx` 传 `EGL_NO_CONTEXT`。**

### 11.55.3 方法（可回退）
两个 `LD_PRELOAD` shim：
- `libb8000_grallocshim.so`（`device/lenovo/b8000/gpu/gralloc_shim.c`）：gralloc → MTK。
- `libb8000_eglloader.so`（`device/lenovo/b8000/gpu/eglloader_shim.c`）：
  `opendir("/vendor/lib/egl")` → PVR 目录；`dlopen` 路径（`/vendor/lib/egl/`、
  `/system/vendor/lib/egl/`、相对名）重定向到 `/data/local/tmp/pvr/`。
- `LD_PRELOAD` 多库**必须冒号分隔**（空格实测不生效）。
- 运行前 `stop gralloc-2-0`，跑完 `start gralloc-2-0`。

### 11.55.4 最终阻塞（本机实测）
`glEGLImageTargetTexture2DOES` **死锁**：
- 主线程 `State: R (running) wchan=0`（用户态忙等），`SWD-3D` worker `futex_wait_queue_me`。
- 已排除 surfaceless / pbuffer、`EGL_IMAGE_PRESERVED_KHR`、`ctx` 参数取值。
- 推测（未证实）：A820 4.4 blob 的「外部 MTK gralloc buffer → GPU 纹理」映射/同步
  与 B8000 kernel PVR 不兼容（同 §11.40.3 的 4.4/8.1 ABI 家族问题）。

### 11.55.5 下一步（按成本）
1. 换 5.x+ 编译的 MT6589 SGX544 blob（窗口/drawable ABI 与 8.1 一致，最可能同时修复）。
2. 或 pbuffer + `glReadPixels`（慢路径），实测帧率。
3. 或逆向 `glEGLImageTargetTexture2DOES` 的 futex 等待点。

### 11.55.6 设备基线（已恢复，本机确认）
`boot_completed=1`、SF running（SwiftShader）、`gralloc-2-0` running、USB `acm,ffs`、
`/vendor/lib/egl` 仅 SwiftShader 三件套、`/vendor/lib/hw` 仅 `gralloc.default.so`。
所有 shim/工具在 `/data/local/tmp`，**未改任何系统文件**。

---

## 11.56 关机充电修复（2026-11-06，主机侧完成；p67 待设备充电后验证）

### 根因
`device/lenovo/b8000/rootdir/init.mt6589.rc` 里已经有
`service charger /charger`（`class charger`），`init.rc` 也有
`on charger: class_start charger`，ramdisk 里有 `/sbin/charger` 二进制。
**但 `charger_res_images`（图片包）没有加入 `PRODUCT_PACKAGES`**，ramdisk 里
没有 `/res/images/charger/`，`healthd_mode_charger.cpp` 加载
`charger/battery_scale` 失败 → charger 能启动但显示黑屏。

### 修复
`device/lenovo/b8000/device.mk`：
```make
PRODUCT_PACKAGES += charger_res_images
```
重新 `make ramdisk` 后，ramdisk 内出现：
```
/res/images/charger/battery_scale.png
/res/images/charger/battery_fail.png
```

### 打包 p67（本机）
用 `twrp/make-mtk-image.sh`（`RAMDISK_NAME=ROOTFS`）+ `zImage-v16` + 新 `ramdisk.img`：
```
boot-b8000-p67.img  5099520 B  md5 d7095c024bb5c2e45481b89897dd802e  SIZE=9960
```
已登记到 `test-v3.sh` 的 `p67)` 分支。

### 触发条件确认（本机解包 4.4 stock boot）
解包 `boot-4.4-backup.img` 的 ramdisk：`init.rc` 同样是
`on charger: class_start charger`，只是 4.4 的服务是 `healthd -n`。
说明 LK 关机充电时确实传 `androidboot.mode=charger`，
8.1 的 `on charger` 会同样触发；缺的只是图片资源。

### 刷写（设备充电后）
```
./test-v3.sh p67
```

---

## 11.57 关机充电进 KPOC（不再“充电就开机”）修复（2026-11-06，本机编译完成，待刷 p68）

### 现象
关机后插充电器，设备自动正常开机，不进入关机充电（KPOC）模式。

### 根因（本机源码确认）
- 内核与 LK 都启用了 `MTK_KERNEL_POWER_OFF_CHARGING=yes`，
  `KERNEL_POWER_OFF_CHARGING_BOOT = 8`。
- LK 在 `g_boot_mode == KERNEL_POWER_OFF_CHARGING_BOOT && 充电器插入` 时进充电模式；
  `g_boot_mode` 来自 RTC 的 `PDN1_KPOC` 标志。
- 内核写该标志的唯一路径是 `arch_reset(cmd=="kpoc")`
  （`mediatek/kernel/kernel/system.c`）。
- **但 8.1 关机走 `RB_POWER_OFF` → `kernel_power_off` → `pm_power_off` =
  `mt_power_off`（`mediatek/platform/mt6589/kernel/core/core.c:23` 注册）。**
  `mt_power_off`（`mediatek/custom/blade10/kernel/core/src/board.c`）
  **只调 `rtc_bbpu_power_down()` 断电，从不写 KPOC 标志。**
- MTK 4.2 是靠用户空间 `shutdown` / `reboot kpoc` 写这个标志；AOSP 8.1 没有。

### 修复
`mediatek/custom/blade10/kernel/core/src/board.c` 的 `mt_power_off()`：
```c
void mt_power_off(void)
{
	printk("mt_power_off\n");
	rtc_mark_kpoc();        /* 新增：断电前写 KPOC */
	/* pull PWRBB low */
	rtc_bbpu_power_down();
	...
}
```
（`board.c` 已 include `<mach/mtk_rtc.h>`，`rtc_mark_kpoc()` 在
`MTK_KERNEL_POWER_OFF_CHARGING` 下为真实函数。）

### 编译与打包（本机）
```
cd $KERNEL
source ./mbldenv.sh
./mk blade10 remake kernel       # 语法: mk <project> <action> [module]
# zImage -> out/target/product/blade10/obj/KERNEL_OBJ/arch/arm/boot/zImage

cd $SRC/lenovo_b6000-8000_kernel_source/twrp
RAMDISK_NAME=ROOTFS ./make-mtk-image.sh <上面的 zImage> \
  $AOSP/out/target/product/b8000/ramdisk.img \
  out/boot-b8000-p68.img
```
p68 = `5117952 B / 9996 sectors`，md5 `425ae94f8a7fc286beb359340743d758`。
（p67 只修充电图片；p68 = KPOC 修复 + 充电图片。）

### 刷写
```
./test-v3.sh p68
```

## 11.58 全局 5 秒延迟：HWC1 + DispSync 根因修复（2026-11-07，本机验证）

> 详细过程/数据/踩坑见 `../display-gpu/GPU-REVERSING.md` §N。

**结论：不是 GPU、不是触摸、不是单个 App。** 四个独立问题叠加：

1. **没有 HWC** → SurfaceFlinger 用 SwiftShader 合成，4 核 100%。
   自写最小 HWC1（`device/lenovo/b8000/hwc/`）后 CPU 占用降到 ~0。
2. **App 没有 AOT**（`/data/dalvik-cache` 空、`cmd package compile` 失败）。
   补 boot image 软链 + `patchoat` 全局镜像 + `-Xnorelocate` 后，
   Settings 冷启动 18s → 5.3s。
3. **HWC1 的 SurfaceFlinger 从不启动 `DispSyncThread`**：
   `SurfaceFlinger_hwc1.cpp` 漏了 `mPrimaryDispSync.init()`（HWC2 版本有）。
   结果所有 App 的 Choreographer 只能按 ~1 Hz 超时跑 → **全局 5 秒**。
   补上后 App vsync 恢复 **p50 16.7ms**。
4. **present fence / `hasSyncFramework`**：HWC 返回 `-1` 且 configstore 报
   true，SF 从不 `enableHardwareVsync()`。用 `sw_sync` 返回真实 retire fence，
   并把 `hasSyncFramework` 强制为 false（`RUNNING_WITHOUT_SYNC_FRAMEWORK=1`）。

另外修了 HWC 的 client 路径（ANR/DimLayer 时黑屏或停在 boot logo）：
`presentClientTarget()` 直接把 client target blit 到 fb，并用
`FB_ACTIVATE_VBL`（`FB_ACTIVATE_NOW` 在 MTK fb 驱动上不翻页）。

**当前状态**：系统可用但动画仍不流畅（通知栏展开 ~6 帧、PVR 回读 42–76ms/帧）；
开机仍有 TelecomService 的一次性 ANR（点 Wait）。设备侧改动已持久化，
构件备份：2026-11-07 的本地快照目录（已删除；内容已由 git 源码与当前镜像取代）。

补充（同一天）：
- **开发者选项**打不开是 `UsbManager` 为 null（没有 `usb` 系统服务）导致
  `DevelopmentSettings` NPE。已加空指针保护；构建时需
  `LOCAL_DEX_PREOPT := false` 才能得到带 `classes.dex` 的完整 APK
  （主机 dex2oat 的 mmap 失败）。详见 `../display-gpu/GPU-REVERSING.md` §N.12。
- **返回键**：`qemu.hw.mainkeys=0` 会让 SystemUI inflate 导航栏时崩溃
  （`libz.so inflate`），已回退为 `1`；返回键方案未实施。
