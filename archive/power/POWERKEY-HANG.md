# 电源键 3 分钟后强制重启（Qwdt）排查记录

日期：2026-11-15

## 1. 现象

- 充电时频繁重启，大约 **4–5 分钟一次**；拔掉充电器/不碰电源键时能稳定运行。
- `/proc/last_kmsg`（dropbox 里的 `SYSTEM_LAST_KMSG`）尾部总是：

```
kick=0x0000000f,check=0x0000ffff
Qwdt at [  271.913...]
```

- 多数 dump 里 4 个 CPU 都在 `cpu_idle`；偶尔 CPU0 停在
  `rt_mutex_slowlock`（栈里混有 IPI 帧，属于栈残留，不是根因）。
- 电池 7%、3.6–3.8 V，充电中；温度 28–34 °C；没有欠压/过热关机记录。
- **当前这次开机没有按物理电源键，已经 9+ 分钟没有重启**，dmesg 里
  WDK 每 20 s 正常打印：

```
[WDK]: kick Ex WDT,RT[...]
```

## 2. 根因：`CONFIG_MTK_AEE_POWERKEY_HANG_DETECT`

MTK 的“电源键假死检测”逻辑（`mediatek/kernel/drivers/aee/aed/monitor_hang.c`）：

1. 物理电源键按下时，keypad 驱动调用
   `aee_powerkey_notify_press(1)`：
   - `pwk_start_monitor = 1`
   - `wdt_kick_status = 0`
2. WDK 每 20 s 调一次 `aee_kernel_wdt_kick_api()`。
3. 3 分钟后，要求 `wdt_kick_status` **同时**包含
   `WDT_SETBY_Display | WDT_SETBY_SF`：

```c
if ((wdt_kick_status & (WDT_SETBY_Display | WDT_SETBY_SF))
        != (WDT_SETBY_Display | WDT_SETBY_SF))
        ret = WDT_PWK_HANG_FORCE_HWT;
```

- `WDT_SETBY_Display` 由内核显示驱动
  （`DISP_StartOverlayTransfer` / `mtkfb_early_suspend`）设置；
- `WDT_SETBY_SF` 原本由 **MTK 定制的 SurfaceFlinger** 通过
  `/dev/aed` 的 `AEEIOCTL_WDT_KICK_POWERKEY` 设置。

**我们移植的是 AOSP 8.1 的 SurfaceFlinger/HWC，没有这个 ioctl**
（`frameworks/native`、`frameworks/av` 里都搜不到 `WDT_SETBY_SF`），
所以 SF 位永远为 0 → 3 分钟到点必失败。

4. 返回 `WDT_PWK_HANG_FORCE_HWT` 后，WDK 把

```c
cpus_kick_bit = 0xFFFF;   // “Try to force to HWT”
```

而 MT6589 只有 4 个 CPU，`kick_bit` 最多只能凑到 `0x000F`，
**永远不可能等于 `0xFFFF`** → 之后再也不 kick 外部看门狗
→ WDT 超时 → `Qwdt` 复位。

这也解释了 dump 里的 `check=0xffff`（正常应该是 `0x000f`）和
`kick=0x000f` 的组合。

时间线完全吻合：

```
开机/Android 起来   ~60 s
物理电源键按下       t0
监控 180 s          t0+180
WDT 超时/复位       ≈ t0+210~240  → 观测到的 271 s
```

## 3. 触发条件

- **按过物理电源键**之后 3 分钟（每次按下都会重新武装）。
- 与充电、Minecraft、电池电量无关；不按电源键就不会触发。
- 历史上那些 Qwdt（07:47、11:44、12:02、12:29、14:06、18:45/50/56 …）
  都是同一原因，不是某个驱动/应用特例。

## 4. 修复

`mediatek/config/mt6589/autoconfig/kconfig/platform`：

```diff
-CONFIG_MTK_AEE_POWERKEY_HANG_DETECT=y
+# CONFIG_MTK_AEE_POWERKEY_HANG_DETECT is not set
```

重新编内核后：

- `aee_powerkey_notify_press()` 的调用点在 keypad 驱动里整体编译掉；
- WDK 不再走 `WDT_PWK_HANG_FORCE_HWT`，`cpus_kick_bit` 保持 `0x000F`；
- 4 个 CPU 正常轮流 kick，外部看门狗按 20 s 周期刷新。

> 为什么不是去实现 SF 的 kick：MTK 的 Display 位还依赖
> `DISP_StartOverlayTransfer`，我们的 HWC1 路径未必触发；
> 而且这个检测本来就是为原厂 SF 设计的，AOSP 8.1 下误报率 100%，
> 直接关掉最稳妥。

## 5. 临时规避（还没刷修复内核时）

- **不要按物理电源键**。
- 用 adb 控制屏幕：

```sh
adb shell input keyevent 26        # 开关屏（走 input 子系统，不会武装监控）
adb shell svc power stayon true    # 充电时保持常亮
```

- 充电时放着不动即可；当前 boot 已验证 9+ 分钟无重启。

## 6. 备注

- dmesg 里的 `[Hang_Detect] hang_detect disabled.` 是 RT monitor 的
  30 s 周期打印（`hd_detect_enabled=0` 时每轮都打），不是触发源。
- `Qwdt` 里的 CPU0 rtmutex/IPI 栈只是看门狗触发瞬间的现场残留；
  真正的状态是 `cpus_kick_bit=0xFFFF`，kick 永远凑不齐。

## 7. 已构建镜像（未刷机）

- 内核：`3.4.67 #6 SMP PREEMPT Mon Nov 16 03:09:07 CST 2026`
  （含录音/耳机驱动 + 本修复）
- `boot-b8000-capture2.img`：`4,724,736 B`，md5
  `a953070bc813944146c8a6f9c110dd20`
- 对应 system.img 仍是录音/耳机那版：
  md5 `1c9cbda3ade7308c4a8a57619434cc8b`

刷机请仍按约定走 TWRP 刷 boot/system，不在 Android 运行时写 mmcblk0p5。
