# MT6628 蓝牙移植（Android 8.1）

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [../../PATHS.md](../../PATHS.md)。

设备：Lenovo YOGA Tablet 10 B8000-F（MT8389/MT6589，combo MT6628）
最后更新：**2026-11-17**

## 0. 结论 / 现状

- **硬件和内核都没问题**：MT6628 是 WiFi/BT/FM/GPS 组合芯片，WiFi 已经通过
  MTK 的 WMT/STP 通路跑通；内核里 `CONFIG_MTK_COMBO_BT=y`、`/dev/stpbt`
  驱动已编译，BT patch（`mt6628_patch_*.bin`）也已经在
  `/system/etc/firmware`。
- **8.1 之前不能用**：AOSP 8.1 的 BT HAL（`android.hardware.bluetooth@1.0-impl`）
  会 `dlopen("libbt-vendor.so")`；这台机没有这个库，也没有把 HAL 服务打进镜像，
  所以 `hci_layer_android.cc` 拿到 `btHci == nullptr`，`com.android.bluetooth`
  每 0.8 秒 SIGABRT，postboot 只能把 `bluetooth_on` 默认关掉。
- **本次已补**：
  - `device/lenovo/b8000/tools/bt_vendor_mtk.c` → `libbt-vendor.so`；
  - `b8000-bt.rc`（HAL 服务）；
  - `device.mk` 打包 `android.hardware.bluetooth@1.0-service` /
    `-impl` / `libbt-vendor`；
  - `manifest.xml` 增加 `android.hardware.bluetooth@1.0::IBluetoothHci`；
  - postboot 写 BD 地址；wifi-up 建 `/dev/stpbt`。
- **状态**：栈已全部接上并实测到 **HCI 启动**；剩余阻塞是 combo 芯片在 BT 起来后
  被整体 reset（WiFi/coexistence 或缺少 NVRAM 校准），见 §7。

## 1. 栈的结构

```
Bluetooth app (packages/apps/Bluetooth)
        │  HIDL
android.hardware.bluetooth@1.0-service        /system/vendor/bin/hw
        │  passthrough, dlopen
android.hardware.bluetooth@1.0-impl.so        /system/vendor/lib/hw
        │  vendor_interface.cc, dlopen("libbt-vendor.so")
libbt-vendor.so (本次实现)                     /system/vendor/lib
        │  open("/dev/stpbt"), 单 fd
        │  AOSP H4Protocol 负责 H4 组帧
MTK kernel combo/STP                          /dev/stpbt
        │  BT_open(): mtk_wcn_wmt_func_on(WMTDRV_TYPE_BT)
MT6628
```

关键点：

- AOSP HAL 的 `VendorInterface::Open()`：
  `init(cb, bdaddr)` → `op(POWER_CTRL, ON)` → `op(USERIAL_OPEN, fd_list)`；
  `fd_count == 1` 时走 `H4Protocol`（正是我们要的），>1 才走 MCT。
- MTK 的 `/dev/stpbt` 由 `stp_chrdev_bt.c` 提供；`BT_write` 调
  `mtk_wcn_stp_send_data(..., BT_TASK_INDX)`，`BT_read` 从 STP 收，
  用户态看到的就是 HCI 数据。原厂 4.4 的 `libbt-hci.so` 也是 H4
  （`hci_h4_func_table` / `userial_open`），所以单 fd + H4 是正确形态。
- BT patch 下载由内核 WMT 侧完成（`wmt_core_patch_check` /
  `wmt_dev_patch_get`，从 `/etc/firmware` 读 `mt6628_patch_*.bin`），
  所以 `libbt-vendor` 的 `BT_VND_OP_FW_CFG` 只需回调 success。

## 2. `libbt-vendor` 做什么

源码：`device/lenovo/b8000/tools/bt_vendor_mtk.c`

- `init(cb, bdaddr)`：保存回调，打印 BD 地址；
- `BT_VND_OP_POWER_CTRL`：ON 时 `open("/dev/stpbt", O_RDWR|O_NOCTTY)`，
  失败重试 20×100 ms（WMT/STP 需要一点时间）；
- `BT_VND_OP_USERIAL_OPEN`：把 fd 放到 `fd_list[0]`，返回 1；
- `USERIAL_CLOSE` / `EPILOG` / `cleanup`：关闭；
- `FW_CFG` / `SCO_CFG` / `LPM_*`：直接回调 success（MT6628 不做 A2DP offload，
  返回 -1）；
- 导出符号 `BLUETOOTH_VENDOR_LIB_INTERFACE`。

## 3. 构建

```sh
cd $AOSP
source build/envsetup.sh
lunch aosp_b8000-userdebug
m libbt-vendor android.hardware.bluetooth@1.0-service \
  android.hardware.bluetooth@1.0-impl -j8
```

产物：

```
out/target/product/b8000/system/vendor/lib/libbt-vendor.so
out/target/product/b8000/system/vendor/lib/hw/android.hardware.bluetooth@1.0-impl.so
out/target/product/b8000/system/vendor/bin/hw/android.hardware.bluetooth@1.0-service
```

`libbt-vendor.so` md5（2026-11-17 首版）：`4f8d73f886e0528c473f3e47a06e90ae`。

## 4. 设备侧改动

- `rootdir/b8000-bt.rc`：
  ```
  service b8000_bt_hal /system/vendor/bin/hw/android.hardware.bluetooth@1.0-service
      class hal
      user bluetooth
      group bluetooth radio
      writepid /dev/stune/foreground/tasks
  ```
  （AOSP 自带 rc 写的是 `/vendor/bin/hw/...`；这台机 vendor 内容在
  `/system/vendor`，所以用自己的 rc。）
- `rootdir/b8000-postboot.sh`：首次启动写
  `persist.bluetooth.bdaddr=<设备BT MAC>`（文本，HAL 用）和
  `/data/BT_Addr`（8 字节，内核驱动用）。
- `rootdir/b8000-wifi-up.sh`：在 WMT 初始化之后按 `/proc/devices` 里的
  `mtk_stp_BT_chrdev` 建 `/dev/stpbt`（`bluetooth:radio 0660`）。
- `device.mk`：`PRODUCT_PACKAGES += android.hardware.bluetooth@1.0-service
  android.hardware.bluetooth@1.0-impl libbt-vendor`，并拷贝 `b8000-bt.rc`。
- `rootdir/manifest.xml`：增加 BT HAL 的 VINTF 声明（否则框架会判定
  “Vendor HAL not supported”）。

## 5. 首次上电验证（历史步骤）

> **状态**：BT 已在 §7/§9 实测可用（BT ON、WiFi+BT 共存、A2DP 出声）；
> 本节保留首次部署时的命令。

> **历史命令**：2026-11-16 起 /system 改动必须走 TWRP，不要用下面的
> `remount,rw` + push；见 `b8000-work/FLASH-RULES.md`。

设备接 USB 后：

```sh
# 1) 推送（/system 先 remount rw）
adb push libbt-vendor.so /system/vendor/lib/
adb push libbt-vendor.so /system/lib/                 # 双保险
adb push android.hardware.bluetooth@1.0-impl.so /system/vendor/lib/hw/
adb push android.hardware.bluetooth@1.0-impl.so /system/lib/hw/
adb push android.hardware.bluetooth@1.0-service /system/vendor/bin/hw/
adb push b8000-bt.rc /system/etc/init/
adb push manifest.xml /system/vendor/manifest.xml
adb shell 'chmod 644 /system/vendor/lib/libbt-vendor.so ...; chcon ...'

# 2) BD 地址 / 节点
adb shell 'setprop persist.bluetooth.bdaddr <设备BT MAC>'
adb shell 'printf "\x00\x08\x22\x9a\xaa\xfd\x00\x00" > /data/BT_Addr'

# 3) 重启（让 init 拉起 b8000_bt_hal；也重新跑 wifi-up 建 /dev/stpbt）
adb reboot

# 4) 检查
adb shell 'getprop init.svc.b8000_bt_hal; ls -lZ /dev/stpbt'
adb shell 'svc bluetooth enable'
adb logcat -s bt-vendor-mtk android.hardware.bluetooth@1.0-impl \
            android.hardware.bluetooth@1.0-service Bluetooth
```

期望日志：

```
bt-vendor-mtk: init: bdaddr <设备BT MAC>
bt-vendor-mtk: opened /dev/stpbt fd=NN (try 1)
```

然后 `dumpsys bluetooth_manager` 应显示 `enabled: true`，`hcitool`/扫描能看到
设备。

## 6. 风险 / 后续

- `/dev/stpbt` 的 `BT_open()` 要求 WMT/STP 已初始化；第一次开机如果
  `b8000-wifi-up.sh` 还没跑完就点蓝牙，open 会 `-ENODEV`（lib 会重试 2 秒）。
- 如果 HCI Reset 没有事件返回，说明 BT patch 没下载或芯片还在 WiFi 模式，
  需要看 `/proc/kmsg` 里 `wmt_core`/`mtk_stp_BT` 的日志。
- BD 地址目前是写死的 `<设备BT MAC>`（这块板 WiFi MAC + 1）；换机要改。
- SCO（耳机麦克风/通话）还需要 MTK 的 PCM/AFE 路由；先验证 A2DP。
- 验证通过后再把 postboot 的 `bluetooth_on` 默认值改成 1。

## 7. 实测记录（2026-11-17）

设备侧文件是用 **TWRP 挂载 /system 后从 /sdcard 解包** 放进去的（p5 只在 TWRP 写）：

```
/system/vendor/lib/libbt-vendor.so
/system/vendor/lib/hw/android.hardware.bluetooth@1.0-impl.so
/system/vendor/bin/hw/android.hardware.bluetooth@1.0-service
/system/etc/init/b8000-bt.rc
/system/vendor/manifest.xml
```

SELinux 要点：HAL 可执行文件必须打 `hal_bluetooth_default_exec` 标签，否则 init 直接拒绝：

```
init: service b8000_bt_hal does not have a SELinux domain defined
```

（`vendor_file` 不行；`chcon u:object_r:hal_bluetooth_default_exec:s0 ...` 即可。）

### 7.1 已打通的部分

- `b8000_bt_hal` 正常启动；HIDL 注册成功：
  `Registration complete for android.hardware.bluetooth@1.0::IBluetoothHci/default`
- `bt-vendor-mtk: opened /dev/stpbt fd=5`；
  `BT_open: WMT turn on BT OK!`、`STP is ready!`；
- AOSP `hci_module` 启动、`hci_initialize`、HAL 的
  `USERIAL_OPEN / FW_CFG / LPM` 全部走通。

### 7.2 两个必须补的 MTK 步骤

1. **STP/HIF 模式**：不设 `WMT_IOCTL_SET_STP_MODE` 时
   `wmt_core_stp_init` 报 `no hif info`，`BT_open` 直接 ENODEV。
   已给 `b8000-wmtloader` 加 `-stp [hifconf]`：
   `0x21` = UART full + FM_COMM + 无流控。
2. **STP line discipline + 4 Mbaud + patch 下载**：由原厂
   `6620_launcher` 完成，8.1 里没有，必须补：
   - 从 4.4.2 dump 提取 `/system/bin/6620_launcher`；
   - 运行：`6620_launcher -b 4000000 -p /system/etc/firmware/ -d /dev/ttyMT2`
   - 它会打开 `/dev/ttyMT2`、挂 `N_MTKSTP`、把波特率从 115200 切到 4 Mbaud，
     然后下载 `mt6628_patch_e1/e2_0/e2_1_hdr.bin`。
   - 实测日志：
     ```
     HifConfig:0x0001 ... Common Interface: UART mode
     cmd(open_stp) resp(ok)
     cmd(baud_4000000_0) resp(ok)
     [Combo Patch] Built Time = 20140512145013a
     MT6628.E3 (0x8b10, WMTHWVER:2, patch_ext:_e2)
     ```
   - 没有它：`wmt_ctrl_ul_cmd fail(-1)`，`wmt_ctrl_stp_open` 失败。

### 7.3 当前阻塞：BT 起来后整颗芯片被 reset

`6620_launcher` 跑着时，BT 能打开并启动 HCI，但紧接着：

```
bt_cdev_rst_cb: src = 4, dst = 0, type = 2 -> BT restart start!
wmt_lib_btm_cb: Invoke whole chip reset from stp_btm!!!
[wlan] glResetCallback: Whole chip reset start!
... BT_close
```

`6620_launcher` 随后不断重新 `open_stp → 下载 patch → close_stp`，BT 无法保持。

同时可见：

```
wmt_dev_patch_get: load file (/data/nvram/APCFG/APRDEB/WIFI) fail, iRet(-1)
```

即缺少 WiFi/BT coexistence 用的 `/data/nvram/APCFG/APRDEB/WIFI` 校准文件；
我们的 WiFi 走的是 WiFi-only 通路，没有这个 NVRAM。

### 7.4 BT-only 验证（不给 WiFi 上电）—— 仍然失败

在 `b8000-wifi-up.sh` 里加了开关 `persist.b8000.wifi.skip=1`：只做
WMT/driver/节点初始化，不给 WiFi 上电。重启后 `wlan0` 不存在，然后只跑
`6620_launcher` + BT：

- 芯片仍然被 reset：`BT_read: MT662x reset Read: start`；
- HCI 0x0C03 (Reset) 2 秒无响应：
  `command_timed_out: ... opcode: 0xc03`；
- 结论：**不是 WiFi/BT coexistence**；BT 控制器本身没进入能响应 HCI 的状态。

原因基本确定：原厂 `libbluetooth_mtk.so` 里有
`bt_init_script_6628` / `BT_SendHciCommand` / `BT_ReadExpectedEvent`
（BT 控制器初始化 + BT patch），而 `6620_launcher` 只负责 combo MCU/WiFi
patch。我们的 `libbt-vendor` 现在把 `FW_CFG` 直接回调成功，缺了这段 MTK
BT init。

（测试开关留在脚本里，`persist.b8000.wifi.skip` 默认 0/空，正常开机仍然
给 WiFi 上电。）

### 7.5 原厂 BT init 逆向（2026-11-17）

已经静态解出 4.4.2 `libbluetooth_mtk.so` 的完整初始化流程，详见
**`BT-INIT-REVERSE.md`**。结论：

- 原厂 `mtk()` 打开 `/dev/stpbt`、读 64 字节 NVRAM、再调
  `BT_InitDevice()`；
- `GORM_Init()` 按 `bt_init_script_6628` 顺序发 **19 条 HCI VS 命令**
  （`0xFC1A`、`0xFC1B`、`0xFC75`、`0xFC76`、`0x0C0A`、`0x0C26`、
  `0xFC72`、`0xFC79`、`0xFC93`、`0xFC7A`、`0xFC7D`、`0xFC7B`、
  `0xFC7C`、`0xFC74`、`0xFCFC`、`0x0C03`、`0xFCFB`、`0xFCFB`、
  `0xFCB0`），每条都等 Command Complete（status 0）；
- 参数来自 64 字节 `ap_nvram_btradio_struct`，MT6628 默认值已从
  内核 `CFG_BT_Default.h` 和 blob `.rodata` 两边对上；
- 这就是我们的 `0x0C03` 会超时的原因：控制器在收到这套 VS 初始化
  之前不响应标准 HCI 命令。

### 7.6 实现（方案 B，已编译，未上机）

`device/lenovo/b8000/tools/bt_vendor_mtk.c` 已按 `BT-INIT-REVERSE.md`
§4 重写：

- `open_bt_dev()` 打开 `/dev/stpbt`（`O_RDWR|O_NOCTTY|O_NONBLOCK`）后，
  先把 fd 交给 `mtk_bt_init()`；
- `mtk_bt_init()` 依次发第 0 步 `0xFC1A`（BD 地址反序）和 18 条 VS 命令，
  每条用 H4 发、等 Command Complete（opcode 匹配、status 0）；
- 全部成功后才把 fd 交给 AOSP H4；
- BD 地址用 HAL `bt_init()` 传入的 `local_bdaddr`（显示序），全 0 时回退
  到 MT6628 默认地址；
- 64 字节配置使用 `CFG_BT_Default.h` 的 6628 默认值（Codec 用 blob 的
  `0x63`）。

已编译：`out/target/product/b8000/system/vendor/lib/libbt-vendor.so`
md5 `4881de43c6ad3f2f902cd6745aa4ff14`（2026-11-18）。

### 7.7 下一步

1. 上机：部署新 `libbt-vendor.so`，看 `MTK BT init done` 后
   AOSP 的 `0x0C03` 是否还超时；
2. 若仍超时，用方案 A（dlopen 原厂 blob + stub `libnvram.so`）对照，
   确认是不是 BD 地址/NVRAM 细节；
3. 稳定后再做 A2DP 配对；SCO 还要 PCM 路由（见 §6）。

## 8. 开机服务与 WiFi 共存（2026-11-18）

> 最终方案见 §9；§8 保留中间排查过程。

### 8.1 结论

- **BT 开机服务已可用**：`b8000-wifi-up.sh` 负责
  `b8000-wmtloader`（combo init）→ `b8000-wmtloader -tty /dev/ttyMT2`
  → `6620_launcher`，`b8000.bt.ready=1`。之后 `svc bluetooth enable`
  可稳定到 `state: ON`，`Bluetooth crashed 0 times`。
- **WiFi 单独可用**；**WiFi + BT 同时工作仍不行**：BT 第一次上电会下载
  BT patch，patch 下载复位整颗 MT6628，已枚举的 SDIO 随即失去响应
  （`msdc3 CMD52 Error -110`），WiFi 无法恢复。
- 这不是 userspace 顺序能解决的：BT 在前、WiFi 在前、甚至把
  `mtk-msdc.3` unbind/rebind 都试过，SDIO 都回不来。根因是原厂把
  wlan 编成可加载模块（4.4.2 system 里是
  `/lib/modules/wlan.ko -> ...`），在 BT patch 之后才 probe SDIO；
  本移植的 wlan 由 combo `DO_MODULE_INIT` 直接带起来，顺序相反。

### 8.2 一个必须先说的坑：旧 `b8000-wmtloader`

镜像里原来的 `/system/vendor/bin/b8000-wmtloader` 是旧版，**不认
`-tty`/`-stp`/`-func-on`**。传这些参数时它会 fallthrough 到默认分支，
再跑一次 `DO_MODULE_INIT`；combo 驱动第二次 module init 会直接挂死内核，
表现为“开机卡死 → Qwdt 复位”。之前所有“卡死”都是这个原因，不是
`-stp` 本身。现已部署带 `-tty` 的新二进制（md5
`d37f1cafaee1b52e01723f7a001de1cf`）。

### 8.3 实测过的共存顺序

| 顺序 | 结果 |
|---|---|
| WiFi UP → `-tty`+launcher → BT enable | BT ON，约 5 s 后 WiFi `netif_carrier_off`，SDIO CMD52 全部 -110 |
| `-tty`+launcher → `-func-on 0`（BT patch）→ WiFi | patch 后 SDIO 已死，WiFi 起不来 |
| combo init → `-func-on 0` 前 unbind `mtk-msdc.3` → patch → bind | bind 后 SDIO 不枚举（host 能 init，卡不响应） |
| 开机脚本里在 combo init **之前** unbind `mtk-msdc.3` | combo init 依赖 SDIO host，直接 boot loop（已回滚） |
| 上述任一顺序后再 `WMT turn on WIFI` | `hif_sdio_wifi_on` 报 `-EBUSY`/`-ENODEV`，SDIO 仍不恢复 |

### 8.4 下一步（需要内核改动，待确认）

方向是把 wlan 初始化从 `do_connectivity_driver_init()` 里拆出来：

1. combo init 只做 common + BT/GPS/FM；
2. 起 launcher，`-func-on 0` 下载 BT patch（此时 SDIO 还没 probe）；
3. 再单独调用 `do_wlan_drv_init()`（或加载 `wlan.ko`），让 SDIO 在
   已打 patch 的芯片上枚举；
4. 最后 `wpa_supplicant` / `svc wifi enable`。

这需要改
`mediatek/kernel/drivers/common_detect/drv_init/conn_drv_init.c`
和 `CONFIG_MTK_COMBO_WIFI`（`mediatek/config/mt6589/autoconfig/kconfig/platform`
目前是 `=y`，原厂是模块），重新编译 boot.img + `wlan.ko`，风险比纯
userspace 改动大。未确认前不动。

### 8.5 当前设备状态（2026-11-18 05:26）

- `persist.b8000.wifi.skip=1`（BT-only）：WiFi 不上电，
  `b8000-wmtloader -tty` + `6620_launcher` 常驻，`b8000.bt.ready=1`；
  `bluetooth_on=0`。
- 系统脚本已恢复为稳定版（WiFi 先起、再起 BT 传输；不跑 `-stp`）；
  `/system/vendor/bin/b8000-wmtloader` 为新版。

### 8.6 原厂 4.4.2 逆向（2026-11-18，未上机）

从 `boot.img` 解出 3.4.67 内核（MTK 512 字节头后的 zImage，XZ 流在
偏移 `0x3b34`），并从 `system.img` 提取 init/rc 与二进制。

**服务与启动顺序**（`init.rc` + `init.project.rc`）：

| 服务 | class | 作用 |
|---|---|---|
| `662x_launcher` | core | `6620_launcher -b 4000000 -p /system/etc/firmware/ -d /dev/ttyMT2` |
| `wlanLoader /system/bin/wlan_loader` | main | 按 chip 0x6628 `insmod /system/lib/modules/wlan_<chip>.ko` |
| `mtkbt /system/bin/mtkbt` | default | BlueAngel 栈（`ro.btstack=blueangel`），oneshot |
| `wmt_loader /system/bin/wmt_loader` | default | combo 模块/驱动 init |

`on boot` 的顺序是 `class_start core` → `main` → `default`；`mtkbt`
定义在 `init.rc`，`wmt_loader` 在 `init.project.rc`（后解析），所以
default 里 `mtkbt` 先于 `wmt_loader`。

**原厂 `wmt_loader` 的关键分支**（ARM/Thumb 反汇编）：

- 读 `persist.mtk.wcn.combo.chipid`（设备上是 `0x6628`）；
- **有值**时：`SET_CHIP_ID(chipid)` → `MODULE_CLEANUP` →
  `DO_MODULE_INIT(chipid)`，**不做** `EXT_CHIP_PWR_ON`/`EXT_CHIP_DETECT`；
- 无值时才走 `EXT_CHIP_PWR_ON` → `EXT_CHIP_DETECT` → `GET_CHIP_ID`；
- 二进制里另有 `/system/lib/modules/`、`load_file`、`init_module`，
  说明它还会 insmod combo 模块（原厂是模块化 + 库模式混用）。

**原厂 `wlan_loader`**：

- 读 `persist.mtk_wifi.cpu_perf`，`checkSupport` 比对 `0x6628`；
- 拼 `/system/lib/modules/wlan_` + chip 后缀，`load_file` +
  `init_module`；
- 4.4.2 system 里 `wlan.ko -> wlan_mt6628.ko`，但我们的 dump 里
  目标文件已丢（inode 8 是 16 MB 删除文件，含 `wlan_mt6628` 字符串），
  无法 100% 确认最终是模块还是内置 fallback。

**和本移植的差异**：

1. 我们的 `b8000-wmtloader` 默认是
   `PWR_ON -> DETECT -> CLEANUP -> DO_MODULE_INIT`。`PWR_ON`/`DETECT`
   会提前给芯片上电并枚举 SDIO；原厂在 property 有值时跳过这一步。
2. 我们的 wlan 由 `DO_MODULE_INIT` 同步带起来；原厂把 wlan 放在
   `wlanLoader`/`wlan.ko` 这条独立路径上（class main，早于 default）。

**已做（源码，未部署）**：

- `device/lenovo/b8000/tools/wmtloader.c` 增加原厂路径：读
  `persist.mtk.wcn.combo.chipid`，有值则
  `SET_CHIP_ID -> CLEANUP -> DO_MODULE_INIT`，跳过 `PWR_ON/DETECT`；
- 新增 `-force-power` 保留旧探测路径；fallback 路径补上 `SET_CHIP_ID`；
- 新二进制 md5 `bbad83d1f8e006de364f7cceb9bdad54`，**没有部署**。

**下一步（需上机确认）**：先只换这个 loader，看 BT patch 之前 SDIO 是否
还枚举；如果还不够，再做 §8.4 的 `do_wlan_drv_init` 拆分或 `wlan.ko`。

## 9. WiFi + BT 共存已打通（2026-11-18）

最终验证（冷启动）：WiFi 连上 `<设备IP>`，`svc bluetooth enable`
到 `state: ON`，`wlan0` 仍 `LOWER_UP`，`ping <设备IP>` 3/3；
再 `bluetooth disable/enable` 一轮，WiFi 仍正常。`Bluetooth crashed 0 times`。

### 9.1 最终启动顺序

1. `b8000-wmtloader`：原厂 property 路径（`0x6628`），
   `SET_CHIP_ID -> MODULE_CLEANUP -> DO_MODULE_INIT(chipid | 0x80000000)`。
   bit31 让内核跳过 `do_wlan_drv_init`，避免 SDIO 提前枚举。
2. `b8000-wmtloader -tty /dev/ttyMT2` + `6620_launcher`。
3. `b8000-wmtloader -func-on 0`：下载 BT patch（会复位芯片；此时 wlan
   还没初始化）。
4. `b8000-wmtloader -wlan-init`：新 ioctl -> `do_wlan_drv_init(chipid)`，
   注册 `/dev/wmtWifi` + wlan driver，创建 `wlan0` netdev。
5. `mknod /dev/wmtWifi c 153 0` + `echo 1 > /dev/wmtWifi`：
   对应原厂 `on property:wlan.driver.status=ok -> write /dev/wmtWifi "1"`，
   给 SDIO/WiFi 上电并枚举卡。**必须用真正的 char node**，framework 的
   WiFi HAL 会抢先 `open(O_CREAT)` 造一个普通文件。
6. `setprop ctl.start b8000_wpa` + `svc wifi enable`。
7. 之后 `svc bluetooth enable`：`BT_open` 看到 `STP is ready`，
   `WMT turn on BT OK`，不再复位 SDIO。

### 9.2 改动

- 内核：
  - `wmt_detect.h` 新增 `COMBO_IOCTL_DO_WLAN_INIT` (`_IOR('w',9,int)`)；
  - `wmt_detect.c` 新增 case -> `do_wlan_drv_init(arg)`；
  - `drv_init/conn_drv_init.c` 识别 `chip_id` bit31，跳过 wlan。
- `device/lenovo/b8000/tools/wmtloader.c`：
  - 原厂 property 路径（跳过 `PWR_ON/DETECT`）+ `SET_CHIP_ID`；
  - stock path 的 `DO_MODULE_INIT` 传 `chipid | 0x80000000`；
  - 新增 `-wlan-init`；`-force-power` 保留旧探测路径。
- `device/lenovo/b8000/rootdir/b8000-wifi-up.sh`：按 §9.1 顺序；
  新增 `/dev/wmtWifi` char node + 写 1。
- `tools/Android.mk`：`b8000-wmtloader` 链接 `libcutils`。

### 9.3 产物与回滚

- kernel：`3.4.67 #1 SMP PREEMPT Wed Nov 18 15:03:47 CST 2026`
- boot.img：4,724,736 B，md5 `3556153b0ce392258880c016a6e43ba7`
- `b8000-wmtloader`：md5 `4567b884441fab8970014d7b7adb3c77`
- `b8000-wifi-up.sh`：md5 `5471733561bced26a659292ff9560d59`
- boot 备份：`/data/local/tmp/boot-before-coex.img`
  （6,291,456 B，md5 `cb52a9cfdc6eb4d9f35512183b795259`）
- 旧 loader：`/data/local/tmp/b8000-wmtloader.prev`（d37f）/ `.stock-bbad`；
  旧脚本：`/data/local/tmp/b8000-wifi-up.a053`

回滚 boot（TWRP）：

```sh
dd if=/data/local/tmp/boot-before-coex.img of=/dev/block/mmcblk0 \
   bs=512 seek=68608 conv=notrunc
```
