# 窗口路径崩溃调查——最新证据与判断（2026-11-07 16:40）

## 已完全确证的事实（按时间顺序，全部本机/设备实测）

1. **`eglCreateWindowSurface` 只进入一次**：
   - LD_PRELOAD 拦截（v4/v5）：`depth=1` 两次（SF 的 FBS surface + BootAnimation），
     `depth=2/3/100/1000` 从未出现；
   - 源码级深度探针（`B8000EGL cws depth=…`，编译进 libEGL）：同样只有 `depth=1`。
   → 排除「eglCreateWindowSurface 自递归」。

2. **崩溃是线程栈溢出**：`fault addr = sp-8`（页边界），8 MB 栈被
   **固定 40 字节周期**的帧填满（`repeats≈6552` 每页、全栈 209,612 个单元）。

3. **每个 40 字节帧的内容**（v5 解码，maps 对照）：
   ```
   +00  0
   +04  0
   +08  <匿名映射+0x1f008>          ← 每次值相同（同一对象?）
   +0c  libEGL+0xb649               ← blx _ZdlPv 之后的返回地址
   +10  <栈内指针>
   +14  0
   +18  libEGL+0x28                 ← libEGL 数据页（canary?）
   +1c  <随机>                      ← 栈保护 canary
   +20  libEGL+0xb5e1               ← 又一个 delete 之后的返回地址
   +24  0x3140                      ← EGL_NATIVE_BUFFER_ANDROID 相关常量
   ```

4. **崩溃 PC 的家族**（多次运行）：`libEGL+0xa52a`、`+0xa55a`、`+0xa8d2`——
   全部是 `stringstream/istream` 的 **deleting-destructor thunk**
   （`push {r4,r5,r7,lr}; … blx _ZdlPv@plt` 结构）。

5. **operator delete 被反复调用在同一指针上**（LD_PRELOAD 拦截）：
   ```
   p=0xb5b94750  count=2,3  ra=libhidlbase+0x12227
   p=0xb5b99520  count=2,3,5 ra=libhidltransport+0x22221
   p=0xb589e040  count=2,3   ra=libui+0x1280f / +0x126fb
   p=0xb5896050  count=2,3   ra=libui+0x12485
   ```
   注：ra 的偏移经查都在 `.rel.dyn/.rel.plt`（数据段）——LD_PRELOAD 拦截下
   `__builtin_return_address` 取到的是 PLT 跳板，偏移不可直接当符号用；
   但「同一指针被 delete 2-5 次」本身是独立可信的观测。

6. **源码级析构探针（无 LD_PRELOAD，无干扰）**：
   `egl_object_t/egl_surface_t` 析构只发生 **1 次**（`n=1`），
   然后照常 SIGSEGV。→ 递归不在 egl_object/egl_surface 的析构里。

## 推论（当前最优解释）

帧结构「40 字节 + canary + 多个 `blx _ZdlPv` 返回地址 + 同一指针反复 delete」
指向：**libEGL 内静态链接的 libc++ 容器在释放时进入无限析构链**——
`delete(p) → deleting dtor → 成员 string/deque 节点析构 → 再 delete(p) → …`
（每次递归 40 字节帧，每帧带自己的 canary）。

第一次析构发生在 `B8000DTOR egl_surface_t n=1 this=0xb5c1b108 win=0x0`——
一个 **win==NULL 的 egl_surface_t 被销毁**（正常初始化失败的清理路径），
紧接着崩溃。递归对象不是 egl_surface_t 本身，而是它析构过程中触发的
**某个 C++ 对象图**（比如 `egl_display_t` 内的 `std::deque`/blob cache，
或者 configstore 相关对象——观测里有大量 libhidl 系 delete 重复）。

## 与「删掉的东西」对照

- 观测到 `libui+0x12485/0x1280f`（GraphicBuffer 析构链）与
  `libhidltransport+0x22221` 反复 delete 同一指针；
- `0x3140` 常量多次出现（EGL_KHR_image 相关 target 值）；
- 崩溃线程始终是 SF 主线程，时机在初始化结束、开始第一次合成前后。

## 下一步（按信息增益排序）

1. **给 `egl_display_t::~egl_display_t()` / `egl_cache_t` / `Loader` 全局对象
   的析构加同样的源码级探针**——第一次 `win=NULL surface` 析构后紧接着崩，
   真正的递归对象大概率在 display/cache 的 C++ 成员里。
2. **libui 侧探针**：`GraphicBuffer::~GraphicBuffer` / `~GraphicBufferAllocator`
   加计数，确认 libui 的 delete 循环是不是主凶（0x12485 一带）。
3. 若 1、2 都没抓到，则直接上 **valgrind 式堆校验**不可行（无环境），
   改为把 libEGL 的 `operator delete`（而非 LD_PRELOAD）替换成带
   调用者打印的版本，一次性拿到可靠 ra。

## 当前设备状态（实验间隙）

- PVR 模式，实验用的 `libEGL.so` 变体（md5 `e0f860b0…`）在设备上；
- 之前推送的 `libEGL-fp/depth` 版本已被覆盖；
- 原版 libEGL 备份：`backups/libEGL-orig-20261107.so`（23f4def2…）。

---

## 2026-11-07 16:47 关键时间轴（dtor2 探针，PVR + MTK gralloc + 自写HWC）

```
16:47:18.709  loaded libEGL_mtk.so
16:47:18.964  GL 信息：PowerVR SGX 544MP / 1.12@2824438   ← GL 完全起来了
16:47:18.986  B8000DTOR egl_surface_t n=1 this=0xb5c1b108 win=0x0
16:47:19.079  shader cache generated - 24 shaders
16:47:19.080  Set power mode=2 (display on)
16:47:19.912  Gralloc0Allocator alloc 1280x800 usage=0x1a00   (FramebufferSurface)
16:47:19.919  ★ GraphicBufferExtra_hal: getMVA(...) failed 1 (Unknown error -1)
16:47:20.160  Gralloc0Allocator alloc 1280x800 usage=0xb00    (BootAnimation 的 3 个)
16:47:20.296  Fatal signal 11, fault addr 0xbe0a0ff8 (sp-8, 栈溢出)
```

### 新事实

1. **`GraphicBufferExtra_hal` 只存在于自写 HWC 里**（设备上 grep 全部 .so 只有
   hwcomposer.mt6589.so 含这个字符串）——它走 **MTK gralloc 的 getMVA/ION**，
   且在崩溃前 377 ms **失败**（failed 1）。
2. egl_display_t / egl_cache_t 的析构**从未触发**（探针零输出）→
   递归环不在 libEGL 自己的 display/cache 对象里。
3. 时间线重新解读：崩溃不是发生在「初始化失败清理」时——
   GL 已就绪、显示已 power on、第一块 FBS buffer 已分配。
   崩溃发生在 **BootAnimation 开始渲染、又分配 3 块 buffer** 的合成阶段。

### 修正后的主嫌疑链

`getMVA failed` = MTK gralloc 把 ION fd 映射成 GPU 可用物理地址（MVA）失败。
PVR 的 WSEGL 拿到的 buffer handle 里 MVA 无效 → 渲染/合成时坏数据 →
下游 C++ 对象（BasicString/deque 等）析构链成环 → 爆栈。

即：**爆栈是 MVA 失败的次生现象，根因可能在 gralloc/PVR 的 buffer 传递**。
「为什么 getMVA 失败」成为新的主问题（ION 配置? libb8000_gfxshim? usage 位?）。

---

## 2026-11-07 17:02 关键 A/B：**getMVA 是无关的**（实测否定）

之前所有 PVR 测试都是 `b8000-work/scripts/gpu-on.sh` 装的 **MTK 原厂 HWC（257,553 字节, 8a9b7ec0）**，
`getMVA` 就在它里面。你们的架构用的是 **24,848 字节自写 shim（0d7bed02）**，不含 getMVA。

A/B 条件：PVR EGL + MTK gralloc + **自写 shim HWC**

```
17:02:29.385  SurfaceFlinger is starting
17:02:29.641  Using composer version 1.1        ← shim 报 1.1（MTK 是 1.2）
17:02:29.758  shader cache generated - 24 shaders
17:02:30.903  alloc 1280x800 usage=0xb00  ×3
17:02:31.044  Fatal signal 11, fault addr 0xbe2f0ffc   ← 照样崩，位置一致
```

**结论：`getMVA failed` 与崩溃无关**，它只是 MTK HWC 的副作用。
换掉 HWC 后崩溃点、时序、特征（sp-8 栈溢出）完全不变。

→ 主嫌疑回到 **PVR EGL + MTK gralloc + SF 合成** 这个组合本身，
与 HWC 实现无关。`egl_display_t/egl_cache_t/egl_surface_t/egl_object_t` 的析构
探针均未命中，`eglCreateWindowSurface` 只进一次。
下一个待验证点：合成期间反复调用的 **`eglSwapBuffers` / `eglMakeCurrent` /
`egl_cache_t::setBlob`**（libEGL 里 40 字节帧+canary 的函数正好是
`setBlob` / `saveBlobCacheLocked` / `__grow_by_and_replace` / `operator+` / `append`）。

---

## 2026-11-07 17:56 开机卡死的真实位置（ANR trace 实证）

从 `/data/anr/anr_2010-01-04-17-41-38-658`（设备卡死期间自动生成的 ANR）里拿到 SF 主线程栈：

```
#00 glEGLImageTargetTexture2DOES        /system/lib/libGLESv2.so
#01 GLConsumer::bindTextureImageLocked  /system/lib/libgui.so
#02 SurfaceFlingerConsumer::bindTextureImage
#03 Layer::onDraw
#04 SurfaceFlinger::doComposeSurfaces
#05 SurfaceFlinger::doDisplayComposition
#06 SurfaceFlinger::doComposition
```

结论：**卡死发生在图层合成（GPU 合成）里的 EGLImage 绑定**，
不是截图路径。触发条件是 HWC 把某个图层判为 client composition（HWC_FRAMEBUFFER），
SF 退回 GL 合成，于是 `GLConsumer` 用 `eglCreateImageKHR` + `glEGLImageTargetTexture2DOES`
把 gralloc buffer 变成纹理 —— 而厂商的 `glEGLImageTargetTexture2DOES` **永久阻塞**。

## A/B：换自写 shim HWC（PVR EGL + MTK gralloc + shim HWC）

- SF 不再卡在 EGLImage，但 **96.5% CPU 卡在 shim 的 `hwcSet`**；
- fb0 只有 1.6% 非黑（几乎全黑）；
- 说明 shim HWC 与 **MTK gralloc** 不兼容（该 shim 是按 `gralloc.default` 写的，
  文件头注释里明确写了 "gralloc.default uses stride = align(width,2)"）。

## 结构性冲突（当前最大障碍）

| 组件 | 需要什么 |
|---|---|
| PVR（WSEGL/IMGegl） | **MTK gralloc** 的私有 ops（`+0xb4`/`+0x108`，缺了 eglInitialize 就崩） |
| 自写 HWC shim | **gralloc.default**（stride/格式假设） |
| MTK 原厂 HWC | MTK gralloc ✅，但会把图层判给 client → SF 走 GPU 合成 → EGLImage → 阻塞 |

三者两两冲突，所以：
- MTK HWC + PVR → 卡死在 EGLImage；
- shim HWC + PVR → 卡在 hwcSet（gralloc 不兼容）。

## 待验证的假设

`glEGLImageTargetTexture2DOES` 阻塞与早先 MTK HWC 打出的
`GraphicBufferExtra_hal: getMVA(...) failed 1` 很可能同源：
PVR 的 EGLImage 需要 buffer 的 GPU 虚拟地址（MVA），
而 MTK gralloc 在这套 8.1 + 这个内核上拿不到有效 MVA。

---

## 2026-11-07 19:2x 定位到最终失败点：gralloc 的私有 register 函数

工具 `shim/pvrfn.c`（编译产物 `shim/b8000-pvrfn`，PIE，6.5 KB）用
`dlopen(libEGL)` → `eglInitialize`（触发 WSEGL 加载）→ 从 `/proc/self/maps`
取 WSEGL 基址 → 读 `*(base+0x402c)` 得到 WSEGL 保存的服务结构指针，
再读 `*(g+0xf8)`，用 `dladdr` 解析。实测输出：

```
EGL 1.4 ok
WSEGL base = 0xb5c1d000
slot(base+0x402c) -> g = 0xb5395390
*(g+0xf8) = 0xb538f2c5
FUNCTION = gralloc.mt6589.so + 0x52c5
```

**结论：`g` 不是 PVR 服务表，而是 gralloc module；`+0xf8` 是 gralloc 的私有函数**
（文件偏移 `0x52c4`，Thumb）。

反汇编 `gralloc.mt6589.so +0x52c4`：

```asm
52c4: push {r4,r5,r6,r7,lr}
52cc: cmp  r0,#0            ; module
52d0: cmp  r1,#0            ; handle
52d4: add.w r5, r0, #268    ; module + 0x10c  -> mutex
52da: blx  pthread_mutex_lock
52de: ldrd r4, r5, [r6,#24] ; r4 = handle->magic(0x18), r5 = handle->flags(0x1c)
52e8: bl   0x6dec           ; 在 module+0xe8 的链表里查找
52ee: cbz  r0, fail         ; 找不到 -> 失败
52f0: ldr  r3,[r2,#20]      ; entry->refcount (0x14)
52f4: adds r3,#1 ; str      ; ++refcount
52fe: mov  r0, #0           ; 成功
```

查找函数 `0x6dec`：

```asm
6dee: ldr.w r0, [r0, #232]  ; module + 0xe8 = 链表头
6dfa: ldrd  r4, r5, [r0]    ; entry->key (8 字节)
6dfe: cmp   r5, r3 ; cmpeq r4, r2    ; 与 (handle->magic, handle->flags) 比较
6e06: ldr   r1, [r0, #20]   ; entry->refcount
6e08: cmp   r1, #0 ; beq    ; refcount==0 视为无效，继续下一个
```

**因此 EGLImage 失败的最终原因：gralloc 内部的 (magic, flags) 表里没有
这个 buffer 对应的条目。** 也就是这个 buffer 从未通过 gralloc 的
"注册/建立 MVA 记录"那条路径登记过。

下一步：找 **谁往 `module+0xe8` 的链表里插入条目**（在 gralloc 的 alloc /
registerBuffer / gralloc_mtk_private_* 路径上），确定它要求的 usage/flag 组合，
再对照 PVR 实际拿到的 buffer 的 flags。

---

## 2026-11-07 19:4x 表项从哪来（继续）

`module+0xe8` 的链表只在函数 **0x6a68** 里被插入（`str.w r7,[r9,#232]` @0x6ae4）。
0x6a68 的调用点只有三处，全部是内部包装函数：

| 包装 | 调用者 | 场景 |
|---|---|---|
| 0x6e38 | 无（未被 .text 调用） | 可能是留给外部槽位的 |
| 0x6e60 | 0x3906 | **alloc 路径**（失败时 `native_handle_close`，返回 -13） |
| 0x6e88 | 0x40cc | alloc 路径（附近有 `MTKLogPrintf`，返回 -21 等） |

0x6a68 建表时使用的键：`ldr r4,[handle,#24]; ldr r5,[handle,#28]`
→ **(private_handle_t.magic @0x18, private_handle_t.flags @0x1c)**，
即「magic + usage」为键，条目里 +0x14 是引用计数，+0x5c 是 next。

模块结构体（HMI @0xb390，.data 段）的私有槽位：

```
slot 0xf4 = 0x5271
slot 0xf8 = 0x52c5   <-- ANWBIncRef 调用目标（已实测）
slot 0xfc = 0x53a1
slot 0x100 = 0x5469
slot 0x104 = 0x59c5
slot 0x108 = 0x5b81
```

**当前假设（待验证）**：EGLImage 用的 buffer 不是由 **gralloc.mt6589.so** 分配的，
而是由 `gralloc.default.so`（8.1 的 mapper-HAL 包装）分配的 —— 那样 handle 的
`magic` 就不是 MTK 的私有 magic，`module+0xe8` 表里自然没有条目，
`ANWBIncRef` 必然失败。

验证方法：在 `b8000-pvrfn` 里增加一步——用 libui 的 GraphicBuffer 分配一块 buffer，
打印 `handle->magic` / `handle->flags`，并调用 `slot 0xf8` 看返回码；
同时确认分配实际落在哪个 gralloc 模块（`hw_get_module("gralloc")` 的返回值与
`ro.hardware` / `ro.board.platform` 属性）。

---

## 2026-11-07 20:0x **根因确认：buffer 不是 MTK gralloc 分配的**

工具 `shim/b8000-grallocdbg`（直接走 gralloc0 HAL）实测：

```
module: id=gralloc name=IMG SGX Graphics HAL author=Imagination Technologies
open("gpu0") ok
alloc err=0 handle=0x... stride=64 usage=0x333
  handle[0]=0x0000000c  version
  handle[1]=0x00000001  numFds
  handle[2]=0x00000013  numInts
  handle[3]=0x00000009  fd
  handle[6]=0x0000000f  (0x18)
  handle[7]=0x00000000  (0x1c)
  handle[8]=0x00000333  usage (0x20)
slot+0xf8 = 0x...52c5
ANWBIncRef-equivalent rc = 0 (0 == ok)      <-- MTK 自己的 buffer 完全 OK
```

**结论：MTK gralloc 接受自己分配的 buffer。** 所以 egltest3 里 EGLImage 失败，
只能是因为那块 buffer 不是 MTK gralloc 分配的。

证据链补齐（`frameworks/native/libs/ui/GraphicBufferAllocator.cpp`）：

```cpp
GraphicBufferAllocator::GraphicBufferAllocator()
  : mMapper(GraphicBufferMapper::getInstance()),
    mAllocator(std::make_unique<Gralloc2::Allocator>(mMapper.getGrallocMapper()))
{}
```

**8.1 的 libui 走的是 Gralloc2（HIDL allocator@2.0），不是 gralloc0。**
设备上存在 `android.hardware.graphics.allocator@2.0-impl.so` 与
`android.hardware.graphics.mapper@2.0-impl.so`，所以所有 GraphicBuffer
（包括 SurfaceFlinger 的、App 的）都由 **AOSP 的 mapper 后端**分配，
handle 与 MTK 私有结构无关 → PVR 的 `slot 0xf8` 查表必然失败。

### 这对主线意味着什么

PVR 的窗口/EGLImage 路径**要求 buffer 来自 MTK gralloc0**（它按
`private_handle_t` 的 magic/flags 建表）。而 8.1 的整个 BufferQueue 都走
Gralloc2/HIDL，两者天然不兼容。

可选方案：

| 方案 | 说明 | 代价 |
|---|---|---|
| A. 给 MTK gralloc0 写 gralloc1 适配层 | 让 HIDL allocator 后端落到 MTK gralloc | 中，纯新增代码 |
| B. 改 libui，优先用 gralloc0 | `GraphicBufferAllocator/Mapper` 检测到 gralloc0 模块就用它 | 小，但影响全局（所有 buffer 来源） |
| C. 让 MTK gralloc 也接受 mapper 的 handle | 不可能（magic/结构不同） | — |

B 与「贴近原厂」最一致：原厂 4.4 上就是 MTK gralloc0 在分配一切。

---

## 2026-11-07 20:1x usage 0x133 也通过 IncRef

`b8000-grallocdbg` 用 egltest3 相同的 usage `0x133`：

```
alloc err=0 stride=64 usage=0x133
  handle[6]=0x00000005   magic (0x18)  <- 随 usage 变化（0x333 时是 0x0f）
  handle[7]=0x00000000   flags (0x1c)
  handle[8]=0x00000133   usage (0x20)
ANWBIncRef-equivalent rc = 0 (ok)
```

**结论：IncRef 对 0x133 / 0x333 都成功。**
所以 `IMGeglCreateImageKHR` 的失败点在 **ANWBIncRef 之后**，即紧接着的

```c
iVar12 = (*(**(iVar7+0x20) + 0x30))(image->handle, &params, &render, attr);
//                        ^^^^ WSEGL 跳表 [12] GetDrawableParameters
```

下一步就在这个调用上插桩：打印它返回的值（我们已知它有 7 个 `return 3` 的点），
再对着 MTK buffer 的 format/stride/usage/crop 逐条比对。

---

## 2026-11-07 20:3x **WSEGL 接受 MTK buffer**（关键突破）

工具 `shim/b8000-wseglprobe`（PIE，直接调 WSEGL 跳表）实测：

```
alloc err=0 handle=0xb6ca2840 stride=64        (MTK gralloc0, usage 0x133)
WSEGL base=0xb5989000
table=0xb598ce50
  table[0] 0x4            <- 表版本常量
  table[5] 0xb598a48d     <- CreatePBufferDrawable
  table[12] (0x30)        <- GetDrawableParameters

CreatePBufferDrawable  rc=0  drawable=0xb6fd2004
GetDrawableParameters  rc=0  render=0
  params[6]=1, params[8]=0xb6ca61b8 (mapping 指针)
```

**结论：WSEGL 的 [5] 与 [12] 对一个真实 MTK gralloc buffer 全部成功。**
之前怀疑的 7 个 `return 3` 分支一个都没命中。

因此 `IMGeglCreateImageKHR` 的失败发生在 **WSEGL 之外**——它自己的
display/context 校验或 image 对象构造。注意它要求 `param_2 == 0`（EGL_NO_CONTEXT）
并且用 `iVar7+0x20` 的私有表；probe 里我们用的是全局跳表 base+0x3E50，
若 IMGegl 内部那张表指向别处（例如未初始化的副本），就会出现"我们调成功、
它调失败"的现象。

下一步：在 IMGegl 里打印 `iVar7+0x20` 指向的表地址，与 base+0x3E50 比对。

---

## 设备：开机弹 "process system isn't responding"

**用户确认：这个弹窗在本次改动之前就存在**，不是 PVR 实验引入的。
后续排查时不要把它当作回归。可疑方向（按可能性）：
1. MT6589 + 1GB + 8.1 上 system_server 启动本就慢，超 watchdog 阈值；
2. /data 里多轮实验残留的坏状态（anr/dropbox 目录）；
3. RTC 停在 2010-01-04，开机时间跳变触发误判。

---

## 2026-11-07 21:0x-21:2x 第二个自递归 + MTK gralloc usage 限制

### 1. GL 入口也自递归（SF 100% CPU 自旋的真因）

`glEGLImageTargetTexture2DOES` 在 SF/egltest3 里都会卡死。gdb 连续采样 PC 恒为
`libGLESv2.so+0xbd18`（`ldr ip,[ip,#12]`），`/proc/PID/stat` 显示 3 秒内 utime 涨
305 ticks = **100% CPU 自旋，不是阻塞**。

反汇编 AOSP libGLESv2.so 0xbd14：

```asm
bd14: mrc p15,0,ip,cr13,cr0,{3}   ; ip = TLS
bd18: ldr ip,[ip,#12]             ; ip = hooks
bd1c: cmp ip,#0
bd20: ldrne pc,[ip,#864]          ; tail-call hooks->glEGLImageTargetTexture2DOES
bd24: bx lr
```

而 hooks 里那一项被填成了 `libGLESv2.so+0xbd14` **它自己** —— 和 eglCreateImageKHR
是同一类 bug：厂商 `eglGetProcAddress` 回落到 `dlsym(RTLD_DEFAULT)`，找到的是
AOSP 自己的导出符号。

修复：`Loader.cpp` 的 `b8000_isOwnLibSymbol` 扩展到 libGLESv2/libGLESv3/
libGLESv1_CM，命中则用 `gl_unimplemented` 桩。修复后 egltest3 不再卡死。

### 2. 厂商其实有真实现（探针 `b8000-procprobe`）

```
glEGLImageTargetTexture2DOES
  libEGL_mtk   -> libIMGegl.so+0x4cb5   ✅
  libIMGegl    -> libIMGegl.so+0x4cb5   ✅
  libEGL(AOSP) -> libGLESv2.so+0xbd14   ← 自递归来源
```

后续可以按名字直接问厂商（而不是让 AOSP 的解析盖住），做成"真实现"而非桩。

### 3. MTK gralloc 拒绝 usage bit 0x8000

`b8000-grallocdbg` 矩阵实测（fmt=1 RGBA8888）：

```
usage 0x0133 / 0x0333 / 0x0933 / 0x0800 / 0x0100 / 0x0200 / 0x0003 / 0x0030  -> err=0
usage 0x8933 / 0x8133                                                        -> err=-22
```

差异只在 **0x8000 = GRALLOC_USAGE_CURSOR(8.1)，4.4 里未定义**。
修复：`b8000_gralloc0.h` 增加 `gralloc0Usage()` 掩掉 0x8000。

### 4. 全栈联调结果

PVR EGL + MTK gralloc + libui(gralloc0 v2) + libEGL(glsymfix) + shim HWC：

- SF 不再 SIGSEGV、不再 100% CPU（`prepare: layers=1 client=0`）
- 但 **fb0 全黑**，system_server 出现 ANR（TelecomService）
- 换回 MTK 原厂 HWC(1.2) 则同样黑屏

结论：崩溃/自旋已全部消除，剩下的是**合成结果没有真正上屏**——
下一步要查 shim HWC 与 MTK gralloc buffer 的 stride/格式假设，
以及 SF 的 client target 是否被正确 flip。

---

## 2026-11-07 22:xx 窗口路径全栈联调：又修了三个真 bug，仍卡在「合成输出全黑」

### 已修

1. **GL 入口自递归**（Loader.cpp）：`glEGLImageTargetTexture2DOES` 等被
   eglGetProcAddress 解析回本进程 libGLESv2.so → 100% CPU 自旋。
   自符号检测扩展到 libGLESv2/v3/v1_CM，回落到 gl_unimplemented。
2. **MTK gralloc 拒绝 usage bit 0x8000**（=8.1 的 GRALLOC_USAGE_CURSOR）：
   实测矩阵 0x133/0x333/0x933/0x800 全部 OK，0x8933/0x8133 → -22。
   新增 `b8000::gralloc0Usage()` 掩掉该位。
3. **zygote 缓存了 gralloc0 模块加载失败**（b8000_gralloc0.h）：
   原来用 `static bool sDone` 缓存失败结果，zygote 早期调用失败后
   **所有 app 进程继承 null**，全部退回 Gralloc2/HIDL → MTK lock() 拒绝。
   改为只缓存成功结果后，`gralloc0 lock failed` 从大量降到 3 次。

### 关键诊断手段（本轮新增，可复用）

- HWC shim 通过 property 上报每帧状态：
  `b8000.hwc.stat = "n=5 c=4 t=1 f=60 p=75 th=h1"`（层数/客户端层/target/帧数/present 次数/target handle）
- `b8000.hwc.src = "src=ff000000 mid=... w=1280 h=800"`（客户端目标首像素/中心像素）
- `b8000.hwc.dumpsrc=1` → 把客户端目标整帧写到 /data/local/tmp/client_target.bin
  （注意：SF 是 system 用户，/data/local/tmp 需要 `chmod 777` 才写得进去）
- `shim/hwcprobe`：直接 hw_get_module+open，确认 `HWC_HARDWARE_COMPOSER = "composer"`
  （不是 "hwcomposer"）

### 当前卡点（实测）

```
b8000.hwc.stat = n=3 c=2 t=1 f=90 p=74 th=h1     ← HWC 工作正常
client_target.bin = 4,096,000 字节，全部 0x000000FF（不透明黑）
fb0 两个缓冲同样全黑
```

即：SurfaceFlinger 走 GPU 合成 → 客户端目标 → 我们的 shim 正确拷贝并翻页，
但 **SF 的 GPU 合成输出本身是纯黑**。

仍未解释的 3 条日志（magic=0，说明 handle 不是 MTK private_handle_t）：

```
b8000 gralloc0 lock(0x9d922600) failed: -22 magic=0x0 flags=0x0 usage0=0x0
```

### 下一步方向

1. 确认 SF 的 RenderEngine 是否真的画了东西：给它加一条「绘制后 glReadPixels 取样」
   或直接在 RenderEngine::drawLayers 后 dump 客户端目标；
2. 检查 `glEGLImageTargetTexture2DOES`（厂商实现 libIMGegl+0x4cb5）在 SF 里是否被调用、
   返回什么——SF 8.1 的图层纹理全部走 EGLImage；
3. 若 EGLImage 纹理路径在 SF 里失败，则窗口路径需要另一套「PVR 直接渲染到 gralloc buffer」的方案
   （对应 WSEGL CreateWindowDrawable + SwapBuffers 的 buffer 归属问题）。

---

## 2026-11-07 23:xx **窗口路径原语验证成功** + 又修两个真 bug

### 决定性实验：`b8000-winsurf`（新增工具）

```
BufferQueue -> Surface -> eglCreateWindowSurface
glClear(red) + eglSwapBuffers
consumer->acquireBuffer() -> mapper lock -> 读像素
```

实测（PVR EGL + MTK gralloc + libui v8）：

```
EGL 1.4
eglCreateWindowSurface -> 0xb609afc8        (成功)
GL_RENDERER=PowerVR SGX 544MP
eglSwapBuffers -> 1
acquireBuffer -> 0 frame=1
  buffer 256x256 stride=256 format=1
  mapper lock -> 0
  consumer px[0]=ff0000ff px[mid]=ff0000ff px[last]=ff0000ff   <- 红色
```

**结论：PVR 的 EGL 窗口表面能把像素正确写进 MTK gralloc buffer。**
窗口路径的底层原语是通的，这是本轮最重要的结论。

### 本轮修掉的 bug

1. **GL 入口自递归**：`glEGLImageTargetTexture2DOES` 被解析回本进程
   libGLESv2.so → tail-call 自己 → 100% CPU 自旋。
   `Loader.cpp` 自符号检测扩展到 libGLESv2/v3/v1_CM。
2. **MTK gralloc 拒绝 usage 0x8000**（8.1 的 GRALLOC_USAGE_CURSOR）。
3. **zygote 缓存了 gralloc0 加载失败**：`static bool sDone` 缓存失败结果，
   fork 后所有 app 继承 null → 全部退回 Gralloc2/HIDL。
   改为只缓存成功结果。
4. **跨进程 buffer 未注册**：`GraphicBufferMapper::importBuffer` 在 gralloc0
   路径下直接返回原 handle，跳过了 `registerBuffer`，导致 PVR 报
   `gralloc_module_incref: Failed to look up ID=9` → `ANWBIncRef` 失败 →
   `KEGLGetDrawableParameters: Native window is invalid`。
   加上 registerBuffer 后该类日志归零。

### 当前唯一剩余问题

SurfaceFlinger 的 **GPU 合成输出仍是纯黑**：

```
b8000.hwc.stat = n=4 c=3 t=1 f=720 p=584 th=h1   （HWC 链路完全正常）
client_target.bin = 4,096,000 字节，全部 0x000000FF
```

同时 egltest3 里 `glEGLImageTargetTexture2DOES` 之后
`glCheckFramebufferStatus` 返回 0x8CD6（INCOMPLETE_ATTACHMENT），
说明 **EGLImage 没能真正挂成纹理**。而 8.1 的 SF 渲染图层纹理全部走 EGLImage。

### 下一步（明确）

1. 用 winsurf 的骨架扩一个测试：窗口表面 + 用另一个 gralloc buffer 建 EGLImage，
   `glEGLImageTargetTexture2DOES` 后画一个全屏四边形，读回。
   分别试 `GL_TEXTURE_2D` 与 `GL_TEXTURE_EXTERNAL_OES`。
2. 若纹理路径确实不通，SF 侧有两个备选：
   - 用 `glTexImage2D` 从 lock 到的 CPU 指针上传（慢但可行，hwui 的 B8000HWM 就是这条路）；
   - 修 blob 的 EGLImage→纹理路径（需要 PVR 内部的 plane 属性支持）。
3. MTK 原厂 HWC 因 `getMVA failed` 不可用，继续用自写 shim HWC。

---

## 2026-11-07 23:2x **根因锁定：blob 的 EGLImage→纹理绑定静默失败**

用户观察：屏幕在「界面」和「黑屏」之间约 1 秒交替。
这正好对应两种合成路径交替：overlay（shim CPU 合成，正常）与 client（SF GPU 合成，全黑）。

### 隔离实验 `b8000-wintest`（新增工具）

流程与 SF 的图层纹理路径完全一致：

```
GraphicBuffer(256x256, 棋盘格) -> eglCreateImageKHR(EGL_NATIVE_BUFFER_ANDROID)
  -> glEGLImageTargetTexture2DOES(GL_TEXTURE_2D) -> 画全屏四边形 -> 回读
```

实测（PVR EGL + MTK gralloc + libui v8）：

```
eglCreateWindowSurface -> 0xb609afc8 err=0x3000     ✅
eglCreateImageKHR      -> 0xb60a3ba0 err=0x3000     ✅ 成功
targetTex(2D)          -> err=0x0                   ✅ 不报错
FBO status             -> 0x8cd6 (INCOMPLETE_ATTACHMENT)   ❌ 纹理里没有图像
readback               -> ff000000 ff000000 ff000000       ❌ 全黑
```

换 `GL_TEXTURE_EXTERNAL_OES`：FBO 0x8cd7（外部纹理本就不能做 FBO 附件，属正常），
但绘制报 0x502 且回读仍全黑。

**结论：厂商的 `glEGLImageTargetTexture2DOES` 对 gralloc buffer 静默失败**
（不设 GL 错误，但纹理没有图像）。而 8.1 的 SurfaceFlinger 渲染所有图层纹理
都走 EGLImage —— 这就是 SF GPU 合成输出纯黑的原因，也解释了界面/黑屏交替。

对照：**PVR 的 EGL 窗口表面渲染是正常的**（`b8000-winsurf` 回读得到红色像素），
所以「GPU 直接渲染到 gralloc buffer」这条路可用，坏的只有「把别人的 buffer 当纹理采样」。

### 已实现的规避

`hwc.cpp` 增加 `b8000.hwc.force_overlay`（默认 1）：prepare() 不再因
skip/format/crop 把图层推给 client 合成，尽量全部走 shim 的 CPU overlay 合成，
从根上避免 EGLImage 路径。

### 下一步（两条明确路线）

1. **给 SF 加 CPU 纹理上传回退**（纯 AOSP 侧，推荐）：
   在 RenderEngine/GLConsumer 里，当 EGLImage 不可用时用 `lock()` 拿到像素再
   `glTexImage2D/glTexSubImage2D` 上传。跨进程 lock 已经被 registerBuffer 修好，
   这条路可行（hwui 的 B8000HWM 就是这个思路）。
2. **继续用 force_overlay**：SF 完全不做 GPU 合成，全部由 shim CPU blit。
   代价是没有 GPU 合成能力，但显示可用，且与用户现有架构一致。
