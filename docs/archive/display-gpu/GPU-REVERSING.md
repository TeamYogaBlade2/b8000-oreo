# B8000-F GPU 逆向手册（MTK 1.12 PVR 用户态 blob）

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK`/`$BLOBS` 等变量含义见 [../../PATHS.md](../../PATHS.md)。

> **状态（2026-12-03）**：GPU 已经正常工作。本文是 blob 逆向手册，二进制
> 层面的事实仍然有效；不要把文中「尚未逆清/爆栈」当成设备现状。整体状态
> 以 `../README.md` 和
> `archive/display-gpu/STATUS-PVR-8.1.md` 为准。

> **读者**：接手逆向这套闭源 blob 的 agent。
> **原则**：本文只记录**在本机验证过**的事实——本地 AOSP/内核源码行号、对本地
> `.so` 的反汇编/`strings`/`readelf` 输出、以及设备上跑出的日志/计数。
> 凡来自网络检索或推断的，一律不写；确有必要的，单独标 `[网络, 未本机验证]`。
> 过程性/管理性总结见 `GPU-PORTING.md`；逐轮现场见 `PORTING-PLAN.md` §11.39–§11.54。

---

## A. 逆向目标与分析环境

### A.1 目标二进制（本地 `$BLOBS/gpu/`）

这些是实际装到设备上、能跑到「PVR 离屏正常 / 窗口路径崩溃」的那套。
来源（本机 `git`/`curl` 下载）：`irusanov/android_vendor_lenovo_$BLOBS/gpu` 分支 `cm-12.1`。
**本机验证**：与本地 `bq/aquaris-5` 仓库 `hardware/gpu/user/` 提取的 blob
**6/6 逐字节相同**（md5 一致，见 A.2）。

| 文件 | size | 作用（本机 `readelf -d` NEEDED / 导出符号核实） |
|---|---|---|
| `libIMGegl.so` | 87356 | EGL/IMGegl 实现，导出大量 `IMGegl*`/`KEGL*` |
| `libpvrANDROID_WSEGL.so` | 13600 | 闭源 WSEGL 窗口系统后端（strip 过，仅 17 个 dynsym） |
| `libsrv_um.so` | 238892 | PVR services 用户态，含 `PVRSRVLoadLibrary`/`GetLibFuncAddr` |
| `libsrv_init.so` | 108304 | 导出 `SrvInit`（`b8000-gpu-init` 调它） |
| `libpvr2d.so` | 21688 | 2D blit |
| `libglslcompiler.so` | 214260 | GLSL 编译 |
| `libusc.so` | 973828 | 微码编译器 |
| `egl/libEGL_mtk.so` | 9352 | EGL 入口 veneer 层，导出 `egl*`，NEEDED→`IMGegl*` |
| `egl/libGLESv2_mtk.so` | 447844 | GLES2，`strings` 含 `OpenGL ES 2.0 build 1.12@2824438` |
| `hw/gralloc.mt6589.so` | 43632 | MTK gralloc，PVR 需要它的私有 ops 表 |

本地对照集：`$BLOBS/pvr/` = B8000 原厂 `1.12@2701748` blob（较早 build）。

### A.2 关键 md5（本机 `md5sum`）

```
A820 libIMGegl.so   = 805a21621db1ddb475e75e629912a538
bq   libIMGegl.so   = 805a21621db1ddb475e75e629912a538   (相同)
A820 libGLESv2_mtk  = 9bef56986f8fb9ea6406d5c97b30ec8b
A820 libEGL_mtk     = 6875588a4bf8c429baa42a4ffcef49ea
A820 libsrv_um      = 916c5084db012fbf68f6c27baf8b3d8b
A820 gralloc.mt6589 = c34c677db86899303a6e0a3144f525d5
```

### A.3 内核侧（本地 `$KERNEL/`）

- `mediatek/platform/mt6589/kernel/drivers/gpu/pvr/include4/pvrversion.h:51-56`
  ```
  PVRVERSION_MAJ   1
  PVRVERSION_MIN   12
  PVRVERSION_BUILD 2824438
  ```
- `.../services4/srvkm/common/pvrsrv.c:173` `PVRSRVCompatCheckKM`：
  ```
  if(psUserModeDDKDetails->ui32DDKVersion != ((MAJ<<16)|(MIN<<8))
     || psUserModeDDKDetails->ui32DDKBuild != PVRVERSION_BUILD)
      → PVRSRV_ERROR_DDK_VERSION_MISMATCH   (pvrsrv.c:179)
  ```
  本机算得：`(1<<16)|(12<<8) = 0x10c00`。
- `.../services4/include/pvr_bridge.h:91` `PVRSRV_BRIDGE_UM_KM_COMPAT_CHECK = PVRSRV_IOWR(0)`。
- bridge 命令 `0xc01c6701`（设备日志 `Function ID:3223086849`）= `_IOWR(0x67, 1, ...)`。
  本机 `pvr_bridge.h` 中 bridge 分发 `bridged_pvr_bridge.c` 有 130 个
  `SetDispatchTableEntry`（本机 `grep -c`）。

### A.4 反汇编工具链（本机）

```
OBJ     = $AOSP/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.9/bin/arm-linux-androideabi-objdump
READELF = 同目录 arm-linux-androideabi-readelf
用法： $OBJ -d -M force-thumb <file>     # 这些库是 Thumb-2
       $OBJ -s -j .rodata ...
       $READELF -S/-s/-d/-r --wide <file>
```
`patchelf`(主机) 用于给 `.so` 加 NEEDED（本机已用）。

---

## B. 已逆出的段布局与符号（本机 `readelf`/`objdump`）

### B.1 段布局

`libIMGegl.so`（vaddr == file offset，本机 `readelf -S --wide`）：
```
.plt      0x01808 size 0x308
.text     0x01b10 size 0xddbc   (到 0xf8cc)
.rodata   0x0fe90 size 0x3fdc
.data.rel.ro 0x15d44 size 0x68
.got      0x15ee8 size 0x118
.data     0x16000 size 0x20
.bss      0x16020 size 0x9dc
```
`libpvrANDROID_WSEGL.so`：
```
.plt      0x005b0 size 0xbc
.text     0x0066c size 0x15a0  (到 0x1c0c)
.rodata   0x01ca4 size 0x79c
.got      0x03fbc size 0x44
.data     0x04000 size 0x2c
.bss      0x0402c size 0x20
```

### B.2 关键导出符号（`readelf --dyn-syms --wide` 核实）

`libIMGegl.so` 导出：
```
IMGeglCreateImageKHR  IMGeglDestroyImageKHR  IMGeglCreateWindowSurface
IMGeglCreatePbufferSurface  IMGeglCreatePbufferFromClientBuffer
IMGeglGetError        IMGeglSwapBuffers      IMGeglMakeCurrent ...
KEGLGetDrawableParameters  KEGLResizeRenderSurface  KEGLSurfaceBind/Unbind
KEGLFlagFrameStart ...
```
`libpvrANDROID_WSEGL.so` 只导出 **`WSEGL_GetFunctionTablePointer`**（本机 `readelf -s`，
17 个 dynsym，其余是 UND）。
`libsrv_um.so` 导出 `PVRSRVLoadLibrary` / `PVRSRVUnloadLibrary` /
`PVRSRVGetLibFuncAddr`（本机反汇编确认下面 B.4）。

### B.3 `libEGL_mtk.so` = EGL veneer 层（本机反汇编 + rel.plt）

- 导出 34 个 `egl*`（`eglCreateWindowSurface` / `eglCreatePbufferSurface` /
  `eglGetProcAddress` …），**没有** `eglCreateImageKHR` 导出（经 `eglGetProcAddress` 取）。
- `.rel.plt` 36 项**全部**是 `IMGegl*`（本机 `readelf -r` 核实，无 `egl*` 重定位）。
- 入口 veneer 例（本机 `objdump`）：
  ```
  0000115c <eglCreateWindowSurface>:
     115c: f000 b878  b.w 1250        ; 跳到 ARM veneer
  ```
  ARM veneer `@0x1250`：`ldr ip,[pc]; add pc,ip,pc; ...` 跳到对应 `IMGegl*@plt`，
  GOT slot 例：`IMGeglCreateWindowSurface` → `0x2f9c`。

### B.4 `libsrv_um.so` 的 dlopen/dlsym 封装（本机反汇编）

```
0000cacc <PVRSRVLoadLibrary>:   movs r1,#1 ; b.w 1c9e4   → dlopen(name, RTLD_NOW)
0000cb18 <PVRSRVGetLibFuncAddr>:
    cb1a: mov r4, r2
    cb1c: blx 3e7c <dlsym@plt>       ; dlsym(handle, symname)
    cb20: str r0, [r4, #0]
```
`libIMGegl.so` 的 `LoadWSModule`（本机反汇编 `@0x5770` 区）：
```
5792: blx 1918 <PVRSRVLoadLibrary@plt>   ; dlopen("libpvrANDROID_WSEGL.so", 1)
5796: mov r4, r0                          ; r4 = WSEGL handle
579c: mov r1, r9
579e: add r2, sp, #40
      → PVRSRVGetLibFuncAddr(handle, "WSEGL_GetFunctionTablePointer", &out)
      → 之后 blx r3 调用取到的跳表函数
```
对应字符串（本机 `strings -t x libIMGegl.so`）：
```
0x11658 "Couldn't load WS module %s"
0x11674 "WSEGL_GetFunctionTablePointer"
0x11694 "LoadWSModule: Couldn't get address of jump table retrieval function for %s"
0x11724 "LoadWSModule: Window system is wrong version %s = (%lu) -> OGLES = (%d)"
```
**本机确认**：dlsym 用的是 `dlopen` 得到的**私有 handle**，查的符号名是
`WSEGL_GetFunctionTablePointer` / `glGetString` / `vgGetString` / `clGetContextInfo`，
**没有任何 EGL API 名**（本机 `strings` 全 5 个 PVR 库，`eglCreateWindowSurface` 只作为
`libEGL_mtk` 的导出符号出现）。

### B.5 `libIMGegl.so` 的关键函数与崩溃点（本机反汇编）

**`IMGeglGetError` @0x6e14**（多次成为崩溃 PC）：
```
6e14: b508       push {r3, lr}
6e16: f006 fb7d bl   d514           ; 取线程/TLS
6e1a: 4603       mov  r3, r0
6e1c: b120       cbz  r0, 6e28
6e1e: 6800       ldr  r0, [r0, #0]
6e20: f44f 5240 mov.w r2, #0x3000
6e24: 601a       str  r2, [r3, #0]
6e26: bd08       pop {r3, pc}
6e28: f44f 5040 mov.w r0, #0x3000
6e2c: bd08       pop {r3, pc}
```
本机 `strings`/反汇编确认 `@0xd514` 是 `ldr r3,[pc]; ldr r0,[r3]; b.w f89c`
（TLS getter，不回调 EGL）。

**`KEGLResizeRenderSurface` 内 `[obj+0x108]` 空函数指针**：
```
dba4: f8d7 0428 ldr.w r0, [r7, #1064]   ; 0x428
dba8: f507 717e add.w r1, r7, #1016     ; 0x3f8
dbac: f8d0 3108 ldr.w r3, [r0, #264]    ; 0x108  ← 从对象 +0x108 取函数指针
dbb0: 4798      blx  r3                  ; 空则 SIGSEGV
dbb2: 4605      mov  r5, r0
```
**本机实测**：`eglInitialize` 崩在这里（`lr=libIMGegl+0xdbb3`）当且仅当
**没装 MTK `gralloc.mt6589.so`**。装了就正常 → 该 `+0x108` 函数指针来自
MTK gralloc 提供的私有 ops 表。`KEGLResizeRenderSurface` 起址 `0xd809`
（本机符号表 `0xd809 size 40` 是该名字，其余是同一大函数里被符号表边界误标，
`exidx` 覆盖 `0xb3bc..` 见 B.6）。

**`KEGLGetDrawableParameters` 相关字符串（本机 `strings -t x libIMGegl.so`）**：
```
0x11cf0 "KEGLGetDrawableParameters: No Current thread"
0x11d20 "KEGLGetDrawableParameters: Can't recreate drawable"
0x11d54 "KEGLGetDrawableParameters: Native %s is invalid"
0x11d84 "KEGLGetDrawableParameters: Can't get drawable params"
0x11dbc "KEGLGetDrawableParameters: Out of range render param width = %lu, height = %lu"
0x11e74 "KEGLRecreateDrawable: KEGLGetDrawableParameters() failed"
```

### B.6 `libEGL.so`（**AOSP 系统 wrapper**，非 PVR）与崩溃栈的关系（本机验证）

设备崩溃抓到的 `libEGL.so+0xb648` 等，来自 AOSP 编译的
`out/target/product/b8000/symbols/system/lib/libEGL.so`（本机 md5 与设备一致的那版）。
本机 `readelf -s` + `.ARM.exidx`（`0x15010..0x158d8`）核实：
- `eglCreateWindowSurface` @ `0xb3c5`，size 720（exidx 区间 `0xb3bc..0xb68c`）。
- `0xb5e0` 之后是该函数 **literal pool / 字符串**，不是代码：
  ```
  0xb610 = "B8000 ENTER..." / "error setting native window pixel format: %s (%d)"
  0xb648 = 0x7474 74 74 = ASCII "tt"（该字符串片段）
  ```
- 静/动态函数符号（本机 `readelf -s` LOCAL 段）：
  `0xa49d basic_stringstream D1`、`0xa535 _ZThn8_...stringstream D1`（构造 vtable 设置代码）、
  `0x8949 configstore::get<...hasWideColorDisplay>` 模板（804B）、
  `0xa534` 是 stringstream 虚析构 thunk 的 `push {r4,r5,r7,lr}`。
- **本机结论**：爆栈后 `_Unwind_Backtrace` 报的 `libEGL.so+0xb648`×N、
  `+0xa536`、`+0x8b94` 全部落在**数据/literal pool/相邻小函数**，
  是坏栈 unwind 把栈里的 rodata 指针当 PC，**不是真实返回地址**。

### B.7 `libpvrANDROID_WSEGL.so` 错误字符串表（本机 `strings -t x`）

```
0x1dc0 "DequeueBufferWrapper"      0x1d88 "DequeueLockStoreBuffer"
0x1d34 "QueueCancelBufferWrapper" 0x1d20 "UnlockPostBuffer"
0x1dd8 "MapBufferObtainParams"
0x2074 "%s: Failed to obtain minimal parameters"
0x209c "%s: Failed to query TRANSFORM_HINT"
0x20c0 "%s: Failed to query DEFAULT_WIDTH"
0x20e4 "%s: Failed to query DEFAULT_HEIGHT"
0x2108 "%s: Failed to set buffer dimensions"
0x212c "%s: Failed to de-queue buffer"        ← 无 %d，日志不带错误码
0x214c "%s: Failed to import buffer sync object"
0x2174 "%s: Buffer pixel format was invalid"
0x2198 "%s: Native buffer became NULL"
0x21b8 "%s: Unrecognized magic"
0x21d0 "%s: Mapping buffer failed"
0x22b4 "%s: Failed to obtain buffer parameters"
0x22f4 "%s: FlagNeedFence() failed"
0x2330 "%s: Unsupported framebuffer pixel format (%d)"
0x23d8 "%s: Failed to load HAL module"        (紧邻字符串 "gralloc")
0x241c "%s: Failed to open device (err=%d)"
```

### B.8 WSEGL 读 `ANativeWindowBuffer` 字段（本机反汇编 `@0xf20..0xf70`）

```
f26: f8dc 203c ldr.w r2, [ip, #60]      ; 0x3c handle
f2c: 6a51     ldr  r1, [r2, #36]       ; 0x24
f2e: 6a92     ldr  r2, [r2, #40]       ; 0x28
f46: 6b1a     ldr  r2, [r3, #48]       ; ANativeWindowBuffer+0x30
f48: e9d3 0112 ldrd r0,r1,[r3,#72]     ; +0x48
f4e: 6b5a     ldr  r2, [r3, #52]       ; +0x34
f56: 6b9a     ldr  r2, [r3, #56]       ; +0x38
f5a: 6c1a     ldr  r2, [r3, #64]       ; +0x40
f5e: 6bd8     ldr  r0, [r3, #60]       ; +0x3c
```
本机对照 `frameworks/native/libs/nativebase/include/nativebase/nativebase.h:66-105`
`ANativeWindowBuffer` 定义（字段顺序，本机确认）：
```
0x00 common(32B)  0x20 width 0x24 height 0x28 stride 0x2c format
0x30 usage_deprecated  0x34 layerCount  0x38 reserved[1]
0x3c handle  0x40 usage(uint64)  0x48 reserved_proc[6]
```
**本机可确认的事实**：WSEGL 读 `+0x30/0x34/0x38/0x3c/0x40/0x48`，
即它按这套宽结构体取字段。

### B.9 WSEGL 内部对象偏移（本机反汇编 `blx rN` 前的 `ldr` 统计）

本机 `objdump -d -M force-thumb | grep -B1 "blx r"`，实测到的常量：
```
0x44 (=68)  例 962: 6c43 ldr r3,[r0,#68] / 1746 同
0x3c (=60)  例 1a22: 6bc3 ldr r3,[r0,#60]
0x28 (=40)  例 802: 69e3 ldr r3,[r4,#40]
0xb4 (=180) / 0xac(=172) / 0xfc(=252) / 0x100(=256) / 0xc8(=200) / 0xf4(=244) ...
```
（这些是 WSEGL 自己对象/跳表的偏移；**不要**未经确认就等同 ANativeWindow vtable 偏移。）

### B.10 二进制补丁记录（本机实际改过的字节）

`IMGeglGetError @0x6e14`，原 8 字节 `08 b5 06 f0 7d fb 03 46`
→ 补丁 `4f f4 40 50 70 47 00 bf`
（`mov.w r0,#0x3000; bx lr; nop`）。
本机 `objdump` 验证补丁版：
```
6e14: f44f 5040 mov.w r0, #12288 ; 0x3000
6e18: 4770      bx lr
6e1a: bf00      nop
```
**本机单变量对照实测结论**（`ab.sh`，20 秒窗口、跑过 `b8000-gpu-init`、`BridgeFail=0`）：
原版 Fatal=3 / 补丁版 Fatal=3 → **补丁无效，`IMGeglGetError` 不是递归源**。
（此前"补丁消除爆栈"是伪结论，因当时 `SrvInit` 未跑。）

---

## C. 设备实测事实（本机跑出，不是推断）

### C.1 前置条件（本机反复验证）

- `b8000-gpu-init`（PIE，源码 `device/lenovo/b8000/tools/gpu_init.c`：
  `dlopen("libsrv_init.so")` → `dlsym("SrvInit")` → `SrvInit(1)`）必须先跑。
  跑成功打印 `SrvInit() -> 0`；没跑则 PVR 客户端报
  `PVRSRVBridgeCall: Failed to access device. Function ID:3223086849 (ret=-1, 14)` +
  `PVRSRVEnumerateDevices: BridgeCall failed`，SF 卡早期。
- 必须装 MTK `gralloc.mt6589.so`（B.5 的 `+0x108` 表），否则 `eglInitialize` 空指针崩。
- 必须装 `libb8000_gfxshim.so`（源码 `device/lenovo/b8000/gpu/shim.cpp`）并用
  `patchelf --add-needed` 挂到 `libsrv_um.so`；缺则
  `dlopen failed: library "libb8000_gfxshim.so" not found`。
- `/dev/ion` chmod 0666。
- 设备日志里 `DequeueBufferWrapper: Failed to de-queue buffer` **不带数字**（B.7 格式串无 `%d`）。

### C.2 PVR 离屏能力（本机工具 `b8000-egltest`/`egltest2`，源码在 `tools/`）

装齐前置后，设备上实测打印：
```
[step] eglInitialize  → EGL 1.4 vendor=Android version=1.4 Android META-EGL
[step] GL_RENDERER=PowerVR SGX 544MP
[step] GL_VERSION=OpenGL ES 2.0 build 1.12@2824438
[step] glClear / eglSwapBuffers / glGetError=0x0  → done
```
`egltest2`（`tools/egltest2.c`）实测：
```
EGL_EXTENSIONS 含 EGL_KHR_image / EGL_KHR_image_base
                EGL_ANDROID_image_native_buffer
                EGL_KHR_surfaceless_context
                EGL_ANDROID_framebuffer_target / EGL_KHR_fence_sync / EGL_IMG_context_priority
eglGetProcAddress("eglCreateImageKHR")            = 非 NULL
eglGetProcAddress("glEGLImageTargetTexture2DOES") = 非 NULL
eglGetProcAddress("eglCreatePbufferFromClientBuffer") = 非 NULL
eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx) = 1, err=0x3000
GL_OES_EGL_image = 1
```

### C.3 窗口路径崩溃（本机多次实测）

```
getprop init.svc.surfaceflinger = restarting (每 5 秒)
logcat -d -b crash: Fatal signal 11 (SIGSEGV), code 1, fault addr 0xbeXXXXff8  (= sp-8)
IMGSRV: DequeueBufferWrapper: Failed to de-queue buffer
IMGSRV: KEGLGetDrawableParameters: Native window is invalid
IMGSRV: PrepareToDraw: KEGLGetDrawableParameters() failed
IMGSRV: glClear: Can't prepare to draw / DrawTexture: Can't prepare to draw
ServiceManager: service 'SurfaceFlinger' died / service 'gpu' died
```
本机 `libb8000_crash`（LD_PRELOAD + sigaltstack + hex dump）抓到的栈：
每 **40 字节**一个固定帧无限重复；`_Unwind_Backtrace` 顶部
`BT#02 libIMGegl.so+0x6e14`(=IMGeglGetError)、之后 `libEGL.so+0xb648`×N
（B.6 已证后者是 literal pool 数据，非返回地址）。

### C.4 本机 `libb8000_nwtrace`（替换 `ANativeWindow` vtable 打日志）实测

一轮完整的 WSEGL↔Surface 交互（设备日志原文）：
```
wrapped window magic=0x5f776e64 ver=108
query IS_VALID(17)->0 val=1 ; FORMAT(2)->0 val=1 ; WIDTH(0)->0 val=1280 ; HEIGHT(1)->0 val=800
perform API_CONNECT(13) arg=1 ->0 ; SET_BUFFERS_FORMAT(9) arg=1 ->0
setSwapInterval 1
perform SET_USAGE(0) arg=512 ->0
query TRANSFORM_HINT(8)->0 ; DEFAULT_WIDTH(6)->0 val=1280 ; DEFAULT_HEIGHT(7)->0 val=800
perform SET_BUFFERS_DIMENSIONS(8) 1280,800 ->0
eglCreateWindowSurface -> 0xb5b9b400 (有效)
dequeue -> 0 buf=0x... fence=-1
perform SET_BUFFERS_TRANSFORM(6) arg=0 ->0
queue buf=0x... fence=22 ->0
```
**本机确认**：ANativeWindow 层 query/perform/dequeue/queue 全部 ret=0；
`eglCreateWindowSurface` 返回有效 surface。崩溃不发生在 ANativeWindow 调用上。

### C.5 本机 `Surface::dequeueBuffer` 加日志实测真实返回码

源码 `frameworks/native/libs/gui/Surface.cpp`（本机改过又还原）实测：
```
B8000 DEQUEUE-FAIL result=-32 errno=32 (Broken pipe) w=1280 h=800 fmt=1 usage=0x200
```
`-32 = DEAD_OBJECT`，与 `service 'SurfaceFlinger' died` **同一毫秒**出现 →
是 SF 已死后的果，不是因。`Surface::dequeueBuffer` 在 `Surface.cpp:467`，
`mGraphicBufferProducer->dequeueBuffer(...)` 失败分支 `:510-516`（本机 grep 核实）。

### C.6 本机 `eglApi.cpp` / `libEGL` 逐段加日志实测排除

- `getColorSpaceAttribute ... haveExt=0` → `EGL_KHR_gl_colorspace` 不存在，整块跳过。
- `native_window_set_buffers_format ... err=0` → format 检查通过，失败分支 `ALOGE` 未执行。
- `B8000 CWS call#1 depth=1`，调用链
  `libsurfaceflinger.so+0x24c16 → +0x3cc0e → surfaceflinger+0x2062 → libc`，
  **无 call#2** → `eglCreateWindowSurface` 单进程内不重入。
- `eglGetError`/`eglMakeCurrent`/`IMGeglGetError`/`eglSwapBuffers` 重入计数无触发。

---

## D. AOSP / 内核源码中本机核实的锚点（逆向时对照用）

全部是本地 `$AOSP` / `$KERNEL` 的
`grep -n` / `sed` 结果，行号即本机文件行号。

| 主题 | 本机文件:行 | 核实内容 |
|---|---|---|
| `eglCreateImageKHR` 透传 | `frameworks/native/opengl/libs/EGL/eglApi.cpp:1699` | 只 `cnx->egl.eglCreateImageKHR(dp->disp.dpy, c?c->context:EGL_NO_CONTEXT, target, buffer, attrib_list)`，不建 surface |
| `eglCreateWindowSurface` | `eglApi.cpp:667`、`:702`、`:739` | `:702 getColorSpaceAttribute`、`:739 cnx->egl.eglCreateWindowSurface(...)` 后 `new egl_surface_t` |
| `EGL_NATIVE_BUFFER_ANDROID` | `frameworks/native/opengl/include/EGL/eglext.h:508` | `0x3140` |
| SF 截图 EGLImage 范例 | `frameworks/native/services/surfaceflinger/SurfaceFlinger.cpp:4194` `getWindowBuffer`、`:4220` `native_window_dequeue_buffer_and_wait`、`:4353` `window->queueBuffer`、`:4486` `eglCreateImageKHR(...EGL_NATIVE_BUFFER_ANDROID...)`、`:4496` `BindImageAsFramebuffer` | 源码注释（本机 `sed` 可见）"we didn't have to create an EGLSurface" |
| FBO 绑定 | `.../RenderEngine/GLES20RenderEngine.cpp:339` `glEGLImageTargetTexture2DOES`、`:344` `glFramebufferTexture2D` | EGLImage→FBO 现成实现 |
| SF 主显示 = window surface | `.../DisplayDevice.cpp:144` 和 `:517` `eglCreateWindowSurface` | 崩溃路径入口 |
| HWUI = window surface | `frameworks/base/libs/hwui/renderthread/EglManager.cpp:305` `eglCreateWindowSurface` | 应用侧同样入口 |
| `ANativeWindowBuffer` 结构 | `frameworks/native/libs/nativebase/include/nativebase/nativebase.h:66-105` | 字段顺序见 B.8 |
| `ANativeWindow` vtable | `frameworks/native/libs/nativewindow/include/system/window.h:419 query / :436 perform / :478 dequeueBuffer / :500 queueBuffer / :528 cancelBuffer` | 函数指针字段 |
| gralloc CPU 提交 | `hardware/libhardware/modules/gralloc/framebuffer.cpp:114-131` `memcpy` 到 fb | 软件显示提交现成 |
| 内核版本门槛 | `.../pvrsrv.c:173,179`、`.../include4/pvrversion.h:51-56` | 见 A.3 |

---

## E. 尚未逆清的（明确标注为「未解决」，别当结论）

1. **窗口第一帧栈溢出的递归函数**：未 100% 定位。已知：
   - 爆栈后 unwind 全噪声（B.6）；
   - `eglCreateWindowSurface` 单进程不重入、正常返回（C.4、C.6）；
   - 4 个 EGL 入口无重入、`IMGeglGetError` 补丁无效（B.10、C.6）；
   - ANativeWindow 交互全成功（C.4）。
   - **推测成分**：递归发生在 `eglCreateWindowSurface` 返回后的 PVR
     `PrepareToDraw`/`glClear` 错误路径，涉及 `libIMGegl`/`libsrv_um` 内部
     **不经 PLT 的直接跳转**（LD_PRELOAD 覆盖不到）。**这是推测，未本机定位到函数名。**
2. **`KEGLGetDrawableParameters: Native window is invalid` 的判定条件**：
   字符串表已逆（B.5），但 IMGegl↔WSEGL 的 drawable 参数契约是闭源黑盒，未逆。
3. **`WSEGL_GetFunctionTablePointer` 返回的函数表布局**：只有导出符号名（B.2），
   表项顺序/数量未本机逆（需要静态分析 `WSEGL_GetFunctionTablePointer` 实现或运行时 dump）。

---

## F. 给逆向 agent 的下一步（全部是本机已具备条件的可执行任务）

### F.1 首要：`WSEGL_GetFunctionTablePointer` 跳表 dump（静态/动态）
- 静态：`libpvrANDROID_WSEGL.so` 里该函数在 `.text 0x66c..0x1c0c`；本机 `readelf -s`
  可知唯一导出符号地址，反汇编它，还原 `WSEGL_FunctionTable` 每项函数指针。
- 动态：在 8.1 系统里给单进程 `dlopen` WSEGL（不碰 SF），
  `dlsym("WSEGL_GetFunctionTablePointer")` 调它，打印返回表的 N 项地址→`dladdr`。

### F.2 逆 `KEGLGetDrawableParameters`（`libIMGegl.so`）的失败分支
- 从字符串 xref（B.5 的 `0x11d54` "Native %s is invalid"）反查引用代码，
  定位它调 WSEGL 跳表哪一项、检查 drawable 的哪个字段。
- 目标：确认「为什么 dequeue/queue 都成功（C.4），它仍判定 drawable 无效」。

### F.3 逆 `MapBufferObtainParams` / `DequeueBufferWrapper`（WSEGL）
- 字符串 `0x1dd8` / `0x1dc0` xref → 反汇编 dequeue 成功后读
  `ANativeWindowBuffer` 字段（B.8）与 gralloc `lock`/import 路径。
- 目标：确认 PVR 是否要求 `gralloc` handle 的特定布局 / 特定 usage bits。

### F.4 未跑完的决定性测试 `b8000-egltest3`
源码 `device/lenovo/b8000/tools/egltest3.cpp`、产物
`out/target/product/b8000/system/vendor/bin/b8000-egltest3`（本机已编译，20KB）。
逻辑（本机代码）：`GraphicBuffer → eglCreateImageKHR(NATIVE_BUFFER_ANDROID) →
FBO → glClear(RED) → glFinish → GraphicBufferMapper::lock 读像素`。
- **尚未在正常 8.1 系统里成功跑完**（此前误在 TWRP 跑，内核/libc 都不对，见 G）。
- 运行约束（本机排查结论）：正常 8.1 系统内，**单进程 `dlopen` PVR 库**，
  不改 `/vendor/lib/egl/`、不进 TWRP、SF 保持 SwiftShader。

### F.5 逆出可直接用的「补丁点」
若 F.2/F.3 定位到具体检查，优先做**二进制补丁**（本机已验证 `patchelf` +
手工改字节可行，例 B.10），比改 AOSP 框架轻。

---

## G. 本机遇到过、逆向时必须避开的问题（都是设备实测）

1. **不要在 TWRP 跑 8.1 的 PVR 用户态**：本机实测 `b8000-gpu-init` 在 TWRP 报
   `CANNOT LINK EXECUTABLE: cannot locate symbol "stderr"`，`egltest3` 卡死拖挂 adbd。
   （TWRP 内核 ≠ p65 内核，无 `pvrsrvkm`/`SrvInit`/ION；此句含架构推断，
   但 `stderr` 报错与卡死是本机实测。）
2. **不要在运行的 8.1 系统里切全局 `/vendor/lib/egl/`**（本机实测：SF 崩溃循环 →
   USB/adb/串口全掉线）。单进程测试用 `dlopen` bypass loader。
3. **严格计数，别用瞬时 `getprop`**：SF 每 5 秒重启；用固定 20 秒窗口数
   `Fatal signal` / `Using composer version`，且每次先跑 `b8000-gpu-init` 确认
   `BridgeFail=0`（本机 `ab.sh` 做法）。
4. **`libb8000_gfxshim.so` 是正式依赖**，清理时别 `rm libb8000_*.so`。
5. **LD_PRELOAD 诊断收尾要同时删库文件和 `surfaceflinger.rc` 的 `setenv` 行**
   （本机实测漏删 → `crash_dump32 CANNOT LINK` 风暴）。
6. **爆栈后 `_Unwind_Backtrace` 不可信**（B.6），别据它下调用链结论。

---

## H. 本机未验证 / 网络来源（明确剔除，仅供参考，勿当事实）

以下内容**未在本机验证**，本手册不把它们当依据：
- `[网络, 未本机验证]` IMG DDK `features.mk`（Nougat `PVR_ANDROID_HAS_SHARED_BUFFER`、
  `set_shared_buffer_mode` perform、`QUEUE_CANCEL_BUFFER_CLOSES_FENCE_ON_ERROR` 等按
  Android 版本编译期分叉的说法）。
- `[网络, 未本机验证]` SGX544 上 `glReadPixels` 210ms / TBDR stall 的性能数字。
- `[网络, 未本机验证]` TI《SGX Build Guide》关于 mesa-sgx = Mesa shim + 闭源 UM 的定性。
- `[网络, 未本机验证]` Mesa 官方 `powervr` 驱动只支持 Rogue。
- `[网络, 未本机验证]` ME173X LOS14.1 blob = 1.9@2564405 的拆解结论
  （本手册只用了**本机下载比对**的 A820↔bq 相同这一条，见 A.1/A.2）。
- 文档中若出现「`-19 = NO_INIT` 网上案例」——本机实测是 **-32**（C.5），以本机为准。

---

## I. 附：TWRP 恢复后「卡第一屏 logo / 黑屏有背光」的根因（本机实测，非 GPU 问题）

### 现象（本机 2026-11-06 实测）
一次 TWRP 里跑 `egltest3` 之后重启，设备稳定停在第一屏 logo / 黑屏有背光：
- USB 枚举 `18d1:4ee7`（纯 acm gadget），adb 起初无设备，串口 `/dev/ttyACM0` 有节点但**无响应**；
- zygote/system_server 起到 `boot_progress_system_run`，`logcat` 里
  `ServiceManager: Waiting for service SurfaceFlinger...` 无限重复；
- `getprop init.svc.surfaceflinger` **属性完全不存在**（连 stopped 都没有），
  `logcat -b crash` 无 SF 崩溃记录。

### 排查链（全部本机只读）
1. 读 boot 分区（`count` 必须用镜像实际 sectors：p66=9956、p67=9960、p68=9996，
   从 `test-v3.sh` 的 `SIZE` 取，**不要写死 9956**，否则读到较大镜像会截断 ramdisk）：
   `dd if=/dev/block/mmcblk0 bs=512 skip=68608 count=<SIZE> | md5sum`
   = `1e5a338501eab51c1d454c8d8c4c21b0` = **p66 正确**（注意：脚本是写整个
   `mmcblk0` 的 0x2180000 偏移，不是 `mmcblk0p3`）。
2. `/system/vendor/lib/egl/` = SwiftShader 三件套、`gralloc.default.so`、
   无 LD_PRELOAD、`surfaceflinger.rc` 内容/context 正常 → system 内容没问题。
3. `/system/bin/surfaceflinger` 是 ELF（`7f454c46`），手动执行能常驻（超时 SIGTERM），
   但 `start surfaceflinger` 后 `init.svc.surfaceflinger` 仍空、pid 空。
4. **本机 `ls -Z` 对比**：
   ```
   /system/bin/audioserver        u:object_r:audioserver_exec:s0
   /system/bin/surfaceflinger     u:object_r:system_file:s0      ← 错
   /system/bin/surfaceflinger.real u:object_r:system_file:s0
   ```
   AOSP 本机 `system/sepolicy/private/file_contexts:198`：
   `/system/bin/surfaceflinger  u:object_r:surfaceflinger_exec:s0`。

### 根因
`twrp-restore.sh` 里 `cp /system/bin/surfaceflinger.real /system/bin/surfaceflinger`
**覆盖了二进制但丢了 SELinux label** → init 因可执行标签/域转换不对，
静默不 start SF（不崩溃、无日志），系统停在 logo。这是本项目早先
「`/system/bin/sh` 没有 init→shell 域转换会被静默禁用」同类问题。
重刷 p66 无效（label 在 /system，不在 boot）；重启也无效（label 持久化在 ext4 xattr）。

### 修复（本机实测有效）
```sh
mount -o remount,rw /system
chcon u:object_r:surfaceflinger_exec:s0 /system/bin/surfaceflinger
sync
start surfaceflinger
# → init.svc.surfaceflinger=running, pid 出现, GLES=SwiftShader,
#   sys.boot_completed=1, USB 切 acm,ffs（adb + 串口恢复）
```

### 给恢复/逆向 agent 的规则
- **任何用 `cp`/`adb push` 覆盖 `/system/bin/*` 可执行文件的操作，之后都要
  `chcon` 回正确 label**（查本机 `system/sepolicy/private/file_contexts`）。
- 「卡 logo + SF 服务属性不存在 + 无 crash」优先查 `ls -Z /system/bin/surfaceflinger`，
  别重刷 boot、别怀疑 GPU。

---

## J. 「单进程 dlopen PVR 库」实测（2026-11-06，本机设备，SF 全程 SwiftShader 未动）

### J.1 起因
为避免「在运行的 8.1 系统里切全局 `/vendor/lib/egl/` → SF 崩溃循环 → USB 掉线」，
设计让**单个测试进程** `dlopen` PVR 库（`/data/local/tmp/pvr/`）bypass 系统 EGL loader。
全程 `/system/vendor/lib/egl/` 保持 SwiftShader，SF 不受影响（本机实测：测试期间
`init.svc.surfaceflinger=running` 未变、USB `acm,ffs` 未掉）。

### J.2 链接层：通过（`b8000-pvrdl`，源码 `tools/pvrdl.c`）
```
LD_LIBRARY_PATH=/data/local/tmp/pvr:/system/vendor/lib 下：
dlopen libEGL_mtk.so / libGLESv2_mtk.so / libIMGegl.so / libsrv_um.so  全部 OK
dlsym eglGetProcAddress / eglInitialize / eglQueryString  有效指针
eglGetProcAddress("eglCreateImageKHR") = 有效 PVR 函数指针
```
`libsrv_um.so` 是 patchelf 加过 `libb8000_gfxshim.so` 依赖的，靠
`LD_LIBRARY_PATH` 带 `/system/vendor/lib` 能解析到 shim。

### J.3 初始化层：`eglInitialize` 挂死（`b8000-egltest4`，源码 `tools/egltest4.c`）
`egltest4` 全部 EGL/GLES 符号从 dlopen 的 PVR 库 `dlsym` 取得（不经系统 loader）：
```
dlopen EGL/GLES2 OK；各 dlsym 有效
eglGetDisplay=0x1
calling eglInitialize...  ← 之后卡住，无返回
```
- 加了 `alarm(8)`+SIGALRM handler 也不触发（进程被 `timeout` 外杀）→ 卡在
  不可中断处（疑似内核 ioctl 或内部锁）。
- `logcat` linker 日志**证明 PVR 内部确实成功 dlopen 了**
  `libIMGegl.so`/`libsrv_um.so`/`libpvrANDROID_WSEGL.so`（都从 `/data/local/tmp/pvr/`），
  不是库找不到。
- 无 `IMGSRV`/`PVRSRV` 错误日志 → 卡在 `IMGeglInitialize` 之前的初始化。
- `SrvInit() -> 0` 已由开机 `b8000_gpu_init`(on post-fs oneshot)跑过
  （`/cache/svc-b8000_gpu_init.log` 本机可见两次 `SrvInit() -> 0`）；
  手动再跑得 `129`（init-server 已 RAN，非失败）。`/dev/pvrsrvkm`/`pvr_sync`/`ion` 节点都在。
- **推测（未本机证实）**：`libEGL_mtk`/`libIMGegl` 的 `eglInitialize` 依赖系统
  EGL loader 建立的全局状态（`gEGLImpl`/`egl_connection_t`），dlopen bypass 后
  该状态缺失 → 挂死。**这是推断，不是本机定位到的结论。**

### J.4 结论
「单进程 dlopen PVR 库、完全不碰系统 EGL loader」在**链接层可行、初始化层挂死**。
当前不能用它跑 `egltest3`（GPU 直写 gralloc buffer 的决定性测试）。
`egltest3`(源码 `tools/egltest3.cpp`、产物已编译)仍**未在任何环境成功跑完**。

### J.5 未试的下一步（供逆向/工程 agent 选）
1. 让 `egltest4` 在 `dlopen` PVR 前**先调用系统 `libEGL.so` 的 `eglGetDisplay`**
   初始化 `gEGLImpl`，再用 dlsym 的 PVR `eglInitialize`（补上依赖的全局状态）。
2. 或用 `android_dlopen_ext(ANDROID_DLEXT_USE_NAMESPACE)` 在独立 namespace 里
   完整加载 PVR 三件套，模拟系统 loader 的 `init_api` 填表过程。
3. 或退回：在**受控窗口**内切全局 EGL（先 `stop surfaceflinger`，切 PVR，
   跑 `b8000-egltest3`，再 `start surfaceflinger` 恢复）——SF 不崩因为它停了，
   但要保证 USB/adb 不掉（风险点，本机未验证过这个顺序）。

---

## K. 【重大】单进程 PVR 可用方案与最终阻塞（2026-11-06，本机实测；SF 全程 SwiftShader 未动）

### K.1 结论
PVR 在 8.1 单进程内**完全可用**：`eglInitialize`、`eglGetConfigs total=28`、
`eglChooseConfig n=1`、`eglCreateContext`、`eglMakeCurrent`（surfaceless 与 pbuffer 均可）、
`GL_RENDERER=PowerVR SGX 544MP`、`GL_OES_EGL_image=1`。
**全程不改 `/vendor/lib/egl`、不动 SurfaceFlinger。**
唯一未过的环节：**`glEGLImageTargetTexture2DOES` 死锁**（见 K.5）。

### K.2 方法（本机验证，可回退）
两个 `LD_PRELOAD` shim（源码在 `device/lenovo/b8000/gpu/`）：

1. **`libb8000_grallocshim.so`**（`gralloc_shim.c`）
   - 拦截 `hw_get_module` / `hw_get_module_by_class`：`gralloc` 类返回
     `/data/local/tmp/pvr/gralloc.mt6589.so` 的 `HMI`；其它 HAL 用 `RTLD_NEXT` 转发。
   - 同时拦截 `PVRSRVDebugPrintf` 打印 PVR 日志（可选）。
2. **`libb8000_eglloader.so`**（`eglloader_shim.c`）
   - `opendir("/vendor/lib/egl")` → `opendir("/data/local/tmp/pvr")`
     （让 8.1 loader 的 `MatchFile::find` 看到 `libEGL_mtk.so` 等）。
   - `dlopen()` 重定向：`/vendor/lib/egl/*`、`/system/vendor/lib/egl/*`、以及相对名
     `libEGL_mtk.so`/`libGLESv1_CM_mtk.so`/`libGLESv2_mtk.so` → `/data/local/tmp/pvr/*`。
   - `property_get("ro.hardware.egl")` → `"mtk"`（本机 `/system/etc/ld.config.txt` 是
     legacy 配置、**没有 sphal namespace**，所以 `load_updated_driver` 不会走；此拦截是备用）。

运行（本机验证）：
```sh
stop gralloc-2-0
LD_PRELOAD="/data/local/tmp/b8000_grallocshim.so:/data/local/tmp/b8000_eglloader.so" \
LD_LIBRARY_PATH=/data/local/tmp/pvr:/system/vendor/lib \
  /data/local/tmp/b8000-egltest2
start gralloc-2-0
```
注意：`LD_PRELOAD` 多库**必须用冒号分隔**（空格分隔实测不生效）。

### K.3 三个决定性发现（本机实测）

#### (1) `eglInitialize` 崩在 `libIMGegl+0xdbb3` = PVR 拿到的是 default gralloc
反汇编 `libIMGegl.so+0xdbb3`：
```
dba4: ldr.w r0, [r7, #1064]   ; obj
dbac: ldr.w r3, [r0, #264]    ; obj->[0x108] = NULL 函数指针
dbb0: blx r3                  ; pc=0 → SIGSEGV addr=0
```
`hw_get_module("gralloc")` 在系统只有 `gralloc.default.so` 时返回 AOSP default
（name = `"Graphics Memory Allocator Module"`），`obj->[0x108]` 为 NULL。
**必须让 PVR 拿到 MTK gralloc（name = `"IMG SGX Graphics HAL"`）。**

#### (2) **config=0 的根因：`libIMGegl` 硬编码 GLES 模块绝对路径**
`strings libIMGegl.so` 本机实测：
```
/system/vendor/lib/egl/libGLESv1_CM_mtk.so
/system/vendor/lib/egl/libGLESv2_mtk.so
```
`libIMGegl` 用**绝对路径**加载 GLES 模块；8.1 系统该目录只有 SwiftShader →
`LoadOGLES1/2AndGetFunctions` 失败 → `eglGetConfigs total=0`、`eglChooseConfig n=0`，
但 `eglGetError=0x3000`（**不报错**，只是 0 个 config）。
**用 eglloader shim 把这两个绝对路径也重定向到 `/data/local/tmp/pvr/` 后，
`eglGetConfigs total=28`、`eglChooseConfig n=1`、context 创建成功。**

> 这说明 dlopen 直调与系统 loader 两条路都受此约束；此前从 dlopen 换到系统 loader
> 之所以仍 0 config，就是这个硬编码路径没被覆盖。

#### (3) `eglCreateImageKHR` 栈溢出 = `libEGL.so` 的 `eglGetProcAddress` wrapper 递归
`eglGetProcAddress("eglCreateImageKHR")` 返回 `libEGL.so` 的 wrapper；在 4.4 driver 下
递归耗尽栈：`SIGSEGV addr=sp-8`，`pc=libEGL.so+0xa52a`，`lr=libEGL.so+0xb5fd`
（后者实为 `.rodata` 字符串，**unwind 不可信**，同 §11.40.3 的 `+0xb648="tt"`）。
**绕过方法（本机验证有效）：直接 `dlsym` driver 实现**
```c
void* h = dlopen("/data/local/tmp/pvr/libIMGegl.so", RTLD_NOW|RTLD_LOCAL);
createImage = (eglCreateImageKHR_t)dlsym(h, "IMGeglCreateImageKHR");
```
- `ctx` 参数**必须传 `EGL_NO_CONTEXT`**：传 loader 的 `ctx` 得 `EGL_BAD_CONTEXT (0x3006)`；
  传 `EGL_NO_CONTEXT` 得 `EGL_SUCCESS (0x3000)` 并返回有效 `EGLImage`。
- `EGL_IMAGE_PRESERVED_KHR` 加不加都能创建成功。

### K.4 `b8000-egltest3` 实测结果（本机，`stop gralloc-2-0` 后）
```
[step] eglGetDisplay + eglInitialize
[step] eglInitialize OK (EGL 1.4)
[step] direct IMGeglCreateImageKHR=... (himg=...)
[step] pbuffer=0xb5f9afa0 err=0x3000
[step] GL_RENDERER=PowerVR SGX 544MP
[step] GraphicBuffer initCheck=0 handle=0xb5fa3a80 stride=64
[step] EGLImage=0xb5fa39c0 err=0x3000
[step] glGenTextures ok tex=70001 err=0x0
[step] glBindTexture ok
[step] bind EGLImage as FBO color attachment   ← 之后不返回
```

### K.5 最终阻塞：`glEGLImageTargetTexture2DOES` 死锁（本机实测）
挂起进程现场（`/proc/<pid>/`）：
```
主线程     State: R (running) wchan=0                 ← 用户态忙等，不是 ioctl
SWD-3D     State: S futex_wait_queue_me               ← PVR worker 等锁
其余 2 线程 State: S futex_wait_queue_me
```
- 不是内核阻塞（`wchan=0`），是用户态忙等 + worker futex 死锁。
- 已排除：surfaceless vs pbuffer、`EGL_IMAGE_PRESERVED_KHR`、`ctx` 值（`EGL_NO_CONTEXT`）。
  三种组合都死锁。
- **推测（未证实）**：A820 4.4 的 `libIMGegl`/WSEGL 在 B8000 8.1 上处理
  「外部 MTK gralloc buffer → GPU 纹理」时的映射/同步，与 kernel PVR 不兼容；
  同 §11.40.3 的 4.4/8.1 ABI 家族问题。

### K.6 给后续 agent 的下一步（按成本排序）
1. **换 5.x+ 编译的 MT6589 SGX544 blob**：窗口/drawable ABI 与 8.1 一致，最可能同时修复
   `eglCreateWindowSurface` 与 `glEGLImageTargetTexture2DOES`。
2. **放弃 EGLImage 零回读**：pbuffer + `glReadPixels`（SGX544 慢路径），需实测帧率是否可接受。
3. **逆向 `glEGLImageTargetTexture2DOES` 的同步等待点**：在 `SWD-3D` 线程栈里找
   futex 持有者（`libIMGegl` 内），判断是等 GPU 命令完成还是等 host 映射。
4. **必读前提**：`stop gralloc-2-0` 是 `GraphicBuffer` 分配成功的前提（A820 gralloc
   要求同进程分配，见 PORTING-PLAN §11.41.2）；`start gralloc-2-0` 恢复。

### K.7 设备基线（每次实验后已恢复，本机确认）
`boot_completed=1`、`init.svc.surfaceflinger=running`（SwiftShader）、
`init.svc.gralloc-2-0=running`、USB `acm,ffs`、
`/vendor/lib/egl` 仅 SwiftShader 三件套、`/vendor/lib/hw` 仅 `gralloc.default.so`。
所有 shim/工具都在 `/data/local/tmp`，**未改任何系统文件**。

### K.8 pbuffer + glReadPixels 性能基准（本机实测，工具 `b8000-gfxbench`）

条件：PVR SGX544MP，pbuffer 1280x800 RGBA8888，30 帧平均，`LD_PRELOAD` 双 shim。
源码 `device/lenovo/b8000/tools/gfxbench.c`。

| case | ms/frame | fps |
|---|---|---|
| A `glClear` + `glReadPixels(GL_RGBA,GL_UNSIGNED_BYTE)` | 33.84 | 29.5 |
| B `glReadPixels` only | 30.54 | 32.7 |
| C `glClear` only + `glFinish` | 0.02 | ~64000 |
| D `glClear` + `eglSwapBuffers` | 0.01 | ~158000 |
| E `glReadPixels(GL_RGB,GL_UNSIGNED_SHORT_5_6_5)` | — | **不支持**（`0x502 GL_INVALID_OPERATION`） |
| F `glReadPixels(GL_RGBA,GL_UNSIGNED_SHORT_4_4_4_4)` | — | **不支持**（`0x502`） |
| G `glReadPixels` 仅 1/4 高度（1280x200） | 11.68 | 85.6 |
| H `glClear` + read + `eglSwapBuffers` | 33.83 | 29.6 |

**结论（本机实测）**：
- **回读是唯一成本**（全屏 ~30.5ms），GPU 渲染/swap 几乎免费（0.02ms / 0.01ms）。
- **RGB565 / RGBA4444 驱动不支持**，只能 `GL_RGBA` + `GL_UNSIGNED_BYTE`（4B/px）。
- **回读耗时随面积线性**：1/4 高度 → 11.7ms（85fps）。局部更新场景可远超 30fps。
- 全屏 `glClear`+回读 ~29.5fps（略低于 30fps 线）；纯回读 32.7fps。
- `eglSwapBuffers`（pbuffer）无额外成本。
- **对 Android Go 可用**：桌面/应用等局部更新走 partial read 可达 30fps+；全屏动画（滚动/视频）约 30fps 边缘。
- **不可用**：如果要求全屏 60fps，此路线不满足。

### K.9 多线程回读并行（本机实测，工具 `b8000-gfxbenchmt`）

条件：1280x800，每线程**独立 EGLContext + 独立 pbuffer**，`glClear + glReadPixels`，
`pthread` 并发，30 帧/线程。源码 `device/lenovo/b8000/tools/gfxbench_mt.c`。

| threads | 总 ms/frame | 总 fps | 每 worker 单帧 |
|---|---|---|---|
| 1 | 36.29 | **27.6** | 33.8 ms |
| 2 | 20.74 | **48.2** | 38.5 ms |
| 4 | 12.01 | **83.3** | 44.6 ms |

**结论（本机实测）**：
- **`glReadPixels` 的 tiled→linear 转换在 CPU 侧**，多核并行近线性
  （2 线程 1.75x、4 线程 3.0x）。
- 单 worker 单帧随线程数变慢（33.8→44.6ms，核间/带宽争用），但总吞吐线性提升。
- **2 线程 48fps、4 线程 83fps，远超 30fps 标准，足以覆盖全屏 1280x800 动画。**
- **注意**：这是"每线程独立 pbuffer、各自渲染+回读"的吞吐模型。实际框架若
  单 context 渲染整帧，则回读仍串行（~30fps）。要利用多核，需要：
  1. **tile 并行**：屏幕分 N 条带，每线程用自己的 context 渲染+回读自己的条带；或
  2. **share-group 分块回读**：主 context 渲染到共享 texture，N 个回读 context
     各自绑 FBO 并 `glReadPixels` 不同 y 区间（需实测 PVR 的 share-group + surfaceless）。

### K.10 share-group 分块回读不可行；可行的是 tile 并行（本机实测）

**share-group 方案**（工具 `b8000-gfxsg`）：主 context 渲染整帧到 texture T，
N 个 share-group worker context 各自绑 FBO(T) 并行 `glReadPixels` 不同 y 区间。
- `main fbo status=0x8cd5`（complete）、`wctx[i] fbo status=0x8cd5`、`eglMakeCurrent` 均成功；
- **worker 线程 `glReadPixels` 崩溃**（`SIGSEGV fault addr 0x3c`），
  surfaceless 和加 16x16 pbuffer 都一样；
- **结论：PVR 不支持从共享 texture 的 FBO 跨 context 回读。**

**可行方案 = tile 并行**（`b8000-gfxbenchmt` 已验证）：
- 每线程**独立 context + 独立 pbuffer**；
- 各自渲染完整场景，但只 `glReadPixels` 自己的屏幕条带；
- 写 gralloc buffer 的对应行；
- 实测 2 线程 48fps、4 线程 83fps（1280x800）。
- **代价**：每线程重放完整渲染命令，GPU 命令可能串行（真实 UI 渲染成本需实测）；
  GPU 渲染本身在测试里几乎免费（`glClear` 0.02ms），但真实场景需再测。

### K.11 SwiftShader vs PVR 真实负载对比（本机实测，工具 `b8000-uibench`）

1280x800 pbuffer，同源码 `device/lenovo/b8000/tools/uibench.c`，分别在
SwiftShader（不加 shim）与 PVR（加 shim）下跑：

| 负载 | SwiftShader | PVR |
|---|---|---|
| HWUI-like（20 个纹理+alpha blend quad） | **842.71 ms (1.2 fps)** | **0.23 ms (4319 fps)** |
| SF-like（5 个全屏纹理 quad） | **>70s（未跑完）** | **0.09 ms (11405 fps)** |
| HWUI-like + 全屏 glReadPixels | — | **53.20 ms (18.8 fps)** |

**结论（本机实测）**：
- SwiftShader 的**应用渲染**是绝对瓶颈（842ms/帧，1.2fps）。
- PVR 的同类渲染快约 **3600 倍**（0.23ms）。
- **改 SF 合成无意义**：应用仍在 SwiftShader 里画 842ms。
- **必须改 HWUI**：让应用渲染走 PVR。
- PVR 渲染 + 全屏回读 = 53.20ms（18.8fps）：比纯 `glClear`+回读（33.8ms）高，
  因为真实 draw call 后的 `glReadPixels` 同步/tile 失效成本。
  需配合 **partial read（脏区域）** 与 **tile 并行（2 线程 48fps）** 达到 30fps+。
- SF-like 在 SwiftShader 下 >70s，也印证全局 SwiftShader 不可用。

---

## L. HWUI 改造第一步（PVR pbuffer + 软件提交）—— 进行中（2026-11-06，本机）

### L.1 目标
让应用渲染（HWUI）走 PVR：`eglCreateWindowSurface` → pbuffer，`eglSwapBuffers` →
`glReadPixels` 写入 Surface buffer。SwiftShader 的 HWUI-like 渲染实测 842ms/帧（K.11），
必须替换。

### L.2 已完成的代码改动（可回退）
1. `frameworks/base/libs/hwui/renderthread/EglManager.h`
   - 新增 `mWindow` / `mSurfaceWidth` / `mSurfaceHeight` / `mUsePbuffer`。
2. `frameworks/base/libs/hwui/renderthread/EglManager.cpp`
   - `createSurface()`：若 `getenv("HWUI_PVR_PBUFFER")` 非空，用
     `ANativeWindow_getWidth/Height` + `eglCreatePbufferSurface` 替代
     `eglCreateWindowSurface`。
   - `swapBuffers()`：`mUsePbuffer` 时用
     `ANativeWindow_lock` → `glReadPixels(GL_RGBA,GL_UNSIGNED_BYTE)` →
     `ANativeWindow_unlockAndPost`；stride 不等宽时逐行 memcpy。
   - include `<android/native_window.h>` / `<cstdlib>` / `<cstring>` / `<vector>`。
3. `frameworks/base/libs/hwui/Android.bp`
   - `libhwui` 增加 `shared_libs: ["libnativewindow"]`（否则 `ANativeWindow_*` 链接失败）。
4. 每应用注入用 `wrap.sh` + `setprop wrap.<pkg> /data/local/tmp/wrap.sh`：
   ```sh
   export LD_PRELOAD="/data/local/tmp/b8000_grallocshim.so:/data/local/tmp/b8000_eglloader.so"
   export LD_LIBRARY_PATH="/data/local/tmp/pvr:/system/vendor/lib:/system/lib:/vendor/lib"
   export HWUI_PVR_PBUFFER=1
   exec "$@"
   ```
   **`LD_LIBRARY_PATH` 必须追加 `/system/lib`**，否则 `media_jni`/`soundpool` 等
   系统 JNI 库找不到（本机实测 `UnsatisfiedLinkError`）。

### L.3 本机遇到的问题
- **`libhwui.so` 替换后 SELinux label 必须是 `system_file`**（`restorecon` 的结果）；
  用 `chcon u:object_r:system_lib_file:s0` 是**错的**（会 relabel 成 unlabeled 路径）。
  本机 `restorecon -v` 显示：`Relabeling from system_lib_file to system_file`。
- 替换 `libhwui.so` 后，`pm` 一度报 `Could not access the Package Manager`，
  `restorecon`/`chcon system_file` 后恢复。
- **测试中 SurfaceFlinger 出现一次 `SIGABRT`（`Binder:2485_2`），随后
  `system_server` 也挂（`am` 报 Broken pipe），系统重启。** 重启后恢复。
  **SF 不会加载 libhwui**，所以本次崩溃大概率与 PVR 实验残留（多次
  `stop gralloc-2-0`）或 SF 自身状态有关，**尚未确认与 libhwui 改动无关**。

### L.4 未完成 / 待验证
- **未观察到 `EglManager: PVR pbuffer ... created` 日志**，说明测试应用
  （settings）的 `createSurface` 可能还没被调用（app 黑屏/未渲染），
  或 `HWUI_PVR_PBUFFER` 未在该路径生效（环境变量在 `/proc/<pid>/environ` 可见）。
- 需要用**能立即渲染的简单应用** + `logcat -s OpenGLRenderer` 实时观察。
- **PBUFFER 路径本身不需要 `stop gralloc-2-0`**；但 `LD_PRELOAD` 的 gralloc shim
  会让 app 的 `hw_get_module("gralloc")` 返回 MTK gralloc，若 app 走 allocator 服务
  （跨进程）可能触发 §11.41.2 的进程内假设问题。需澄清是 `stop gralloc-2-0` 还是
  shim 导致应用侧 buffer 问题。

### L.5 设备基线（本机确认，已恢复）
`boot_completed=1`、SF running、launcher/systemui running、USB `acm,ffs`、
`/system/lib/libhwui.so` 已回滚原版（md5 `bee40d51e65990bb234a72fa6c29be3c`）、
`/vendor/lib/egl` 仅 SwiftShader。

---

## M. HWUI pbuffer 集成（2026-11-06，本机；settings UI 已由 PVR 渲染出来）

### M.1 成果
settings 的完整界面由 PVR 渲染并显示（屏幕截图确认）：
PVR 渲染 → pbuffer → `glReadPixels` → `GraphicBufferMapper::lock` → `queueBuffer`
→ SurfaceFlinger（SwiftShader）显示。

### M.2 代码改动（可回退）
- `frameworks/base/libs/hwui/renderthread/EglManager.h`：
  加 `mWindow` / `mSurfaceWidth` / `mSurfaceHeight` / `mUsePbuffer`。
- `EglManager.cpp`：
  - `initialize()`: `mUsePbuffer = (getenv("HWUI_PVR_PBUFFER") != nullptr);`
  - `loadConfigs()`: pbuffer 模式 `EGL_SURFACE_TYPE = EGL_PBUFFER_BIT`。
  - `createSurface()`: `getenv("HWUI_PVR_PBUFFER")` → `eglCreatePbufferSurface(w,h)`。
  - `swapBuffers()`:
    `dequeueBuffer` → `GraphicBufferMapper::get().lock(handle, GRALLOC_USAGE_SW_WRITE_OFTEN, bounds, &vaddr)`
    → `glReadPixels` → `unlock` → `queueBuffer`。
  - `NativeWindowFuncs` 用 `dlopen("libnativewindow.so")` + `dlsym`，
    **不给 libhwui 加 NEEDED**。
- `Android.bp`: `include_dirs: ["frameworks/native/libs/nativewindow/include"]`
  （只头文件，不链接）。
- `device/lenovo/b8000/gpu/gralloc_shim.c`：`hw_get_module("gralloc")` 按调用者：
  `libIMGegl` **或** `libpvrANDROID_WSEGL` → MTK gralloc；其它 → default。
- `wrap.sh`（per-app）：
  `LD_PRELOAD="libb8000_crash:grallocshim:eglloader"`、`HWUI_PVR_PBUFFER=1`、
  `LD_LIBRARY_PATH=/data/local/tmp/pvr:/system/vendor/lib:/system/lib:/vendor/lib`。

### M.3 关键问题（本机实测）
1. **`libpvrANDROID_WSEGL` 也必须拿 MTK gralloc**。反证：
   `B8000CRASH sig=11 addr=0x0 pc=0x0 lr=libpvrANDROID_WSEGL.so+0x1a95`，
   紧跟 `vndksupport: Loading gralloc.default.so`。AOSP 的 `gralloc.default`
   是 gralloc0 壳，`registerBuffer`/`perform` 为 NULL，WSEGL 调它 → 跳 0。
2. **`ANativeWindow_lock` 是 gralloc0-only**，对 allocator/mapper buffer 会崩
   （`fault addr 0x0`，`gralloc.default.so` 加载后）。必须用
   `GraphicBufferMapper`（`Gralloc2::Mapper`，mapper HAL）。
3. **`loadConfigs` 用 `EGL_WINDOW_BIT` 在 pbuffer 模式下会让 `mEglConfig` 无效**，
   要按模式用 `EGL_PBUFFER_BIT`。
4. **`libhwui` 不能加 `libnativewindow.so` NEEDED**：system_server 的
   `GraphicsStatsService` 也加载 libhwui，符号冲突 → `GraphicsStats-d` SIGSEGV。
   改 `dlopen`/`dlsym`。
5. **替换 `/system/lib/*.so` 用 `mv`，不要 `cp`**：`cp` 覆盖会破坏运行中
   system_server 的 mmap → `GraphicsStats-d` SIGSEGV。
6. `libhwui.so` 的 SELinux label 是 `system_file`（`restorecon` 结果），
   不是 `system_lib_file`。

### M.4 当前问题（未解决，继续查）
- **fps/响应时间没有明显改善**：settings `dumpsys gfxinfo` 实测
  `Total frames 6 / Janky 100% / 50th=600ms / 90th=4950ms`。
- **`EglManager: PVR pbuffer ... created` 日志没有出现** → 需要确认
  `createSurface()` 到底走 pbuffer 还是 window surface。
- **`system_server` 持续 ANR**（"Process system isn't responding"）；
  90th=4950ms 正是 ANR 的 5s 超时，gfxinfo 被 ANR 污染。
- 待查：
  1. `createSurface` 路径（pbuffer vs window，加显式日志/断言）；
  2. system_server ANR 根因（`kill -3` 抓 system_server stack；是否新 libhwui 在
     `GraphicsStatsService` 卡住）；
  3. `swapBuffers` 内 `dequeueBuffer`/`lock`/`glReadPixels`/`queueBuffer` 各自耗时；
  4. PVR buffer 交给 SwiftShader SF 合成时的 fence 同步开销。

### M.5 `dequeueBuffer -19` 修复 + 真实帧时间（2026-11-06，本机实测）

#### 修复链（pbuffer 模式必须手动完成 eglCreateWindowSurface 的副作用）
`eglCreateWindowSurface` 内部会做几件事，跳过它就必须自己补，否则
`ANativeWindow_dequeueBuffer` 失败：

1. `native_window_api_connect(window, NATIVE_WINDOW_API_EGL)` —— 8.1 没有
   `ANativeWindow_api_connect` 导出符号，它是 `system/window.h` 的 **inline**
   （`window->perform(window, NATIVE_WINDOW_API_CONNECT=13, api)`）。
   直接用 `#include <system/window.h>` + `native_window_api_connect(...)`。
   缺这一步：`BufferQueue has no connected producer` / errno `-19 (ENODEV)`。
2. `ANativeWindow_setBuffersFormat(window, 1 /* RGBA_8888 */)`
3. `ANativeWindow_setBuffersDimensions(window, w, h)`
4. `ANativeWindow_setBuffersUsage(window, HW_RENDER|HW_TEXTURE|HW_COMPOSER|SW_READ|SW_WRITE)`
5. `ANativeWindow_setBuffersTransform(window, 0)`

（`ANativeWindow_*` 从 `libnativewindow.so` / `libandroid.so` `dlopen/dlsym`；
`getWidth/getHeight/dequeue/queue/setBuffers*` 在 `libandroid.so`。）

#### 真实帧时间（settings，1280x800，`B8000HWM swap` 日志）
```
dq=5752 lock=11  read=57055 q=400  us   (首帧)
dq=430  lock=11  read=55998 q=659  us
dq=477  lock=11  read=76357 q=321  us
dq=232  lock=22  read=42519 q=352  us
dq=197  lock=20  read=42543 q=328  us
```
- `dequeueBuffer`: 0.2–6ms
- `GraphicBufferMapper::lock`: 11–22 **us**
- **`glReadPixels`: 42–76 ms（瓶颈）**
- `queueBuffer`: 0.3–0.7ms

→ 每帧 43–76ms ≈ **13–23fps**。比 SwiftShader（842ms/帧）好很多，但未到 30fps。

> 真实 UI 的回读（42–76ms）比 benchmark（`glClear` 后回读 30ms）更慢，因为真实
> 渲染后 tile 缓存脏，PVR 的 tiled→linear de-tiling 成本更高。

#### 下一步优化候选
1. **partial read（脏区域）**：`swapBuffers` 已有 `screenDirty`（`SkRect`），
   只 `glReadPixels` 脏区域并写入 buffer 对应偏移。HWUI 局部更新场景收益最大。
2. **降分辨率**：pbuffer/回读用 960x600 等，成本近似线性下降（画质换帧率）。
3. **`glReadPixels` 格式**：试 `GL_RGB`/`UNSIGNED_BYTE`（3B/px，若 PVR 支持）。
4. **双 pbuffer + 异步回读**：PVR 的 `glReadPixels` 同步，单线程难重叠；
   需多 context / tile 并行（见 §K.9）。

### M.6 partial read（脏区域回读）实测（2026-11-06，本机）

实现：`swapBuffers()` 用 `screenDirty`（`SkRect`）裁剪 `glReadPixels` 区域，
`gl_y = fbH - (y0+h)` 转 bottom-up，按 `stride`/`x0` 偏移逐行写 `vaddr`。

实测 `read`（glReadPixels）耗时：
```
read=62204 us   (全屏 dirty)
read=65822 us   (全屏 dirty)
read=22729 us   (局部 dirty，点击/输入)   ← partial 生效
```
- **局部更新：~22ms ≈ 45fps**
- **全屏（滚动/动画）：~62ms ≈ 16fps**
- 全屏时 partial 无收益，还多一次 `tmp` 分配 + memcpy（约 2ms）。

结论：
- `glReadPixels` 是 PVR 4.4 blob 的 tiled→linear de-tiling 硬成本；
  全屏 1280x800 真实 UI 约 62ms（benchmark `glClear` 后为 30ms，因 tile 干净）。
- partial read 只对**局部更新**有效；滚动等全屏变化仍是 16fps。
- 要全屏 30fps+，只能**降分辨率**（画质换帧率），例如 pbuffer/buffer 用
  960x600（面积 ~56% → ~35ms → ~28fps）或 800x480（~37% → ~23ms → ~43fps），
  配合 `NATIVE_WINDOW_SCALING_MODE_SCALE_TO_WINDOW` 让 SF 放大到 1280x800。
- 这是 EGLImage 零回读（本机死锁，见 §K.5）不可用后的现实上限。

### M.7 显示上下颠倒的根因与修复（2026-11-06，本机）

**现象**：pbuffer 路径下 settings 界面上下颠倒（一度还叠加左右镜像），状态栏正常。

**根因**：PVR 的 `glReadPixels` 从 pbuffer 读出的是 **GL bottom-up**（上下翻转），
而 Surface buffer 是 top-down。

**修复**：`createSurface()` 里
```cpp
ANativeWindow_setBuffersTransform(window, NATIVE_WINDOW_TRANSFORM_FLIP_V /* 0x2 */);
```
让 SurfaceFlinger 合成时把 buffer 上下翻转回来。

> 注意：**`0x3`（FLIP_H|FLIP_V）会过度翻转成左右镜像**（本机实测），
> 只能用 `0x2`（FLIP_V）。
> 中间还曾因 partial read 的 y 坐标按 top-down 假设而出现 180° 假象；
> 回退全屏后确认是纯上下翻转，FLIP_V 一次修好。

**结果**：settings 界面方向/文字/布局全部正常（screencap 确认）。

### M.8 当前状态与后续
- pbuffer + `FLIP_V` + 全屏回读：显示正常，`glReadPixels` 42–76ms（13–23fps）。
- partial read（脏区域）代码已在 `new11` 验证“局部 22ms vs 全屏 62ms”，
  但因 y 坐标语义（bottom-up + FLIP_V）需要重新推导，暂回退为全屏。
  后续恢复 partial 时的正确写法：
  `glReadPixels(x0, fbH-(y0+h), w, h)`，`tmp` 行 0 对应 UI 底行，
  写入 buffer 时需配合 FLIP_V 的最终方向做翻转。

## N. 全局 5 秒延迟：根因与修复（2026-11-07，本机验证）

### N.1 一句话结论

B8000 上「所有操作延迟 5 秒」不是 GPU、不是触摸、也不是单个 App：
**HWC1 版本的 SurfaceFlinger 从不启动 `DispSyncThread`，导致所有 App 的
Choreographer 只能以 ~1 Hz 超时运行**。补上 `mPrimaryDispSync.init()` 后，
App 的 vsync 恢复 60 Hz。另有 3 个独立问题叠加（SwiftShader 合成、
App 未 AOT、client 路径黑屏）。

### N.2 症状

- 状态栏下拉、点击、滑动全部 ~2.5–7 秒才响应；OTG 鼠标同样。
- `dumpsys gfxinfo`：launcher 50th 450ms / 90th 4950ms；systemui 90th 3450ms。
- `loadavg ~10`，但 `top` 显示 266% idle → 不是 CPU 忙。
- 输入链路本身正常：`getevent` 触摸事件 10ms 间隔；`dumpsys input` 的
  `PendingEvent: <none>`、`OutboundQueue: <empty>`；App 主线程 `epoll_wait`。

### N.3 根因 1：没有 HWC → SwiftShader 软件合成（已修）

- `dumpsys SurfaceFlinger`：`h/w composer not present and enabled`。
- SF 用 SwiftShader 合成，4 个 worker 各 100% CPU
  （`/proc/<sf>/task/*/stat` 的 utime 每秒 +100 tick）。
- 修复：自写最小 HWC1（`device/lenovo/b8000/hwc/hwc.cpp`）：
  - `prepare()` 把图层标成 `HWC_OVERLAY`（Dim/无 buffer 图层除外）；
  - `set()` 直接 2D memcpy/alpha blend 到 fb0，`FB_ACTIVATE_VBL` 翻页；
  - 支持 `FLIP_H/FLIP_V`、crop、stride；不支持的格式/旋转回退 GLES。
- 效果：`400%cpu 115%user 248%idle` → `3%user 383%idle`；
  SF 的 SwiftShader worker 从 100% 降到 ~5%。

> HWC 只解决了 CPU 占用，**没有**解决 5 秒——见 N.5。

### N.4 根因 2：App 没有 AOT（已缓解）

- `pm.dexopt.install=quicken`，`/data/dalvik-cache` 里没有 Settings/Launcher/SystemUI 的 odex。
- `cmd package compile` 失败：
  ```
  Cannot relocate image /system/framework/boot.art to /data/dalvik-cache/...:
  Patching disabled / Only the zygote can create the global boot image
  ```
- 原因：boot image 实际在 `/system/framework/arm/boot.art`，运行时却找
  `/system/framework/boot.art`；且 zygote 启动时把 `/data/dalvik-cache/arm`
  prune 掉后没能重建全局镜像。
- 修复（本机验证）：
  1. `/system/framework/boot.{art,oat,vdex}` 软链到 `arm/`（持久）；
  2. 手动 `patchoat` 生成 zygote 期望的全局镜像
     `/data/dalvik-cache/arm/system@framework@boot.art`（+ 指向 system 的 oat/vdex 软链）：
     ```
     patchoat --input-image-location=/system/framework/boot.art \
       --output-image-file=/data/dalvik-cache/arm/system@framework@boot.art \
       --instruction-set=arm --base-offset-delta=0x01000000
     ```
  3. `/system/build.prop` 加
     `dalvik.vm.dex2oat-flags=--runtime-arg -Xnorelocate`；
  4. `cmd package compile -m speed -f com.android.settings`（launcher/systemui 同理）。
- 效果：Settings 冷启动 18s → **5.3s**；Display 页面热启动 3.7s → **2.4s**；
  `Dexopt state: kOatUpToDate`。

### N.5 根因 3（真正的全局 5 秒）：HWC1 不启动 DispSyncThread（已修）

- 现象：5 秒慢速拖动期间，SF 只合成 **3 帧**（`dumpsys SurfaceFlinger` 的
  `B8000 HWC1 ... frames=` 计数）；App 的 `gfxinfo framestats` 里
  `IntendedVsync` 间隔 **~1000 ms**（不是 16.7ms）。
- 证据：`/proc/$(pidof surfaceflinger)/task/*/comm` 里 **没有 `DispSync` 线程**。
- 源码：`SurfaceFlinger.cpp`（HWC2）在 init 里调用
  ```
  mPrimaryDispSync.init(hasSyncFramework, dispSyncPresentTimeOffset);
  ```
  而 `SurfaceFlinger_hwc1.cpp` 只构造了 `mPrimaryDispSync("PrimaryDispSync")`，
  **从未调用 init()**。`DispSync::init()` 才执行 `mThread->run("DispSync", ...)`。
- 修复：在 `SurfaceFlinger_hwc1.cpp` 的 `SurfaceFlinger::init()` 里、创建
  EventThread 之前补：
  ```cpp
  mPrimaryDispSync.init(hasSyncFramework, dispSyncPresentTimeOffset);
  ```
- 效果：SF 进程出现 `DispSync` 线程；framestats `IntendedVsync` **p50 = 16.7 ms**。

### N.6 根因 4：present fence / hasSyncFramework（已改为强制 HWC vsync）

- `SurfaceFlinger_hwc1.cpp` 里只有两种情况会 `enableHardwareVsync()`：
  ```cpp
  if (retireFence->isValid()) { ... enableHardwareVsync(); }
  if (!hasSyncFramework) { if (hw->isDisplayOn()) enableHardwareVsync(); }
  ```
- 我们的 HWC 返回 `retireFenceFd=-1`，且 configstore 报 `hasSyncFramework=true`
  → `enableHardwareVsync()` 从不调用。
- 修复（双保险）：
  1. HWC 用 `sw_sync` 返回真实 retire fence（`/dev/sw_sync` 需 0666，见 N.9）；
  2. `SurfaceFlinger_hwc1.cpp` 里把 `hasSyncFramework = false`（绕过 configstore
     的编译期常量），并让 configstore 的 `SurfaceFlingerConfigs::hasSyncFramework()`
     返回 false。
  `dumpsys SurfaceFlinger` 确认 `RUNNING_WITHOUT_SYNC_FRAMEWORK=1`。

### N.7 根因 5：HWC client 路径黑屏/停帧（已修）

- 有 `DimLayer`（ANR 对话框/变暗）时，SF 会把图层标 `HWC_FRAMEBUFFER` 并做
  GLES 合成到 client target；旧实现只 `fb->post`，面板显示黑屏或停在 boot logo。
- 修复：
  - `prepare()` 把 `HWC_SKIP_LAYER` 检查放到可见性检查**之前**，强制整帧走 client；
  - 新增 `presentClientTarget()`：锁 client target → memcpy 到 fb 后缓冲 →
    `FB_ACTIVATE_VBL` 翻页。
- 另：`composeAndFlip` 原来用 `FB_ACTIVATE_NOW`，MTK fb 驱动不可靠 → 面板停在
  旧帧；改 `FB_ACTIVATE_VBL`（与 stock `fb_post` 一致）。

### N.8 性能数据（本机实测，2026-11-07）

| 项 | 修复前 | 修复后 |
|---|---|---|
| SF 合成 CPU | 4 核 ×100% | 几乎为 0 |
| launcher gfxinfo p50/p90 | 550ms / 4950ms | 46–48ms / 125ms |
| systemui gfxinfo p50 | 57ms | 7–21ms |
| App `dequeueBuffer` | 960ms | ~1ms |
| Settings 冷启动 | 18s | 5.3s |
| Display 页面热启动 | 3.7s | 2.4s |
| App vsync 间隔 | ~1000ms | p50 16.7ms |

**仍不流畅**：一次通知栏展开仍只有 ~6 帧；PVR pbuffer 每帧 `glReadPixels`
42–76ms。用户主观：仍卡，但「勉强可用」。

### N.9 遇到的问题（本机）

1. **跨文件系统 `mv` 覆盖运行中的二进制** → `Text file busy`。要先 `cp` 到
   **同一目录**再 `mv`（rename 原子替换）。
2. **`/dev/sw_sync` 是 0600 root**，SF 是 system → 打不开。在
   `b8000-perf.rc` 的 `on boot` 里 `chmod 0666 /dev/sw_sync`；HWC 首帧惰性
   重试创建 timeline。
3. **`TARGET_RUNNING_WITHOUT_SYNC_FRAMEWORK=true` 不会重编
   `SurfaceFlingerConfigs.cpp`**（对象缓存）→ configstore 仍返回 true。
   直接改源码，或在 libsurfaceflinger 里硬编码 `hasSyncFramework=false`。
4. **`pkill -f` 会杀掉 adb shell 自己**（命令行里包含匹配串）。
5. **`wrap.*` 属性不持久**；写进 `/system/etc/init/b8000-perf.rc` 的 `on boot`。
6. 换 `/system/lib/*.so` 用 `mv` + `chcon`；`cp` 覆盖会破坏运行中的 mmap。
7. 电量低（<10%）时连续重启会导致设备 adb offline；用墙充。
8. 开机 `Process system isn't responding`（TelecomService）是**另一个** port
   问题（~20s 一次性 ANR），点 Wait；不是 HWC。

### N.10 改动文件清单（本机，可回退）

| 文件 | 作用 |
|---|---|
| `device/lenovo/b8000/hwc/hwc.cpp` / `Android.mk` | 自写 HWC1（2D 合成、sw_sync retire fence、client target blit、VBL 翻页） |
| `device/lenovo/b8000/rootdir/b8000-perf.rc` | 开机 `setprop wrap.*`（settings/launcher/systemui）+ `chmod 0666 /dev/sw_sync` |
| `device/lenovo/b8000/BoardConfig.mk` | `TARGET_RUNNING_WITHOUT_SYNC_FRAMEWORK := true` |
| `frameworks/native/services/surfaceflinger/SurfaceFlinger_hwc1.cpp` | **补 `mPrimaryDispSync.init()`**；`hasSyncFramework=false` |
| `frameworks/native/services/surfaceflinger/DisplayHardware/HWComposer_hwc1.cpp` | 把 layer 的 width/height/stride/format 塞进 `hwc_layer_1_t::reserved` |
| `hardware/interfaces/configstore/1.0/default/SurfaceFlingerConfigs.cpp` | `hasSyncFramework()` 返回 false |
| `frameworks/base/libs/hwui/renderthread/EglManager.cpp` | PVR pbuffer 路径 `setBuffersTransform(0x2)` |

设备侧持久化：
- `/system/vendor/lib/hw/hwcomposer.mt6589.so`
- `/system/lib/libsurfaceflinger.so`
- `/system/lib/libhwui.so`
- `/system/vendor/bin/hw/android.hardware.configstore@1.0-service`
- `/system/framework/boot.{art,oat,vdex}` 软链
- `/system/build.prop` 的 `dalvik.vm.dex2oat-flags`
- `/data/dalvik-cache/arm/system@framework@boot.art`（patchoat 生成）
- `/data/local/tmp/{pvr/,wrap.sh}`

构件备份：2026-11-07 的本地快照目录已删除。其中的二进制都能由 git 源码重编；
当时那份 `libhwui.so` 是已废弃的 pbuffer 构建（见 `AGENTS.md` 的基线说明）。

### N.11 下一步（未完成）

- 通知栏展开仍只有 ~6 帧：需要确认是动画时长/Choreographer 还是 HWC client 路径。
- PVR pbuffer 的 `glReadPixels` 42–76ms：恢复 partial read（注意 `FLIP_V`
  的 y 坐标语义，见 M.8）。
- 开机 TelecomService ANR（~20s）：可考虑禁用 telephony/telecom 或给 RIL 一个快速失败。
- `mtk-tpd` 1000Hz 轮询 / 0.5s 电池日志：与延迟无关，但可降载。

### N.12 两个系统可用性问题（2026-11-07，本机）

**开发者选项打不开（已修）**

- 现象：打开 `android.settings.APPLICATION_DEVELOPMENT_SETTINGS` 立即崩溃。
- 栈：`NullPointerException: UsbManager.isFunctionEnabled(...) on a null object reference`
  at `DevelopmentSettings.updateUsbConfigurationValues(DevelopmentSettings.java:1792)`。
- 原因：本 port 用 legacy ACM gadget，`service list` 里**没有 `usb` 服务**，
  `getSystemService(USB_SERVICE)` 返回 null。
- 修复：`DevelopmentSettings.updateUsbConfigurationValues()` 里加
  `if (manager == null) { mUsbConfiguration.setVisible(false); return; }`。
- 构建问题：`out/.../obj/APPS/Settings_intermediates/package.apk` 只有
  `resources.arsc`、**没有 classes.dex**；主机 `dex2oatd` 又因
  `Failed to mmap at expected address` 失败，最终 APK 没生成。
  在 `packages/apps/Settings/Android.mk` 加 `LOCAL_DEX_PREOPT := false`
  后 `make Settings` 才会生成完整 5.7MB APK（含 `classes.dex`）；
  推到 `/system/priv-app/Settings/Settings.apk`（同目录 `mv`）+ 清
  `/data/dalvik-cache/arm/system@priv-app@Settings*`。
- 结果：开发者选项正常打开（screencap 确认）。

**没有返回键 / 导航栏（未做，已回退）**

- 设备只有电源 + 音量键，`config_showNavigationBar=false`，默认无导航栏。
- 尝试 `qemu.hw.mainkeys=0`：PhoneWindowManager 会创建 NavigationBar，
  但本 port 的 SystemUI 在 inflate 导航栏时**原生崩溃**
  （`runtime.cc:523` + `libz.so inflate`），每 ~5 秒崩一次 →
  屏幕闪烁/黑屏循环（本机实测）。
- 已回退为 `qemu.hw.mainkeys=1`，SystemUI 稳定。
- 返回键候选方案（未实施）：音量下键映射为 BACK；或做一个系统签名的
  悬浮导航栏 App（Back/Home/Recents，`INJECT_EVENTS`）。

### N.13 软件渲染 vs PVR 离屏（2026-11-07，本机对照）

关闭 per-app PVR（注释 `b8000-perf.rc` 里的 `setprop wrap.*`）后，app 回到
系统 SwiftShader；**HWC + DispSync 修复保留**。本机实测：

| 指标 | SwiftShader | PVR pbuffer+glReadPixels |
|---|---|---|
| launcher gfxinfo p50 | **800 ms** | **46 ms** |
| launcher p90 | 4950 ms | 125 ms |
| systemui p50 | 53 ms | 7–21 ms |
| Settings 冷启动 | **>10 s**（`am start -W` timeout） | 5.3 s |
| 通知栏展开 | ui 2 帧 / hwc 15 帧 | ~6 帧 |

结论：**离屏 PVR 对 app 渲染有实质提升**（launcher ~17×，冷启动约 2×）；
「全局 5 秒」是 DispSync 缺失，与是否离屏无关。

切换：
- 回 PVR：取消 `b8000-perf.rc` 里 3 行 `setprop wrap.*` 的注释 + 重启
  （或 `setprop wrap.com.android.{settings,launcher,systemui} /data/local/tmp/wrap.sh`
  + 重启对应 app）。
- 回软件：注释这 3 行 + 重启。

### N.14 gralloc 分工（2026-11-07，本机实测）

`/vendor/lib/hw/` 里只有 AOSP `gralloc.default.so`（25KB）；MTK gralloc 只在
`/data/local/tmp/pvr/gralloc.mt6589.so`（43KB）。

- **软件渲染模式（`wrap.*` 关闭）**：SurfaceFlinger / system_server / 所有 app
  全部映射 `/system/vendor/lib/hw/gralloc.default.so`。我们的 HWC 也通过
  `hw_get_module(GRALLOC)` 拿它来 lock 图层 buffer；fb 是它的 fbdev 映射。
- **PVR 离屏模式（`wrap.*` 打开）**：被 wrap 的 app preload
  `libb8000_grallocshim.so`：
  - `libIMGegl` / `libpvrANDROID_WSEGL` 的 `hw_get_module(gralloc)` →
    **MTK `/data/local/tmp/pvr/gralloc.mt6589.so`**；
  - `libui` / `libgui` 的 `hw_get_module(gralloc)` → **`gralloc.default.so`**
    （窗口 buffer 分配/lock 必须 default，否则 handle 不匹配会 hang）。
  即 app 内「双 gralloc」：窗口 buffer 由 default 分配，PVR 只借用 MTK 的
  accessor 表（`obj->[0x108]`）。

验证：
```sh
grep gralloc /proc/$(pidof surfaceflinger)/maps
grep gralloc /proc/$(pidof com.android.launcher)/maps
```
