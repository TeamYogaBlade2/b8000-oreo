# 4.4 时代 PVR 用户态 blob → Android 8.1：兼容性对照与下一步

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [../../PATHS.md](../../PATHS.md)。
> **历史分析（2026-11-06）**：本文是 GPU 打通前的中间记录。GPU 后来已经
> 正常工作（SurfaceFlinger 报 PowerVR SGX 544MP，见
> `archive/display-gpu/STATUS-PVR-8.1.md`）；文末的「下一步」是当时的
> 计划，不要当成现状。
>
> 目标：把 A820 cm-12.1 那套 PVR 1.12@2824438 用户态在 B8000-F 的 8.1 上跑起来。
> 本文只写**已经用本地文件核对过**的项，以及**尚未证实**的假设（明确标注）。
> 文档 `GPU-REVERSING.md` 里没有复核过的结论，本文不继承。

---

## 1. 已经核对：ABI 是兼容的（不是问题所在）

### 1.1 `ANativeWindow`（4.4 ↔ 8.1）

按 `$TWRP44/system/core/include/system/window.h` 与
`$AOSP/frameworks/native/libs/nativewindow/include/system/window.h` 逐字段计算：

| 字段 | 偏移 | 4.4 | 8.1 |
|---|---|---|---|
| `common` (magic/version/reserved[4]/incRef/decRef) | 0x00–0x1f | ✔ | ✔ |
| flags / minSwapInterval / maxSwapInterval / xdpi / ydpi | 0x20–0x33 | ✔ | ✔ |
| `oem[4]` | 0x34–0x43 | ✔ | ✔ |
| `setSwapInterval` | 0x44 | ✔ | ✔ |
| `dequeueBuffer_DEPRECATED` | 0x48 | ✔ | ✔ |
| `lockBuffer_DEPRECATED` | 0x4c | ✔ | ✔ |
| `queueBuffer_DEPRECATED` | 0x50 | ✔ | ✔ |
| **`query`** | **0x54** | ✔ | ✔ |
| **`perform`** | **0x58** | ✔ | ✔ |
| `cancelBuffer_DEPRECATED` | 0x5c | ✔ | ✔ |
| **`dequeueBuffer`** | **0x60** | ✔ | ✔ |
| `queueBuffer` | 0x64 | ✔ | ✔ |

WSEGL 实际使用的正是 `+0x54` / `+0x58` / `+0x60`，以及 `incRef=+0x18` / `decRef=+0x1c`
（见 `archive/display-gpu/REV-WSEGL.md` §5）。**4.4 编译的指针槽位在 8.1 上全部正确。**

### 1.2 `ANativeWindowBuffer`（4.4 ↔ 8.1）

4.4（`window.h`，本机）：

```
common 0x00..0x1f | width 0x20 | height 0x24 | stride 0x28 | format 0x2c
usage 0x30 | reserved[2] 0x34..0x3b | handle 0x3c | reserved_proc[8] 0x40..
```

8.1（`nativebase.h`）：

```
common 0x00..0x1f | width 0x20 | height 0x24 | stride 0x28 | format 0x2c
usage_deprecated 0x30 | layerCount 0x34 | reserved[1] 0x38 | handle 0x3c
usage(u64) 0x40 | reserved_proc[6] 0x48..
```

**`handle` 都在 0x3c，`width/height/stride/format` 都在 0x20–0x2c，`usage` 都在 0x30。**
WSEGL 读的正是这几个（`+0x30/0x34/0x38/0x3c/0x40/0x48`）。结构体**没有**跨版本错位。

### 1.3 EGL 入口覆盖

8.1 的 loader（`frameworks/native/opengl/libs/EGL/egl_entries.in`）要 67 个名字，
`libEGL_mtk.so` 导出 34 个 —— 差的 33 个**全是扩展**（`eglCreateImageKHR`、
`eglCreateSyncKHR`、`eglSwapBuffersWithDamageKHR`、`eglSetDamageRegionKHR` …），
loader 会回落到 `eglGetProcAddress`。核心 EGL 1.4 的 34 个一个不缺，
且 `libEGL_mtk` 没有导出任何 8.1 不认识的名字。

设备侧已实测 `eglGetProcAddress("eglCreateImageKHR")` 非空（见 `GPU-REVERSING.md` §C.2，
它是设备实测数据，可信度高于推断）。

> 注意：`libIMGegl.so` **不含** `SwapBuffersWithDamageKHR` / `SetDamageRegionKHR` 的实现。
> 这意味着 SF/HWUI 会走 `eglSwapBuffers` 回退路径——**能跑，但没有 partical update**。
> 若将来要追帧率，这是第一处要补的。

---

## 2. 窗口路径的失败点（已定位到调用，未拿到返回码）

`WSEGL_GetDrawableParameters`（跳表第 12 项，0x10cb8）窗口分支的 7 个失败点里，
设备日志命中的是 `dequeueBuffer` 那一条（`DequeueBufferWrapper: Failed to de-queue buffer`，
而且 `%s` 与文案自洽，不是错配），随后返回 3，
IMGegl 打印 `Native window is invalid`。

**缺的唯一一个数据就是那次 `dequeueBuffer` 的返回值。**
8.1 侧它来自 `BufferQueueProducer::dequeueBuffer`，可能值至少包括：

| 返回 | 含义 |
|---|---|
| `NO_INIT` (-19) | 未连接 / 已 abandoned |
| `BAD_VALUE` (-22) | 宽高只有一个为 0；format=0；需要重分配但被禁 |
| `-EBUSY` | 槽位冲突 |
| `DEAD_OBJECT` (-32) | SF 已死（现有日志里的这个值就是这个原因） |

（依据：本机 `frameworks/native/libs/gui/BufferQueueProducer.cpp` 的 `dequeueBuffer` 早退分支。）

---

## 3. 关于「爆栈」的重新评估

静态侧已经把「递归」这条线基本排除：

- libIMGegl 内直接调用图只有 3 个环，绘制路径那个深度有界；
- 6 个库（含 libsrv_um）合并求 SCC，**跨库环 0 个**；
- 215 处间接调用全部向下进 WSEGL 表，没有回边。

而「每 40 字节一个固定帧」这个判读本身来自 `_Unwind_Backtrace` 与手工看栈，
而 `_Unwind_Backtrace` 在同一份材料里已被证明**在坏栈上给出的是数据不是返回地址**。
所以：**「无限递归导致爆栈」目前证据不足，不应作为主线继续投入。**
`fault addr = sp-8` 更可能是「某个函数指针目标为垃圾/释放后的对象」这类错误的次生现象。

---

## 4. 下一步（按信息增益排序）

### T1（最高优先级，1 行补丁 + 一次烧写）：拿到返回码

`libpvrANDROID_WSEGL.so` 里把
`"%s: Failed to de-queue buffer"` 改成 `"%s: Failed to de-queue buffer (%d)"`，
在那个 `PVRSRVDebugPrintf` 调用里多传一个 `iVar1`（返回码寄存器）。
改动点：文件偏移 0x1137a 附近的格式串 + 0x11312 附近的调用点（Ghidra 0x12112c / 0x121380 区域）。

代价：需要在 8.1 里替换 `/vendor/lib/egl/`（正是文档警告会导致 SF 挂掉的操作），
所以更好的做法是**先 `stop surfaceflinger`**，替换、跑一个最小窗口测试程序、再恢复。

### T2：确认失败分支不是被 `%s` 误导

上面已用「文案与 `%s` 自洽」论证是 dequeue 分支；若 T1 打不出预期日志，再回到这一步。

### T3：静态比对 MTK gralloc 私有 ops

WSEGL 会读 gralloc 模块里 `+0xb4` 处的函数指针，IMGegl 也在 `KEGLResizeRenderSurface`
里用 `[obj+0x108]`。把设备上实际使用的 `gralloc.mt6589.so` 的
`HAL_MODULE_INFO_SYM` 展开，确认这些槽位存在且非 NULL，以及 A820 版与 B8000 版是否同一份
（md5 已知相同：`c34c677db86899303a6e0a3144f525d5`）。**纯静态，可随时做。**

### T4：把 libgui / libui / libsync / RenderEngine 也拉进调用图
只有在 T1 仍无结论、且确认崩溃确实发生在 SF 内部时才值得做。

---

## 5. 一个务实的备选路线

若 T1 显示 dequeue 返回的是 `BAD_VALUE`/`NO_INIT` 这类**契约性**错误，
说明 4.4 客户端与 8.1 BufferQueue 的会话建立方式不匹配。
此时比继续逐字节改 blob 更省事的路是：

> 让 SF **自己**继续用 SwiftShader 合成，PVR 只用于应用侧（离屏 + EGLImage → 纹理），
> 或者用 HWComposer 直接投递 PVR 渲染好的 buffer。

离屏 + `eglCreateImageKHR` 路径在本机是**已经跑通的**（`GPU-REVERSING.md` §C.2 的设备实测），
风险远低于修窗口路径。

---

## 6. 2026-11-06 18:35 设备实测：窗口路径失败的真相（带返回码）

用探针版 `libgui`（`Surface::dequeueBuffer` 打印返回码）在 PVR 模式下跑了一轮，
设备状态：内核 3.4.67 #1（user 构建，PVR 已恢复，`SrvInit() -> 0`）。
原始日志：`logs/pvr-window-1835.log`

### 时间线（同一毫秒级）

```
19:45:12.304  SurfaceFlinger is starting
19:45:12.318  loaded /vendor/lib/egl/libEGL_mtk.so
19:45:12.431  loaded /vendor/lib/egl/libGLESv2_mtk.so
19:45:12.579  GL_MAX_VIEWPORT_DIMS = 4096          ← eglInitialize/GL 正常
19:45:12.704  shader cache generated - 24 shaders  ← RenderEngine 正常
19:45:12.705  Set power mode=2 (display on)
19:45:13.706  Timed out waiting for hw vsync; faking it
19:45:13.803  B8000 alloc: 1280x800 fmt=1 usage=0xb00   (x3)
19:45:14.852  Timed out waiting for hw vsync; faking it
19:45:14.929  F/libc: Fatal signal 11 (SIGSEGV), code 1, fault addr 0xbe00effc
              in tid 1829 (surfaceflinger)
19:45:14.982  BootAnimation 的 dequeue: res=-32 (DEAD_OBJECT), consumer=TransactFailed
19:45:14.982  IMGSRV: DequeueBufferWrapper: Failed to de-queue buffer
19:45:22.861  IMGSRV: KEGLGetDrawableParameters: Native window is invalid
              IMGSRV: PrepareToDraw: KEGLGetDrawableParameters() failed
              IMGSRV: glClear: Can't prepare to draw
```

### 结论（推翻之前的所有「窗口契约」猜测）

1. **`Native window is invalid` 是果不是因。** 它的触发条件是 WSEGL 的
   `dequeueBuffer` 返回 `-32`（DEAD_OBJECT），而这发生在 **SF 已经死掉 53 ms 之后**
   ——`consumer=TransactFailed` 说明 binder 事务已经打不通了。
   §2 里列的那些契约性失败（`BAD_VALUE`/`NO_INIT`）**一个都不是**。
2. **PVR 本身初始化是成功的**：EGL 起来了、GL 报告 `GL_MAX_VIEWPORT_DIMS=4096`、
   RenderEngine 编译了 24 个 shader、显示也 power on 了、还完成了 3 次 buffer 分配。
   失败发生在**开始合成之后的约 2.4 秒**。
3. `fault addr 0xbe00effc`（另一次是 `0xbe24bffc`）都落在页边界前 4 字节，
   典型**线程栈溢出**打到 guard page 的特征。这印证了「爆栈」的判读方向，
   但**仍然没有拿到调用链**。
4. tombstone 是 **0 字节**：`crash_dump32` 报
   `failed to resend signal during crash: Operation not permitted`，
   DropBox 里的 `SYSTEM_TOMBSTONE` 也只有头部。**系统层面拿不到 backtrace。**

### 下一步

爆栈发生在 `libsurfaceflinger` / `libhwui(RenderEngine)` / GLES / IMGegl 这条链上，
而之前的调用图分析只覆盖了 6 个 GPU 库。下一步应把
`libsurfaceflinger.so`、`libhwui.so`（以及 `libEGL.so`）一起拉进跨库 SCC 分析。
