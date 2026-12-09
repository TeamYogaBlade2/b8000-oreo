# PVR（4.4 blob）在 Android 8.1 上驱动 GPU —— 成果固化

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [../../PATHS.md](../../PATHS.md)。
> **日期**：2026-11-09
> **目标**：把 MT6589/B8000 上 4.4 时代的 PowerVR 用户空间 blob
> （`1.12@2824438`）在 Android 8.1 上跑起来，并真正驱动显示与触摸。

---

## ⚠ 排查铁律

1. **亮度不是问题。** 即使亮度为 0，屏幕依然清晰可见。严禁把「黑屏 / 看不清」
   归因于亮度、背光、`screen_brightness` 或 `lcd-backlight`。
2. **判断显示必须看内容**：摄像头画面 + 合成数据（fb0 / client_target 像素、
   SurfaceFlinger 图层）。
3. **屏幕结论必须先摄像头确认**，不得只凭 fb0 / dumpsys 推断。
4. **需要用户动手的操作**（触摸、看屏幕、插拔、按键）立刻停下来请求配合。
5. 除非用户显式要求，不要自动退回 SwiftShader / gralloc.default 基线。

---

## 一、当前状态：可用

| 项目 | 状态 |
|---|---|
| 开机动画 | ✅ 正常显示 |
| 锁屏 | ✅ 正常 |
| Launcher 桌面 | ✅ 图标、搜索栏、时钟小部件 |
| 应用启动 / 切换 | ✅ 时钟、设置实测 |
| 设置界面滚动 | ✅ Developer options 完整渲染 |
| 下拉通知栏 / Quick Settings | ✅ 展开、收起 |
| 触摸 | ✅ 点击、滑动 |
| 触摸小白点（show taps） | ✅ 稳定 |
| PointerLocation 十字线 | ✅ 稳定（多点触控实测） |
| 桌面壁纸 | ✅ 设置后正常显示 |

`b8000.hwc.stat` 持续增长（`f`/`p` 同步），说明合成与翻页在正常工作。

---

## 二、当前设备上的文件版本

```
/system/lib/libEGL.so                         46923da99743af0d1867a67e29e7b359
/system/lib/libui.so                          e63adb616ac488c6fcc0d456169a51e6
/system/lib/libgui.so                         99e8527150dc23dd8d6b43180343cf3f
/system/lib/libGLESv2.so                      02e511f40361db7a357a83d9eca85a35
/vendor/lib/hw/gralloc.mt6589.so              834e1e0632cc42ff5f70621aee9ab76f   (MTK 原厂)
/vendor/lib/hw/hwcomposer.mt6589.so           7a2995a7d1bf2f7ec83ab212a8a84fcd   (自写 shim)
/vendor/lib/egl/libEGL_mtk.so                 6875588a4bf8c429baa42a4ffcef49ea
/vendor/lib/libIMGegl.so                      805a21621db1ddb475e75e629912a538   (blob 未改)
/vendor/lib/libpvrANDROID_WSEGL.so            c6db0c07a624a8bfd32b442097dd7e29   (blob 未改)
```

**关键点：PVR 的两个 blob 一个字节都没改。** 全部修复都在 AOSP 侧和自写 shim 里。

---

## 三、11 个真 bug 及修法

### AOSP 侧（7 个）

| # | 问题 | 修法 | 文件 |
|---|---|---|---|
| 1 | `eglCreateImageKHR` 自递归爆栈 | Loader 自符号检测：解析结果落在本进程 libEGL 内则按 `eglFoo→IMGeglFoo` 重新解析 | `frameworks/native/opengl/libs/EGL/Loader.cpp` |
| 2 | `glEGLImageTargetTexture2DOES` 自递归 100% CPU 自旋 | 同上，自符号检测扩展到 libGLESv2/v3/v1_CM | 同上 |
| 3 | `eglGetProcAddress` 对内置 GL 函数返回自己的包装层 | `init_api()` 常规解析失败后直接问 `IMGeglGetProcAddress` | 同上 |
| 4 | 8.1 libui 全走 Gralloc2/HIDL，PVR 要 gralloc0 | 新增 `b8000_gralloc0.h`，module 版本 ≤0.3 时直接用 gralloc0 | `frameworks/native/libs/ui/` |
| 5 | 跨进程 buffer 未在本进程注册 | `importBuffer` 里调 `m->registerBuffer()` | `GraphicBufferMapper.cpp` |
| 6 | MTK gralloc 拒绝 usage `0x8000`（8.1 的 CURSOR 位） | `gralloc0Usage()` 掩掉该位 | `b8000_gralloc0.h` |
| 7 | `gralloc0Module()` 缓存失败结果，zygote 早期失败后全进程继承 null | 只缓存成功结果 | 同上 |

### 窗口路径 / 驱动交互（7 个）

| # | 问题 | 修法 | 文件 |
|---|---|---|---|
| 8 | 驱动窗口记录缓存 `ANativeWindowBuffer*`，其 handle 内存在驱动仍使用时被释放 | **immortal handle**：第一次拿到有效 handle 就复制、注册、永不释放，让 ANB 指向副本。**必须在 `GetDrawableParameters` 调用之后做**（驱动是在函数内部才 dequeue 出 buffer 的） | `EGL/b8000_wsegl_hook.cpp` |
| 9 | `getSlotFromBufferLocked()` 只比 handle 指针，而 gralloc 会回收 handle 内存 → 两个 slot 同址 → 入队解析到错误 slot | 先按 buffer 对象指针精确匹配，再退回 handle 匹配 | `libs/gui/Surface.cpp` |
| 10 | `unlockAsync` 在 gralloc0 失败时直接返回错误 → surface 永远停在已锁定 | 失败时回退到 HIDL mapper，保证 lock/unlock 同后端 | `libs/ui/GraphicBufferMapper.cpp` |
| 11 | shim HWC 用 CPU 逐像素混合 5 个全屏图层（~87ms/帧） | 改由 SurfaceFlinger 用 PVR 做 GPU 合成，shim 只做一次 memcpy；另加异步 flip 线程 | `hwcomposer.mt6589.so`（自写） |
| 12 | `importBuffer` 直接返回调用方的 handle 指针，而它指向 binder parcel 里的临时副本，parcel 复用后变成别的数据（实测变成 UTF-16 字符串 `"android.ui.Surf..."`）→ 之后 `lock()` 永远 EINVAL | 拷贝一份 handle 内容（**不 dup fd**），返回稳定副本 | `GraphicBufferMapper.cpp` |
| 13 | 拷贝出来的 handle 需要在 `freeBuffer` 里回收，否则内存泄漏 | 维护 clone 集合，`freeBuffer` 只 `free()` 自己那份内存，绝不释放底层 buffer | 同上 |
| 14 | `lockAsync` 的 gralloc0 分支吞掉了 acquire `fenceFd` 且从不关闭 → 每次 lock 泄漏 1 个 fd，触摸时 system_server 每 3 秒涨 50-70 个 fd，撞到 1024 后 `Could not open input channel pair (EMFILE)` 崩溃、回开机动画 | `sync_wait(fenceFd, -1)` + `close(fenceFd)` | 同上 |

### 附带修复（非 GPU）

- `NetworkPolicyManagerService.initService()` 在 `isBandwidthControlEnabled()==false`
  时跳过 `initCompleteSignal.countDown()`，导致开机必等 30 秒 ANR。
  修法：`countDown()` 移进 `finally`。已修（`services.jar`）。

---

## 四、排查中遇到过的问题（不要再犯）

1. **`egltest3` 的 `dlopen("/data/local/tmp/pvr/libIMGegl.so")`** 加载了第二个未初始化的实例
   → 所有 EGLImage 调用静默失败。探针必须用无路径 `dlopen` 命中已加载实例。
2. **`Surface::lock` 里 disconnect/connect 重连** 会调 `freeAllBuffers()`，
   把 SurfaceFlinger 还在用的 handle 释放 → 把「卡住」变成 use-after-free。
   已移除。
3. **在 libEGL 构造函数 / libhardware 里提前替换 gralloc 私有槽位**
   （`module+0xc8` / `+0xf8`）会打死 surfaceflinger 甚至 system_server。
   只能在 libui 里惰性包装。
4. **重启 SF 会把 bootanim 重新拉起且永不退出**。
   救法：`setprop service.bootanim.exit 1`。
5. **`b8000-work/scripts/gpu-off.sh` 会连带删掉 shim HWC**，必须手动放回。
6. **`adb push` 传大文件可能被截断**（曾观察到 adbd 直接断连）；改用
   `split -b 100000` 分片 + 设备端 `cat` 合并 + md5 校验（见 `b8000-work/docs/FLASH-RULES.md` §3）。
7. **`adb remount` 有时会触发重启**，改用 `mount -o rw,remount /system`。
   （2026-11-16 起 /system 只能走 TWRP；这条只作历史。）
8. **锁屏看起来和黑屏一模一样**（锁屏壁纸是黑的），且锁屏会让 SystemUI 的
   StatusBar 窗口全屏 + 持有焦点，吃掉所有触摸。判断「卡死」前先看
   `dumpsys input | grep FocusedWindow`。

---

## 五、安装 / 回滚

- 安装脚本：`b8000-work/scripts/install-pvr-window.sh`
- 恢复脚本：`recovery/restore-graphics.sh`
- 备份：`backups/`（boot 分区、system 图形栈）
- 大文件推送：`split -b 100000` 分片 → 逐片 `adb push` → 设备上 `cat c* > file`
  → `md5sum` 校验 → `cp` 到 `/system` → `chmod 0644` → `chcon u:object_r:system_file:s0`

---

## 六、已解决的遗留（保留过程供参考）

### 6.1 PointerLocation 十字线只画一次 —— 已修（bug 12）

slot 缓存的 handle 指针指向 binder parcel 里的临时副本，parcel 复用后
那块内存变成了别的数据。用 gdb 读到当时的垃圾内容是
UTF-16 字符串 `"android.ui.Surf..."` —— 这就是铁证。
修法见 bug 12/13。多点触控实测稳定。

### 6.2 桌面壁纸黑 —— 同源，已修

`ImageWallpaper` 走 CPU canvas，与 6.1 同一个根因。修好后设置壁纸即正常显示。

### 6.3 「一闪进开机动画」—— fd 泄漏，已修（bug 14）

采样数据（触摸期间每 2 秒采一次 system_server 的 fd 数）：

```
18:13:41  193
18:14:27  550
18:14:43  993
18:14:46 1022   ← 上限 1024
18:14:54  dead
```

其他进程（SF / launcher / SystemUI）完全稳定，所以泄漏只在 system_server 的
触摸绘制路径上。原因是 `lockAsync` 吞掉 acquire fence 不关闭。
修复后空闲/触摸下 fd 恒为 185。

## 七、仍未解决

1. ~~`screencap` 在 PVR 下不可用~~ —— **已恢复**（2026-11-09 实测：`screencap -p`
   出 1280x800 PNG，2328 色，100% 非黑，画面内容正确）。
2. MTK 原厂 HWC 的 `getMVA` 仍失败（内核无 M4U/ION MVA 节点），
   原生 overlay 合成在改内核前不可用。
3. 性能未做系统测量（目前 SF 帧时间约 10~12ms）。

---

## 八、稳定性测试结果（2026-11-09 18:35 ~ 19:02，27 分钟）

脚本：`b8000-work/scripts/stability-test.sh`（每分钟采样，每 5 分钟一轮 UI 负载：
通知栏展开/收起 → 桌面滑动 → 设置 → 返回 → 时钟 → 回桌面 → 解除锁屏）。

| 指标 | 起 | 止 | 结论 |
|---|---|---|---|
| `uptime` | 116s | 1770s | 单调增长，**无重启** |
| `system_server` pid | 532 | 532 | **未变化**（没崩过） |
| `crash` 计数 | 0 | 0 | **零崩溃** |
| `system_server` fd | 196 | 204 | 有波动（196/200/201/204），**无泄漏** |
| `surfaceflinger` fd | 67 | 89 | 增长后稳定在 89（图层增加导致），无泄漏 |
| HWC `f`/`p` | 2280 | 4800 | 同步增长，合成与翻页持续工作 |
| 图层数 `n`/`c` | 4/3 | 5/4~6/5 | 随应用开关变化，负载确实生效 |
| `MemFree` | 386MB | 27~84MB | 下降后稳定，属页面缓存占用 |

**结论：27 分钟连续 UI 负载下，无崩溃、无重启、无 fd 泄漏，合成与呈现持续正常。**

测试结束时摄像头确认：应用抽屉正常显示（计算器/日历/时钟/联系人/邮件/文件/图库/音乐/
搜索/设置等图标齐全），顶部 PointerLocation 坐标条也在正常绘制。

> 注：本次之前有一次 3 分钟的测试因为主机侧 USB 连接中断而作废
> （`adb devices` 为空），与系统稳定性无关。

---

## 九、调试日志清理（2026-11-09）

移植过程中在热路径上加了很多 `ALOGI`（每次 buffer import、每次窗口 drawable
参数查询、每次 queueBuffer 都打），会明显拖慢帧率。现在统一改成**受开关控制的日志**。

### 机制

新增 `frameworks/native/libs/ui/b8000_log.h`：

```cpp
#define B8LOGI(...) do { if (::b8000::debugLog()) ALOGI(__VA_ARGS__); } while (0)
```

`debugLog()` 在进程内**只读一次**开关并缓存，之后就是一次分支判断：

1. `debug.b8000` 属性
2. `b8000.debug` 属性
3. `/data/local/tmp/b8000.debug` 标记文件

### 打开 / 关闭

```bash
# 打开（system_server / surfaceflinger 这类系统域进程）
adb shell setprop debug.b8000 1
adb shell stop surfaceflinger; adb shell start surfaceflinger   # 或重启

# 关闭
adb shell setprop debug.b8000 0
adb shell setprop b8000.debug 0
adb shell rm -f /data/local/tmp/b8000.debug
```

> 开关在进程启动时读取并缓存，**改完要重启对应进程**才生效。
> 应用进程受 SELinux 限制读不到属性，正常使用也不需要它们的日志；
> 真要在应用里调试就临时改代码重编。

### 效果

- 默认情况下 `logcat | grep -cE "b8000|b8wrap"` = **0**
  （只剩一条每个进程一次的 `gralloc0 module=...` 初始化日志）
- 打开后 surfaceflinger 立刻能打出完整追踪（实测 540 行）
- 实测 `b8000.hwc.perf`：`avg` 在 11~16ms 区间波动（60Hz 周期约 16.7ms），
  其中 fence 等待 4~6ms

### 保留的非开关日志

- `b8000 gralloc0 alloc(...) failed` / `module unavailable`（ALOGE）
- `b8000 gralloc0 registerBuffer failed`（ALOGW，仅失败时）
- `b8000 gralloc0 lock/unlock failed`（ALOGW，仅失败时）
- `B8000EGL no usable implementation` / `B8000GL ... unresolved`（ALOGW，每个符号一次）

## 十、2026-11-10：WiFi 功能闭环 + 壁纸开机丢失（bug #15/16）

### WiFi（详见 `../../../../device/lenovo/b8000/WIFI.md` 第二部分第七节）

四个卡点依次解决后，**WiFi 开关 / 连接 / DHCP / DNS / 外网 / 状态栏图标全部打通**：

1. `libwifi-system.so` 里的 supplicant 服务名常量（不是 wificond）
2. 内核 3.4 无 `FRA_UID_RANGE` → netd 加 uid 规则失败 → 接口进不了 netId → DNS 全挂
3. 缺 `android.hardware.wifi.xml` → 没有 `FEATURE_WIFI` → **SystemUI 完全不画 Wi-Fi 图标**
4. 开机 WifiService 抢跑失败后不重试 → 加 boot 脚本补 `svc wifi enable`

> 2026-11-14 后续又修了：重建镜像丢固件/manifest、`b8000_wpa`
> 服务名与 seclabel 回归、大陆连通性探测 URL、MTK 驱动
> `RATE_INFO_BITRATE` 导致 RSSI=-127/无信号格。详见
> `../../../../device/lenovo/b8000/WIFI.md` 第二部分第八~十节。

### bug #15：替换 daemon 二进制后必须修 SELinux 标签

`cp` 覆盖 `/system/bin/netd` → 标签退化成 `system_file` → init 的
`ComputeContextFromExecutable()` 算不出 transition → 打印
`EXEC scon EMPTY -> service disabled`（在 `/cache/dbg.log`）→ netd 不启动 →
system_server 连不上 → **开机卡死在动画**。

铁律：替换 `/system/bin/*`、`/system/vendor/bin/*` 后必须
`restorecon <path>` 并 `ls -Z` 确认是 `<name>_exec`。

### bug #16：每次重启壁纸变黑

dumpsys 关键状态：`mService=null mEngine=null`，
ServiceRecord `app=null`。logcat：

```
I ActivityManager: Start proc 789:com.android.systemui for service .ImageWallpaper
I ActivityManager: Start proc 909:com.android.systemui for added application
W ActivityManager: No pending application record for pid 789
```

开机早期 WallpaperManagerService 先 bind ImageWallpaper（起进程 789），
紧接着 SystemUI 应用本身要起进程 909，789 被丢弃 →
ImageWallpaper 的 ServiceRecord 不再有 app → 没人画壁纸。

修法：`b8000-postboot.sh`（`on property:sys.boot_completed=1` 触发）睡 25s
后检查 `dumpsys wallpaper`，若 `mService=null` 就 `am force-stop com.android.systemui`
让它重新绑定（实测一次就恢复）。同时把 SystemUI 的进程启动时间缩短也有帮助
（可选：`cmd package compile -m speed -f com.android.systemui`）。

顺带：`b8000-wifi-up.sh` 在 supplicant 起来后按 `wifi_on` 补一次
`svc wifi enable`（带重试），解决开机 WiFi 停在 unknown。

### bug #17：全系统没有底部导航栏（2026-11-10）

现象：设置里（以及所有应用）都没有底部导航栏，返回/主页/多任务全靠按键事件。

根因：`device/lenovo/b8000/system.prop` 里

```
# B8000 has no physical back/home keys; force the on-screen navigation bar.
qemu.hw.mainkeys=1
```

注释写的是"强制显示导航栏"，但 **取值语义是反的**：

```java
// PhoneWindowManager.init()
String navBarOverride = SystemProperties.get("qemu.hw.mainkeys");
if ("1".equals(navBarOverride))      mHasNavigationBar = false;
else if ("0".equals(navBarOverride)) mHasNavigationBar = true;
```

所以 `1` = 隐藏导航栏。framework 默认 `config_showNavigationBar=false`，
再被这个属性覆盖一次，导航栏在整台设备上都没了。

修法：改 `qemu.hw.mainkeys=0`（源码 system.prop + 设备 /system/build.prop）。

实测（重启后）：

```
qemu.hw.mainkeys = 0
Window #0 Window{f958ace u0 NavigationBar}
mFrame=[0,752][1280,800]  mHasSurface=true  isOnScreen=true  isVisible=true
Surface: shown=true rect=(0.0,752.0) 1280.0 x 48.0
appBounds 高度 728 = 800 - 48，应用内容会自动避开导航栏
```

排查记录：一开始把 `setprop qemu.hw.mainkeys 0` 写在
`/system/etc/init/b8000-gfx.rc` 的 `on init` 里，**完全不生效** ——
`/system/etc/init/*.rc` 是在 `on init` 触发之后才解析的。要早期生效只能改
build.prop（或 boot 镜像里的 `/init.<hardware>.rc`，那是 ramdisk，只读）。

### bug #18（2026-11-14）：F-Droid 硬件位图渲染错乱

现象：F-Droid 2.0.3 的应用详情页里，横向截图（1080x1920 PNG）显示成
花屏横线 + 底部大块黑色；同一页的小图标和顶部 banner 正常。

排查：

- 从 `/data/data/org.fdroid.fdroid/cache/coil/` 拉出缓存图，`file`
  显示是合法 PNG；在主机打开内容正常。
- 同一个 PNG 放进 `/sdcard/Pictures/`，用 AOSP Gallery 打开，
  显示完全正常。
- F-Droid 用 **Coil 3**，默认 `allowHardware=true`，大图会解码成
  `Bitmap.Config.HARDWARE`；硬件位图由 gralloc 分配、再经 EGLImage
  采样。本机 PVR/gralloc 的 EGLImage 路径对 stride 处理有误，
  采样出来的纹理就是错行的。

修法（`frameworks/base/core/jni/android/graphics/BitmapFactory.cpp`）：

```cpp
isHardware = GraphicsJNI::isHardwareConfig(env, jconfig);
/* B8000: force software bitmaps (PVR/gralloc EGLImage stride bug) */
isHardware = false;
```

即所有 `BitmapFactory` 解码都走软件位图（ARGB_8888），不再创建
hardware bitmap。实测 F-Droid 的 FOSS Browser banner 和 6 张截图
全部正常。

代价：失去 hardware bitmap 的 GPU 内存/零拷贝优化，图片多的应用
会多一点 heap/CPU；在 1GB 设备上目前可接受。真正的根治是修
gralloc/EGLImage 的 stride，见后续。

提交：`8c918693 b8000: force software bitmaps to work around hardware bitmap corruption`

#### 后续（2026-11-24）：找到真正根因，恢复 hardware bitmap

用新写的两个探针实测（源码在 `device/lenovo/b8000/media/`）：

- `b8000-grallocstride`：gralloc stride 本身是**对的**（1080→1088、
  1000→1024、1280→1280），加不加 `0x33` SW 位都一样；
- `b8000-eglimgprobe`：**EGLImage 采样也是对的**（按 stride）；
- 错在**写入**：PowerVR 的 `glTexSubImage2D` 往 EGLImage 纹理里写多行时
  不认目标 stride，把 height 行按 width 连续铺。1080 宽的图每行错 8 像素
  → 花屏横线 + 底部越界黑块。改成每次只写一行（height=1）时，驱动会用
  正确 stride，数据写对。

修法（`frameworks/base`）：

- `libs/hwui/renderthread/OpenGLPipeline.cpp`、
  `libs/hwui/pipeline/skia/SkiaOpenGLPipeline.cpp`：hardware bitmap 上传
  改成逐行 `glTexSubImage2D`；
- `core/jni/android/graphics/BitmapFactory.cpp`：去掉 `isHardware = false`。

验证：F-Droid 的 1080x1920 全屏截图、838x409 banner、120x213 缩略图
（stride 864 / 128）全部正常；logcat 可见
`B8000 hwbitmap 838x409 stride=864 (per-row upload)`。

代价：每张图一次逐行上传（约 height 次 GL 调用），只在解码/首绘发生，
不是每帧。

### bug #19（2026-11-14）：1 GB 无 swap → kswapd/IO thrash 再次卡死

F-Droid 硬件位图修好后，设备又出现“卡死”。这次不是 EINT 风暴：

```
EINT: 106（不增长）
load average: 35.96 / 20.35 / 13.50
MemFree: 13 MB, Cached 28 MB
400%cpu  0%idle  313%iow
kswapd0   D 28%
mmcqd/0   D  9%
com.apkpure.aegon  96 MB RES  D (sleep_on_page_killable)
```

根因：**1 GB RAM + 完全没有 swap**。强制软件位图（bug #18）会多占
heap，再叠加 APKPure 这类重应用，直接把内存打满；内核进入
kswapd/块设备回收抖动，`am force-stop` 都因为进程处于 D 状态而卡住。
LMK 也不可靠（没有 memcg，日志里是 `Error opening /dev/memcg/...`）。

修法：启用 **512 MB zram swap**（内核已有 zram0）：

```
device/lenovo/b8000/rootdir/b8000-zram.sh
device/lenovo/b8000/rootdir/b8000-zram.rc
```

`b8000_zram` 在 `sys.boot_completed=1` 时执行：

```sh
echo 536870912 > /sys/block/zram0/disksize
mkswap /dev/block/zram0
swapon /dev/block/zram0
echo 100 > /proc/sys/vm/swappiness
```

实测（重启后）：

```
/proc/swaps: /dev/block/zram0  524284k
MemFree: 498 MB
CPU: 347% idle
init.svc.b8000_zram: stopped（oneshot 完成）
```

紧急恢复手段（不重启）：

```sh
am kill-all
am force-stop <大内存应用>
# root: echo 3 > /proc/sys/vm/drop_caches
```

注意：zram 只是兜底；软件位图的内存开销仍在。如果后续继续出现
内存压力，考虑只对 F-Droid 强制软件位图，或根治 gralloc/EGLImage
stride 后恢复 hardware bitmap。

提交：`887f787 b8000: enable 512MB zram swap at boot`

### bug #20（2026-11-14）：打开 APKPure 导致 system_server SIGABRT / 进开机动画

现象：APKPure 3.20.8201 启动到 `FirstSeemPageActivity` 切
`MainTabActivity` 时，`system_server` 直接 `SIGABRT`，zygote 重启，
屏幕回到开机动画。每次必现。

日志：

```
F Bitmap  : Hardware config is only supported config in Bitmap_getGraphicBuffer
F libc    : Fatal signal 6 (SIGABRT), code -6 in tid ... (Binder:...), pid ... (system_server)
```

根因：`TaskSnapshotLoader.loadTask()` 用
`options.inPreferredConfig = Config.HARDWARE` 解码 Recents 里持久化的
快照，然后调用 `Bitmap.createGraphicBufferHandle()`。而 bug #18 把
`BitmapFactory` 全局改成软件位图，于是这里拿到的是 `ARGB_8888`，
`Bitmap_getGraphicBuffer` 的 `LOG_ALWAYS_FATAL_IF(!isHardware)` 直接把
system_server 打死。APKPure 启动时 WMS 加载它的任务快照，正好走这条路。

修法（`frameworks/base/core/jni/android/graphics/Bitmap.cpp`）：
不再 fatal。软件位图先 `Bitmap::allocateHardwareBitmap()` 复制成硬件
位图，再返回它的 `GraphicBuffer`；分配失败返回 `NULL`，两个调用方
本来就会处理空 buffer。

```cpp
if (!bitmapHandle->isHardware()) {
    SkBitmap src;
    bitmapHandle->bitmap().getSkBitmap(&src);
    sk_sp<Bitmap> hwBitmap = Bitmap::allocateHardwareBitmap(src);
    if (!hwBitmap.get()) { ALOGW(...); return NULL; }
    sp<GraphicBuffer> buffer(hwBitmap->graphicBuffer());
    return createJavaGraphicBuffer(env, buffer);
}
```

实测（重启后）：Recents 能正常加载 APKPure 快照；连续启动 APKPure、
进出 Recents、打开 F-Droid，`system_server` pid 不变，无 tombstone，
无 `Fatal signal`。zram 同时工作（`/proc/swaps` used 有增长）。

提交：`5235fa74 b8000: stop aborting when a software bitmap asks for its gralloc buffer`

顺带观察（已由 bug #21/#22 修复）：本机 `dumpsys sensorservice` 显示
**No Sensors on the device**，即没有方向传感器。APKPure 这类强制竖屏的
app 会把 display 转到 rotation 3；退出后 WMS 不会自己转回 0，桌面/其他
应用会保持 800x1280 横躺。

当时的临时恢复（现在不需要了）：

```sh
settings put system accelerometer_rotation 0
settings put system user_rotation 0
```

（改设置会触发 WMS 重新计算旋转，display 立即回到 1280x800。）

### bug #21（2026-11-14）：LMK 实际没工作 → APKPure 启动极慢 / ANR

现象：系统起来后 APKPure 冷启动要一两分钟，卡在 splash 或白屏，
有时弹 "APKPure isn't responding"；`MemFree` 只剩 20 MB，zram 用到
350 MB+，load 15+。

排查：

```
ro.config.low_ram = true
lmkd 已运行，但 /sys/module/lowmemorykiller/parameters/minfree = 0,0,0,0,0,0
/dev/memcg 是空目录（没有 memory.usage_in_bytes / memory.pressure_level）
lmkd 日志: Error opening /dev/memcg/apps/uid_.../memory.soft_limit_in_bytes
```

根因：

- 内核没有可用的 memory cgroup（CONFIG_MEMCG 未生效），userspace lmkd
  既拿不到 pressure event，也没有 per-app 统计；
- 同时 `ro.config.low_ram=true` 让 lmkd 把设备当成 Go device，
  `use_inkernel_interface=false`，于是它把内核 LMK 的 minfree/adj
  全部写成 0；
- 结果：整机**没有任何 low memory killer**。后台进程只增不减，1 GB
  内存只能靠 zram 硬扛，重应用启动时就是持续 swap thrash。

修法（`system/core/lmkd/lmkd.c`）：

```c
has_inkernel_module = !access(INKERNEL_MINFREE_PATH, W_OK);
/* 有内核模块就优先用内核 LMK；本机没有 memcg，userspace 路径不可用 */
use_inkernel_interface = has_inkernel_module;
```

重启后：

```
/sys/module/lowmemorykiller/parameters/minfree
    18432,23040,27648,32256,36864,46080   （页，72/90/108/126/144/180 MB）
adj 0,100,200,300,900,906
```

`Displayed com.apkpure.aegon/...MainTabActivity: +8s211ms`（之前 ~90 s
甚至 ANR），启动到内容加载完成约 40 s，zram 基本不再增长。

提交：`2b7eefe lmkd: prefer the in-kernel LMK when there is no memory cgroup`

### bug #22（2026-11-14）：竖屏 app 让整个 display 横躺 / 窄条 letterbox

现象：打开 APKPure 后整个界面相对 1280x800 的屏幕转了 90°，退出后
桌面也横躺；用户描述为"用横屏显示竖屏内容"。

根因：面板是 1280x800 横屏，且**没有方向传感器**。APKPure 请求竖屏时
WMS 把 display 转到 rotation 3（800x1280）；之后 unspecified 的桌面
因为没法读传感器，rotation 一直保持 3。

修法分两层：

1. `device/lenovo/b8000/overlay/.../config.xml`：

   ```xml
   <bool name="config_forceDefaultOrientation">true</bool>
   ```

   `PhoneWindowManager` 初始化时 `1280x800 @160dpi` 满足
   `longSizeDp >= 960 && shortSizeDp >= 720`，`mForceDefaultOrientation`
   生效，`rotationForOrientationLw()` 永远返回 `ROTATION_0`。

2. 只做第 1 步时，竖屏 app 会触发 WMS 的 "alt orientation"，把逻辑
   display 缩成 615x800 的竖屏 letterbox（两边大黑边）。因此在
   `PhoneWindowManager.rotationHasCompatibleMetricsLw()` 里，强制默认
   方向时直接返回 `true`，让 app 拿完整的 1280x752 横屏窗口。

实测：打开 APKPure 后 `dumpsys window displays` 始终是
`init=1280x800 cur=1280x800 app=1280x752`，APKPure 直接以横屏平板
布局铺满全屏；退出后桌面保持 1280x800；F-Droid 图片仍正常。

提交：

```
c8d93b1 b8000: force fixed landscape orientation
892194eb b8000: keep full landscape bounds for portrait apps
```

### bug #23（2026-11-14）：意外关机 = PVR/ION 内核 panic

现象：设备在 2026-11-13 21:30、2026-11-14 14:27、14:58 三次无预警
重启，屏幕直接回开机动画。电池 49%、温度 29–36 °C，不是没电也不是
过热。

取证（`/data/system/dropbox/SYSTEM_LAST_KMSG@*.txt.gz`，三次完全
相同的调用栈）：

```
ram console header, hw_status: 5        <- 正常重启是 hw_status: 2
Kernel panic - not syncing: Fatal exception
Backtrace:
  ion_handle_validate+0x0/0x30
  ion_sg_table+0x34/0x78
  IonImportBufferAndAcquirePhysAddr+0xd4/0x360
  PVRSRVMapIonHandleKM+0x1ac/0x524
  PVRSRVMapIonHandleBW+0xf8/0x230
  BridgedDispatchKM+0x1c4/0x234
  PVRSRV_BridgeDispatchKM+0x20c/0x3dc
  sys_ioctl
Code: ... (e591101c)        <- ldr r1, [r1, #0x1c]
r1 = 0xfffffea / 0xffffffea <- ERR_PTR(-EINVAL)
进程: Binder:215_3 / Binder:215_4 = SurfaceFlinger (pid 215) 的 binder 线程
```

根因在 MTK PVR 内核驱动：

`mediatek/platform/mt6589/kernel/drivers/gpu/pvr/services4/srvkm/env/linux/ion.c`

```c
psImportData->apsIonHandle[i] = ion_import_dma_buf(psIonClient, fd);
if (psImportData->apsIonHandle[i] == IMG_NULL) {   /* 只判了 NULL */
    ...
}
psSgTable = ion_sg_table(psIonClient, psImportData->apsIonHandle[i]);
```

`ion_import_dma_buf()` 失败返回的是 `ERR_PTR(-EINVAL)`，不是 NULL。
于是错误指针被当成 `struct ion_handle *` 传给 `ion_sg_table()`，
`ion_handle_validate()` 解引用 `[r1 + 0x1c]` 直接 panic。

触发条件：SurfaceFlinger 在 GPU 合成 / 创建 EGLImage 时导入了一个
已经失效的 ION fd（gralloc buffer 被并发释放或 fd 过期）。内核本应
把这个错误返回给用户态，结果整机被看门狗复位。

修复（待应用，未编译/未上机）：

```c
psImportData->apsIonHandle[i] = ion_import_dma_buf(psIonClient, fd);
if (IS_ERR(psImportData->apsIonHandle[i]) ||
        psImportData->apsIonHandle[i] == IMG_NULL) {
    /* 清成 NULL，避免 exitFailImport 的循环对 ERR_PTR 调 ion_free() */
    psImportData->apsIonHandle[i] = IMG_NULL;
    eError = PVRSRV_ERROR_BAD_MAPPING;
    goto exitFailImport;
}
```

效果：非法 fd 只会让这次 EGLImage 映射失败（SF 打错误日志），
不再 panic/重启。注意这个 bug 在 11-13 就出现过，早于本次的
bitmap/横屏/LMK 改动，不是新回归。

#### 修复与上机验证（2026-11-14 23:30）

源码提交：`db5bd1ceb0e pvr: don't feed an ERR_PTR to ion_sg_table`

编译（按 KERNEL-FIX 文档，user 模式干净重建）：

```sh
cd $KERNEL
./makeMtk -t -o=TARGET_BUILD_VARIANT=user blade10 n k
# kernel_blade10.bin  d2edd2082b028b6d15b968a378e5c3bd
```

打包 + 刷入（boot 分区在 mmcblk0 + 0x2180000 = sector 68608）：

```sh
python3 b8000-work/scripts/pack-boot.py <kernel_blade10.bin> \
        out/target/product/b8000/ramdisk.img $WORK/boot.img
# boot.img 4,722,688 B, md5 ff2dea4aefbced5c16cf3094cccc532c
adb push $WORK/boot.img /data/local/tmp/
dd if=/data/local/tmp/boot.img of=/dev/block/mmcblk0 \
   bs=512 seek=68608 count=9224
sync
# 回读 md5 = ff2dea4a...（一致）
```

刷前备份（`boot.img`，6,291,456 B，md5
`3ace79330e541cf740fd4a81425d055f`，主机也留了一份）。

验证：

```
uname -a -> 3.4.67 #1 SMP PREEMPT Sat Nov 14 23:27:38 CST 2026   （新内核）
dumpsys SurfaceFlinger -> PowerVR SGX 544MP / GLES 2.0            （PVR 正常）
Minecraft 1.18.10 启动并正常渲染（重 GPU/ION 压力）
dumpsys window displays -> 1280x800（强制横屏仍在）
minfree -> 18432,...（内核 LMK 仍在）
/proc/last_kmsg -> 0 字节（本次启动无 panic）
```

反汇编确认 `IonImportBufferAndAcquirePhysAddr` 里已经编译进
`cmn r0,#4096` / `IS_ERR` 分支，错误指针会走 `PVRSRV_ERROR_BAD_MAPPING`
而不是 `ion_sg_table()`。

注意：验证时设备上 **APKPure 已被卸载**（`pm list packages` 无
`com.apkpure.aegon`，`/data/data/com.apkpure.aegon` 也不存在），
所以这轮没能再跑 APKPure；需要的话重新安装后再压测。

#### 后续：刷内核后又出现一次“开机动画”（2026-11-14 17:07）

现象：`system_server` 重启、出现开机动画，但**设备没有重启**
（uptime 连续，内核还是新内核）。

日志（同一毫秒级窗口，四个进程一起挂）：

```
F/libc ( 215): Fatal signal 11 (SIGSEGV), code 1, fault addr 0x0  tid 215 (surfaceflinger)
F/libc ( 418): Fatal signal 11 (SIGSEGV), code 1, fault addr 0x34 tid 526 (android.anim)  pid 418 (system_server)
F/libc ( 652): Fatal signal 6 (SIGABRT), code -6 in tid 895 (RenderThread) pid 652 (ndroid.systemui)
F/libc (1218): Fatal signal 6 (SIGABRT), code -6 in tid 6407 (RenderThread) pid 1218 (fdroid)
```

- `/proc/last_kmsg` 为空；`/cache/kmsg.log` 在崩溃前后只有
  `Power/GPU_DVFS` 和 `pvr_sync` 的 permissive avc，没有 kernel panic、
  没有 `ion_import_dma_buf` / `another exporter` 错误；
- 说明这次**不是** bug #23 的内核 panic，而是 PowerVR/GPU 用户态栈
  崩溃（所有 GL 客户端同时失去 context），SF 先挂，system_server /
  SystemUI / F-Droid 随后被带走；
- 触发场景：Minecraft + F-Droid + Gallery + 反复 Recents / 截图 /
  force-stop 的压测，内存和 GPU 压力都很大；
- `crash_dump` 在这个 port 上拿不到 native 栈：
  `failed to attach to thread ...: Operation not permitted` /
  `failed to wait for signal ...: Success`，tombstone 只有几行。

顺带观察到 ION 用量：压测时 `ion_mm_heap` 总量到过 ~643MB，
其中大量是 SurfaceFlinger 导入的窗口/截图 buffer；`screencap`
一次会临时增加一个 4,096,000 字节的 buffer（之后会被回收）。

已做：
- 内核日志 ring 从 4MB/2MB 扩到 **32MB/16MB**（`7036977`），
  避免崩溃窗口被 GPU_DVFS 日志冲掉；
- 设备上另起了 `logcat -b all -r 8192 -n 8`（64MB）持久化日志。

结论：bug #23 的内核 panic 已修好（这次没有 kernel panic）；
剩下的 GPU 用户态崩溃需要在**正常使用**下复现并抓 32MB kmsg +
持久 logcat，或者继续给 PVR/HWC 加日志。压测触发的这次不能代表
日常使用。

### bug #24（2026-11-14 19:26）：SF 在 WSEGL 里空指针崩溃 → 已修

用户反馈“用浏览器时又重启”，日志与 16:25/17:07 完全同一签名：

```
F/libc (215): Fatal signal 11 (SIGSEGV), code 1, fault addr 0x0  tid 215 (surfaceflinger)
F/libc (1653): Fatal signal 11 (SIGSEGV), code 1, fault addr 0x34 tid 1789 (android.anim) pid 1653 (system_server)
F/libc (1922): Fatal signal 6 (SIGABRT), code -6 tid 2187 (RenderThread) pid 1922 (systemui)
```

内核日志没有 panic（`/proc/last_kmsg` 空），所以继续用 gdbserver 抓
SF。gdb 捕获到：

```
Thread 1 "surfaceflinger" received signal SIGSEGV
pc 0xb5012de2
=> ldr.w r1, [lr]        ; lr = 0
```

反查 PC：指令序列 `ldr.w lr,[sp,#60] / mov r0,r11 / ldr r2,[sp,#20] /
ldr r3,[sp,#24] / ldr.w r1,[lr]` 与
`libpvrANDROID_WSEGL.so` 文件偏移 `0xdd8` 完全匹配，即
`WSEGL_GetDrawableParameters` 里调用完 gralloc 的 `module+0xc8` 之后，
从 `[sp,#60]` 取出 out 指针并解引用。

根因：`frameworks/native/libs/ui/b8000_gralloc0_wrap.cpp` 把
`module+0xc8`（vendor “get params”）换成了裸寄存器 trampoline
`wrapGetEntry`。这个 trampoline 对参数的假设不可靠，vendor 函数有时
返回 0 但没有填 out 槽，WSEGL 随后解引用 0 → SF 崩，system_server /
SystemUI / 前台 app 的 RenderThread 被一起带走。

修法：默认**不安装** get hook（`b8000.wrapget` 默认 0），只保留
`module+0xf8` 的 map hook；需要调试时
`setprop b8000.wrapget 1` 再重启进程。

验证：

```
/system/lib/libui.so  md5 3faba5e886ceddcd283f62cdfbcdcb17
getprop b8000.wrapget  -> 空（默认关闭）
浏览器 + Minecraft + F-Droid + Gallery + Termux（MemFree ~39MB）
连续滚动/点链接 6 轮：system_server 601、surfaceflinger 663 不变，
无 Fatal signal，页面/图片渲染正常。
```

提交：

```
frameworks/native  657758b b8000: disable the WSEGL gralloc get-params trampoline by default
```

注意：这修的是 **GPU 用户态崩溃**；18:49 那种
`WATCHDOG KILLING SYSTEM PROCESS: Blocked in handler on ActivityManager`
是内存/IO thrash（合成压测下才会出现），与 WSEGL 崩溃是两件事。






