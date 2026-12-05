# 关机充电（KPOC）自动进 Android 的排查与修复

日期：2026-11-16

> 2026-12-06 更新：已实测通过，关机插充电器会停在充电界面
> （`b8000-work/README.md` 已标 ✅）。

## 1. 现象

- 平板关机后插上充电器，不是显示充电图标/充电动画，而是**直接启动整个 Android**。
- 充电过程中在系统里点“关机”，设备也会马上重新启动，回到 Android 桌面
  （而不是停在关机状态或充电界面）。
- 电池电量很低（5% 左右）时也一样，和电量无关。

## 2. 背景：MTK 的 KPOC 链路

MTK 的“关机充电”叫 **KPOC**（Kernel Power Off Charging），链路是：

```
关机（内核 mt_power_off）
  -> rtc_mark_kpoc()           // RTC_PDN1 bit14 (0x4000) 置位
  -> rtc_bbpu_power_down()     // 断电
  （如果充电器还插着，VBUS 供电，PWRBB 断不掉 -> 只能 arch_reset 回 bootloader）
  -> preloader 读到 0x4000，置 kpoc_flag
  -> LK 检测到充电器 -> g_boot_mode = KERNEL_POWER_OFF_CHARGING_BOOT (8)
  -> LK 写 ATAG_BOOT（bootmode=8）
  -> 内核 g_boot_mode = 8，用户空间进入充电模式
```

## 3. 两个断点

### 3.1 充电中关机：`mt_power_off()` 用错了 reset 命令

`mediatek/custom/blade10/kernel/core/src/board.c`：

```c
while (1) {
    if (pmic_chrdet_status() == KAL_TRUE)
        arch_reset(0, "power_off_with_charger");   // 旧代码
}
```

`arch_reset()`（`mediatek/kernel/kernel/system.c`）只认识
`"charger"` / `"recovery"` / `"bootloader"` / `"kpoc"`。
未知命令会走最后的 `else reboot = 1`，即 **正常重启**：

```c
} else {
    reboot = 1;                 // 不是 kpoc
}
wd_api->wd_sw_reset(reboot);    // WDT 按“正常重启”处理
```

LK 的 `is_force_boot()` 看到 `WDT_BY_PASS_PWK_REBOOT` 就直接正常启动
Android，于是“关机”变成了“重启”。

**修复**：充电器还在时改用 `arch_reset(0, "kpoc")`，重新置 KPOC 位并以
`reboot=0` 复位，LK 才会进入充电模式。

### 3.2 关机后插充电器：AOSP 8.1 init 不认识 MTK 的充电标志

AOSP 8.1 的 `system/core/init/init.cpp` 只按 **`ro.bootmode == "charger"`**
选择充电模式：

```cpp
std::string bootmode = GetProperty("ro.bootmode", "");
if (bootmode == "charger") {
    am.QueueEventTrigger("charger");   // 只启动 charger 服务
} else {
    am.QueueEventTrigger("late-init"); // 正常启动整个系统
}
```

而 `ro.bootmode` 来自 `export_kernel_boot_props()` 的映射：
`ro.boot.mode -> ro.bootmode`，`ro.boot.mode` 又来自内核命令行里的
`androidboot.mode=...`。

MTK 的 LK **不会**写 `androidboot.mode=charger`，它只：

- 用 `ATAG_BOOT` 把 `g_boot_mode = 8` 传给内核；
- 在命令行里加一个旧标志 **`kernel_charging_boot`**（strings `lk.bin`
  可见这个字符串）。

MTK 4.2 的 init 认识 `kernel_charging_boot`，我们移植的 AOSP 8.1 init
不认识，于是 `g_boot_mode` 虽然已经是 8，用户空间仍然按普通开机的
`late-init` 走 → 整个 Android 启动。

**修复**：在内核 `mt_fixup()` 里把 MTK 的 boot mode 翻译成 Android 的标准
命令行参数（`mediatek/platform/mt6589/kernel/core/mt_devs.c`）：

```c
#ifdef MTK_KERNEL_POWER_OFF_CHARGING
    if (g_boot_mode == KERNEL_POWER_OFF_CHARGING_BOOT ||
        g_boot_mode == LOW_POWER_OFF_CHARGING_BOOT) {
        if (!strstr(*cmdline, "androidboot.mode=charger") &&
            strlen(*cmdline) + sizeof(" androidboot.mode=charger") <
            COMMAND_LINE_SIZE)
            strcat(*cmdline, " androidboot.mode=charger");
        printk("mt_fixup: power-off charging boot (mode %d), cmdline: %s\n",
               g_boot_mode, *cmdline);
    }
#endif
```

这样 `/proc/cmdline` 里会出现 `androidboot.mode=charger`，init 设置
`ro.bootmode=charger`，只执行 `on charger: class_start charger`，
运行 ramdisk 里的 `/charger`（`/sbin/charger`）+ `res/images/charger/*`，
显示充电动画，不再启动 framework。

## 4. 为什么不是“电量低”或“充电器检测”

- 电量 5% 时 LK 走的是 `LOW_POWER_OFF_CHARGING_BOOT (9)`，同样被上面的
  翻译覆盖。
- `[BATTERY:bq24196] invalid current selected ... use 500mA` 和
  `Disable check battery exist for SMT` 都只是充电驱动的调试打印/回退。
- 真正的重启类问题（Qwdt）另有记录，见 `POWERKEY-HANG.md`。

## 5. 验证方法（需要设备）

1. 刷入含本修复的 boot 镜像。
2. 关机（充电器插着）/ 关机后插充电器，两种各试一次，应当停在充电界面。
3. 启动后（无论是充电模式还是正常模式）抓：

```sh
cat /proc/cmdline | tr ' ' '\n' | grep androidboot
getprop ro.bootmode
getprop ro.boot.mode
cat /proc/boot_mode
```

  充电模式下应看到 `androidboot.mode=charger`、`ro.bootmode=charger`，
  内核日志有 `mt_fixup: power-off charging boot (mode 8)`。
4. 在充电界面长按电源键，应正常启动 Android（LK 看到电源键会走
   `is_force_boot()` 的 normal boot 分支）。

## 6. 已构建镜像（未刷机）

- 内核：`3.4.67 #8 SMP PREEMPT Mon Nov 16 03:46:12 CST 2026`
  （录音/耳机 + Qwdt 关闭 + KPOC reset + charger cmdline）
- `boot-b8000-kpoc.img`：`4,724,736 B`，md5
  `4ed72030ffdfee505b4ad15b4b4573b3`
- 旧的 `boot-b8000-capture2.img`（无 KPOC 修复）：
  md5 `a953070bc813944146c8a6f9c110dd20`
- 对应 system.img（录音/耳机）：
  md5 `1c9cbda3ade7308c4a8a57619434cc8b`

刷机仍按约定走 TWRP 刷 boot/system，不在 Android 运行时写 `mmcblk0p5`。

## 7. 当前状态（2026-12-03）

- 修复已在源码里：`mediatek/custom/blade10/kernel/core/src/board.c` 的
  `mt_power_off` 会 `rtc_mark_kpoc()`，充电器仍在时
  `arch_reset(0, "kpoc")`；
- 当前设备内核是 2026-12-02 构建（`3.4.67 #1 SMP PREEMPT Wed Dec 2
  19:47:36`），来自同一棵树，按源码应当包含该修复；
- **2026-12-06 已实测通过**：关机插充电器会停在充电界面，
  `b8000-work/README.md` 已标 ✅；
- 本文 §6 的 `boot-b8000-kpoc.img` 是当时的构建，不是当前设备的 boot。
