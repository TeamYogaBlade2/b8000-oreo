# B8000 传感器移植（BMA056 / BMM056 / AL3320x）

> 2026-11-19。目标：把重力传感器（加速度计）接进 Android 8.1。

## 0. 状态

| 能力 | 状态 |
|---|---|
| BMA056 3-axis accelerometer | ✅ 数据上报（`dumpsys sensorservice`） |
| BMM056 magnetic / orientation | ✅ 出现在 sensor list |
| AL3320x light | ✅ 内核驱动已补齐：raw 随光照 0（遮挡）→ ~1000（强光）变化（2026-11-25，见 §7） |
| 自动旋转 | ✅ 已修：强制横竖屏和物理旋转均已验证（见 `GPU-ROTATION-RE.md` §9） |
| 当前默认 | `config_forceDefaultOrientation=false`，`accelerometer_rotation=1`，按传感器自动旋转 |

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

## 4. 自动旋转（2026-11-19 已修）

打开 `config_forceDefaultOrientation=false` + `accelerometer_rotation=1`
后，display 会按 BMA056 在 1280x800 / 800x1280 之间切换。

### 4.1 曾经的崩溃现场（保留供排查）

以前的版本旋转后 SystemUI/Launcher 的 RenderThread 会 SIGABRT：

```
F/OpenGLRenderer: Failed to create EGLSurface for window ..., eglErr = EGL_BAD_NATIVE_WINDOW
F/libc: Fatal signal 6 (SIGABRT), code -6 in tid ... (RenderThread)
```

- tombstone 只有 85 字节（`crash_dump` 本身失败），当时拿不到 native 栈；
- 日志里能看到 PVR/gralloc：`libpvrANDROID_WSEGL.so`、`gralloc.mt6589.so`。

### 4.2 根因

不是 PVR/gralloc 的旋转渲染路径，而是 `libEGL` 里的 WSEGL hook：

- WSEGL `GetDrawableParameters` 在尺寸/rotation 变化时返回 **9**；
- 原厂 IMGegl 对 9 的处理是 `Create -> Delete` 握手，Delete 会把驱动
  记录 `+0x20` 的 flag 清 0；
- hook 当时自己重试 Get 并直接返回 0，绕过了握手，flag 一直是 1；
- 旋转时真实 `eglDestroySurface` 看到 flag=1 只清标志、不摘链；
- 紧接着同一 Surface 的 `eglCreateWindowSurface` 命中
  「已有记录且 flag==0」→ `CreateWindowDrawable` 返回 3 →
  `EGL_BAD_NATIVE_WINDOW` → hwui `LOG_ALWAYS_FATAL` → SIGABRT。

### 4.3 修法

`frameworks/native/opengl/libs/EGL/b8000_wsegl_hook.cpp`：
**删掉手动 9 重试，把 9 原样返回给 IMGegl**，让原厂握手正常执行。

完整逆向、现场日志和验证步骤见
`GPU-ROTATION-RE.md` §9。

### 4.4 上机验证

- 强制 `user_rotation` 0↔1、`input swipe` 下拉状态栏、打开设置：无 crash；
- 物理旋转 90° 再转回：`mCurrentOrientation` 跟着 3↔0 变化，
  `logcat -b crash` 为空，SystemUI/Launcher 不重启；
- 日志中的正常握手：

```
GetDrawableParameters -> 9 (pass to IMGegl)
create-before ... flag=1     (原厂 Create 复用)
delete-before ... flag=1     (原厂 Delete 清 flag)
delete-before ... flag=0     (真实销毁：摘链)
create-before ... found=0    (新建记录，成功)
```

## 5. 回滚/备份

设备上：

- `/data/local/tmp/framework-res.before-rotate.apk`（横屏版，已恢复）
- `/data/local/tmp/framework-res.rotate-broken.apk`（自动旋转版，会崩）
- `/data/local/tmp/boot-before-sensor.img`（传感器 ABI 之前的 boot）

内核回滚：把 `ID_SENSOR_MAX_HANDLE` 改回 `ID_BASE+10` 并重编 boot.img
（不建议，sensor 数据会失效）。

## 6. 当前设备状态

- `boot=1`，`config_forceDefaultOrientation=false`
- `accelerometer_rotation=1`，`user_rotation=0`
- 物理旋转时 `mCurrentOrientation` 在 0↔3 之间切换，`cur` 在
  1280x800 / 800x1280 之间切换
- `bma056` 在 sensor list；`sensors-hal-1-0` running
- SystemUI / Launcher 稳定，crash buffer 为空

## 7. 光感 AL3320B 内核驱动（2026-11-25）

### 7.1 问题

4.4.2 `sensors.default.so` 的 sensor list 里一直有
`al3320x Light Sensor`，但那是 HAL 自己的静态表；内核侧其实没有驱动：

- `ProjectConfig.mk` 写了 `CUSTOM_KERNEL_ALSPS = al3320x`；
- `mediatek/custom/blade10/kernel/alsps/al3320x/` 只有 `cust_alsps.c`；
- `mediatek/custom/common/kernel/alsps/` 下没有 `al3320x` 目录；
- 设备上 `i2c-3` 只有 `3-0011 (BMA255)` 和 `3-0013 (bmm050)`，
  没有 `3-001c`；
- 所以 HAL 能列出光感，但 `hwmsen` 里没有 `ID_LIGHT` 的
  `sensor_operate`，永远拿不到数据。

### 7.2 从原厂内核还原

原厂内核 `lenovo_b6000-8000_kernel_source/target_bin/kernel_blade10_prc_wifi.bin`
是「MTK 头 + gzip」：gzip 流在 0x4a28，解压后是原始 ARM vmlinux。
用 `vmlinux-to-elf` 从 kallsyms 恢复符号后反汇编，得到：

| 符号 | 地址 | 作用 |
|---|---|---|
| `AL3320B_init` | `c07fb9e8` | `i2c_register_board_info(bus=3, "AL3320B", 0x1c)` + `platform_driver_register("als_ps")` |
| `AL3320B_i2c_probe` | `c03930fc` | 分配对象、`hwmsen_attach(ID_LIGHT)`、`polling=1` |
| `AL3320B_enable_als` | `c0392fa0` | `0x07=0x04`、`0x09=0x0f`、`0x00=0x01`；关闭写 `0x00=0x00` |
| `AL3320B_read_als` | `c03937f4` | 读 `0x22`(LSB)、`0x23`(MSB) |
| `AL3320B_get_als_value` | `c0392dfc` | `als_level[]`/`als_value[]` 阶梯映射 |
| `AL3320B_als_operate` | `c03938e0` | `SENSOR_ENABLE` / `SENSOR_GET_DATA` |
| `AL3320B_set_cali` | `c0393ae4` | 写 `0x34` 校准字节 |

寄存器映射与 AL3320A 一致：

```
0x00 CONFIG       bit0 = ALS_EN
0x07 CONFIG_RANGE bit[2:1] = 增益（原厂 0x04 → range 3）
0x09 MEAN_TIME    原厂 0x0f
0x22 ALS_DATA_LSB
0x23 ALS_DATA_MSB
0x34 校准
```

`AL3320B_als_operate` 的关键行为（照原厂实现）：

- `SENSOR_GET_DATA`：读 raw → 迟滞（raw≤2999 时 25%，否则 6.25%）
  → 查 `als_level[]` 得到档位 → 返回 `als_value[档位]`；
- 刚使能后的第一个采样返回 `-1`，由 `hwmsen` 的
  `SENSOR_INVALID_VALUE` 过滤掉；
- `value_divide = 1`，`status = SENSOR_STATUS_ACCURACY_MEDIUM`。

### 7.3 驱动位置

```
android_kernel_lenovo_b8000-new/
  mediatek/custom/common/kernel/alsps/al3320x/al3320x.c
```

板级表沿用 `mediatek/custom/blade10/kernel/alsps/al3320x/cust_alsps.c`
（i2c 3 / 0x1c / polling_mode_als=1 / 8 个 level、9 个 value）。
内核启动时由 `platform_driver("als_ps")` → `i2c_add_driver` →
`i2c_register_board_info` 拉起，不需要额外的 userspace 文件。

调试接口（i2c client sysfs）：

```sh
cat /sys/bus/i2c/devices/3-001c/als_raw      # 原始 16-bit ADC
cat /sys/bus/i2c/devices/3-001c/als_reg      # 0x00/01/06/07/08/09/22/23
su 0 sh -c 'echo "00 01" > /sys/bus/i2c/devices/3-001c/als_reg'  # 手动开
su 0 sh -c 'echo "00 00" > /sys/bus/i2c/devices/3-001c/als_reg'  # 手动关
```

### 7.4 上机验证（2026-11-25）

```
# i2c 绑定
/sys/bus/i2c/devices/3-001c/driver -> .../drivers/AL3320B
# 寄存器（使能后）
00=01 01=80 06=00 07=04 08=01 09=0f 22=06 23=00
# raw 随光照变化
环境光        raw=5~6
手完全遮住    raw=0
手机补光灯    raw=556 / 982 / 346 / 571
# sensor list
0x00000004) al3320x Light Sensor | LITE-ON | type: android.sensor.light(5)
```

映射结果：raw 5~6 → `als_value[0] = 20 lux`；raw 556 → 档位 2
→ 350 lux；raw 982 → 档位 3 → 1100 lux。

内核版本：`#4 SMP PREEMPT Wed Nov 25 14:47:39 CST 2026`，
boot.img md5 `26d1213758a78697c4e952dd2ff4f3ba`。

### 7.5 部署注意

- 只改了内核，boot.img 通过 TWRP 写入
  `mmcblk0` 偏移 `0x2180000`（`seek=68608`）；
- 本机 adb 的 `push`/`pull` 会静默截断大文件（4.7 MB 的 boot.img
  只剩几 KB）。可靠做法：把镜像切成 128 KB 块，用
  `adb shell 'cat > /data/local/tmp/xxx' < 块` 逐块写入并逐块校验
  md5，最后在设备上 `cat` 合并；
- MTP（`jmtpfs`）在 Android 侧有时 `PTP_ERROR_IO`，TWRP 侧更可靠；
- 手动 `adb root` 在这台机器上可能让 adbd 起不来，需要重启设备。

## 8. 自动亮度（2026-11-25）

### 8.1 overlay

`device/lenovo/b8000/overlay/frameworks/base/core/res/res/values/config.xml`：

```xml
<bool name="config_automatic_brightness_available">true</bool>
<integer-array name="config_autoBrightnessLevels">
    <item>20</item><item>90</item><item>350</item><item>1100</item>
    <item>3500</item><item>5600</item><item>8700</item>
</integer-array>
<integer-array name="config_autoBrightnessLcdBacklightValues">
    <item>10</item><item>35</item><item>70</item><item>120</item>
    <item>170</item><item>210</item><item>240</item><item>255</item>
</integer-array>
```

档位直接对齐 HAL 的 `als_value[]`
（20/90/350/1100/3500/5600/6700/8700/10240），避免再引入一套 lux 标定。

**资源名坑**：这个版本的 AOSP 资源名是 snake_case
`config_automatic_brightness_available`。写成 camelCase 会让 aapt
直接报：

```
error: resource bool/config_automaticBrightnessAvailable does not override
an existing resource.
```

### 8.2 生效结果

`dumpsys display` 里的 spline：

```
(0.0, 0.039) (20, 0.137) (90, 0.275) (350, 0.471)
(1100, 0.667) (3500, 0.824) (5600, 0.941) (8700, 1.0)
```

打开自动亮度后：

```
mLightSensor={Sensor name="al3320x Light Sensor", ... type=5, maxRange=10240.0}
mLightSensorEnabled=true
mAmbientLux=20.0
mScreenAutoBrightness=35（用户调整后实测 53）
mActualBacklight=53
```

手动遮住/照射光感孔，屏幕亮度跟随变化（用户已上机确认）。

### 8.3 部署

framework-res.apk 通过 TWRP 覆盖 `/system/framework/framework-res.apk`
（md5 `e2d29d2eb58e163e535978a1f7a3c053`），回滚版本
`b8000-work/backups/framework-res.before-autobright.apk`
（md5 `2774dd3bed895905979874f117a8169a`）。

### 8.4 两个 AOSP 8.1 时序问题

- 刚开机时 `settings get system screen_brightness_mode` 已经是 1，
  但 `mPowerRequest.useAutoBrightness` 可能还是 false、光感客户端
  没起来；把 `screen_brightness_mode` 0→1 再写一次即可。
- 屏幕熄灭时 `mLightSensorEnabled` 会是 false，唤醒后才变 true，
  属正常行为。

### 8.5 最低亮度闪烁（2026-11-25 已修）

现象：环境光很暗、自动亮度滑到最低时，屏幕可见闪烁。

根因：

- framework 默认 `config_screenBrightnessDark = 1`；
- `DisplayPowerController` 的自动亮度下限是
  `min(config_screenBrightnessSettingMinimum=10,
       config_screenBrightnessDim=10,
       config_screenBrightnessDark=1) = 1`；
- 暗光 + 最低调整时 `mScreenAutoBrightness` / `mActualBacklight` 会到 1；
- BLS PWM 周期 256，duty=1 时占空比约 0.4%，这块面板会闪。

寄存器实测（`/sys/kernel/debug/dispsys` 的 `regr:`）：

```
duty=1   BLS_PWM_DUTY = 0x00080001   （可见闪烁）
duty=10  BLS_PWM_DUTY = 0x0008000A   （稳定）
BLS_PWM_CON = 0x00050024             （div=0x24）
```

修法：overlay 把 `config_screenBrightnessDark` 抬到 10，与手动最小亮度
`config_screenBrightnessSettingMinimum` 一致。改后：

```
mScreenBrightnessDarkConfig=10
mScreenBrightnessRangeMinimum=10
mAmbientLux=20.0
mScreenAutoBrightness=10
mActualBacklight=10
```

用户确认最低亮度不再闪烁。framework-res.apk 更新为
`a2e26b2217a24877bc7537ab44de5cfe`。
