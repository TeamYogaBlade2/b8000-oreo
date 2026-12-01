> ## ⚠ 排查铁律（用户明确要求，务必遵守）
>
> 1. **亮度不是问题。** 即使亮度为 0，屏幕依然清晰可见。严禁把「黑屏 / 看不清」归因于亮度、背光、`screen_brightness` 或 `lcd-backlight`。
> 2. **判断显示必须看内容**：摄像头画面 + 合成数据（fb0 / client_target 像素、SurfaceFlinger 图层）。不看内容就下「黑屏」结论 = 错。
> 3. **屏幕结论必须先摄像头确认**，不得只凭 fb0 / dumpsys 推断。

# PVR 窗口路径打通 —— 完整记录（2026-11-07/08）

**结果：SurfaceFlinger 运行在 PowerVR SGX544MP EGL 上，界面正常显示，无闪烁、无崩溃。**

```
EGL implementation : 1.4 build 1.12@2824438
GLES: Imagination Technologies, PowerVR SGX 544MP, OpenGL ES 2.0 build 1.12@2824438
surfaceflinger: running，5 秒内 CPU 6 ticks（约 1.2%，空闲）
fb0 两个缓冲：97.4% 非黑、9278 色，主色 0xda8ea3（壁纸粉紫）
应用（Settings）可正常打开并显示
```

---

## 一、根因总览：一共 7 个真 bug

| # | Bug | 症状 | 修复位置 |
|---|---|---|---|
| 1 | `eglCreateImageKHR` 被解析回自己 | 每 1.4 秒 SIGSEGV，8MB 栈被 40 字节帧填满 | `Loader.cpp`：自符号检测 + `IMGegl*` 命名回退 |
| 2 | `glEGLImageTargetTexture2DOES` 等 GL 入口被解析回自己 | 100% CPU 自旋（不是阻塞） | `Loader.cpp`：自符号检测扩展到 libGLESv2/v3/v1_CM |
| 3 | MTK gralloc 拒绝 usage bit `0x8000` | alloc 返回 `-22` | `b8000_gralloc0.h`：`gralloc0Usage()` 掩码 |
| 4 | `gralloc0Module()` 缓存了**失败**结果 | zygote 早期失败后所有 app 继承 null，全部退回 Gralloc2 | `b8000_gralloc0.h`：只缓存成功 |
| 5 | `importBuffer` 跳过 `registerBuffer` | `gralloc_module_incref: Failed to look up ID=9` → `ANWBIncRef` 失败 → `Native window is invalid` | `GraphicBufferMapper.cpp` |
| 6 | 8.1 的 buffer 走 HIDL Gralloc2，不是 MTK gralloc0 | PVR 的 WSEGL 认不出 buffer | `GraphicBufferAllocator/Mapper.cpp`：优先 gralloc0 |
| 7 | **AOSP `eglGetProcAddress` 的 `findBuiltinWrapper()` 拦截内置 GL 函数** | 厂商的 EGLImage→纹理实现永远拿不到，SF 的 GPU 合成输出纯黑 | `Loader.cpp`：`init_api()` 最后回落到 `IMGeglGetProcAddress` |

另外两个 HWC 侧的问题：

| # | Bug | 症状 | 修复 |
|---|---|---|---|
| 8 | client target 呈现要求 `h->fbdev` 非空 | 厂商 gralloc 下 `framebuffer_open` 失败 → 整条呈现路径被禁用 → 全黑 | 去掉该条件（只用 fb0 fd + mmap） |
| 9 | client target 与 overlay 二选一 | 同一帧只画其中一种 → 面板在「界面」和「黑屏」之间约 1 秒交替 | `presentClientTarget()` 先把 client target 作底，再把 overlay 图层画在上面 |

## 二、关键验证工具（都在 `device/lenovo/b8000/tools/`）

| 工具 | 作用 | 关键输出 |
|---|---|---|
| `b8000-winsurf` | EGL 窗口表面 → 渲染 → 回读 | `readback px=ff0000ff` 证明 PVR 能写 gralloc buffer |
| `b8000-wintest` | EGLImage → 纹理 → 画四边形 → 回读 | `FBO status=0x8cd5`（COMPLETE）证明纹理路径可用 |
| `shim/b8000-grallocdbg` | gralloc0 分配/加锁/私有槽位 | usage 矩阵、magic/flags、IncRef 返回码 |
| `shim/b8000-procprobe` | 三家的 eglGetProcAddress 对照 | 暴露 AOSP 抢走符号 |
| `shim/b8000-wseglprobe` | 直接调 WSEGL 跳表 | 跳表[5]/[12] 返回 0 |
| `shim/b8000-pvrfn` | 读 PVR 全局槽位 + dladdr | 定位到 gralloc 私有函数 |
| `shim/b8000-hwcprobe` | hw_get_module + open | `HWC_HARDWARE_COMPOSER = "composer"` |
| `b8000-grallocstride` | gralloc0 各宽度/usage 的 stride 与 handle 字段 | `1080 -> stride 1088`，stride 在 +0x4c |
| `b8000-eglimgprobe` | EGLImage 采样 / `glTexSubImage2D` 上传的 stride 行为 | 上传按 width 铺行，逐行上传才正确 |

HWC 通过 property 自报状态（无 logcat 也能诊断）：

```
b8000.hwc.stat  = "n=5 c=1 t=1 f=120 p=97 th=h1"
b8000.hwc.path  = client | overlay
b8000.hwc.cli   = "ok <首像素>" | "lock-fail"
b8000.hwc.src   = "src=<首像素> mid=<中心> w=1280 h=800"
b8000.hwc.flip  = "client cur=1 next=0 nbuf=2 rc=0 readback=0"
b8000.hwc.dumpsrc = 1   → 把当前帧写到 /data/local/tmp/*.bin
```

## 三、当前工作组合（已验证）

```
/system/lib/libui.so                       c056ed98  (gralloc0 + registerBuffer + usage mask)
/system/lib/libEGL.so                      4f88662a  (自递归保护 + IMGeglGetProcAddress 回退)
/system/vendor/lib/hw/gralloc.mt6589.so    834e1e06  (MTK 原厂)
/system/vendor/lib/hw/hwcomposer.mt6589.so 04367fce  (自写 shim + 合成顺序修复 + 诊断)
/system/vendor/lib/egl/{libEGL,libGLESv1_CM,libGLESv2}_mtk.so   (A820 4.4 blob)
b8000.hwc.force_overlay = 0
```

一键安装脚本：`b8000-work/install-pvr-window.sh`，文件在 `b8000-work/blobs/working/`。

## 四、结论与后续

- **窗口路径已经真正跑起来**：PVR EGL 驱动 SurfaceFlinger，EGLImage 纹理可用，GPU 合成可用（零 CPU 拷贝）。
- 应用层（hwui）仍走各自路径；`wrap.*` 应用的 pbuffer+回读方案已被用户判定性能不可接受并放弃。
- 未解决/待优化：
  1. `screencap` 在 PVR 下仍拿不到图（`captureScreenImplLocked` 路径），需要单独查；
  2. MTK 原厂 HWC 的 `getMVA` 仍失败（硬件 OVL 合成不可用），目前用自写 shim；
  3. ~~系统偶发 `TelecomService` ANR~~（2026-11-25 已解决：本机无 modem，已从设备树移除 `TeleService`/`Telecom`，见 `DEVICE-NOTES.md` §8）；
  4. 性能基线尚未测量。

---

## 五、卡顿/卡死的真因（2026-11-08）

### 1. 每帧 200 ms —— shim 用 CPU 逐像素混合所有图层

逐段计时（`b8000.hwc.flip` / `b8000.hwc.perf`）：

| 阶段 | 耗时 |
|---|---|
| acquire fence | 4.7 ms |
| gralloc lock | 4.7 ms |
| memcpy 4 MB | 0.2 ms |
| **overlay CPU 混合 5 个全屏图层** | **127 ms** |
| flip | 12.6 ms |

修法：既然 EGLImage 纹理路径已通，让 SurfaceFlinger 用 GPU 合成
（`b8000.hwc.force_client=1`），shim 只保留一次 memcpy。
`avg 233 ms -> 21 ms`。

### 2. mtkfb 的 pan_display ioctl 阻塞约 12 ms

`FBIOPAN_DISPLAY` 与 `FBIOPUT_VSCREENINFO` 阻塞时间相同（12.6 ms），
是驱动 `mtkfb_pan_display_impl()` 等一个刷新周期的固有行为。
改为专用 flip 线程（`flipWorker` + `flipQueue`/`flipWaitIdle`），
`hwc_set` 不再等 vsync。

### 3. **真正的卡死来源：遗留的 hwui pbuffer 路径**

`device/lenovo/b8000/rootdir/b8000-perf.rc` 里还有：

```
setprop wrap.com.android.launcher /data/local/tmp/wrap.sh
setprop wrap.com.android.settings /data/local/tmp/wrap.sh
setprop wrap.com.android.systemui /data/local/tmp/wrap.sh
```

而 `wrap.sh` 会 `export HWUI_PVR_PBUFFER=1` + 三个 LD_PRELOAD 垫片。
于是**连 launcher 也在走「离屏 pbuffer + glReadPixels 回读」**，实测日志：

```
OpenGLRenderer: B8000HWM: createSurface pbuf=1
EglManager: PVR pbuffer 1280x800 created
GraphicBufferMapper: lock(...) failed: 2
Surface: queueBuffer: error queuing buffer to SurfaceTexture, -22
EglManager: dequeueBuffer failed -38      (-38 = INVALID_OPERATION:
                                           dequeued more buffers than allowed)
Choreographer: Skipped 80 frames!         (≈1.3 s 冻结)
```

这正是用户看到的「经常性卡死」。清掉 wrap.* 后（`wrap.sh` 改成 no-op）：

```
Skipped frames: 0        （之前 80）
dequeueBuffer failed: 0  （之前 28）
frame avg 11.8 ms / max 14.2 ms
launcher 进程 maps 里是 libGLESv2_mtk.so + libIMGegl.so（真正的 PVR）
```

已同步修改 `b8000-perf.rc`（不再设置 wrap.*），下次重编 boot 生效；
当前设备上直接把 `/data/local/tmp/wrap.sh` 覆盖为 no-op 即可持久生效。

### 结论

窗口路径 + GPU 合成可用后，**旧的 per-app pbuffer 方案必须彻底停用**，
否则它会把每个 app 拖回「离屏渲染 + 回读」的老路。

---

## 六、应用窗口表面崩溃：根因定位进展（2026-11-08）

### 现象

- SurfaceFlinger 跑在 PVR 上、GPU 合成正常（帧时间 ~12 ms）。
- 但**任何应用**一建 EGL 窗口表面就崩：
  ```
  IMGSRV: gralloc_module_map: Cannot map buffer ID=...
  IMGSRV: MapBufferObtainParams: Mapping buffer failed
  IMGSRV: WSEGL_GetDrawableParameters: Failed to obtain buffer parameters
  IMGSRV: KEGLRecreateDrawable: Couldn't create a drawable
  OpenGLRenderer: glViewport error! GL_INVALID_VALUE
  Fatal signal 6 (SIGABRT)          <- hwui 的 LOG_ALWAYS_FATAL
  ```

### 已确认的链路（静态逆向 + 运行时验证）

1. `WSEGL_GetDrawableParameters`（libpvrANDROID_WSEGL.so @0x10cb8）里：
   ```c
   uVar4 = *(u32*)(handle + 0x18);   // magic
   uVar5 = *(u32*)(handle + 0x1c);   // flags
   iVar1 = (**(code**)(module + 0xc8))(module, *(module+0xc8),
                                       uVar4, uVar5, usage, out);
   ```
   `module+0xc8` = gralloc 的 `FUN_00014388`：在 module 的进程内链表
   （`mutex+0xe8` = module+0x1f4）里按 (magic, flags) 查记录，找不到就报
   “Cannot map buffer ID”并返回 -0x16。

2. 记录由 `FUN_00016a68`（find-or-create）建立：
   ```c
   node = calloc(1, 0x60);
   node[0] = magic; node[1] = flags; node[10] = format; node[2] = usage;
   node[0x17] = list_head; list_head = node;
   ```
   `registerBuffer`(module+0x80) 会调用它，并对 handle 做 `ion_import`。

3. **跨进程实验成功**：新增 `b8000-grallocprobe`，进程 A 用 gralloc0 分配
   buffer 并通过 unix socket + SCM_RIGHTS 把 native_handle 传给进程 B；进程 B
   调 `registerBuffer` → 0，再调 `module+0xc8` → **0（成功）**。
   说明「跨进程注册 + 查询」这条机制本身是通的。

4. 但在真实应用里，libui 对同一个 handle 调 `module+0xc8` 返回 **0**，
   紧接着 PVR 调它却失败 —— 说明 **PVR 用的 (magic, flags) 与 handle 里的不同**，
   或者 PVR 用的不是同一个 module 实例。

5. 用 `b8_get_install()` 把 `module+0xc8` 换成带日志的包装后，
   **包装函数从未被调用**（PVR 的失败依旧），说明 PVR 调的不是这个实例的 0xc8
   —— 需要 gdb 断点确认它到底调了什么。

### 新增的可控复现器

`device/lenovo/b8000/tools/sfsurf.cpp`（`b8000-sfsurf`）：
用 `SurfaceComposerClient` 创建真实 Surface（buffer 由 SF 分配），
再建 EGL 窗口表面渲染。实测第一帧就失败：

```
eglCreateWindowSurface -> 0xb601afa0 err=0x3000
frame 0 glErr=0x0 swap=0 eglErr=0x300d     (EGL_BAD_SURFACE)
logcat: gralloc_module_map: Cannot map buffer ID=0
```

它不崩、会 sleep 等调试器，是 attach gdb 的理想载体。

### 另外解决的两件事

- **adb 频繁掉线根因**：`persist.sys.usb.config` 被设成 `acm`（只有串口），
  USB 重新枚举后 gadget 只剩 acm。改成 `adb,acm` 并重新配置 gadget 即可。
  串口控制台在 `/dev/ttyACM0`（root shell），需 `sudo chmod 666`。
- **不要在生产路径调用 gralloc 私有函数**：在 libui 里包装私有表（module+0xb4..0x110）
  会导致 SurfaceFlinger 在 gralloc 互斥量上死锁、开机卡在 Lenovo logo。
  调试时必须只在目标进程、且只包装已知签名的槽位。

---

## 七、「经常性卡死」真凶：NetworkPolicyManagerService 的 latch 泄漏（2026-11-09）

### 现象

每次开机必然弹一次 `Process system isn't responding`，system_server 主线程卡 30 秒。
用户最初的抱怨"经常性卡死"就是这个。

### 证据

ANR trace（`/data/anr/anr_2010-01-05-21-24-46-956`）里 system_server 主线程：

```
"main" prio=5 tid=1 TimedWaiting
  at java.util.concurrent.CountDownLatch.await(CountDownLatch.java:278)
  at com.android.server.net.NetworkPolicyManagerService.systemReady(NetworkPolicyManagerService.java:815)
  at com.android.server.SystemServer.lambda$-com_android_server_SystemServer_75815(SystemServer.java:1752)
```

而 `NetworkPolicy` 处理线程（tid=41）**空闲在 epoll_wait** —— `initService` 已经跑完了，
但 latch 没被 countDown。

### 根因（AOSP 上游 bug）

`NetworkPolicyManagerService.initService()`：

```java
if (!isBandwidthControlEnabled()) {
    Slog.w(TAG, "bandwidth controls disabled, unable to enforce policy");
    return;                       // ← 直接 return，跳过了 initCompleteSignal.countDown()
}
...
initCompleteSignal.countDown();   // 只有走完全程才会执行
```

本机 `isBandwidthControlEnabled()` 返回 false（netd 的 bandwidth 控制不可用），
所以每次开机都走早退分支 → latch 永远是 1 → `systemReady()` 等满 30 秒 → ANR。

大多数设备 bandwidth control 是开着的，所以这个 bug 不显现。

### 修复

把 `countDown()` 移进 `finally`，任何退出路径（早退、异常、正常）都释放：

```java
} finally {
    initCompleteSignal.countDown();
    Process.setThreadPriority(oldPriority);
    Trace.traceEnd(Trace.TRACE_TAG_NETWORK);
}
```

### 验证

- 日志只有 `B8000 initService start`，没有 `B8000 readPolicyAL done`
  → 确实走了早退分支
- 本次开机 **ANR 数 = 0**，`/data/anr/` 没有新文件
- 修复前每次开机必有一次 30 秒主线程阻塞

### 附带教训

- `adb push` 在这台机器上 **>1MB 就会把 adbd 打死**（`failed to read copy response`）。
  传大文件必须切成 200KB 分片：`split -b 200000` → 逐片 push → 设备上 `cat c* > file`。
  一次 `adb push` 到 /system 失败时把 `services.jar` 弄没了（0 字节后消失），
  靠 javalib.jar 分片恢复。
- `m services` 的 dexpreopt 在这台宿主上过不去
  （`Failed to mmap at expected address ... instead of 0x7039b000`，setarch -R 也无效）。
  绕过办法：直接构建 `out/target/common/obj/JAVA_LIBRARIES/services_intermediates/javalib.jar`，
  推到 `/system/framework/services.jar`，删掉旧 `oat/arm/services.odex`，让它 JIT 运行。

## 八、更正：fb0 不能用来判断原厂 HWC 是否在显示

之前我用 `fbgrab` 读 fb0 看到 Lenovo logo，就判定原厂 HWC 没有呈现 —— **这是错的**。
摄像头拍到画面正常。

原因：原厂 HWC 走 **overlay**，显示引擎直接扫描图层 buffer，**根本不写 fb0 内存**。
`dumpsys SurfaceFlinger` 的 `HWC Compose State` 显示 `f=1`（= HWC_OVERLAY），
证实 overlay 路径是通的。

原厂 HWC 的真实问题只剩 `getMVA(...) failed 1`（每秒约 10 次）：
overlay 帧能显示，需要 GPU 合成（FB target）的帧因为拿不到 MVA 而变黑 → 屏幕闪烁。
`getMVA` 走 gralloc_extra 设备的 `+0x50`，本机内核没有 `/dev/m4u`、ion 也没有
`ION_CMD_GET_MVA`，所以必然失败。

结论：**判断显示状态一律用摄像头；fb0 只在确定走 GPU 合成路径时才有意义。**

---

## 九、应用窗口崩溃：已把范围压缩到「PVR 查了一个从未注册的 buffer」

### 运行时证据（libui 里给 gralloc 私有槽位加日志）

在 `b8000_gralloc0_wrap.cpp` 里同时包装两个私有入口：
- `module+0xf8` = `gralloc_module_map`
- `module+0xc8` = get params

launcher 进程里一次崩溃的完整序列：

```
b8wrap install module=... map=... get=...
b8wrap get ENTER magic=0x113 usage=0xb33  -> 0     ← 窗口 buffer，查到了
b8wrap map ENTER magic=0x113 usage=0xb33  -> 0
b8wrap get ENTER magic=0x113 usage=0x300  -> 0
b8wrap get ENTER magic=0x113 usage=0x300  -> 0
b8wrap get ENTER magic=0x100 usage=0x300  -> -22   ← 查不到，ID=256
b8wrap get ENTER magic=0x100 usage=0x300  -> -22
OpenGLRenderer: glViewport error! GL_INVALID_VALUE -> SIGABRT
```

**结论：**
- 窗口 buffer 本身是好的（magic=0x113，`module+0xc8` 和 `+0xf8` 都返回 0）
- PVR 随后又查了一个 **magic=0x100（或 0x0）** 的 buffer —— 这个 buffer 在本进程里**从未注册过**
- `importBuffer` 只出现过一次（magic=0x113），launcher 自己也没有分配过 buffer
- 所以那个 0x100/0x0 的 handle 来源不明：不是 dequeue 出来的窗口 buffer

调用点（gdb 不可用时用 `__builtin_return_address(0)` + `dladdr` 拿到）：

```
b8wrap get magic0 ra0=... libpvrANDROID_WSEGL.so+0xd93
```

`+0xd93` 落在 `WSEGL_GetDrawableParameters`（文件偏移 0xcb8）里，
该处 `ldr sl, [ip, #0x3c]` 然后读 `[sl+0x18]`(magic) / `[sl+0x1c]`(flags)。

`ANativeWindowBuffer::handle` 在 4.4 和 8.1 都是 **0x3c**（已逐字段核对，
8.1 是 `common/width/height/stride/format/usage_deprecated/layerCount/reserved[1]/handle`），
所以偏移没错；是 `handle` 指向的那块内存里 magic 就是 0。

### 已排除

- `Surface::dequeueBuffer` 出来的 buffer 未注册 → 已试过在 dequeue 时补
  `GraphicBufferMapper::importBuffer()`，**无效**（那个 buffer 本来就已经注册好了），
  而且这个改动会让 shim 的 client target `lock()` 失败（`client target lock failed`
  → 屏幕停在 Lenovo logo），**已回滚**。
- `initWithHandle(WRAP_HANDLE)` 补注册 → 实测这条路径根本没被走到（无日志）。

### 下一步

需要确认那个 magic=0/0x100 的 handle 到底是哪个 buffer。可行手段：
1. 在 `WSEGL_GetDrawableParameters` 里 dump `[ip+0x3c]` 指针和它周围 32 字节
   （需要运行时插桩，静态分析到此为止）
2. 或者换思路：既然窗口 buffer 本身可用，检查 PVR 是否在查「上一帧/下一个 slot」的 buffer，
   把该 BufferQueue 的所有 slot 都提前注册

---

## 十、应用窗口崩溃：最后一个未解点（2026-11-09 凌晨）

### 先更正一个我自己搞错的结论

我一度以为 8.1 的 `ANativeWindowBuffer::handle` 从 0x3c 挪到了 0x44，
**这是错的**。实测（`offsetof` 编译期常量 vs 运行时差值）：

```
offsetof(ANativeWindowBuffer, width)  = 32 (0x20)
offsetof(ANativeWindowBuffer, handle) = 60 (0x3c)
sizeof(android_native_base_t)         = 32 (0x20)
sizeof(ANativeWindowBuffer)           = 96 (0x60)
```

`handle` 确实在 ANB 内 **0x3c**，和 4.4 完全一致。
我算出的 0x44 是因为 `GraphicBuffer` 对象里 **ANB 子对象从 +8 开始**
（前面 8 字节是别的基类/虚表指针），而日志里打印的 `gbuf.get()` 是
GraphicBuffer 起点，不是 ANB 起点。错位两个字，把 magic 读成了 `rfb_`。

修正后的正确解读（`buf+8` 起算）：

```
ANB+0x00 5f626672   magic "rfb_" (= ANDROID_NATIVE_BUFFER_MAGIC)  ✓
ANB+0x04 00000060   version = 96 = sizeof(ANB)                    ✓
ANB+0x18 b5e2828d   incRef
ANB+0x1c b5e28299   decRef
ANB+0x20 00000500   width  = 1280
ANB+0x24 00000320   height = 800
ANB+0x28 00000500   stride = 1280
ANB+0x2c 00000001   format = 1
ANB+0x34 00000001   layerCount = 1
ANB+0x3c b5ba2ae0   handle  ← 正确
```

**结论：ANB 布局没有 ABI 漂移，这条线索排除。**

### 现在卡在哪

`sfsurf`（真 Surface + EGL window surface，稳定复现）的完整时序：

```
b8000 importBuffer handle=0xb60239c0 magic=0x490 ok        ← 跨进程 buffer 注册成功
b8000 dequeue handle=0xb60239c0 magic=0x490 usage=0xb33    ← dequeue 成功，buffer 有效
IMGSRV: gralloc_module_map: Cannot map buffer ID=3052367872  ← 传进去的是垃圾指针
b8wrap get FAIL magic=0x0
b8wrap get FAIL DRAWABLE r4=0xb6042008: 5f776e64 0000006c ... [0x3c]=0
```

- `drawable+0x3c`（PVR 存放 buffer handle 的位置）**是 0**
- 也就是说 PVR 的窗口 drawable **从来没有拿到 buffer**
- 但 `dequeueBuffer` 明明成功返回了一个已注册的有效 buffer

### 已排除

| 假设 | 状态 |
|---|---|
| 跨进程 buffer 未注册 | 排除（registerBuffer 成功，magic 有效） |
| ANB 布局 4.4→8.1 漂移 | 排除（handle 都在 0x3c） |
| dequeueBuffer 失败 | 排除（返回 0，slot 有效） |
| buffer 被提前释放 | 未见 `free_handle`/`cancelBuffer` 作用于该 handle |
| 我方 importBuffer 调试代码污染 | 已精简为只 register + 一行日志，现象不变 |

### 下一步

PVR 的 drawable 为什么拿不到 buffer，只能在 WSEGL 层看调用顺序。
计划：从 libui 里 `dlopen("libpvrANDROID_WSEGL.so", RTLD_NOLOAD)` →
调 `WSEGL_GetFunctionTablePointer()` 拿到跳表 → `mprotect` 后替换
表项 [4] CreateWindowDrawable、[7] SwapDrawable，记录调用顺序和参数。

---

## 十一、WSEGL 跳表探针上线 + 一个需要修正的判断（2026-11-09 中午）

### 探针

新增 `frameworks/native/opengl/libs/EGL/b8000_wsegl_hook.cpp`：
`eglCreateWindowSurface()` 入口处 `dlopen("libpvrANDROID_WSEGL.so", RTLD_NOLOAD)`
→ `WSEGL_GetFunctionTablePointer()` 拿跳表 → `mprotect` 后替换表项
[4] CreateWindowDrawable、[5] CreatePBufferDrawable、[6] DeleteDrawable、
[7] SwapDrawable、[12] GetDrawableParameters、[13] ConnectDrawable。

**工作正常**（bootanimation 进程的完整时序）：

```
CreateWindowDrawable  -> 0
GetDrawableParameters -> 0   x3
ConnectDrawable       -> 0   x2
GetDrawableParameters -> 0   (内部触发 dequeue + importBuffer + gralloc map, 全部成功)
SwapDrawable          -> 0
```

### 修正：drawable+0x3c 不是裸的 buffer handle

之前我按「`+0x3c` = ANativeWindowBuffer* 或 handle*」解读，**是错的**。

正常工作的 drawable 里 `+0x3c = 0x5f666c61`（"afl_"），是一个嵌套结构的 magic，
不是指针。而失败的 drawable 里 `+0x3c = 0` 表示该嵌套结构还没初始化 ——
但即便如此，`GetDrawableParameters` 仍返回 0（成功）。

所以「drawable 没有 buffer 所以失败」这个结论**不成立**，需要重新审视。

### 当前设备状态（摄像头确认）

- 屏幕：**全黑**（有背光、有反光）
- `b8000.hwc.stat = n=2 c=1 t=1 f=60 p=60` → 合成/呈现链路正常，60 帧已翻页
- 内容黑是因为 launcher 起不来、退到 `FallbackHome`（纯黑）
- launcher 每 ~3 秒 SIGABRT 一次，**而且崩溃点提前了**：现在在 EGL 初始化阶段
  （`hasWideColorDisplay retrieved: 0` 之后立刻 abort，没有任何 EGL/GL 日志）
- A/B 验证：换回旧 libEGL（4354f1f2，不含 WSEGL 探针）**现象完全一样**
  → 不是新探针引起的

### 障碍：拿不到 abort 原因

`crash_dump32` 报 `failed to resend signal during crash: Operation not permitted`，
tombstone 全是空的（`tombstone_37` 只有一行 "failed to wait for signal"）。
所以 hwui 的 `LOG_ALWAYS_FATAL` 消息拿不到。

### 下一步

用 gdbserver 直接挂 launcher 的 RenderThread，catch SIGABRT 拿 backtrace 和 abort 消息。

---

## 十二、launcher 崩溃的精确调用序列（WSEGL 探针实测，2026-11-09）

```
b8000win createWindowSurface 1280x800 fmt=1        ← 窗口几何正常，不是 0x0
CreateWindowDrawable  d=0x9cd58008
GetDrawableParameters -> 9                          ← 第一次就失败
CreateWindowDrawable  (重试, 同一地址)
GetDrawableParameters -> 6                          ← 带 "Cannot map buffer ID=<垃圾>"
CreateWindowDrawable  (重试)
GetDrawableParameters -> 6
CreateWindowDrawable  (重试)
GetDrawableParameters -> 6
F OpenGLRenderer: glViewport error! GL_INVALID_VALUE (0x501)  → abort
```

对照：**能正常工作的进程**（bootanimation）同样的调用全部返回 0：

```
CreateWindowDrawable  -> 0
GetDrawableParameters -> 0
GetDrawableParameters -> 0
GetDrawableParameters -> 0
ConnectDrawable       -> 0
GetDrawableParameters -> 0
SwapDrawable          -> 0
```

### 已确认不是原因

- 窗口尺寸：`1280x800`，正常（我原以为是 0x0，实测否定了）
- 窗口格式：fmt=1，正常
- buffer 跨进程注册：`importBuffer ... ok`
- ANB 布局：handle 在 0x3c，与 4.4 一致

### 观察

- 失败时 `CreateWindowDrawable` 返回 0，但紧接着第一次 `GetDrawableParameters` 返回 9，
  之后重试返回 6（伴随 gralloc map 失败）。
- 也就是说 **drawable 建出来了，但拿不到 buffer 参数**；
  正常进程在建完之后立刻就能拿到。
- 说明差别在「drawable 创建时有没有绑定到窗口的第一个 buffer」。

### 下一步

1. 对比正常/失败窗口的 usage（`NATIVE_WINDOW_*` query / `perform`）
2. 在 WSEGL 层看 CreateWindowDrawable 内部是否调用 dequeueBuffer（挂 `Surface::dequeueBuffer` 日志，已有）
3. 若确认「创建时未 dequeue」，考虑在 `eglCreateWindowSurface` 之后主动 dequeue 一次

---

## 十三、launcher 窗口的完整调用轨迹（2026-11-09，最详细一版）

给 `Surface` 的 `hook_query` / `hook_perform` / `hook_dequeueBuffer_DEPRECATED` 全加了日志，
用 `adb logcat` 流式落盘（logcat 缓冲区转得太快，必须边跑边存）。

launcher（pid 19250）创建窗口表面到崩溃的完整序列：

```
query 17 (IS_VALID)      -> 1
query 0/1/2 (W/H/FMT)    -> 1280 / 800 / 1
perform 13               -> 0
perform 9                -> 0
CreateWindowDrawable     -> 0
query 2 (FMT)            -> 1
query 2/0/1              -> 1 / 1280 / 800
GetDrawableParameters    -> 0
GetDrawableParameters    -> 0
GetDrawableParameters    -> 0
perform 0 (SET_USAGE)    -> 0
query 8 (TRANSFORM_HINT) -> 0
query 6 (DEFAULT_W)      -> 1280
query 7 (DEFAULT_H)      -> 800
perform 8 (SCALING_MODE) -> 0
dequeue req=1280x800 usage=200 -> 1 slot=2          ← 成功
dequeue buf handle magic=0x6fb usage=0xb33          ← buffer 有效
importBuffer magic=0x6fb ok
b8wrap map ENTER magic=0x6fb -> 0                   ← gralloc 映射成功
GetDrawableParameters    -> 0
GetDrawableParameters    -> 0
GetDrawableParameters    -> 9                       ← 失败，且没有任何 gralloc 报错
CreateWindowDrawable (重试) -> 0
GetDrawableParameters    -> 6
CreateWindowDrawable (重试) -> 3
...
glViewport error! GL_INVALID_VALUE -> abort
```

### 关键结论

1. **buffer 本身完全正常**：dequeue 成功、magic=0x6fb、importBuffer ok、gralloc map 返回 0。
2. 第 6 次 `GetDrawableParameters` 返回 **9**，此时**没有任何 gralloc 错误** ——
   所以这一次不是 buffer/映射问题，而是驱动对 drawable 本身判了错。
3. drawable 的 `+0x3c` 全程稳定是 `0x55`，不是变化的因素。
4. drawable 里 `+0x38`/`+0x40` 是 `0x716e9544`/`0x716c57a4` 这类**栈地址**，
   看着像是「指向创建时栈上临时数据的悬垂指针」。

### 与正常进程的差异

正常进程（bootanimation，pid 16262）在同一步调的是
`perform 6 (SET_BUFFERS_DIMENSIONS)`，而 launcher 调的是 `perform 0 (SET_USAGE)`。
是否相关还需确认。

### 下一步

1. 查清 WSEGL 错误码 9 的含义（在 blob 里找错误字符串/返回路径）
2. 确认 drawable 里那两个栈指针是不是悬垂的（创建函数返回后失效）

---

## 十四、错误码 9 的含义（读 blob 反汇编，非猜测）+ 一个关键新发现

### 公开的 wsegl.h 只到 8

网上可查的 `wsegl.h`（v1/v2，Qt/wayland-wsegl 等）错误码枚举：

```
WSEGL_SUCCESS = 0
WSEGL_CANNOT_INITIALISE = 1
WSEGL_BAD_NATIVE_DISPLAY = 2
WSEGL_BAD_NATIVE_WINDOW = 3
WSEGL_BAD_NATIVE_PIXMAP = 4
WSEGL_BAD_NATIVE_ENGINE = 5
WSEGL_BAD_DRAWABLE = 6
WSEGL_BAD_CONFIG/BAD_MATCH = 7
WSEGL_OUT_OF_MEMORY = 8
```

我们的驱动跳表版本号是 **4**，比公开头文件新，所以 9 是私有扩展码。

### 反汇编确认 9 的来源

`WSEGL_GetDrawableParameters`（文件偏移 0xcb8）在 0x100c 调用辅助函数 **0x6f8**，
把返回值放进 r7 再原样返回。0x6f8 里：

```
6fc: r0 = [drawable+24]      ; 缓存的旧值
706: if (r0 == r1) goto 73c  ; 没变就继续正常流程
712: 查表 ...
716: if (表项 == 0) goto 730
718: 清 [drawable+72..]
720: r0 = 9                  ; ← 返回 9
724: [drawable+32] = 1
726: [drawable+24] = r1      ; 把新值写进缓存
728: [drawable+28] = r2
72c: return 9
```

也就是说 **9 = 「参数变了，我已经把新值缓存下来了」**，本质是个通知而不是错误。
但 `GetDrawableParameters` 在 0x101e 把 9 和 6 一样当成错误往上抛，
IMGegl 收到后就当失败处理。

### 实测：重试拿不到好结果

在 EGL 层给 `GetDrawableParameters` 加了「返回 9 就再调一次」：

```
GetDrawableParameters -> 9, retry -> 6
```

第二次返回 6（WSEGL_BAD_DRAWABLE），所以**简单重试解决不了**。

### 关键新发现：失败的 gralloc map 不经过我们包装的那个模块实例

同一个进程（pid 19493）的时序：

```
b8wrap install module=0x9d673390 ...          ← 我们包装的实例
importBuffer magic=0x710 ok
b8wrap map ENTER magic=0x710 -> 0             ← 成功的 map 走我们的包装
GetDrawableParameters -> 0
GetDrawableParameters -> 0
IMGSRV: gralloc_module_map: Cannot map buffer ID=7696581394432   ← 失败的 map
GetDrawableParameters -> 9, retry -> 6
```

**失败的这次 map 完全没有 `b8wrap map ENTER` 日志** ——
说明 PowerVR 用的 gralloc 模块**不是** libui 里 `hw_get_module()` 拿到的那一个实例。

这解释了之前很多矛盾：我们一直在补丁一个实例，而驱动用的是另一个。
最可能的原因是 Android 8.1 的 **linker namespace**：日志里有
`Loading /vendor/lib/hw/gralloc.mt6589.so from current namespace instead of sphal namespace`，
不同 namespace 下 `hw_get_module` 可能各加载一份。

### 下一步

hook `hw_get_module` / `hw_get_module_by_class`，记录每次请求返回的 module 指针，
确认进程里到底有几个 gralloc 实例，以及 PVR 用的是哪一个。

---

## 十五、证伪「两个 gralloc 实例」+ 一次我自己造成的回归（2026-11-09）

### 证伪：进程里只有一个 gralloc 模块实例

给 `libhardware` 的 `hw_get_module_by_class()` 加日志（记录调用者），
launcher 进程里四个调用者拿到的是**同一个指针**：

```
get_module gralloc module=0x9d77a390 caller=libIMGegl.so
get_module gralloc module=0x9d77a390 caller=libpvrANDROID_WSEGL.so
get_module gralloc module=0x9d77a390 caller=android.hardware.graphics.mapper@2.0-impl.so
get_module gralloc module=0x9d77a390 caller=libui.so
```

所以「linker namespace 导致两份实例」的猜测**不成立**。

那么失败那次 map 为什么不经过我们的包装？只能是
**PowerVR 在自己初始化时就把 module+0xf8 的函数指针缓存下来了**，
而 libui 的包装是后来才装上的。

### 回归：过早包装 gralloc 私有槽位会打死 surfaceflinger

我在 libEGL 的构造函数里、以及 libhardware 的 `load()` 之后直接替换
module+0xc8/+0xf8，结果：

```
F libc: Fatal signal 11 (SIGSEGV), fault addr 0x0 in tid ... (surfaceflinger)
F libc: Fatal signal 11 (SIGSEGV), fault addr 0x4 in tid ... (surfaceflinger)
```

surfaceflinger 崩成僵尸，系统卡在 Lenovo logo 起不来。
（这和早先那条教训一致：包装 gralloc 私有表会让 SF 死锁/崩溃，只能包装已知签名的槽位。）

**已回滚**：libEGL 去掉早期包装、libhardware 恢复原样，
重新编译并刷回 `libhardware.so`（08f52300）和 `libEGL.so`（e47fae7e），
重启后 `sys.boot_completed=1`，HWC `f=90 p=90` 恢复。

### 下一步（更安全的做法）

只在**非 surfaceflinger 进程**里做早期包装，或者
从 `eglInitialize` 之前装（那时 SF 还没用到这些槽位）。
另外必须给包装函数加参数校验，SF 调用这些槽位时的签名和 PowerVR 不同。

---

## 十六、早期包装 gralloc 槽位的结论：不可行（2026-11-09 下午）

### 实验

在 libEGL 的 `__attribute__((constructor))` 里、`hw_get_module("gralloc")` 之后
直接替换 `module+0xc8`（get params）和 `module+0xf8`（map），
并跳过 surfaceflinger 进程、对指针做 mincore 可读性校验。

### 结果

- 包装确实装上了（日志有 `b8000gr install ... pid=...`），
  launcher 进程里能看到 `b8000gr map/get` 调用（调用者显示为 libui，
  说明是 libui 的包装再链到我们的）。
- **但系统随后崩了**：`system_server` 消失、`sys.boot_completed` 为空、
  adb 反复 offline、串口里只有 zygote/SF 活着。重启后依旧。
- 换回不含早期包装的 libEGL（ade29ee9）后重启，系统立刻恢复：
  `boot_completed=1`、`system_server`/`surfaceflinger` 正常、HWC `f=60 p=60`。

**结论：早期全局包装 gralloc 私有槽位会打死 system_server，不可行。**
（和之前 SF 那条教训一致，这次连 system_server 一起。）

### 附带确认的一件事

即使包装装上去了，**失败的那次 `gralloc_module_map: Cannot map buffer ID=<垃圾>`
依然不经过任何槽位包装**。结合「全进程只有一个 gralloc 实例」这个已证实的事实，
说明：**这次 map 是 vendor 模块内部自己调的**（在 `module+0xc8` 的实现里直接调用），
不是通过 `module+0xf8` 槽位。

所以从外部拦截这条路走不通，只能去解 vendor 内部「drawable 里那个 buffer 指针」的结构。

---

## 十七、离线逆向 WSEGL_GetDrawableParameters 的成果（2026-11-09）

用 Ghidra 反编译 `FUN_00010cb8`（= WSEGL_GetDrawableParameters，1730 字节，Ghidra 地址 0x10cb8）。

### 关键更正：窗口 drawable 就是 ANativeWindow 本身

函数开头 `if (*param_1 == 0x5f776e64)`，而
**0x5f776e64 = ANDROID_NATIVE_WINDOW_MAGIC**（`'_nwd'` 常量）。
所以 `param_1` 不是独立的 WSEGL 结构，**就是 ANativeWindow\***。
（我之前的「drawable 结构体」解读全部作废。）

### 驱动自己的每窗口记录（链表节点）

驱动用一个链表保存每个窗口的状态，节点字段（从反编译得到）：

| 偏移 | 含义 |
|---|---|
| +0x00 | ANativeWindow*（= 传入的 drawable） |
| +0x04 | 当前 ANativeWindowBuffer* |
| +0x08 | fence fd |
| +0x0c | sync 对象指针 |
| +0x18 | 缓存宽度 |
| +0x1c | 缓存高度 |
| +0x24 | 旋转 |
| +0x2c | 标志（是否已有 buffer） |
| +0x30 | 宽度（来自 handle+0x24） |
| +0x34 | 高度（来自 handle+0x28） |
| +0x38 | stride |
| +0x3c | handle |
| +0x40 | 格式 |
| +0x48/+0x4c | 缓存的 magic/flags |
| +0x50 | 链表 next |

### private_handle_t 布局（2026-11-24 实测更正）

```
+0x24 width   +0x28 height   +0x2c 1（不是 stride）
+0x38 size（字节，= stride * height * 4）
+0x4c stride  +0x50 height
```

`b8000-grallocstride` 在 1080/1280 宽 RGBA 上逐字段对比得出；之前记的
「+0x2c = stride」是错的，+0x2c 恒为 1。

### 错误码 9 的真正含义

`FUN_000106f8(record, width, height)` 是**尺寸缓存**：
缓存的宽高 > 0 且与新值不同时，写入新值并返回 9。
`GetDrawableParameters` 把 9 原样往上抛，IMGegl 当成失败。

### 窗口路径的完整状态机

```
没有 buffer（record+0x2c == 0）:
    query(FORMAT) / query(WIDTH) / query(HEIGHT)
    perform(SET_BUFFERS_DIMENSIONS)
    dequeueBuffer()                      → 失败则 "Failed to de-queue buffer", 返回 3
    calloc(0x18) 建 sync 对象
    记录 buffer / fence / sync
有 buffer:
    FUN_000106f8(record, handle+0x24, handle+0x28)   尺寸没变 → 0
    MapBufferObtainParams()                          → "Mapping buffer failed"
    填 WSEGLDrawableParams（宽/高/stride/格式/地址）
SwapDrawable:
    queueBuffer()
    FUN_000107d0(buffer)
    record+0x04 = 0                      ← 清空 buffer 指针
```

### 错误字符串全表（来自 blob）

`Failed to de-queue buffer`、`Native buffer became NULL`、`Mapping buffer failed`、
`Failed to obtain buffer parameters`、`Failed to obtain minimal parameters`、
`Buffer pixel format was invalid`、`Unmapping previous buffer failed`、
`Unmapping buffer failed`、`Failed to import buffer sync object`、
`Failed to set buffer dimensions`、`Failed to query DEFAULT_WIDTH/HEIGHT/TRANSFORM_HINT`、
`R/RG remapping not possible...`、`Unrecognized magic`。

### 附带发现

ANativeWindow 的 `oem[4]`（偏移 0x34..0x43）在不同进程里内容不同：
正常进程里是字符串 `"vertex_half_float"`，失败进程里是 `0x19/0x716e9544/0x55/0x716c57a4`。
这块是未初始化内存（AOSP 不用它），驱动看起来也不读，暂时记下。

---

## 十八、驱动层面的 A/B：surfaceflinger 的窗口表面完全正常（2026-11-09）

从一次完整开机的日志里按进程统计 `GetDrawableParameters` 的成功/失败次数：

```
pid    ok  bad   进程
5485  155    0   surfaceflinger        ← 155 次全成功，0 次失败
5510    7    8   (fmt=4 的 565 表面)
5555    5    3   com.android.launcher
5700    5    3   com.android.launcher
6191    5    3   com.android.launcher
...     5    3   （每个 launcher 实例都一样）
```

**同一个驱动、同样是 1280x800 的窗口表面：SF 的 155 次全部成功，launcher 每次都是 5 次成功后失败。**

这是目前最干净的对照实验。说明问题不在「驱动不能用窗口表面」，
而在 launcher 这个使用者的某个差异上。

### 字段映射修正

- 驱动记录里 `record[0xf]`（偏移 0x3c）是**格式**，不是 handle。
- handle 在 **ANativeWindowBuffer + 0x3c**（`ANB->handle`）。
- `private_handle_t`：magic@0x18、flags@0x1c、**width@0x24、height@0x28、format@0x2c**。
  （用 512x384 的 buffer 实测验证过：+0x24=0x200、+0x28=0x180、+0x2c=1）

### 失败机理（现在能串起来了）

`GetDrawableParameters` 的「已有 buffer」分支：

```
record[1] = ANativeWindowBuffer*
handle = *(ANB + 0x3c)
FUN_000106f8(record, *(handle+0x24), *(handle+0x28))   ← 尺寸缓存比较
```

如果 handle 是垃圾 → 读到垃圾宽高 → 尺寸缓存判定「变了」→ 返回 9；
同时 `MapBufferObtainParams` 用这个垃圾 handle 去 map → `Cannot map buffer ID=<垃圾>`。

所以 launcher 的问题就是：**第 6 次调用时，驱动记录里的 ANB 指针（或它的 handle）已经失效**。

### 下一步

驱动把每个窗口的记录挂在 lib 内部的链表上（Ghidra 里是 `lib_base + 0xe94`）。
可以做一个运行时探针：遍历这条链表，找到 `node[0] == 当前 ANativeWindow` 的节点，
dump 它的 `[1]`（ANB）、`[6]/[7]`（缓存宽高）、`[0xf]`（格式）、
以及 `ANB+0x3c` 的 handle —— 就能看到它是什么时候变脏的。

---

## 十九、一次被我自己搞错的验证：fb0 写入是截断的（2026-11-09）

为了判断「面板到底有没有在扫 fb0」，我做了这个实验：
停掉 surfaceflinger，往 `/dev/graphics/fb0` 写全白，再拍照。

结果屏幕还是黑的，我一度得出「面板不扫 fb0」的结论。**这个结论是错的。**

原因是写 fb0 的写入被截断：

```
dd if=/dev/zero bs=4096 count=2100 | tr "\000" "\377" | dd of=/dev/graphics/fb0 ...
  → "3177 bytes transferred"
```

每次只有约 3KB 真正写进去，也就是说屏幕上最多只有最上面一两行变白，
剩下 8MB 全是原来的内容。所以照片里屏幕照旧是黑的，完全正常。

**更正：没有任何证据表明面板不扫 fb0。** 显示链路是好的。

### 显示链路其实是正常的，黑是「内容黑」

```
b8000.hwc.stat = n=2 c=1 t=1 f=30 p=30      ← 一直在翻页
b8000.hwc.cli  = ok ff808080                ← client target 左上角
b8000.hwc.src  = src=80808080 mid=00000000  ← 中心是纯黑
```

合成结果中心像素是 0x00000000。也就是说 **SF 的 GPU 合成输出本身是黑的**，
因为 launcher 一直崩、系统退到 FallbackHome（纯黑画面）。
黑屏是应用窗口崩溃的下游结果，不是显示故障。

### 另外：input swipe 的坐标在屏幕外

`input swipe 500 1000 500 1000 1000` 里的 y=1000 超出了 1280x800 的屏幕范围，
大概率没有产生有效触摸事件。有效坐标应落在 0..1279 x 0..799。

---

## 二十、探针命中：handle 在两次调用之间被清零（2026-11-09）

用反编译得到的偏移做了运行时探针（链表头在 `lib_base + 0x4034`，
节点 `+0x00`=窗口、`+0x04`=ANB、`+0x28`=状态、`+0x50`=next）。
探针一上就抓到了完整现场：

```
17.894  b8000rec node=0xb329c180 win=b32b5008 anb=b32ad288 ...
17.894  b8000rec   anb ... handle=b329c360
17.894  b8000rec   handle magic=0x61 flags=0x0 usage=0xb33 w=1280 h=800 fmt=1   ← 有效
17.894  b8wrap map ENTER magic=0x61 -> 0
17.894  GetDrawableParameters -> 0                                             ← 成功

        ... 31 毫秒，没有任何 dequeue ...

17.925  b8000rec node=0xb329c180 win=b32b5008 anb=b32ad288 ...                   ← ANB 还是同一个
17.925  b8000rec   handle magic=0x0 flags=0x0 usage=0x0 w=0 h=0 fmt=0          ← 全被清零！
17.925  gralloc_module_map: Cannot map buffer ID=0
17.925  MapBufferObtainParams: Mapping buffer failed
17.925  GetDrawableParameters -> 9, retry -> 6
17.958  b8000 free_handle pid=2420 handle=0xb329c360 magic=0x0 owner=1         ← free_handle 反而在后面
```

### 结论

**同一个 handle 指针 `b329c360`，在 31 毫秒内从「完全有效」变成「全零」。**

- 驱动记录里的 ANB 指针（`b32ad288`）没变
- ANB 里的 handle 指针（`b329c360`）也没变
- 但 handle 指向的内存被清零了

也就是说：**buffer 被释放了，而 PowerVR 的窗口记录还指着它。**

`free_handle` 的日志出现在 17.958，**晚于**清零时刻（17.925），
说明清零不是 free_handle 做的，而是更早的某次 `freeBuffer`/`gralloc->free` 做的
（MTK gralloc 释放时会把 handle 的 magic 等字段清零）。

### 这条结论同时解释了两件事

1. 为什么 `GetDrawableParameters` 会返回 9（尺寸缓存读到 0×0，判定「变了」）
2. 为什么 `gralloc_module_map` 报 `Cannot map buffer ID=0`（magic 是 0）

### 而且不是 launcher 独有

这次抓到的是 **BootAnimation 进程（pid 2420）**，说明开机动画和桌面
是同一个 bug。对照 SF 自己的表面 155/0 全成功 —— SF 的 buffer 从头到尾
由 SF 自己持有，不会被别人释放。

### 下一步

在 libui 里给 `GraphicBufferMapper::freeBuffer` / `unregisterBuffer`
和 `GraphicBuffer::~GraphicBuffer` 加日志（handle + 返回地址），
找出是谁在 PVR 还引用着的时候把这个 buffer 释放掉。

---

## 二十一、继续追「谁释放了 handle」（2026-11-09）

### 加了三个探针

- `GraphicBufferAllocator::free()` —— 打印 handle、magic 和调用者
- `Surface::queueBuffer()` —— 打印 buffer 和 handle
- `Surface::cancelBuffer()` —— 打印 buffer 和 handle

### 结果：不是走 allocator 释放的

失败发生的那一刻（同一进程、同一窗口）：

```
54.773  dequeue buf=0xb332d280 handle=0xb331c360 magic=0xa3
54.773  importBuffer 0xb331c360 magic=0xa3 ok
54.773  b8wrap map magic=0xa3 -> 0
54.773  GetDrawableParameters -> 0   (成功)
54.774  BootAnimationShownTiming
        ← 这 31 毫秒里没有任何 dequeue / queueBuffer / cancelBuffer / allocfree 日志
54.805  gralloc_module_map: Cannot map buffer ID=0
54.805  GetDrawableParameters -> 9, retry -> 6
```

`GraphicBufferAllocator::free` 的日志**一次都没在这个窗口里出现**，
`queueBuffer` / `cancelBuffer` 也没有。

### 关键新证据：内存不是被清零，是被释放后复用了

另一轮抓到的现场：

```
b8000rec   handle magic=0x0 flags=0x0 usage=0xa400dd88 w=140002 h=1 fmt=200
```

`usage`/`w`/`h`/`fmt` 是**随机值**，不是 0。说明这块内存
被 `free()` 之后又被别的分配复用了 —— 典型的 use-after-free。

### 所以

MTK 的 `private_handle_t` 内存在 PowerVR 还引用着的时候被释放了，
而且**不是**经过 `GraphicBufferAllocator::free` / `free_handle` 这两条我们已知的路径。

### 下一步：用 gdb 硬件观察点直接抓写入者

日志法已经到头了。可行做法：
1. 用探针拿到有效 handle 的地址（日志里已有，如 `0xb331c360`）
2. gdbserver 附加到目标进程，`watch *(int*)0xb331c360`
3. 让进程继续跑，谁写这个地址就断在谁身上，直接拿到调用栈

这是唯一能确定「谁释放的」的方法。

---

## 二十二、gdb 硬件观察点：确认 use-after-free（2026-11-09）

### 方法

在 libEGL 的探针里加了一个「暂停」开关：当 `b8000.hold=1` 且拿到有效 handle 时，
把进程 sleep 40 秒（并跳过 surfaceflinger，否则总是先被 SF 抢走）。

流程：
1. `setprop b8000.hold 1`，启动 launcher
2. 探针打印 `HOLD handle=0x... pid=...` 后停住
3. 主机 `adb forward tcp:5039 tcp:5039` + `gdbserver --attach`
4. `watch *(int*)<handle>`，continue

### 结果

```
Watchpoint 1: *(int*)0xa723aae0
Old value = 12
New value = -1235247748
0xb5db35a0 in ?? ()
#0  0xb5db35a0   → libc.so+0x195a0  = syscall
#1  0xb5de08ad   → libc.so+0x468ad  = __futex(void volatile*, int, int, timespec const*, int)
```

第一次命中更干净：

```
Old value = 12
New value = 0
0xb3a09668 in ?? ()      ← 紧跟在 svc 之后
```

### 解读

- 被监视的是 handle 的**第一个字**（`version`，正常值 12）
- 命中的写入发生在 `__futex` / `syscall` 路径上
- 也就是说：**这块内存已经被释放并复用**，复用者把它当成 futex/同步字在写

这解释了为什么读到的内容是「12 → 0」或「12 → 随机值」：
不是有人专门清零 handle，而是 handle 的内存被回收后交给了别人。

### 已排除

- 不是 `GraphicBufferAllocator::free` 释放的（加了日志，从未在该时刻触发）
- 不是 `GraphicBuffer::free_handle`（日志时间晚于损坏时刻）
- 不是 `Surface::queueBuffer` / `cancelBuffer`（该窗口内没有调用）
- 不是两个 gralloc 实例（已证实全进程只有一个 module 指针）

### 下一步

给 vendor gralloc 的 `alloc_device_t::free` 装包装（我们有 `gralloc0AllocDev()`，
可以直接改 `dev->free`），打印 handle 和调用者 —— 这是 MTK 释放
`private_handle_t` 的唯一入口，能直接抓到释放者。

---

## 二十三、包装 alloc_device_t::free 的收获（2026-11-09）

在 `b8000_gralloc0.h` 里加了 `b8_alloc_free_install()`：拿到 alloc_device_t 后
替换 `dev->free`，打印 handle / magic / usage / 调用者。

### 结果一：包装本身工作正常

```
b8000 wrap alloc free dev=0xb5bb2540 orig=0xb4625ee5 pid=11144
b8000 devfree pid=11144 handle=0xb5ba2fc0 magic=0x27f usage=0xb33 from /system/lib/libui.so
```

（pid 11144 = surfaceflinger，正常释放自己的 buffer）

### 结果二：应用进程里根本没有安装包装

应用进程（pid 11162）的日志只有：

```
gralloc0 module=0xb22e3390 api=0.2
importBuffer 0xb321c360 magic=0x27f usage=0xb33 fd=13 ok
```

**没有 `b8000 gralloc0 alloc`，也没有 `wrap alloc free`。**
因为应用进程从不 `allocate`，它只是 `importBuffer` 接收 SF 分配的 buffer。
包装只在 `GraphicBufferAllocator::allocate` 里安装，所以应用进程里没装上。

### 结果三：时间线（同一次崩溃）

```
22.826  app  importBuffer 0xb321c360 magic=0x27f ok
22.826  app  dequeue buf=0xb322d280 handle=0xb321c360 magic=0x27f
22.826  app  b8000rec handle magic=0x27f ... (有效)
22.861  app  b8000rec handle magic=0x0 ...   ← 损坏（27ms 后）
22.861  app  gralloc_module_map: Cannot map buffer ID=0
22.888  app  free_handle handle=0xb321c360 magic=0x0 owner=1   ← 晚于损坏
22.889  SF   free_handle handle=0xb5ba2fc0 magic=0x27f owner=2  ← SF 释放同一个 buffer
```

### 关键点

- 应用进程里那块 handle 内存**在它自己的 GraphicBuffer 析构之前**就已经失效
- SF 在 28ms 后才释放底层 buffer（magic 同样是 0x27f，是同一个 buffer）
- 应用进程里没有任何我们已知的释放路径触发

所以失效发生在**应用进程内部**，且不经过 GraphicBuffer / GraphicBufferAllocator /
alloc_device_t::free 这三条路径中的任何一条。

---

## 二十四、A 路线：gdb 观察点 + 断点，结果与意外（2026-11-09）

### 配置修正（关键）

之前的 backtrace 全是坏的，原因是没加载符号。加上：

```
set sysroot /home/aa/source/android-go/out/target/product/b8000/symbols
set solib-search-path .../symbols/system/lib
sharedlibrary
```

之后 backtrace 就能用了。

### 观察点命中的上下文

```
Watchpoint 1: *(int*)0xa71b2ae0
Old value = 12
New value = -1252631172
#0  syscall () at bionic/libc/arch-arm/bionic/syscall.S:45
#1  __pthread_cond_timedwait(...)  at bionic/libc/private/bionic_futex.h:48
#2  0xb550eb9c
```

写入来自 **pthread 条件变量等待**，即这块内存已被复用成同步对象。

### 意外：free / munmap / madvise 断点一次都没命中

用符号正确设置了三个条件断点（针对同一个 handle 地址）：

```
Breakpoint 1 at 0xb3df6488: malloc_common.cpp, line 89      (free)
Breakpoint 2 at 0xb3e28378: syscalls/munmap.S, line 8
Breakpoint 3 at 0xb3e28210: syscalls/madvise.S, line 8
```

整个运行过程中**三个断点都没有命中**，进程最后是正常的
`glViewport → LOG_ALWAYS_FATAL → abort`。

### 这说明

那块 handle 内存**不是**通过 `free()` / `munmap()` / `madvise()`
在应用进程里被释放的，但它确实被复用了。

剩下的可能：
- `realloc()` 内部释放（不走 `free` 符号）
- 分配器自己的 purging / decay 路径
- 该内存本来就属于某个更大的块，被整体回收

### 下一步

1. 把 `realloc` 也加进断点
2. 改成监视 **ANB 指针**（驱动缓存的是 ANB，handle 是从 ANB+0x3c 读出来的）
3. 或者直接在 `native_handle_create` 处下断点，记录这块内存的「出生」，
   再在分配器层面看它的「死亡」

---

## 二十五、定位到「表面销毁/重建」这个时刻（2026-11-09）

### 先排除一个假设：驱动只有一条记录

给探针加了「打印所有匹配节点 + 总节点数」：

```
b8000rec window 0xb3235008: 1 matches / 1 nodes
```

整个进程里始终只有 1 个节点。所以我们 dump 的就是驱动实际使用的那个，
「拿错记录」的假设排除。

### 损坏时刻的完整现场

```
10.400  CreateWindowDrawable d=0xb3235008
10.401  -> 0
10.426  importBuffer 0xb321c360 magic=0x34a ok
10.426  b8wrap map magic=0x34a -> 0
10.426  GetDrawableParameters -> 0            ← 成功拿到 buffer
10.427  BootAnimationShownTiming              ← 第一帧画完
10.458  handle magic=0x0 flags=0x0 usage=0x0 w=0 h=0 fmt=0   ← 全零
10.458  gralloc_module_map: Cannot map buffer ID=0
10.458  GetDrawableParameters -> 9
10.459  CreateWindowDrawable (同一 window，新参数)
10.459  DeleteDrawable -> 0
10.460  CreateWindowDrawable ...
```

### 结论

损坏的时刻**精确对应「应用画完第一帧、销毁并重建窗口表面」**：

- 10.426 驱动成功拿到 buffer
- 10.427 应用报告第一帧完成
- 10.458 驱动记录里的 buffer 已经失效
- 10.459 表面被重建（CreateWindowDrawable → DeleteDrawable → CreateWindowDrawable）

也就是说：**应用在销毁表面时释放了 buffer，而 WSEGL 的记录仍然指着它，
下一次 GetDrawableParameters 就踩到已释放的内存。**

### 这条证据的价值

之前只知道「某个时刻 handle 变脏」。现在知道它发生在
**表面销毁/重建的边界上**，而不是绘制过程中间。

### 下一步

1. 给 `eglDestroySurface` 加日志，确认它和损坏时刻的先后
2. 确认 `DeleteDrawable` 是否真的把驱动记录里的 buffer 引用清掉了
3. 如果 DeleteDrawable 清得晚，那就是 IMGegl 的调用顺序问题（我们这侧可修）

---

## 二十六、销毁顺序与「记录没被清掉」（2026-11-09）

### 加了两个探针

- `eglDestroySurface()` —— 打印 surface 指针和它绑定的 window
- `DeleteDrawable` 之后打印驱动记录链表的节点数

### 结果一：失败时的 destroySurface 是「空窗口清理路径」

```
b8000win destroySurface pid=16853 surface=0xb5c1b108 win=0x0
```

`win=0x0` —— 这是 `eglCreateWindowSurface` 失败后清理那个半成品 surface，
不是正常销毁。

### 结果二：DeleteDrawable 之后记录还在

```
b8000wsegl DeleteDrawable -> 0 (list now: 1 nodes)
```

调用 `DeleteDrawable` 之后，驱动链表里**仍然有 1 个节点**。

### 结果三：失败进程的完整时序（bootanimation, pid 16871）

```
37.202  CreateWindowDrawable d=0xb3235008
37.213  ConnectDrawable -> 0  (两次)
37.229  importBuffer 0xb321c360 magic=0x388 ok
37.229  b8wrap map magic=0x388 -> 0
37.230  GetDrawableParameters -> 0        ← 成功
37.231  BootAnimationShownTiming          ← 第一帧
37.264  handle magic=0x0                  ← 34ms 后失效
37.264  Cannot map buffer ID=0
37.264  GetDrawableParameters -> 9
```

**关键：这中间没有 SwapDrawable，也没有 queueBuffer。**
应用拿到 buffer、画完第一帧，但没有 swap，buffer 就被释放了。

### 目前的完整因果链（已证实的部分）

1. 应用创建窗口表面 → 驱动建记录 → dequeue buffer → 映射成功 → 绘制
2. 应用没有 swap（或者 swap 没走到 WSEGL）
3. buffer 被释放 → handle 内存被回收
4. 驱动的记录仍指向那个 buffer
5. 下一次 GetDrawableParameters 读到垃圾 → 返回 9 → IMGegl 当失败
6. hwui 拿到无效尺寸 → glViewport(GL_INVALID_VALUE) → abort

### 待解的矛盾

我们的 `GraphicBufferMapper::freeBuffer` 补丁在 gralloc0 模式下**直接返回不释放**，
按理 handle 内存不应该被回收。但观察到的却是「内存被回收并复用成 condvar」。
说明还存在一条我们没覆盖的释放路径。

---

## 二十七、突破：immortal handle 生效，开机动画在屏幕上显示出来了（2026-11-09）

### 做法

在 libEGL 的 WSEGL 钩子里加了 `pinHandle()`：
每次 `GetDrawableParameters` 之前，如果窗口 drawable 的记录里有有效的 ANB 和 handle，
就 `malloc` 一份 handle 副本、用 vendor gralloc 的 `registerBuffer` 注册，
然后把 `ANB->handle` 指向这份**永不释放**的副本。

### 关键观察

```
47.821  importBuffer 0xa72baae0 magic=0x3bd usage=0xb33 fd=78 ok
47.821  b8wrap map magic=0x3bd -> 0
47.821  GetDrawableParameters -> 0
47.821  Loading gralloc.mt6589.so from current namespace...
47.822  E/ion: ioctl c0084905 failed with code -1: Bad file descriptor
47.822  immortal handle 0xa72baae0 -> 0xa72baae0 magic=0x3bd register=0
47.822  rec handle magic=0x3bd  (有效)
```

注意 `malloc` 返回的地址和原 handle **完全相同** —— 说明原 handle 在那之前
就已经被释放了（freed 内存仍保留旧内容，所以 magic 还读得到）。
我们接管这块内存后，它就不会再被别人复用。

### 结果：摄像头确认开机动画显示出来了

之前一直黑屏（有背光）。加上这个修复后，摄像头拍到了完整的
**"android" 开机动画字样**，屏幕正常显示。

这是第一次有应用窗口表面真正在 PVR 栈上显示出内容。

### 当前状态

```
sys.boot_completed = 1
launcher           = 运行中（17608）
GetDrawableParameters 成功次数 = 5682
glViewport error   = 0
```

### 遗留问题

`service.bootanim.exit 1` 让开机动画退出后，launcher / Settings 的窗口
显示为空白（背光正常、SF 层存在，但画面无内容），且 SF 的合成计数不再增长。
下一步要查这一段。

---

## 二十八、桌面出来了（2026-11-09）

### 摄像头确认

重启后：

1. 开机动画正常显示（"android" 字样）
2. 锁屏时钟正常显示
3. 一次滑动后，**launcher 桌面完整显示**：
   - 顶部搜索栏
   - 状态栏
   - 应用图标（图库、设置）
   - 滑动时画面正常更新（`f` 从 2250 → 2370）

这是 4.4 的 PVR blob 在 8.1 上第一次真正驱动出应用界面。

### 关键修复回顾

| # | 修复 | 文件 |
|---|---|---|
| 10 | **immortal handle**：把驱动缓存的 gralloc handle 复制一份、注册、永不释放 | libEGL `b8000_wsegl_hook.cpp` |

前 9 个是之前修好的（EGLImage 自递归、GL 入口自递归、gralloc0 直连、
registerBuffer、usage 0x8000 掩码、HWC 合成顺序、present 路径、等）。

### 当前遗留

- 触摸事件只在前几秒有效，之后点击无响应（滑动能触发几帧，点击无反应）
- 系统空闲后 `f` 不再增长（这一条本身可能是正常的：没有新帧就不合成）

### 一个重要的观察

`malloc` 复制 handle 时返回的地址**与原 handle 完全相同**，
证明原 handle 在 `importBuffer` 之后立刻就被释放了 —— 这正是
「驱动记录指向已释放 handle」的根源，immortal handle 正好绕开了它。

---

## 二十九、「卡住」的真因：输入被 SystemUI 的全屏 StatusBar 窗口吃掉（2026-11-09）

界面本身是好的 —— 摄像头拍到 launcher 桌面和应用抽屉（计算器、日历、时钟、
联系人、邮件、文件、图库、相机、设置、Play 商店）全部正常渲染。

但触摸无响应。`dumpsys input` 给出了答案：

```
FocusedWindow: name='Window{42204fc u0 StatusBar}'

0: name='Window{... StatusBar}', hasFocus=true, canReceiveKeys=true,
   frame=[0,0][1280,800], touchableRegion=[0,0][1280,800], ownerPid=886
3: name='Window{... com.android.launcher/...Launcher}', hasFocus=false,
   frame=[0,0][1280,800], ownerPid=1410
```

**SystemUI 的 StatusBar 窗口是 1280x800 全屏、并且持有焦点、可触摸区域也是全屏。**

- 所有触摸都被送到 SystemUI 的 StatusBar 窗口
- launcher 窗口 `hasFocus=false`，永远收不到输入
- SystemUI 主线程在 epoll 空闲（**不是** ANR、不是死锁）

所以「卡住」不是 GPU 问题，是**窗口焦点/触摸区域**问题。

### 正常情况

StatusBar 窗口应该只有顶部一条（约 24~25px）可触摸，
launcher 应该持有焦点。现在这两条都不对。

### 下一步

查为什么 StatusBar 的 `touchableRegion` 变成了全屏、以及 launcher 为什么失焦。
可能方向：
- SystemUI 的 status bar 高度计算（160dpi 下应为 25dp）
- WindowManager 的 focus 计算
- 之前那次 SystemUI ANR 是否留下了坏状态

---

## 三十、真相：不是卡死，是锁屏（keyguard）挡住了输入（2026-11-09）

### 定位过程

`dumpsys input` 显示：

```
FocusedWindow: name='Window{42204fc u0 StatusBar}'
StatusBar: hasFocus=true, frame=[0,0][1280,800], touchableRegion=[0,0][1280,800]
Launcher : hasFocus=false
```

翻 AOSP 8.1 的 `StatusBarWindowManager.java`：

```java
private void applyHeight(State state) {
    if (isExpanded(state)) mLpChanged.height = MATCH_PARENT;
    else                     mLpChanged.height = mBarHeight;
}
private boolean isExpanded(State state) {
    return !state.forceCollapsed && (state.isKeyguardShowingAndNotOccluded()
            || state.panelVisible || ...);
}
private void applyFocusableFlag(State state) {
    ...
    } else if (state.isKeyguardShowingAndNotOccluded() || panelFocusable) {
        mLpChanged.flags &= ~FLAG_NOT_FOCUSABLE;   // 变成可聚焦
```

**只要 keyguard 在显示，SystemUI 的 StatusBar 窗口就是全屏 + 可聚焦。**
这是 AOSP 的正常设计 —— 锁屏本来就要吃掉所有触摸。

所以「卡住」= **设备停在锁屏上**，而锁屏画面正好是纯黑（壁纸没加载），
看起来像黑屏死机。

### 验证

```
$ adb shell wm dismiss-keyguard
$ dumpsys input | grep FocusedWindow
FocusedWindow: name='Window{d84fb19 u0 com.android.launcher/...Launcher}'
$ getprop b8000.hwc.stat
f=5040        ← 从 4800 涨到 5040，画面开始更新
```

焦点回到 launcher，帧数开始增长。

### 再验证：点开应用

```
$ adb shell input tap 431 182        # 时钟图标
$ dumpsys window | grep mCurrentFocus
mCurrentFocus=Window{237144d u0 com.android.deskclock/com.android.deskclock.DeskClock}
```

摄像头确认：**时钟应用完整显示**（00h 00m 00s + 数字键盘 + 橙色主题）。

### 结论

GPU / 显示 / 输入链路全部正常。之前所有的「黑屏」「卡死」，
最后一次是锁屏挡住输入，不是驱动问题。

### 备注

锁屏壁纸是黑的，所以锁屏看起来和黑屏一模一样 —— 这也是之前
一直误判的原因之一。

---

## 三十一、两个假象：锁屏 + 亮度（2026-11-09）

### 假象一：又「卡住」= 锁屏又回来了

进设置后再次「卡住」，`dumpsys input` 又是同一个签名：

```
FocusedWindow: Window{c317165 u0 StatusBar}, frame=[0,0][1280,800]
```

这次的原因很简单：**屏幕超时熄灭 → 再亮起时锁屏自动回来了**，
而锁屏（keyguard）在 AOSP 里本来就会让 StatusBar 窗口全屏+聚焦。

修法（持久化）：

```
adb shell locksettings set-disabled true
adb shell settings put system screen_off_timeout 2147483647
```

验证：手动 `KEYCODE_SLEEP` + `KEYCODE_WAKEUP` 之后，
焦点仍然在 launcher，锁屏不再出现。

### 更正：亮度不是原因（用户明确指正）

我曾把「黑屏」归因于 `screen_brightness` / 背光值偏低。**这是错的。**

用户明确说明：**即使亮度为 0，屏幕依然清晰可见。**
本机面板不存在「亮度低就看不清」的情况，亮度从来不是显示问题的原因。

严禁再把任何「黑屏 / 看不清」推给亮度或背光。
判断显示必须基于合成数据（fb0 / client_target 像素、SurfaceFlinger 图层）
和摄像头拍到的画面内容本身。

（本次真实发生的是：锁屏挡住了输入；画面内容本身是正常的。）

### 当前状态（可用）

```
launcher     焦点正常，桌面正常渲染
设置         可打开、可滚动、页面完整
应用         可启动（时钟已验证）
锁屏         已禁用
亮度         150
```

---

## 三十二、下拉状态栏卡死：同一个 use-after-free，但补丁没覆盖到（2026-11-09）

### 现象

下拉通知栏必卡死。日志里 SystemUI（pid 884）刷：

```
E/IMGSRV: gralloc_module_map: Cannot map buffer ID=1416944274
E/IMGSRV: gralloc_module_map: Cannot map buffer ID=0
E/IMGSRV: gralloc_module_map: Cannot map buffer ID=2568499200
```

和之前应用窗口崩溃是**同一个 use-after-free**。

### 为什么之前的修复没救到它

`immortal handle` 在 SystemUI 里**一次都没触发**（`grep -c = 0`）。

对比两边的记录：

| | GetDrawableParameters 进入时 record.anb |
|---|---|
| 应用窗口 | `anb=b332d288`（已经有 buffer） |
| SystemUI | `anb=00000000`（每次都是空） |

原因：**驱动是在 `GetDrawableParameters` 内部才 dequeue 出 buffer 的**。
我把 `pinHandle()` 放在调用**之前**，所以对 SystemUI 来说，
它每次都看到一个空记录，什么也没 pin。

应用窗口之所以有效，是因为它的记录在进入前就已经有 buffer 了。

### 修复

在 `hookGetParams` 里，**调用之后再 pin 一次**：

```cpp
int r = gGetParams(d, a, b, c, e);
pinHandle(d);   // 驱动刚刚 dequeue 完，记录这时才有 ANB
```

同时把 handle 上限从 16 提到 512（系统窗口多，16 个根本不够）。

### 验证（libEGL c2f7e6bf）

```
$ input swipe 640 5 640 600 300      # 下拉
immortal handle 计数 = 3
Cannot map 计数      = 0             ← 之前是刷屏
FocusedWindow: StatusBar             ← 通知栏拿到焦点（正常）
```

摄像头确认：**通知栏完整展开** —— Quick Settings 六个磁贴
（WiFi / 蓝牙 / 勿扰 / 手电筒 / 旋转 / 飞行模式）、"No SIM card"、
"No notifications"，下面透出桌面。

再上滑关闭：

```
FocusedWindow: com.android.launcher/...Launcher   ← 焦点回到桌面
```

摄像头确认：回到桌面（状态栏 WiFi 图标 + 9:28 时间 + 搜索栏 + 时钟小部件）。

**下拉、收起都正常，不再卡死。**

### 结论

这个 bug 的统一描述是：**PowerVR 的窗口记录缓存了 ANativeWindowBuffer\*，
而它指向的 gralloc handle 内存在驱动仍在使用时被释放回收**。
修法统一是「第一次拿到有效 handle 就复制一份、注册、永不释放，并让 ANB 指向副本」，
只是**必须在驱动 dequeue 之后**做。

---

## 三十三、触摸小白点（show taps）不显示（2026-11-09）

### 已查到的

```
settings get system pointer_location  -> 0      # Pointer location 关闭
settings get secure show_touches      -> null   # Show taps 从未设置过
```

**「Show taps」这个开关本身就是关着的**（`show_touches` 为 null），
这足以解释「没有小白点」。

已打开：`settings put secure show_touches 1`。

打开后 `Sprite#0` 图层存在、buffer 也分配了（33x33, usage=0x8933），
但在一次 3 秒的 `input swipe`（按住不动）期间：

```
Region visibleRegion (this=0xb2a95008, count=1)
  [  0,   0,   0,   0]          ← 空
queued-frames=0
```

**触摸过程中 sprite 图层的可见区域仍然是空的**，说明 sprite 没有被显示。

### 待用户配合验证

需要真实手指触摸来区分：
- 注入事件（`input` 命令）不走 pointer controller
- 还是 sprite 真的坏了

需要用户按住屏幕不放，同时抓 `Sprite#0` 的 `visibleRegion` / `queued-frames`。

### 深入一层：sprite 锁失败的原因

`SpriteController`（system_server，pid 531）在每次绘制前调
`surface->lock(&outBuffer, NULL)`，每次都失败：

```
E Sprites: Error -38 locking sprite surface before drawing.
```

-38 = `-ENOSYS`，在 AOSP 里 `INVALID_OPERATION` 就是这个值。

追到 `Surface::lock`：

```cpp
if (!mConnectedToCpu) {
    int err = Surface::connect(NATIVE_WINDOW_API_CPU);
    if (err) return err;          // ← 从这里返回 -38
```

`BufferQueueProducer::connect()` 在 **producer 已经连接过** 时返回
`INVALID_OPERATION`。所以 sprite 的 BufferQueue 在 CPU 连接之前
已经被别的 Surface 对象连上了，之后永远连不上。

这是 system_server 内部的 CPU canvas 路径，**和 GPU/EGL 无关**。

时间跨度：用户触摸的约 500ms 内每一帧都失败（09:41:35.163 ~ .680），
不是偶发。

---

## 三十四、触摸小白点修好了（2026-11-09）

### 诊断（带日志版 libgui）

```
b8000lock enter pid=525 locked=0x0 cpu=1
b8000 dequeue pid=525 req=0x0 fmt=0 usage=33 -> -38 slot=0
E Sprites: Error -38 locking sprite surface before drawing.
```

- `locked=0x0` → 不是「已锁住」
- `cpu=1` → 不是 connect 失败
- 失败在 `dequeueBuffer`，返回 **-38**

-38 = `INVALID_OPERATION`，在 `BufferQueueProducer::waitForFreeSlotThenRelock()` 里只有一个来源：

```cpp
if (mCore->mBufferHasBeenQueued &&
        dequeuedCount >= mCore->mMaxDequeuedBufferCount) {
    BQ_LOGE("... attempting to exceed the max dequeued buffer count ...");
    return INVALID_OPERATION;
}
```

**sprite 的 BufferQueue 卡死：有一个 buffer 被 dequeue 出去后再也没还回来**，
于是之后每次 dequeue 都超限 → 永远失败 → 小白点永远不出现。
（一旦坏掉就不会自愈，符合「经常性不显示」的表现。）

### 修复

`Surface::lock()` 里，dequeue 返回 `INVALID_OPERATION` 时断开重连一次，
重置 BufferQueue 状态：

```cpp
status_t err = dequeueBuffer(&out, &fenceFd);
if (err == INVALID_OPERATION) {
    disconnect(NATIVE_WINDOW_API_CPU);
    mConnectedToCpu = false;
    if (Surface::connect(NATIVE_WINDOW_API_CPU) == NO_ERROR) {
        setUsage(GRALLOC_USAGE_SW_READ_OFTEN | GRALLOC_USAGE_SW_WRITE_OFTEN);
        err = dequeueBuffer(&out, &fenceFd);
    }
}
```

### 验证（libgui 69617951）

```
I Surface: b8000lock: dequeue INVALID_OPERATION, reconnecting
I Surface: b8000lock: retry dequeue -> 0
```

用户确认：**小白点正常显示了。**

### 备注

同一批日志里还出现过一次
`Error -22 unlocking and posting sprite surface after drawing.`，
是重连瞬间那一帧的 queueBuffer 失败，之后正常。

---

## 三十五、桌面壁纸全黑（2026-11-09）

`dumpsys wallpaper`：

```
mWallpaperComponent=ComponentInfo{com.android.systemui/com.android.systemui.ImageWallpaper}
Wallpaper connection ...:
    mService=null
    mEngine=null
    mLastDiedTime=-251590
```

- **壁纸服务根本没连上**（`mService` / `mEngine` 都是 null）
- SurfaceFlinger 图层列表里**没有 wallpaper 图层**
- `dumpsys activity services` 里 `ServiceRecord{... .ImageWallpaper}` 的 `app=null`

所以桌面背景是纯黑，不是渲染错了，是**根本没有壁纸在画**。

待查：为什么 `ImageWallpaper` 绑定不上（是它自己起来就死，还是绑定流程卡住）。
注意设备上的 `SystemUI.apk` 是 2026-11-04 的旧构建，需要先确认它是否包含该服务。

---

## 三十六、PointerLocation / sprite 的 -22 真因：slot 处于 ACQUIRED（2026-11-09）

### 完整错误链（libui 42475d58 实测）

```
E/BufferQueueProducer(185): [Sprite#0] queueBuffer: slot 0 is not owned by the producer (state = ACQUIRED)
E/Surface(531): queueBuffer: error queuing buffer to SurfaceTexture, -22
E/BufferQueueProducer(185): [Sprite#0] dequeueBuffer: attempting to exceed the max dequeued buffer count
E/Surface(531): b8000lock: dequeue INVALID_OPERATION, reconnecting
```

PointerLocation 完全同构：

```
E/BufferQueueProducer(185): [PointerLocation#0] queueBuffer: slot 0 is not owned by the producer (state = ACQUIRED)
E/ViewRootImpl[PointerLocation](531): Could not unlock surface
```

### 机理

1. 生产者（system_server）lock 成功、画完
2. `queueBuffer` 时 slot 0 处于 **ACQUIRED** —— 消费者（SurfaceFlinger，pid 185）还持有它
3. 入队失败 -22 → 该 buffer 永远留在「已 dequeue」状态
4. 下一次 `dequeueBuffer` 撞上 `dequeuedCount >= max` → -38
5. 我们的重连逻辑把它救回来 → 循环

**所以「小白点/十字线只能工作一下」= 消费者不释放 buffer，生产者在等。**

### 已修的部分

`GraphicBufferMapper::unlockAsync` 不再把 gralloc0 的失败直接返回，
失败时回退到 HIDL mapper（保证 lock/unlock 用同一个后端）。
这解决了「surface 永远停在已锁定状态」。

### 仍存在的部分

SF 侧持有 slot 不放（ACQUIRED）。这需要查为什么消费者不 `releaseBuffer`。
可能和 shim HWC 的合成/呈现时序有关（图层没被合成时 SF 不释放旧 buffer）。

### 用户反馈

改完后用户确认：**小白点正常**。

---

## 三十七、slot 错位修好了；PointerLocation 还剩 gralloc CPU lock 失败（2026-11-09）

### 已修：getSlotFromBufferLocked 只比 handle 指针

`Surface::getSlotFromBufferLocked()` 原来只比较 `handle` 指针。
vendor gralloc 会回收 `native_handle` 内存，两个 slot 可能拿到同一个地址，
于是查找永远返回 slot 0，而实际 dequeue 的是 slot 1/2：

```
dequeue -> slot=1
queueBuffer slot=0 -> -22        ← 解析错位
dequeue -> -38                    ← 死锁
```

改成先按 **buffer 对象指针**精确匹配，匹配不到才退回 handle 匹配。
修复后日志变成：

```
dequeue -> slot=1 ; queueBuffer slot=1 -> 0
dequeue -> slot=2 ; queueBuffer slot=2 -> 0
```

`not owned by the producer` / `Could not unlock surface` 全部消失。
用户确认：**小白点稳定正常了。**

### 仍存在：PointerLocation 只画一下就停

```
W/GraphicBufferMapper: b8000 gralloc0 lock(0xb36a4a00) failed: -22 (usage=0x33, retry 0x33 -> -22)
W/GraphicBufferMapper: b8000 gralloc0 unlock(0xb36dea20) failed: -22, falling back to HIDL
```

MTK gralloc **拒绝 CPU lock 这些 buffer**（-22 EINVAL），即使
`importBuffer` 时 `registerBuffer` 返回成功、magic 也是 MTK 的（0x24）。

后果链：

1. `Surface::lock` → dequeue 成功
2. `backBuffer->lockAsync()` 失败 → `lock` 返回错误
3. 那个 buffer 永远留在 DEQUEUED 状态（没人 queue 回去）
4. 下次 dequeue 撞上 `max dequeued buffer count` → -38
5. 表面再也不重绘

当前 PointerLocation 的 slot 状态就是证据：

```
[00] state=DEQUEUED   ← 卡住的那个
[02] state=ACQUIRED   ← SF 正在用
[01] state=FREE
```

### 下一步

用设备上的 `b8000-grallocdbg` 实测 MTK `lock()` 接受哪些 usage 组合
（尤其是「同一进程 allocate 后立刻 lock」和「importBuffer 后 lock」的区别），
再决定 `lockAsync` 里该怎么传参。

### PointerLocation 卡住的精确现场（libgui 515c1434，已去掉重连）

```
10:35:26.574  dequeue -> 1 slot=0        （NEEDS_REALLOCATION，importBuffer 拿到有效 handle）
10:35:26.576  queueBuffer slot=0 -> 0
        ... 5 秒 ...
10:35:31.683  dequeue -> 0 slot=0        （复用 slot 0，没有 reallocation）
10:35:31.683  E/IMGSRV: validate_handle: Unsupported usage bits (0x00750053)
10:35:31.683  gralloc0 lock(0xac26bda0) failed: -22  magic=0x690075 flags=0x49002e
10:35:31.683  failed locking buffer
10:35:31.683  E/Sprites: Error -38
10:35:31.694  dequeue -> 1 slot=2        （另一个 slot 触发 reallocation）
10:35:31.695  importBuffer 0xac26bda0 magic=0x24 usage=0x933   ← 同一地址又变有效
```

**同一个地址 `0xac26bda0`，31.683 时是垃圾（magic=0x690075、usage=0x00750053），
31.695 时又是有效 handle（magic=0x24）。**

也就是说 slot 0 缓存的 handle 内存在这两帧之间被释放并复用，
`lock()` 读到垃圾 → 返回 -22 → 这个 buffer 永远留在 DEQUEUED →
两次之后撞上 `max dequeued` → -38 死循环。

### 已排除

- `GraphicBufferAllocator::free`：整个日志 0 次（我们的 `allocfree` 探针从未触发）
- `GraphicBuffer::free_handle`：该 handle 0 次
- 我们自己的重连 hack：已移除

**释放发生在所有已插桩路径之外**，需要对该地址下硬件观察点才能抓到。

### 影响面

只影响需要 **CPU canvas** 的系统覆盖层：
- PointerLocation 十字线（小白点走 sprite 位图，已正常）
- 桌面壁纸（ImageWallpaper 同样是 CPU canvas，`mService=null` 未连上）

应用窗口、launcher、通知栏、设置全部正常（走 GPU 路径）。
