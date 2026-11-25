# B8000 振动移植（MT6320 PMIC）

> 2026-11-25。目标：让 Android 应用/系统触发的振动真正驱动马达。

## 0. 状态

| 能力 | 状态 |
|---|---|
| 内核驱动 / PMIC 振动 | ✅ `/sys/class/timed_output/vibrator/enable` 直写可振动 |
| Android 框架振动 | ✅ `VibratorService` → HIDL → legacy HAL → sysfs 全链路 |
| `cmd vibrator vibrate 200` | ✅ 有振动，dmesg 可见 PMIC 开关 |
| 应用 `Vibrator.vibrate()` | ✅ 同一条 HAL 路径 |

## 1. 现象

最开始应用/`cmd vibrator` 都没有振动：

```
E/VibratorService: vibratorOff command failed (1).
E/VibratorService: vibratorOn command failed (1).
W/hwservicemanager: getTransport: Cannot find entry
  android.hardware.vibrator@1.0::IVibrator/default in either framework
  or device manifest.
```

但内核侧直写 sysfs 是好的：

```sh
echo 1000 > /sys/class/timed_output/vibrator/enable
# dmesg:
# [vibrator]vibrator_enable: vibrator start: 1000
# [Power/PMIC] [dct_pmic_VIBR_enable] 1
# ... 1000ms 后 ...
# [Power/PMIC] [dct_pmic_VIBR_enable] 0
```

## 2. 内核侧

- `CONFIG_MTK_VIBRATOR=y`，驱动
  `mediatek/kernel/drivers/vibrator/vibrator_drv.c`；
- 暴露 `/sys/class/timed_output/vibrator/enable`（timed_output）；
- 硬件使能走 `vibr_Enable_HW()` → `dct_pmic_VIBR_enable(1)`，
  即 MT6320 PMIC；
- 板级 `cust_vibrator.c`（从原厂内核还原）：
  `vib_timer=60`、`vib_limit=-1`，小于 60ms 的请求会被抬到 60ms。

内核和 PMIC 都已就绪，问题在 userspace。

## 3. 根因

Android 8.1 的 `VibratorService` JNI
（`frameworks/base/services/core/jni/com_android_server_VibratorService.cpp`）
**只调用 HIDL**：

```cpp
static sp<IVibrator> sHal = IVibrator::getService();
// vibratorOn -> IVibrator::on(timeout_ms)
```

旧的 `/system/vendor/lib/hw/vibrator.default.so` 不会被
`VibratorService` 直接加载；它必须由 HIDL impl
（`android.hardware.vibrator@1.0-impl.so`）通过 `hw_get_module()`
间接打开。

设备树里两样都没有：

- `PRODUCT_PACKAGES` 没有 `android.hardware.vibrator@1.0-service`
  和 `@1.0-impl`；
- `rootdir/manifest.xml` 没有 `android.hardware.vibrator@1.0::IVibrator/default`。

## 4. 修复

`device/lenovo/b8000/device.mk`：

```make
PRODUCT_PACKAGES += \
    android.hardware.vibrator@1.0-service \
    android.hardware.vibrator@1.0-impl
```

`device/lenovo/b8000/rootdir/manifest.xml`：

```xml
<hal format="hidl">
    <name>android.hardware.vibrator</name>
    <transport>hwbinder</transport>
    <version>1.0</version>
    <interface>
        <name>IVibrator</name>
        <instance>default</instance>
    </interface>
</hal>
```

`vibrator.default.so` 由 `build/make/target/product/generic_no_telephony.mk`
自带，不需要额外加。

## 5. 部署坑：SELinux 标签

TWRP 里 `cp` 出来的文件标签是 `u:object_r:unlabeled:s0`。init 只加载
`/vendor/etc/init` 下标签为 `vendor_configs_file` 的 rc，所以服务
`vibrator-1-0` 根本不会启动（`getprop init.svc.vibrator-1-0` 为空）。

TWRP 里补标签：

```sh
mount /system
chcon u:object_r:vendor_configs_file:s0 \
    /system/vendor/etc/init/android.hardware.vibrator@1.0-service.rc
chcon u:object_r:hal_vibrator_default_exec:s0 \
    /system/vendor/bin/hw/android.hardware.vibrator@1.0-service
chcon u:object_r:vendor_file:s0 \
    /system/vendor/lib/hw/android.hardware.vibrator@1.0-impl.so
sync
umount /system
```

AOSP sepolicy 本身已经包含：

```
system/sepolicy/vendor/hal_vibrator_default.te
  hal_server_domain(hal_vibrator_default, hal_vibrator)
  init_daemon_domain(hal_vibrator_default)
  allow hal_vibrator sysfs_vibrator:file rw_file_perms;
```

所以二进制标签正确后，init 会正常切到 `hal_vibrator_default`，
并由它写 `/sys/class/timed_output/vibrator/enable`。

## 6. 验证

```
getprop init.svc.vibrator-1-0        # running
lshal | grep vibrator
  android.hardware.vibrator@1.0::IVibrator/default ... 225
dumpsys vibrator
  Previous vibrations: ... effect: OneShot{mTiming=200 ...}
cmd vibrator vibrate 200 test
dmesg | grep -E "vibrator_enable|dct_pmic_VIBR"
  [vibrator]vibrator_enable: vibrator start: 200
  [Power/PMIC] [dct_pmic_VIBR_enable] 1
  [Power/PMIC] [dct_pmic_VIBR_enable] 0
```

2026-11-25 上机：框架 200ms 和 sysfs 1s 均有明显振动，用户确认。

## 7. 部署产物

| 文件 | md5 |
|---|---|
| `/system/vendor/bin/hw/android.hardware.vibrator@1.0-service` | `326cb523fcb7ed156b338a96f25b1c96` |
| `/system/vendor/lib/hw/android.hardware.vibrator@1.0-impl.so` | `6e2bfcafc373210c63f86da8011a709d` |
| `/system/vendor/manifest.xml` | `e686a22d540e8c417e8f592bce32d7fd` |

内核未改动。
