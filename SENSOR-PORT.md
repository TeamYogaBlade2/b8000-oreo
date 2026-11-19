# B8000 传感器移植（BMA056 / BMM056 / AL3320x）

> 2026-11-19。目标：把重力传感器（加速度计）接进 Android 8.1。

## 0. 状态

| 能力 | 状态 |
|---|---|
| BMA056 3-axis accelerometer | ✅ 数据上报（`dumpsys sensorservice`） |
| BMM056 magnetic / orientation | ✅ 出现在 sensor list |
| AL3320x light | ✅ 出现在 sensor list |
| 自动旋转 | ⚠ 不支持：转到 800x1280 时 PVR/gralloc RenderThread SIGABRT，SystemUI/Launcher 崩溃重启 |
| 当前默认 | 强制横屏（`config_forceDefaultOrientation=true`），`accelerometer_rotation=0`；传感器仍可供 app 使用 |

## 1. 硬件与内核

- 芯片：Bosch **BMA056**（加速度）、**BMM056**（磁力/方向）、LITE-ON **AL3320x**（光感）。
- `mediatek/config/blade10/ProjectConfig.mk`：
  - `CUSTOM_KERNEL_ACCELEROMETER = bma056`
  - `MTK_SENSOR_SUPPORT = yes`
  - `MTK_AUTO_DETECT_ACCELEROMETER = no`
- 内核已内置：
  - `mediatek/kernel/drivers/hwmon/hwmsen/hwmsen_dev.c`
  - `mediatek/custom/common/kernel/accelerometer/bma056/bma056.c`
  - 设备：`/dev/hwmsensor`（misc 10:31）、input `hwmdata`（event2）

### 1.1 数据 ABI 修复（关键）

`mediatek/kernel/include/linux/hwmsensor.h`：

```c
/* B8000: 4.4.2 sensor HAL 的 hwm_trans_data 是 15 项 / 728 字节 */
#define ID_SENSOR_MAX_HANDLE    (ID_BASE+14)   /* 原来是 ID_BASE+10 */
```

- `hwm_trans_data` 从 11 项变成 15 项；
- `HWM_IO_GET_SENSORS_DATA` 命令号变成 **`0xc2d89107`**，与 4.4.2
  `sensors.default.so` 完全一致；
- 不改的话 HAL 会一直报
  `hwmsen_unlocked_ioctl ... have no this paramenter -1025994489`，
  sensor list 能列出来但永远没有数据。

## 2. Userspace

链路：

```
sensorservice (HIDL client)
  -> android.hardware.sensors@1.0-service (passthrough)
  -> android.hardware.sensors@1.0-impl.so (legacy wrapper)
  -> /system/lib/hw/sensors.default.so (MTK 4.4.2 nusensors)
  -> /dev/hwmsensor + input hwmdata
```

### 2.1 4.4.2 HAL

- 源码位置（device tree）：
  `device/lenovo/b8000/prebuilt/system_lib_hw/sensors.default.so`
- 26,168 B，md5 `b9ad5a954919cfdf6990c11acc93aa67`
- 安装到 `/system/lib/hw/sensors.default.so`
- 依赖 `libstdc++.so` / `libstlport.so`，8.1 镜像里已经存在。

### 2.2 8.1 HIDL wrapper 兼容 1.0

`hardware/interfaces/sensors/1.0/default/Sensors.cpp`：

- 4.4.2 HAL 的 `common.version == 0`；把原来的
  `CHECK_GE(getHalDeviceVersion(), SENSORS_DEVICE_API_VERSION_1_3)`
  放宽为接受 0（视为 legacy 1.0）；
- `batch()` 在 `< 1.3` 时回退到 `setDelay()`；
- `flush()` 直接返回 `OK`；
- direct report / inject / setOperationMode 对 <1.3 返回不支持。

`android.hardware.sensors@1.0-service.rc`：

```
service sensors-hal-1-0 /vendor/bin/hw/android.hardware.sensors@1.0-service
    class hal
    user system
    group system input
    seclabel u:r:shell:s0
    capabilities BLOCK_SUSPEND SYS_NICE
```

- `input` 组用于读 `/dev/input/*`；
- `seclabel u:r:shell:s0` 是因为设备 sepolicy 没有
  `hal_sensors_default` 域，init 否则拒绝启动；
- rc 文件在 `/vendor/etc/init/`，标签必须是 `vendor_configs_file`。

### 2.3 设备节点权限

`device/lenovo/b8000/rootdir/b8000-sensor.rc`：

```
on post-fs
    chown system system /dev/hwmsensor
    chmod 0660 /dev/hwmsensor
    chown system system /sys/class/misc/m_acc_misc/accactive
    chmod 0660 /sys/class/misc/m_acc_misc/accactive
    ...
```

- 本机 BMA056 走 **old hwmsen** 的 `/dev/hwmsensor`，`m_acc_misc`
  sysfs 不存在，所以那几条 chown 会报 no such file，可忽略；
- `/dev/input/*` 是 `root:input 0660`，service 已加 `input` 组。

### 2.4 device.mk / manifest

- `PRODUCT_COPY_FILES`：
  - `sensors.default.so -> system/lib/hw/sensors.default.so`
  - `b8000-sensor.rc -> system/etc/init/b8000-sensor.rc`
- `PRODUCT_PACKAGES`：
  - `android.hardware.sensors@1.0-service`
  - `android.hardware.sensors@1.0-impl`
- `rootdir/manifest.xml` 增加：
  `android.hardware.sensors@1.0::ISensors/default`

## 3. 启动与验证

```sh
adb shell dumpsys sensorservice | head -40
# Total 4 h/w sensors, 4 running:
# 0000000000) bma056 3-axis Accelerometer | Bosch | type: android.sensor.accelerometer(1)
# 0000000001) bmm056 3-axis Magnetic Field sensor | Bosch
# 0000000002) bmm056 Orientation sensor | Bosch
# 0000000004) al3320x Light Sensor | LITE-ON
# Recent Sensor events:
#  ... 0.41, 9.58, 2.84
```

```sh
adb shell getprop init.svc.sensors-hal-1-0    # running
adb shell cat /proc/bus/input/devices          # hwmdata (event2)
adb shell getprop sys.boot_completed           # 1
```

## 4. 旋转限制（重要）

把 `config_forceDefaultOrientation` 改成 `false`、打开 auto-rotate 后：

- display 转到 portrait：`mCurrentOrientation=1`，`cur=800x1280`；
- SystemUI / Launcher 的 **RenderThread** 反复 SIGABRT：

```
F/libc: Fatal signal 6 (SIGABRT), code -6 in tid ... (RenderThread), pid ... (ndroid.systemui)
F/libc: Fatal signal 6 (SIGABRT), code -6 in tid ... (RenderThread), pid ... (ndroid.launcher)
```

- 状态栏下拉会触发新的 relayout/redraw，同样命中崩溃，表现为桌面崩溃/重启；
- tombstone 只有 85 字节（`crash_dump` 本身失败），拿不到 native 栈；
- 日志里能看到 PVR/gralloc：
  `libpvrANDROID_WSEGL.so`、`gralloc.mt6589.so`、`/dev/pvr_sync`；
- 回到横屏 + `accelerometer_rotation=0` 后稳定；
  用 `input swipe 640 0 640 600 300` 模拟状态栏下拉不再崩溃。

结论：**传感器本身没问题，是 PVR/gralloc/HWC 的 800x1280 旋转渲染路径
会 abort**。当前保持 `config_forceDefaultOrientation=true`，传感器仍
可用，但系统 auto-rotate 关闭。要恢复 UI 旋转，需要单独排查图形栈的
旋转 buffer 路径。

## 5. 回滚/备份

设备上：

- `/data/local/tmp/framework-res.before-rotate.apk`（横屏版，已恢复）
- `/data/local/tmp/framework-res.rotate-broken.apk`（自动旋转版，会崩）
- `/data/local/tmp/boot-before-sensor.img`（传感器 ABI 之前的 boot）

内核回滚：把 `ID_SENSOR_MAX_HANDLE` 改回 `ID_BASE+10` 并重编 boot.img
（不建议，sensor 数据会失效）。

## 6. 当前设备状态

- `boot=1`，`mCurrentOrientation=0`，`cur=1280x800`
- `accelerometer_rotation=0`，`user_rotation=0`
- `bma056` 在 sensor list；`sensors-hal-1-0` running
- SystemUI / Launcher 稳定，无 crash buffer 记录
