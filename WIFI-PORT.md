# WiFi（MT6628）移植进度

设备：Lenovo YOGA Tablet 10 B8000，MT8389/MT6589，主板 blade10，WiFi 芯片 **MT6628**（combo：WiFi/BT/FM/GPS）。

## 最终状态（2026-11-14）

**WiFi 全链路已完成并在新编译/新刷入的镜像上验证：**
`wlan0` 自动出现、扫描、连接、DHCP、DNS、外网、状态栏信号格、
连通性 `VALIDATED` 全部正常。

最终 `system.img` md5 `dc6446af92376c28942c239849ef3d3f`。

维护用速查文档见 `device/lenovo/b8000/WIFI.md`。
本文以下章节保留完整的排查过程与踩坑记录；其中早期的
「卡在 -EBUSY / 框架起不来 / 仍卡住」等结论是**历史状态**，
最终修法以第八、九、十节为准。

## 一、结论先说（历史记录）

整条链路分三层。以下表格是**当时的进度**（2026-11-09），
最终状态见文首「最终状态」。

| 层 | 内容 | 状态 |
|---|---|---|
| 1 | 内核 combo/WMT/STP/HIF/WLAN 驱动启动 + 芯片识别 + SDIO 枚举 | ✅ 通 |
| 2 | `/etc/firmware/WMT.cfg` + `WIFI_RAM_CODE_MT6628` → **`wlan0` 出现** | ✅ 通 |
| 3 | 8.1 侧 wpa_supplicant / wifi HAL / 框架 | ✅ 最终已通（见八~十节） |

**当时的中间结果：`wlan0` 已存在，驱动 probe 完整，可 `ip link set up`；
后续的 supplicant/框架/校验/信号问题均已解决。**

## 二、第 1 层：内核侧已经通了

### 2.1 之前为什么「驱动好像在，又好像不在」

`/proc/devices` 里只有 `154 mtk_wcn_detect`，没有 `190 mtk_stp_wmt`、没有 `153 mtk_wmt_WIFI_chrdev`，
`dmesg` 也什么都看不到。查源码后原因有三条，都不是"没编译"：

1. **驱动被编成"库"模式**。`mediatek/kernel/drivers/Makefile:85` 无条件加了
   `-D MTK_WCN_REMOVE_KERNEL_MODULE`，于是 `wmt_dev.c` 走
   `mtk_wcn_combo_common_drv_init()` 导出符号分支，**没有 module_init**，内核启动时不会自己初始化。
2. **必须由用户态触发**。`common_detect/wmt_detect.c` 的 ioctl
   `COMBO_IOCTL_DO_MODULE_INIT` → `do_connectivity_driver_init()` 才把
   HIF-SDIO / WMT / STP / WLAN 全部注册起来。原厂那是 `wmt_loader` 这个专有二进制干的活。
3. **设备节点没人建**。`REMOVE_MK_NODE` 为 0，内核不建 class/device，需要自己 `mknod`。

### 2.2 自己写了个 wmt_loader 替代品

`b8000-work/tools/wmtloader.c`（源码同步在 `device/lenovo/b8000/tools/wmtloader.c`，
编进 `/system/vendor/bin/b8000-wmtloader`）。

正确顺序（少一步都不行）：

```
open("/dev/wmtdetect")
  COMBO_IOCTL_EXT_CHIP_PWR_ON    (GPIO14=PMU_EN, GPIO225=RST)   -> 0
  COMBO_IOCTL_EXT_CHIP_DETECT    (读 BGF_EINT，查 SDIO id)      -> 0
  COMBO_IOCTL_GET_CHIP_ID                                       -> 0x6628
  COMBO_IOCTL_MODULE_CLEANUP     ★ 关键，见下
  COMBO_IOCTL_DO_MODULE_INIT     -> 0（全部成功）
```

**`MODULE_CLEANUP` 是踩出来的关键一步**：`sdio_detect` 模块在 init 时就注册了名为
`mtk_sdio_client` 的 SDIO 驱动；`hif_sdio_init` 之后要注册**同名**驱动，
不先 cleanup 就 `-EBUSY`，然后 WMT 拿不到 hif info，`wmt_core_stp_init` 报
`no hif info`，WiFi 上电直接失败。

### 2.3 两处内核补丁

都在 `mediatek/kernel/drivers/common_detect/drv_init/`：

- `common_drv_init.c`：**STP-UART 的失败不计入** `i_ret`。
  8.1 内核上 `tty_register_ldisc(N_MTKSTP, ...)` 返回 -EBUSY（ldisc 号冲突），
  而 MT6628 走 SDIO，UART STP 根本用不到。原代码把这个失败累加进返回值。
- `conn_drv_init.c`：common 失败时**不再 abort**，继续初始化 WLAN/BT/GPS/FM。
  原代码 `if (tmp_ret) return i_ret;` 会因为一个可选子模块失败而跳过 WiFi。

编译/刷入（照旧）：

```sh
cd ~/source/android_kernel_lenovo_b8000-new
./makeMtk -t -o=TARGET_BUILD_VARIANT=user blade10 n k
python3 ~/source/android-go/b8000-work/scripts/pack-boot.py \
    out/Download/flash/kernel_blade10.bin <ramdisk.img> /tmp/boot.img
# 备份在 b8000-work/backups/boot-6M-20261109-pre-wifi.img (md5 d9a6ca62…)
```

> 注意：boot 分区在 `mmcblk0 + 0x2180000`（**68608 扇区起，12288 扇区 = 6MB**），
> 不是 scatter 里写的 0x2780000。

### 2.4 实测证据

```
$ /system/vendor/bin/b8000-wmtloader -v
  EXT_CHIP_PWR_ON   -> 0
  EXT_CHIP_DETECT   -> 0
  GET_CHIP_ID       -> 0x6628      ← 芯片识别成功
  MODULE_CLEANUP    -> 0
  DO_MODULE_INIT    -> 0           ← 全部初始化成功

$ grep -E "153|190" /proc/devices
153 mtk_wmt_WIFI_chrdev
190 mtk_stp_wmt
```

`/proc/kmsg` 里还能看到 SDIO 真的枚举出来了：

```
ksdioirqd/mmc2 ... hif_sdio_irq ... probed_idx(0)
```

即 **MT6628 挂在 mmc2 上，芯片活着、有中断**。这是很关键的一步——说明硬件链路没问题。

### 2.5 一个坑：irq storm

`DO_MODULE_INIT` 成功、把 `echo 1 > /dev/wmtWifi` 上电后，HIF 客户端还没 probe
完，EINT 一直被芯片拉住，`hif_sdio_irq` 刷屏（3 秒 6 万行），load average 冲到 10。

**目前只能靠重启恢复**（驱动不初始化就没事）。等固件到位、probe 走完应该自然消失；
如果不行，需要在工具里加"失败就 `EXT_CHIP_PWR_OFF`"的收尾。

## 三、第 2 层：从原厂 dump 取固件 → wlan0 出现

### 3.1 dump 的定位过程

`/media/sf_BaiduNetdiskDownload/all1`（3.8GB，full eMMC dump 第一部分，**只读**）：

- 不是从 0 开始的原样 eMMC 镜像：文件开头是 `EMMC_BOOT` 头；
- 但内部布局与 stock scatter 对得上：`ANDROID!` 出现在 0x2780000（boot）、0x2D80000（recovery）；
- system 分区（ext4，`Last mounted on: /system`，UUID `57f8f4bc-abf4-0000-675f-946fc0f9f25b`）
  在 **0x4700000**。

定位方法：先 grep 到 `/etc/firmware` 目录块（0x195D0000 附近）里的 ext4 dirent，
再向前找 ext4 superblock 并校验 `Last mounted on`。

### 3.2 提取（不动原目录）

```sh
sudo dd if=/media/sf_BaiduNetdiskDownload/all1 of=/tmp/sys71.img \
        bs=512 skip=145408 count=2097152          # 1GB
debugfs -R "ls -l /etc/firmware" /tmp/sys71.img
debugfs -R "dump /etc/firmware/WMT.cfg /tmp/fw/WMT.cfg" /tmp/sys71.img
debugfs -R "dump /etc/firmware/WIFI_RAM_CODE_MT6628 /tmp/fw/WIFI_RAM_CODE_MT6628" /tmp/sys71.img
```

原厂 `/etc/firmware` 内容（debugfs 实测）：

```
mt6628_ant_m1.cfg             91
mt6628_patch_e1_hdr.bin    28496
mt6628_patch_e2_0_hdr.bin   5516
mt6628_patch_e2_1_hdr.bin  34076
S_ANDRO_SFL.ini              417
WIFI_RAM_CODE             158784
WIFI_RAM_CODE_E6          159184
WIFI_RAM_CODE_MT6628      157344   ← 要的
WIFI_RAM_CODE_MT6630      235616
WIFI_RAM_CODE_SOC         160368
WMT.cfg                       95   ← 要的
```

`WMT.cfg` 全文只有三行（天线配置映射）：

```
mt6620.defAnt=mt6620_ant_m3.cfg
mt6628.defAnt=mt6628_ant_m1.cfg
mt6630.defAnt=mt6630_ant_m1.cfg
```

### 3.3 安装

```sh
adb shell mount -o rw,remount /system
adb shell mkdir -p /system/etc/firmware
adb push WMT.cfg WIFI_RAM_CODE_MT6628 mt6628_ant_m1.cfg /system/etc/firmware/
adb shell chmod 644 /system/etc/firmware/*
adb shell chcon u:object_r:firmware_file:s0 /system/etc/firmware/*
```

### 3.4 上电

```sh
/system/vendor/bin/b8000-wmtloader           # DO_MODULE_INIT -> 0
mknod /dev/stpwmt c 190 0
mknod /dev/wmtWifi c 153 0
echo 1 > /dev/wmtWifi
```

结果：

```
$ ip -o link show wlan0
7: wlan0: <BROADCAST,MULTICAST,UP> mtu 1500 ...
$ cat /sys/class/net/wlan0/address
00:08:22:9a:aa:fc
```

`/proc/kmsg`：

```
[wlan] wlanProbe: (INIT INFO) MAC address: 00:08:22:9a:aa:fc
[wlan] tx_thread starts running...
```

> 注意 `nvram_read: failed to open!!` —— 缺 `/data/nvram/APCFG/APRDEB/WIFI`，
> 驱动用默认值（MAC 仍正确）。这一条会影响扫描，见第四节。

## 四、第 3 层：supplicant 能跑，但扫描 -EBUSY

### 4.1 先把 wpa_supplicant 编出来

`external/wpa_supplicant_8/Android.mk` 顶层是：

```make
ifneq ($(filter VER_0_8_X VER_2_1_DEVEL,$(WPA_SUPPLICANT_VERSION)),)
include hostapd/Android.mk wpa_supplicant/Android.mk
endif
```

没定义 `WPA_SUPPLICANT_VERSION` 时这些模块**根本不注册**，`m wpa_supplicant`
会报 `unknown target`。所以在 `device/lenovo/b8000/BoardConfig.mk` 加了：

```make
WPA_SUPPLICANT_VERSION := VER_0_8_X
BOARD_WPA_SUPPLICANT_DRIVER := NL80211
BOARD_HOSTAPD_DRIVER := NL80211
WPA_SUPPLICANT_DRIVER := NL80211
WIFI_DRIVER_FW_PATH_PARAM := "/dev/wmtWifi"
```

产物：`/vendor/bin/hw/wpa_supplicant`（1.46MB）、`/vendor/bin/wpa_cli`。

### 4.2 手工跑

```sh
printf "ctrl_interface=/data/local/tmp/wpa_sock\nupdate_config=1\n" > /data/local/tmp/wpa.conf
mkdir -p /data/local/tmp/wpa_sock; chmod 777 /data/local/tmp/wpa_sock
wpa_supplicant -B -i wlan0 -D nl80211 -c /data/local/tmp/wpa.conf
wpa_cli -i wlan0 -p /data/local/tmp/wpa_sock status
```

依赖三个 8.1 设备上没有的库（vendor wifi 部分没编进镜像）：

```
libkeystore-wifi-hidl.so
libkeystore-engine-wifi-hidl.so
android.hardware.wifi.supplicant@1.0.so      ← 1.38MB，adb push 必须分片
```

手工测试时放 `/data/local/tmp/libs/`，用 `LD_LIBRARY_PATH` 指过去。

### 4.3 当前结果

```
$ wpa_cli status
wpa_state=INACTIVE
address=00:08:22:9a:aa:fc

$ wpa_cli scan
OK
$ wpa_cli scan_results
bssid / frequency / signal level / flags / ssid      ← 空

logcat: wlan0: CTRL-EVENT-SCAN-FAILED ret=-16
```

`-16 = EBUSY`，且 `/proc/kmsg` 里**完全没有**扫描相关日志 —— 请求没走到 MTK 驱动的
scan 函数，是 cfg80211 核心层直接返回的（内核里已经有一个悬挂的 `scan_req` 没完成）。

### 4.4 怀疑与下一步

1. **reg domain 为空**：probe 时日志是
   `rlmDomainGetDomainInfo: Domain: map=0, idx=0, code=0x0000`，
   加上 `nvram_read` 失败 —— 没有可用信道表。
   把原厂 `/data/nvram/APCFG/APRDEB/WIFI` 从 dump 的 userdata 里捞出来可能一并解决。
2. 确认 cfg80211 里那个悬挂 scan：加日志看 `rdev->scan_req` 是谁设的。
3. 兜底方案：MTK 的扫描本来走 `SIOCSIWPRIV`（`wlanoidSetScan`），
   可以写一层把 nl80211 scan 转成 priv ioctl 的垫片。

### 4.5 开机自动化（已生效）

`device/lenovo/b8000/rootdir/b8000-wifi.rc` + `b8000-wifi-up.sh`，已装到设备
`/system/etc/init/` 和 `/system/vendor/bin/`。

**两个时序坑（都实测踩过）**：

1. **不能在 `post-fs-data` 跑**。那时 SDIO 主机/客户端没就绪，`DO_MODULE_INIT`
   返回 0 但 hif info 没登记，随后写 `/dev/wmtWifi` 报 `WMT-CORE: no hif info!`，
   `opfunc_func_on: func(3) pwr_on fail`。改成 `on property:sys.boot_completed=1`。
2. **`DO_MODULE_INIT` 之后要等约 8 秒**再上电。HIF 配置由 `mtk_wmtd` 内核线程
   异步落地，紧接着写 `/dev/wmtWifi` 一定失败。
3. **同一次开机里重复跑 wmtloader 会挂死内核**（重复 `DO_MODULE_INIT`）——
   脚本用 `/data/local/tmp/.wmt_inited` 做 sentinel 防重入。

实测（重启后自动）：

```
$ ls /sys/class/net
ifb0 ifb1 ip6tnl0 lo sit0 tunl0 wlan0
$ cat /sys/class/net/wlan0/address
00:08:22:06:62:fc
$ cat /data/local/tmp/wifi-up.log
=== b8000-wifi-up ===
wmtloader rc=0
power on try 1 rc=1
wlan0 up: 00:08:22:06:62:fc
```

> MAC 每次开机会变（没有 NVRAM，驱动用随机值）。有 NVRAM 后才会固定。

### 4.6 扫描为什么卡住（调试记录）

驱动侧证据（`/proc/kmsg`）：

```
[wlan] scnFsmSteps: (SCN STATE) TRANSITION: [0] -> [1]     ← 扫描状态机启动
[wlan] aisFsmScanRequest: (AIS WARN) Scan Request dropped. (state: 2)   ← 后续请求被丢
```

`mtk_cfg80211_scan()` 的实现是：

```c
if (prGlueInfo->prScanRequest != NULL) return -EBUSY;   // 上一次扫描还没完成
rStatus = kalIoctl(prGlueInfo, wlanoidSetBssidListScanExt, ...);
if (rStatus != WLAN_STATUS_SUCCESS) return -EINVAL;
prGlueInfo->prScanRequest = request;                    // 记下，等固件回事件
```

而清除它只发生在 `EVENT_ID_SCAN_DONE`（`nic_rx.c:1900` → `scnEventScanDone` →
`gl_kal.c:1741 cfg80211_scan_done`）或 `wlanStop`（接口 down）。

**实测：扫描期间 SDIO 中断计数完全不变**（`/proc/interrupts` 的 mtk-msdc 三行，
`71/72/74` 数值一动不动），说明固件根本没回 `SCAN_DONE`。
所以第一次扫描之后 `prScanRequest` 永久非空，之后所有 `scan` 都是 -EBUSY。

怀疑固件没收到扫描命令或没有可用信道（`rlmDomainGetDomainInfo: map=0, idx=0,
code=0x0000` + `nvram_read failed`）。下一步要么补 NVRAM，要么在
`scnSendScanReq` 里加上日志看实际信道数。

### 4.7 NVRAM 从 dump 里拿不到

- `NVRAM` 分区（scatter `0xe00000`，14MB）里没有任何 `APCFG`/`wifi` 明文；
- `userdata`（scatter `0x4C500000`）在 dump 里是**加密数据**（不是 ext4，也没有
  f2fs 魔数）。

所以要么另找原厂 `/data/nvram` 备份，要么用别的途径设置国家码/信道表。

## 五、下一步（历史计划，均已完成）

> 以下为 2026-11-09 的计划，保留用于说明当时的判断。
> 实际完成情况见第八、九、十节。

1. **扫描**：补 NVRAM（原厂 `/data/nvram/APCFG/APRDEB/WIFI`）或在驱动里
   `scnSendScanReq` 打印实际信道数，确认是不是空信道表。
2. **连接**：扫描通了之后 `wpa_cli add_network/set_network/enable_network` 连 AP，
   验证 DHCP（`dhcpclient` 也要补进 PRODUCT_PACKAGES）。
3. **框架层（"WiFi 开关打不开"）**：这一层目前完全没有。
   Settings 的开关走 `WifiManager` → `wificond` → `android.hardware.wifi@1.0-service`
   → `libwifi-hal`。设备上连 `wifi@1.0-service` 都没有，所以开关必然是灰的/直接失败。
   需要：
   - 编 `android.hardware.wifi@1.0-service`（AOSP 有 reference 实现）
   - `libwifi-hal`：MTK 4.4 的是专有库，要么从原厂 system 抠 + 做 ABI 适配，
     要么基于 nl80211 自己写一个薄实现
   - `wpa_supplicant` 作为 init service 常驻（现在只是手工/脚本跑）
   - `/data/misc/wifi/wpa_supplicant.conf`、`wifi.interface=wlan0`（device.mk 已有）
4. 修 MAC 固定（NVRAM 或 `wlan0` 的 `addr` 参数）。

## 六、参考

- `github.com/haltia-de/device-lenovo-b8000h`（同型号 Linux 移植，WiFi 可用）
  - `docs/wifi-mt6628.md` — 实战笔记（AKM、MAC、固件路径）
  - `docs/mt6628-vendor-map.md` — MTK 3.4 combo 驱动全函数映射（52KB）
  - `docs/firmware-manifest.md` — 原厂包与各分区 SHA-256

## 七、B 路线：自写 WiFi HAL（进行中）

### 7.1 为什么这条路可行

`frameworks/opt/net/wifi/libwifi_hal/Android.mk` 的机制是：

1. `init_wifi_stub_hal_func_table()` 先把所有 HAL 函数指针填成 stub（返回 NOT_SUPPORTED）；
2. 再调**厂商**的 `init_wifi_vendor_hal_func_table(wifi_hal_fn *fn)`，厂商只覆盖自己支持的项。

所以自写 HAL 只需要实现"框架启动 WiFi 必需"的那几个入口，其余保持 stub 即可。

另外 Android O 里**扫描走 wificond（nl80211），不走 HAL 的 gscan**；
连接走 wpa_supplicant。所以 HAL 的职责其实很窄。

### 7.2 已实现

新增（源码在设备树里）：

```
device/lenovo/b8000/wifi_hal/Android.mk          -> libwifi-hal-b8000 (static)
device/lenovo/b8000/wifi_hal/wifi_hal_b8000.cpp   ~230 行
device/lenovo/b8000/rootdir/manifest.xml          VINTF 声明
device/lenovo/b8000/rootdir/b8000-wifi.rc         开机/服务
device/lenovo/b8000/rootdir/b8000-wifi-up.sh      芯片上电
device/lenovo/b8000/rootdir/b8000-wpa.sh          supplicant 包装（带日志）
device/lenovo/b8000/rootdir/wpa_supplicant.conf
```

覆盖的 HAL 入口：

| 入口 | 说明 |
|---|---|
| `wifi_initialize` / `wifi_cleanup` / `wifi_event_loop` | event loop 必须**阻塞**到 cleanup |
| `wifi_get_supported_feature_set` | 只报 `WIFI_FEATURE_INFRA` |
| `wifi_get_concurrency_matrix` | 单组 INFRA |
| `wifi_get_ifaces` / `wifi_get_iface_name` | 返回 `wlan0` |
| `wifi_get_valid_channels` / `wifi_get_supported_channels` | 2.4G 1..13 |
| `wifi_set_country_code` | 接受但空实现（驱动没有 set_reg） |
| `wifi_get_firmware_version` / `wifi_get_driver_version` | 字符串 |

编译开关：

```make
# device/lenovo/b8000/BoardConfig.mk
BOARD_WLAN_DEVICE := b8000
# frameworks/opt/net/wifi/libwifi_hal/Android.mk 里加了对应分支
```

### 7.3 踩到并修掉的 4 个坑

1. **event loop 立刻返回 → 服务 abort**
   `wifi_legacy_hal.cpp:1274` 会 FATAL：
   "Legacy HAL event loop terminated, but HAL was not stopping"。
   改成条件变量阻塞，`wifi_cleanup` 唤醒。

2. **没有 VINTF manifest → "Vendor HAL not supported"**
   日志：`getTransport: Cannot find entry android.hardware.wifi@1.0::IWifi/default
   in either framework or device manifest`。
   补 `/vendor/manifest.xml`（= /system/vendor/manifest.xml）。

3. **manifest 写法**（两次失败）
   - 同一个 HAL 名不能出现两个 `<hal>`：`Duplicated manifest.hal entry`
   - **每个 major 版本只能写一个 `<version>`**：写 `1.0` + `1.1` 被判
     `'android.hardware.wifi' is not a valid Manifest HAL`
   - 可以用 `out/host/linux-x86/bin/assemble_vintf -i <file> -o /tmp/x` 本地校验

4. **wificond 拿不到 MAC → "No usable interface found"**
   MTK 驱动的 `NL80211_CMD_GET_INTERFACE` 不回 `NL80211_ATTR_MAC`。
   给 `system/connectivity/wificond/net/netlink_utils.cpp` 加了
   `SIOCGIFHWADDR` 兜底。修完后日志出现
   `Got MAC for wlan0 via SIOCGIFHWADDR fallback`，
   wificond 才开始建 scanner。

### 7.4 当前进展

```
WifiVendorHal: Vendor Hal started successfully   ✅
wificond: create scanner for interface with index: 7
wificond: subscribe scan result for interface with index: 7
android.hardware.wifi.supplicant@1.0::ISupplicant/default   ✅ 能注册
```

**卡在最后一步**：framework 通过 `setprop ctl.start wpa_supplicant` 拉起
supplicant 时它立刻退出（`init.svc.wpa_supplicant=stopped`，
`WifiStateMachine: Failed to start supplicant!`），但**手工用同样的命令行跑是成功的**。
已加 `/system/vendor/bin/b8000-wpa.sh` 包装，把 init 启动时的输出写到
`/data/local/tmp/wpa-init.log`，下一步看这个文件就能定位。

> 已知与 `-g@android:wpa_wlan0` 有关：手工带上它会
> `Failed to open Android control socket 'wpa_wlan0'`（init 的 socket 没建出来），
> 已从服务定义里去掉。

### 7.5 最新进展（B 路线）

**重要的正面结论：驱动和固件完全正常。**

- `wlan0` 每次开机自动出现（`b8000-wifi-up.sh` 末尾会 `setprop ctl.start b8000_wpa`）
- 扫描实测**能返回真实 AP 列表**：

```
34:97:f6:a9:91:24  2467  -58  [WPA2-PSK-CCMP]  ASUS
00:03:7f:50:a0:3c  2412  -30  [WPA2-PSK+PSK-SHA256-CCMP]  9343
42:6b:22:5c:39:cb  2412  -52  [WPA2-PSK-CCMP]  HUAWEI-F1A9YX_Wi-Fi5
```

- 内核侧扫描状态机能正常闭合：`scnFsmSteps [0]->[1] -> [0]`
- **4.4 原厂 supplicant 也能跑在 8.1 上**（`b8000-work/blobs/wifi44/`），
  需要额外提供 4.4 的 `libssl/libcrypto/libstdc++`（8.1 的 libssl 是 NDK stub，
  缺 `SSL_ctrl` 等内部符号），否则 `CANNOT LINK EXECUTABLE`

> 这也推翻了之前的判断：早先 `scan` 一律返回 `-EBUSY` 是**残留的
> `prScanRequest`**（接口被别的实例占用后未清），不是驱动不兼容。
> 换一个干净的 supplicant 实例就正常了。

### 7.6 仍卡住的一步：framework 起不来（InitialState 循环）

> **已解决（2026-11-14）**：根因不是 binder，而是 supplicant 服务名
> `b8000_wpa` 不一致 / 服务缺少 `seclabel`，见第 8.x 节。以下保留当时分析。

现象（`dumpsys wifi`）：

```
WifiStateMachine: curState=InitialState
  CMD_START_SUPPLICANT 反复被处理，每次 dest=<null>
Wi-Fi is unknown state
```

排除过程：

| 环节 | 结论 |
|---|---|
| `startHalIfNecessary()` | ✅ 通过（日志 `Vendor Hal started successfully`，且没有 "Failed to start HAL"） |
| `wificond.createClientInterface()` | ✅ 通过（`create scanner` / `subscribe scan result`） |
| `mDeathRecipient.linkToDeath(...)` | ❌ **这里返回 false** |

`StateMachineDeathRecipient.linkToDeath` 只在 `binder.linkToDeath()` 抛
`RemoteException`（对端已死）时返回 false，且**不打任何日志** —— 与观察到的
"create 之后完全静默"一致。

也就是说：wificond 活着（pid 稳定、无重启），但它返回的 `IClientInterface`
binder 被判为"已死"。`createClientInterface` 的实现在
`system/connectivity/wificond/server.cpp:116`，对象进 `client_interfaces_`，
理论上应保活。**这条还没查清**。

### 7.7 两个 init 相关的坑（已绕过）

1. **`service wpa_supplicant` 在 init 里不生效**：`ctl.start wpa_supplicant`
   静默无动作、无 fork、无日志；换成别的名字（`b8000_wpa`）立刻正常。
   已把 `libwifi_system/supplicant_manager.cpp` 的
   `kSupplicantServiceName` / `kSupplicantInitProperty` 改成 `b8000_wpa`。
2. **`-g@android:wpa_wlan0` 必须去掉**：本机 init 没建出 `wpa_wlan0` socket，
   supplicant 会 `Failed to open Android control socket` 直接退出（rc=255）。
   Android O 的框架走 HIDL，不需要这个 socket。

### 7.8 最终闭环：netd 的两件事（2026-11-10）

WiFi 从"能连"到"能上网"之间还差 **DNS**，根因在 netd。

#### (1) 内核 3.4 不支持 uidrange 规则 → 接口进不了 netId

```
E Netd: Error adding IPv4 rule: Invalid argument
E Netd: failed to add interface wlan0 to netId 104
E Netd: interface wlan0 not assigned to any netId
→ DNS 解析一律失败（java.net.UnknownHostException: No address associated with hostname）
```

验证内核确实不支持（不是猜）：

```
$ ip rule add uidrange 0-0 pref 12345 lookup 104
RTNETLINK answers: Invalid argument
$ grep -rn FRA_UID_RANGE kernel/include kernel/net  →  无结果
```

Android 8.1 的 netd 在 `modifyOutputInterfaceRules()` / `addDirectlyConnectedRule()`
里会给规则加 `UID_ROOT` 范围；3.4 的 `fib_rules` 没有 `FRA_UID_RANGE`，整条
`addInterfaceToNetwork` 因此失败。

**修法（userspace，已改 `system/netd/server/RouteController.cpp`）**：
uid 规则遇到 `-EINVAL` 时降级跳过（只影响转发/tethering，不影响普通上网）。

#### (2) 换 binary 必须同时修 SELinux 标签（血的教训）

`cp` 覆盖 `/system/bin/netd` 后标签变成 `u:object_r:system_file:s0`。
init 的 `ComputeContextFromExecutable()` 需要 `security_compute_create()`
得到 transition，普通 `system_file` 没有对应 transition → 返回空 →
init 认为 **"EXEC scon EMPTY -> service disabled"**，直接不启动 netd。

后果：netd 缺失 → system_server 连不上 → **开机卡死在动画**（本次卡了十几分钟）。

```
# 正确的修法（每次替换 daemon 二进制后都要做）
restorecon /system/bin/netd        # 或 chcon u:object_r:netd_exec:s0
ls -Z /system/bin/netd             # 必须是 netd_exec
```

以后凡是替换 `/system/bin/*`、`/system/vendor/bin/*`，都要：
1. `restorecon <path>`
2. `ls -Z` 确认标签是 `<name>_exec`
3. 再重启

#### 验证结果（实测）

```
Wi-Fi is enabled
NetworkAgentInfo [WIFI () - 101] CONNECTED/CONNECTED   extra: "9343"
PROBE_DNS www.google.com 47ms OK 185.45.5.35
PROBE_DNS connectivitycheck.gstatic.com 77ms OK
ip: 192.168.10.187/24
ping www.baidu.com: 2 packets, 0% loss
```

#### 排查工具：/cache/dbg.log

这台设备的 init 打了 `b8000_dbg` 钩子，把 init 内部动作写到 `/cache/dbg.log`
（14MB 滚动）。init 自己的 stdout 和 kmsg 都看不到，但这里能看到：

```
CMD: start netd
EXEC scon EMPTY -> service disabled
EXEC [netd] argv[1] scon=<computed> : [/system/bin/netd]
REAP Service 'netd' (pid 138) ...
```

**以后 init/服务起不来，第一件事就是 `grep -i <svc> /cache/dbg.log`。**

## 八、2026-11-13 回归：重新编译后又不可用

现象：`/sys/class/net` 里没有 `wlan0`，`/proc/devices` 只有 `154 mtk_wcn_detect`，
`init.svc.b8000_wifi` 根本不存在；`/system/etc/firmware` 是空目录；
`hwservicemanager` 报 `Cannot find entry android.hardware.wifi@1.0::IWifi/default`。

三个独立原因，都是"上次是手工 push 的/后来被改掉了"，重建镜像后一起爆发：

1. **固件没进构建**：`WMT.cfg`、`WIFI_RAM_CODE_MT6628`、`mt6628_ant_m1.cfg`
   等原来只手工 push 到 `/system/etc/firmware`，`PRODUCT_COPY_FILES` 里没有。
   重建/重刷 system.img 后目录为空，`request_firmware` 失败，写
   `/dev/wmtWifi` 后 `wlan0` 永远不出现。
   → 已把 8 个文件放进 `device/lenovo/b8000/prebuilt/firmware/` 并加入 device.mk。
2. **supplicant 服务名不一致**：`libwifi_system/supplicant_manager.cpp` 里
   `kSupplicantServiceName = "b8000_wpa"`（wificond 通过它
   `ctl.start`），但 `b8000-wifi.rc` 的服务被改名成了 `wpa_supplicant`，
   `b8000-wifi-up.sh` 也去启动 `wpa_supplicant`。
   结果 `enableSupplicant()` 永远等不到 `init.svc.b8000_wpa=running`，
   返回 false → `WifiStateMachine` 直接落到 `Wi-Fi is unknown state`。
   → 服务名统一回 `b8000_wpa`。
3. **两个服务丢了 `seclabel`**：`b8000_wifi` 和 supplicant 服务在
   11-13 的编辑里被删掉了 `seclabel u:r:shell:s0`。这两个脚本的标签是
   `system_file`/`vendor_file`，没有对应的域转换，
   `ComputeContextFromExecutable()` 返回空 → init 打印
   `EXEC scon EMPTY -> service disabled` 并**静默禁用服务**
   （`setprop ctl.start b8000_wifi` 完全无反应）。→ 已恢复 seclabel。
4. 顺带：`/system/vendor/manifest.xml` 也是手工 push 的，已加入
   `PRODUCT_COPY_FILES`；`b8000-wpa.sh` 在 `/data` 全清时会从
   `/system/etc/wifi/wpa_supplicant.conf` 补一份配置。

**以后凡是 WiFi 相关文件，必须能从 `m systemimage` 的产物里找到，
不允许再依赖手工 push。**

### 8.1 编译与落盘验证（2026-11-14）

主机侧 `dex2oatd` 预编译应用 odex 会因 boot image 固定地址 mmap 失败
（`Failed to mmap at expected address`，`setarch -R` 无效），按既有做法：

```sh
source env.sh && source build/envsetup.sh
lunch aosp_b8000-userdebug
m systemimage -j8 WITH_DEXPREOPT=false
```

产物 `out/target/product/b8000/system.img`（1 GiB，md5
`b6a8fd40e81f3d562b7026f952f447b8`）里已实测包含：

```
/system/etc/firmware/{WMT.cfg,WIFI_RAM_CODE_MT6628,mt6628_ant_m1.cfg,...}
/system/vendor/manifest.xml
/system/etc/init/b8000-wifi.rc   -> service b8000_wifi / b8000_wpa + seclabel
```

刷机（**大文件只用 MTP**；具体规则见 `FLASH-RULES.md`）：

```sh
# 1) 主机用 MTP 把 system.img 传到设备（见 FLASH-RULES.md §2）
# 2) 进 TWRP；system.img 只能在这里写 p5
#    TWRP Advanced → Terminal（root）：
dd if=/data/local/tmp/system.img of=/dev/block/mmcblk0p5 bs=1048576 count=1024
sync
```

> ⚠ 禁止在 Android 运行时（`adb shell` / `su` / rootcmd）写
> `/dev/block/mmcblk0p5`。2026-11-15 在线覆盖 system 导致动态链接器
> 立即崩溃，只能进 TWRP 重刷。

回读 `md5sum /dev/block/mmcblk0p5` 与镜像一致后重启。

**实测结果（重启后，全新镜像自带文件，无任何手工补充）**：

```
ro.build.fingerprint = Lenovo/aosp_b8000/b8000:8.1.0/OC/aa11132250:userdebug/test-keys
wlan0: 00:08:22:20:e7:fd
/proc/devices: 153 mtk_wmt_WIFI_chrdev / 190 mtk_stp_wmt
Wi-Fi is enabled
wpa_state=COMPLETED  ssid=9343  ip=192.168.10.192/24
ping www.baidu.com: 2 packets, 0% loss（DNS 正常）
```

> 刷机经验：写入 `mmcblk0p5` 后运行中的 `/system` 已与磁盘不一致，
> adbd 还能应答 `adb reboot`，但 `adb shell` 可能因动态链接器读到新
> 磁盘而 segfault（rc=139）。dd + sync 完成后直接 `adb reboot`。

## 九、连通性探测地址改为大陆可达（2026-11-14）

上一节刷完镜像后，WiFi 已连接、DHCP/DNS 正常、`ping www.baidu.com` 也通，
但 `dumpsys connectivity` 一直是：

```
Capabilities: ...（没有 VALIDATED）
everValidated{false}  lastValidated{false}
```

根因是 AOSP `NetworkMonitor` 写死的探测地址：

```
https://www.google.com/generate_204
http://connectivitycheck.gstatic.com/generate_204
```

大陆不可达，探测永远失败，系统把 WiFi 判成“无 Internet”。

修法（`frameworks/base/services/core/java/com/android/server/connectivity/NetworkMonitor.java`）：

```java
DEFAULT_HTTPS_URL     = "https://connect.rom.miui.com/generate_204";
DEFAULT_HTTP_URL      = "http://connect.rom.miui.com/generate_204";
DEFAULT_FALLBACK_URL  = "http://wifi.vivo.com.cn/generate_204";
DEFAULT_OTHER_FALLBACK_URLS =
    "http://connectivitycheck.platform.hicloud.com/generate_204,"
  + "http://www.qualcomm.cn/generate_204";
```

四个候选均实测返回 HTTP 204。编译 `m services` 后把
`system/framework/services.jar`（md5 `3ba0e9c7…`）推到设备并删除旧的
`framework/oat/arm/services.*`，重启即可。

实测：

```
NetworkAgentInfo [WIFI () - 100] CONNECTED/CONNECTED
Capabilities: ...&VALIDATED&...
everValidated{true} lastValidated{true}
Score{38}
```

重新打包的 `system.img` md5 = `05992dd9b562807ff2ca5630b6f7cd2e`。

## 十、状态栏 WiFi 信号为空（2026-11-14）

WiFi 连接、上网都正常，但状态栏没有信号格：

```
mWifiInfo ... RSSI: -127, Link speed: -1Mbps
mLastSignalLevel -1
WificondControl: Invalid signal poll result from wificond   （每 3 秒）
wificond: Failed to get NL80211_RATE_INFO_BITRATE32          （每 3 秒）
```

`WificondControl.signalPoll()` 要求 HIDL 返回 3 个 int，而
`ClientInterfaceImpl::SignalPoll()` 因为 `GetStationInfo()` 失败返回 false。

根因：MTK 3.4 驱动的 station info 只有旧版 16 位
`NL80211_RATE_INFO_BITRATE`，没有 `NL80211_RATE_INFO_BITRATE32`；
AOSP `NetlinkUtils::GetStationInfo()` 只认后者，直接 `return false`。

修法（`system/connectivity/wificond/net/netlink_utils.cpp`）：

```cpp
uint32_t tx_bitrate;
if (!tx_bitrate_attr.GetAttributeValue(NL80211_RATE_INFO_BITRATE32,
                                       &tx_bitrate)) {
  uint16_t legacy_tx_bitrate;
  if (tx_bitrate_attr.GetAttributeValue(NL80211_RATE_INFO_BITRATE,
                                        &legacy_tx_bitrate)) {
    tx_bitrate = legacy_tx_bitrate;   // 同为 100kbit/s
  } else {
    tx_bitrate = 0;                   // 保住 RSSI 轮询
  }
}
```

实测（推 `wificond` 到 /system/bin，重启）：

```
mWifiInfo ... RSSI: -21, Link speed: 65Mbps, Frequency: 2412MHz
mLastSignalLevel 4
```

> 注意 `/proc/net/wireless` 的 quality 仍显示 0（MTK 驱动没填），
> 但 nl80211 station info 的 RSSI 是有效的；框架用的是后者。

重新打包的 `system.img` md5 = `dc6446af92376c28942c239849ef3d3f`
（`/system/bin/wificond` = `ec36351080bbd67a764990531d606bda`）。

## 十一、2026-11-14 卡死：MT6628 EINT/SDIO 中断风暴

### 现象

设备“经常卡死”：界面卡顿、触摸无响应、load average 10~17。
adb 还能连，`top` 里最显眼的是：

```
PID   USER  PR  NI  ...  S[%CPU]  TIME+   ARGS
1011  root  -2   0   ...  R 45~90%  3:40    [ksdioirqd/mmc2]
1031  root  20   0   ...  R 13~32%  1:17    [tx_thread]
```

`/proc/interrupts` 的 EINT 行：

```
148:  12132615  0 0 0  -  EINT
```

5 秒增加 4~6 万次（**8k~13k IRQ/s**），而 `wlan0` 的 RX/TX
字节数完全不变 —— 不是网络流量，是纯中断风暴。

### 已排除

| 测试 | 结果 |
|---|---|
| `svc wifi disable`（WiFi 关） | EINT 仍 ~9k/s，风暴不停 |
| `iw dev wlan0 set power_save off` | 已生效，风暴不停（不是 PS） |
| 重启时 WiFi 保持 disabled | EINT 冻结，0 次/s |
| 重启时 WiFi enabled | 开机即开始风暴 |
| `wlan0` 统计 | RX/TX 为 0，无流量 |

### 关键判定

用新增的 `b8000-wmtloader -off`（`COMBO_IOCTL_EXT_CHIP_PWR_OFF`）
给整颗 combo 芯片断电后：

```
148:  12132615 ...   # 5 秒内计数完全不变
ksdioirqd/mmc2 从 top 消失，tx_thread 变 sleeping
```

即 **中断源在 MT6628 芯片侧**，不是 AP、不是 UI、不是 SD 卡。
重启后只要 WiFi 初始化/连接，风暴就会回来。

### 初步根因

MTK 3.4 vendor combo 驱动的 SDIO IRQ 路径：

- `mtk_sdio_interrupt()` 只写 `WHLPCR_INT_EN_CLR` 关闭 WLAN 中断，
  然后 `wake_up` tx_thread；
- tx_thread 读 `WHISR` 后 `nicEnableInterrupt()` 重新打开；
- 芯片仍拉住 EINT 时就会“关→开→立刻再中断”循环。

只有 SDIO function 1（WLAN）被枚举；MT6628 的 func2（STP/BT）
不在 `/sys/bus/sdio/devices`。如果芯片在 func2 或某个未处理事件上
持续拉低 EINT，WLAN 驱动无法清掉它，就会出现这个风暴。

### 临时处置

```sh
svc wifi disable
/system/vendor/bin/b8000-wmtloader -off
```

设备会立刻恢复可用（WiFi 关闭）。注意：下次再用 WiFi 仍可能复现。

### 下一步（需要内核侧）

在 `mtk_sdio_interrupt()` / `nicProcessIST()` 加**限频**日志：
打印 `sdio_writel(WHLPCR_INT_EN_CLR)` 的返回值、`WHISR` 实际值、
以及 `sdio_irq_pending` 对应的是哪个 function。确认是
“WHISR=0 的假中断”还是“func2/未处理事件”，再决定：

1. 在 MMC SDIO IRQ 层对无 handler 的 function 做 mask/ack；
2. 或换用不会被芯片拉住的中断清除序列；
3. 兜底是 watchdog：检测 EINT 速率过高时自动断电 + 重启 WiFi。

## 十二、2026-11-14 卡死修复：EINT 风暴自动降级 polling

### 内核侧实测（已确认）

在 `sdio_irq.c` / `hif_sdio.c` / `mtk6628 sdio.c` 加限频日志后，
风暴现场是：

```
b8000sdio: single_irq func=1 cccr_intx=0x00 ret=0
b8000hif: entry func=1 idx=0 irq_en=1
b8000wlan: entry flag=0x0
b8000wlan: irq clr=0 whisr=0x0 flag=0x0
b8000wlan: ist status=0x0
```

即：

- `CCCR_INTx = 0`：卡上没有任何 function 挂起中断；
- `WHISR = 0`：WLAN 也没有中断状态；
- 但 EINT9（GPIO128，level-low）一直被拉住，
  `ksdioirqd/mmc2` 每 5 秒被唤醒 4~6 万次。

触发点是 **WiFi 连接/扫描之后**，不是单纯上电；与流量无关
（`wlan0` RX/TX 为 0 时也风暴）。已排除：

| 测试 | 结果 |
|---|---|
| `svc wifi disable` | EINT 仍 ~9k/s |
| `iw ... set power_save off` | 无效 |
| 强制 PS=CAM（内核改） | 无效 |
| WMT `-func-off 0/1/2/3` | 无效 |
| 整颗芯片 `EXT_CHIP_PWR_OFF` | **立刻停止** |

### 修法（hybrid：正常走 EINT，风暴时降级 polling）

`kernel/drivers/mmc/core/sdio_irq.c` 的 single-IRQ 快路径：

1. 每次 IRQ 读一次 `SDIO_CCCR_INTx`；
2. 如果连续 100 次 `pending == 0`，判定为假中断风暴；
3. 清掉 `MMC_CAP_SDIO_IRQ` 并调用 `enable_sdio_irq(host, 0)`
   把 EINT9 mask 掉；
4. `sdio_irq_thread` 自动切到 10ms 轮询 `CCCR_INTx`。

正常情况仍走硬件中断；只有芯片进入这种“EINT 拉住但状态为 0”
的异常状态才降级，避免永久牺牲性能。

### 实测（hybrid 内核，WiFi 已连接）

```
EINT: 106（5 秒内不增长，之前是 ~1M/分钟）
ksdioirqd/mmc2: 0% CPU
ping www.baidu.com: 28ms, 0% loss
everValidated{true} lastValidated{true}
adb push 4.7MB over WiFi: 2.2MB/s
```

内核提交：`cd3f45ab208 b8000: fall back to SDIO polling on MT6628 spurious EINT storm`。

### 排查命令

```sh
grep "^148:" /proc/interrupts        # EINT 计数，5 秒不涨即正常
top -n 1 -b | grep -E "ksdio|tx_thread"
dmesg | grep b8000sdio               # 是否触发降级
/system/vendor/bin/b8000-wmtloader -off   # 应急：整芯片断电
```





## 十三、固定 WiFi MAC（2026-11-25）

### 现象

每次开机 `wlan0` 的 MAC 都变，规律是 `00:08:22:xx:xx:xx`。

### 根因

- `/data/nvram/APCFG/APRDEB/WIFI` 不存在；
- `wlanUpdateNetworkAddress()`（`wlan/common/wlan_lib.c`）在
  `kalRetrieveNetworkAddress()` 失败后动态生成：

  ```c
  rMacAddr[0] = 0x00;
  rMacAddr[1] = 0x08;
  rMacAddr[2] = 0x22;
  kalMemCopy(&rMacAddr[3], &u4SysTime, 3);   // jiffies 低 3 字节
  ```

  所以每次开机都不同。

### 关键点：短文件

驱动读 MAC 和读“NVRAM 是否可用”的位置不同：

- `kalRetrieveNetworkAddress()`：只读
  `OFFSET_OF(WIFI_CFG_PARAM_STRUCT, aucMacAddress) = 4` 开始的 6 字节；
- `glLoadNvram()`：先读 offset
  `sizeof(WIFI_CFG_PARAM_STRUCT) - 2 = 510`，成功才设
  `fgNvramAvailable = TRUE`，然后加载国家码/TX power/EFUSE/信道表。

因此给一个 **10 字节文件**（4 字节版本 + 6 字节 MAC）即可：

- MAC 从 offset 4 读到 → `Using host-supplied MAC address`；
- offset 510 读取失败 → `fgNvramAvailable=FALSE`，国家码/TX power/
  信道表继续用驱动默认值，不改变现有 Wi-Fi 行为。

WMT combo 驱动会打印：

```
mt6628_crystal_triming_set: nvram len(10) too short,
    crystalTimging value offset(109)
```

属预期——它回退到默认 crystal trim，和完全没有 NVRAM 时一致。

### 实现：设备端从 eMMC CID 派生

eMMC CID 是每台设备唯一的（本机
`1501004b385530304d04656888908073`），用它派生 MAC：

```sh
H=$(echo -n "$CID" | md5sum | cut -c1-6)   # 6 个 hex 字符
# MAC = 00:08:22:${H[0:2]}:${H[2:4]}:${H[4:6]}
```

- 首次开机脚本：`rootdir/b8000-wifi-mac.sh`，只在文件不存在时
  `mkdir -p /data/nvram/APCFG/APRDEB` 并按上面的规则生成 10 字节文件；
- CID 为空/非 hex/全 0/全 f 时退回 `/dev/urandom` 取 3 字节；
- 全 0 后缀会改成 `...:00:00:01`，避免异常 MAC；
- init 服务：`rootdir/b8000-wifi-mac.rc`，
  `class core` + `oneshot` + `seclabel u:r:init:s0`，
  `on post-fs-data` 启动；
- `device.mk` 把 rc/脚本复制进 `/system`。

不同设备的 CID 不同，生成的 MAC 也不同；同一设备即使恢复出厂设置
（`/data` 被清空）也会从同一个 CID 重新生成同一个 MAC。

WLAN probe 在开机约 60 秒后（WMT 初始化完成）才执行，
`post-fs-data` 早已把文件准备好。

### 验证

```
init.svc.b8000_wifi_mac = stopped          # oneshot 完成
/data/nvram/APCFG/APRDEB/WIFI:
  00 00 00 00 00 08 22 77 bd 18            # 10 字节
ip link show wlan0
  link/ether 00:08:22:77:bd:18
```

本机 CID `1501004b...8073` → md5 前 6 位 `77bd18`；连续重启 MAC 不变。

连续两次重启 MAC 均保持 `00:08:22:77:bd:18`。

同一设备删掉 `/data/nvram/APCFG/APRDEB/WIFI` 后重启会按同一 CID
重新派生（值不变）。确实需要换值时，可手工在 `/data` 写入 10 字节
文件，或临时修改脚本里的派生规则。
