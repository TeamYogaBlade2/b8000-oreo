# 自动旋转崩溃：原厂 PowerVR blob 离线逆向（2026-11-19）

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [../../PATHS.md](../../PATHS.md)。
> 目标：只读逆向本地 blob，解释「display 转到 800x1280 后
> SystemUI/Launcher 的 RenderThread 反复 SIGABRT」。
> 本文所有地址都是 **Ghidra 地址 = 文件偏移 + 0x10000**（文档里另注明者除外）。
> 本次**没有接触设备**。

---

## 0. 结论摘要

1. 原厂 blob **是支持旋转的**，而且走的是「驱动自己处理旋转」的路线：
   `WSEGL_GetDrawableParameters` 读 `NATIVE_WINDOW_TRANSFORM_HINT`，
   90/270 时把 `DEFAULT_WIDTH/HEIGHT` 交换后再
   `SET_BUFFERS_DIMENSIONS`，并把自己的 rotation 字段更新；
   之后 `SwapDrawable` 用 `SET_BUFFERS_TRANSFORM` 告诉 BufferQueue
   「这块 buffer 已经转过」。
2. 旋转导致 dimension/rotation 缓存变化时，`WSEGL_GetDrawableParameters`
   返回 **9**。IMGegl 把 9 解释为「参数变了，重建 drawable」，
   在 `KEGLGetDrawableParameters` 内部执行 `KEGLRecreateDrawable`
   （顺序是 **先 Create、后 Delete**）。
3. WSEGL 给每个 `ANativeWindow*` 维护一条 0x58 字节的记录，记录里有
   一个 **0x20 偏移的 flag**：
   - 参数变化时置 1（`FUN_106f8`）；
   - `DeleteDrawable` 看到 1 时只把 flag 清零，**不摘链、不 free、不 decRef**；
   - 这是为「Create 先于 Delete」的握手准备的。
4. 静态分析能确认的、会把 `SIGABRT` 直接送进 app RenderThread 的
   **直接路径**是：

   ```
   WSEGL_CreateWindowDrawable 返回 3
     -> IMGeglCreateWindowSurface 返回 EGL_BAD_NATIVE_WINDOW
     -> libEGL eglCreateWindowSurface = EGL_NO_SURFACE
     -> hwui EglManager::createSurface
        LOG_ALWAYS_FATAL("Failed to create EGLSurface for window ...")
     -> abort()
   ```

   同源的还有 `eglMakeCurrent` / `eglSwapBuffers` 收到未预期 EGL 错误。
   但这些都要先有一次 WSEGL Get/Create 失败。

5. `CreateWindowDrawable` 返回 3 的条件只有两个：
   - 窗口 magic 不对；或
   - **链表中已经存在同一个 `ANativeWindow*` 的记录，且其 flag==0**。
6. flag 的正常生命周期（9 → Create 看到 1 复用 → Delete 清零 → 重试 Get）
   是自洽的；**纯静态分析找不到「旋转必然让 flag 留 1」的路径**。
   所以还剩两类需要运行时证据的可能：
   - 某次真实 `DeleteDrawable` 在 flag==1 时执行（记录保留、窗口引用也保留），
     之后同一 Surface 的 `eglCreateWindowSurface` 必然收到 3；
   - 旋转后 Get 在 `MapBufferObtainParams` 处失败（返回 6），重建也失败，
     最后 `eglMakeCurrent`/`eglSwapBuffers` 触发 hwui 的另一个
     `LOG_ALWAYS_FATAL`。这一条与「ION fd 失效 / handle 复用」有关，
     不需要残留记录。
   两者都能解释 RenderThread SIGABRT，但看到的日志不同，必须抓
   **第一条 abort 的 message** 才能定案。
7. 本次已给 `b8000_wsegl_hook.cpp` 加了只读探针（不改变行为）：
   Create 前后打印「是否已有记录 / flag / conn / rot」，
   Delete 前打印 flag / ANB / 链表节点数。

> **2026-11-19 上机已定案**：根因是 hook 里「9 手动重试」绕过了
> IMGegl 的 Create→Delete 握手，导致 flag 一直是 1；真实 Delete
> 看到 flag=1 不摘链，下一次 Create 返回 3 →
> `EGL_BAD_NATIVE_WINDOW` → hwui fatal。修法是**把 9 原样交给 IMGegl**。
> 详见 §9。

---

## 1. 目标二进制

| 文件 | md5 | 说明 |
|---|---|---|
| `libpvrANDROID_WSEGL.so` | `c6db0c07a624a8bfd32b442097dd7e29` | 窗口/pbuffer drawable 的 WSEGL 实现 |
| `libIMGegl.so` | `805a21621db1ddb475e75e629912a538` | EGL 前端、9 的重试/重建逻辑 |
| `gralloc.mt6589.so` | `834e1e0632cc42ff5f70621aee9ab76f` | WSEGL 直接调用的 gralloc0 |
| `libEGL_mtk.so` | `6875588a4bf8c429baa42a4ffcef49ea` | EGL veneer |

WSEGL 只有 52 个函数，跳表版本 4，表项含义见
`REV-WSEGL.md` §3（同目录）。

---

## 2. WSEGL 的每窗口记录（本次新逆出的字段）

`CreateWindowDrawable`、`GetDrawableParameters`、`Swap/Delete` 共用一条
挂在 `lib base + 0x4034` 的单链表，节点 0x58 字节：

| 偏移 | 类型 | 含义 | 写入点 |
|---|---|---|---|
| 0x00 | `ANativeWindow*` | key（**只按指针比较**） | Create |
| 0x04 | `ANativeWindowBuffer*` | 当前持有的 buffer | Get（dequeue 后） |
| 0x08 | int | acquire fence fd | Get |
| 0x0c | void* | PVR 的 sync 对象（calloc 0x18） | Get |
| 0x10 | int | Create 时置 1 | Create |
| 0x14 | int | 上一次的 rotation（0..3），也是 `Create` 的输出 | `FUN_106f8` |
| 0x18 | int | 缓存宽 | `FUN_106f8` |
| 0x1c | int | 缓存高 | `FUN_106f8` |
| 0x20 | int | **params-changed / recreate 握手 flag** | `FUN_106f8` 置 1，Delete 清 0 |
| 0x24 | int | 本次 rotation（0..3，来自 transform hint） | Get |
| 0x28 | int | connected 计数 | ConnectDrawable/DisconnectDrawable |
| 0x2c | int | Get 时清零的临时字段 | Get |
| 0x30 | int | 最近一块 buffer 的宽 | Swap |
| 0x34 | int | 高 | Swap |
| 0x38 | int | stride | Swap |
| 0x3c | int | private_handle 的 format | Swap |
| 0x40 | int | rotation 快照（Swap 用它设置 buffer transform） | Swap |
| 0x48/0x4c | int | handle magic/flags 快照 | Swap / `FUN_106f8` 清零 |
| 0x50 | next | 链表 | Create/Delete |

> 注意：`record[0x20]` 不是 hook 注释里早先写的 "hasBuffer"。
> 是否已有 buffer 看 `record[1]`；连接状态看 `record[0x28]`。

### 2.1 `FUN_106f8`（0x106f8）：尺寸/旋转缓存

反汇编（节选，文件偏移 0x6f8）：

```asm
6f8:  push {r4,r5,r6,r7}
6fc:  ldr  r0,[r0,#0x18]      ; cachedW
6fe:  ldr  r4,[r3,#0x14]      ; lastRotation
700:  cmp  r0,#0
702:  ldr  r6,[r3,#0x24]      ; newRotation
704:  ble  0x73c
706:  cmp  r0,r1               ; cachedW == newW ?
708:  beq  0x73c
...
718:  movs r4,#0                ; 清 magic/flags 快照
71c:  strd r4,r5,[r3,#0x48]
720:  movs r0,#9               ; return 9
722:  movs r4,#1
724:  str  r4,[r3,#0x20]       ; <-- flag = 1
726:  str  r1,[r3,#0x18]       ; cachedW = newW
728:  str  r2,[r3,#0x1c]       ; cachedH = newH
72a:  str  r6,[r3,#0x14]       ; lastRotation = newRotation
72c:  pop  {r4,r5,r6,r7}; bx lr
```

- **宽、高、format/rotation 任一变化 → 9 + flag=1**；
- 9 的同时已经把新值写进 0x18/0x1c/0x14，所以「重试一次」应当成功；
- 90° 交换（宽高互换）有单独识别分支（0x730/0x734），但仍返回 9。

### 2.2 `CreateWindowDrawable`（0x117b4）

```asm
17f4:  ldr  r5,[r0,#0x20]      ; 已有记录的 flag
17f6:  cmp  r5,#0
17f8:  ite eq
17fa:  moveq r5,#3             ; flag == 0  -> WSEGL_BAD_NATIVE_WINDOW
17fc:  movne r5,#0             ; flag != 0  -> 复用，返回成功
```

即：**同一个 `ANativeWindow*` 已经有记录、且 flag 为 0 时，Create 直接失败**，
不会新建第二条记录。只有链表中没有这个窗口，才 `incRef(window)` +
`calloc(0x58)` + 挂链。

### 2.3 `DeleteDrawable`（0x11918）

```asm
1982:  ldr  r5,[r3,#0x20]      ; flag
1984:  cbz  r5,0x1998         ; flag == 0 -> 真正删除
1986:  movs r2,#0
1988:  str  r2,[r3,#0x20]     ; flag != 0 -> 只清零
198a:  ... unlock; return 0
1998:  ... unlock; FUN_1081c(window, 0)   ; 取消/回收 buffer
19b0:  ... 从链表摘除、free(node)、decRef(window)
```

`flag != 0` 时**记录继续留在链表里，窗口引用也不释放**。
这是为了配合 IMGegl 的「Create 先于 Delete」握手；
如果这个 Delete 其实是最后一次销毁，记录就会变成
「同窗口、flag=0」的定时炸弹，下一次 Create 必返回 3。

### 2.4 `SwapDrawable`（0x118cc → `FUN_1081c(win, 1)`）

- `perform(6, table[record[0x14]])` —— 把当前 rotation 写进 BufferQueue；
- queueBuffer / cancelBuffer；
- 用 handle 回填 record 的 0x30..0x4c 快照；
- `rec[1] = 0`。

---

## 3. 旋转时到底发生了什么（时序）

以 1280x800 面板、转到 90° 为例：

```
WMS/SF:  display rotation 0 -> 1；app 窗口逻辑尺寸 800x1280；
         SurfaceFlinger 把 BufferQueue 的 transform hint 设为 1。

WSEGL GetDrawableParameters（下一次 makeCurrent/draw）:
  query(8)  TRANSFORM_HINT       -> 1
  query(6)  DEFAULT_WIDTH        -> 800
  query(7)  DEFAULT_HEIGHT       -> 1280
  uVar6 = table[1]               -> 内部 rotation 1
  (uVar6 & 0xfffffffd) == 1      -> 交换：SET_BUFFERS_DIMENSIONS(1280,800)
  dequeueBuffer                  -> 仍然是 1280x800 的 buffer
  record[0x24] = 1
  FUN_106f8(rec, handleW=1280, handleH=800)
     老 cachedW=1280、cachedH=800，但 rotation 0 -> 1
     => 返回 9，flag=1
```

IMGegl 收到 9：

```
KEGLGetDrawableParameters 的 do { } while (ret == 9) 循环：
  KEGLRecreateDrawable(drawable, recreate)
      table[4]  CreateWindowDrawable(connection->window)
          -> 记录已存在且 flag==1  -> 返回 0（复用）
      table[18] DeleteDrawable(drawable->window)
          -> flag==1 -> 清零，记录保留
  GetDrawableParameters 重试
      -> cached 与新值一致 -> 0
```

所以**正常的一次旋转**：缓冲区仍然是 1280x800，只是 rotation 字段变 1，
握手清掉 flag，继续渲染。这套设计本身是对的。

---

## 4. 崩溃可能的入口（全部有静态证据）

### 4.1 Create 返回 3 → EGL_BAD_NATIVE_WINDOW

`IMGeglCreateWindowSurface`（0x17fb8）对 WSEGL Create 的返回码映射：

```c
switch (rc) {
  case 0: 成功，建 EGLSurface 对象；
  case 3: FUN_166ac(..., 0x300b /* EGL_BAD_NATIVE_WINDOW */); break;
  case 7: EGL_BAD_MATCH;
  case 8: EGL_BAD_ALLOC;
}
return NULL;   // -> libEGL: EGL_NO_SURFACE
```

hwui 8.1 `EglManager::createSurface()`：

```cpp
EGLSurface surface = eglCreateWindowSurface(...);
LOG_ALWAYS_FATAL_IF(surface == EGL_NO_SURFACE,
        "Failed to create EGLSurface for window %p, eglErr = %s", ...);
```

→ **RenderThread SIGABRT**。这是与「旋转后 systemui/launcher 崩在
RenderThread」最吻合的一条。

### 4.2 Get 失败（3/6）→ makeCurrent/swap 失败

`KEGLGetDrawableParameters` 对 3/4 直接打印 `Native window is invalid`
并返回 0；对 6 走重建握手，失败后打印 `Can't recreate drawable` 返回 0。
上层 `eglMakeCurrent` 失败时 hwui 又有：

```cpp
LOG_ALWAYS_FATAL("Failed to make current on surface %p, error=%s", ...);
```

`eglSwapBuffers` 只要不是 `EGL_BAD_SURFACE`/`EGL_BAD_NATIVE_WINDOW`，
hwui 同样 `LOG_ALWAYS_FATAL("Encountered EGL error %d ...")`。

所以 WSEGL 只要在旋转后的第一个 Get/换页失败，app 就会 abort。

具体到 `MapBufferObtainParams`：它用当前 `ANativeWindowBuffer->handle`
（0x3c）去调 vendor gralloc 的 map。历史现场
（`SUCCESS-WINDOW-PATH.md` §9/§10）已经证明，只要这个 handle 的内存被
回收/复用，就会打出 `gralloc_module_map: Cannot map buffer ID=<垃圾>`，
Get 返回 6。旋转会触发 BufferQueue 重新协商尺寸/transform，
是这条路径最容易触发问题的时点。`immortal handle` 只保住 handle 的内存，
**不 dup fd**，所以 ion fd 先失效时仍然 map 失败。

### 4.3 为什么「同窗口旧记录」会出现在 Create 时

静态上只有一条：**某次 DeleteDrawable 在 flag==1 时执行，而它并不是
Create→Delete 握手的一部分**。之后：

- 链表里留下 `(window, flag=0)`；
- 之后同一 Surface 的 `eglCreateWindowSurface` → Create 返回 3 → 4.1 崩溃。

注意：Create 时 WSEGL 会 `incRef(window)`，Delete 才 `decRef`。所以残留记录
**会把那个 ANativeWindow 钉住**，不会出现「地址被新窗口复用」的野指针；
真正危险的是 **同一个 Surface / 同一次旋转重建**。这也解释了为什么
崩溃与旋转强相关，而不是随机地址。

需要运行时确认的两个点：

1. 第一次 SIGABRT 前最后一条 `EglManager::createSurface` 是否失败，
   `eglErr` 是否是 `EGL_BAD_NATIVE_WINDOW`；
2. 崩溃前 `DeleteDrawable` 时记录的 flag、链表节点数。

---

## 5. 已排除 / 已确认

| 假设 | 结论 |
|---|---|
| ANativeWindowBuffer/ANativeWindow ABI 漂移 | 已排除（handle 在 0x3c，8.1 与 4.4 一致） |
| 旋转时 buffer 尺寸真的变成 800x1280 | **不是**。WSEGL 用 transform hint 交换 DEFAULT_W/H，buffer 仍是 1280x800 |
| gralloc 对 800x1280 有尺寸限制 | 未发现。`gralloc.mt6589.so` 的字符串/导出里没有宽高上限检查 |
| `DeleteDrawable` 总能摘链 | 不是。flag==1 时只清零；`SUCCESS-WINDOW-PATH.md` §26 的 `list now: 1 nodes` 就是现场 |
| 9 会泄漏到上层 | 不会。IMGegl 在 `KEGLGetDrawableParameters` 内部 `do..while(9)` 消化 |
| `record[0x20]` = hasBuffer | 错误。hasBuffer 看 `record[1]`，连接数看 `record[0x28]` |

---

## 6. 下一步探针（已写入 hook，默认只读，已编译验证）

`frameworks/native/opengl/libs/EGL/b8000_wsegl_hook.cpp` 增加：

- `dumpRecord` 打印 `flag=record[8] conn=record[10] rot=record[9]`；
- `hookCreateWindow` 在调用真实 Create 之前打印「是否已有记录 + flag」，
  Create 返回 3 时再打印一次现场；
- `hookDelete` 在调用真实 Delete 之前打印 flag / ANB / 链表节点数。

`m libEGL` 已在主机上编译通过（**尚未部署到设备**）。

设备回线后复现一次旋转，只需要：

```sh
adb logcat -c
# 旋转到 portrait
adb logcat -b main -b system -b crash -v threadtime > $WORK/rotate.log
adb shell dumpsys display | grep -E "mCurrentOrientation|DisplayDeviceInfo"
adb shell getprop b8000.hwc.stat
```

关键不是只看 `Fatal signal 6`，而是找 **abort 之前那条 F 级日志**：

```sh
grep -nE "Failed to create EGLSurface|Failed to make current|Encountered EGL error|Can't recreate drawable|Native window is invalid|Cannot map buffer|glViewport" $WORK/rotate.log
```

三种结果对应三条不同修法：

| abort 前一条日志 | 根因 | 修法 |
|---|---|---|
| `Failed to create EGLSurface ... EGL_BAD_NATIVE_WINDOW` | Create 3，记录残留 | hook 里区分握手/真实 Delete，真实 Delete 前清 flag |
| `Cannot map buffer` / `Can't recreate drawable` / `Failed to make current` | handle/ion fd 失效或 map 失败 | 修 immortal handle（dup fd）/ 让 WSEGL 删前取消 buffer |
| `Encountered EGL error ...` / `glViewport` | swap/尺寸参数错误 | 看 EGL error 码，再回到 transform/dimension 缓存 |

并且对照探针日志：

```
b8000wsegl create-before win=... found=1 flag=1 conn=1 rot=0   # 正常握手
b8000wsegl create-before win=... found=1 flag=0 conn=1 rot=1   # <-- 定时炸弹
```

如果证实是 flag 残留，最小修法（AOSP 侧，不动 blob）：

- 在 `hookDelete` 里区分「握手 Delete」和「真正销毁 Delete」：
  握手时保持原样；真正销毁时先把 `record[0x20]` 清零再调真实 Delete，
  让 WSEGL 走完整摘链 + decRef 路径；
- 兜底：`hookCreateWindow` 真实调用返回 3 时，摘掉同窗口的 stale 记录后
  重试一次（只对默认关闭的 `b8000.wsegl.fixstale=1` 生效）。

---

## 7. 与显示侧（HWC shim）的关系

同日还发现一个**独立**的旋转缺陷，但它不会让 app abort：

`device/lenovo/b8000/hwc/hwc.cpp` 的 `presentClientTarget()` 用
`fb0` 的 `vi.xres/yres`（永远 1280x800）作为源缓冲区的宽高：

```cpp
int width = vi.xres;       // 1280
int height = vi.yres;      // 800
...
memcpy(dst + y*h->fbLineLength, s + y*width*4, width*4);
```

如果旋转后 SurfaceFlinger 的 client target 是 800x1280（取决于
`DisplayDeviceInfo` 的 real size 是否随 rotation 交换），这里会按
1280 的 stride 读一个 800 宽的 buffer，越界并得到花屏。
正确做法是用 `gralloc->lock(..., &outBuffer)` 返回的实际
`width/height/stride`，必要时再做旋转/缩放。

这一条解释「界面异常」可以，解释不了 RenderThread SIGABRT；
两者要分开修、分开验证。

---

## 8. 复现命令（本机，离线）

```sh
G=$TOOLS/ghidra_12.1.4_PUBLIC
export JAVA_HOME=$G/jdk-25.0.5+8 PATH="$JAVA_HOME/bin:$PATH"
cd $AOSP/b8000-work

# WSEGL 记录生命周期
$G/support/analyzeHeadless $PWD/ghidra1214 b8000 \
  -process libpvrANDROID_WSEGL.so -noanalysis \
  -scriptPath $PWD/scripts -postScript Decomp.java \
  0x117b4 0x11918 0x118cc 0x10cb8 0x106f8 0x1081c

# IMGegl 的 9 重试/重建
$G/support/analyzeHeadless $PWD/ghidra1214 imgegl \
  -process libIMGegl.so -noanalysis \
  -scriptPath $PWD/scripts -postScript Decomp.java \
  0x15d1c 0x16124 0x17fb8 0x191d8 0x19050
```

原始输出已归档到 `b8000-work/logs/`：

- `wsegl-lifecycle-20261119.log`（Create/Delete/Swap/Connect）
- `wsegl-getparams-20261119.log`（GetDrawableParameters / FUN_106f8 / FUN_1081c）
- `imgegl-getparams-recreate-20261119.log`（9 的重试与 KEGLRecreateDrawable）
- `imgegl-surface-api-20261119.log`（CreateWindowSurface/Destroy/QuerySurface）
- `imgegl-makecurrent-swap-20261119.log`（MakeCurrent_impl / SwapBuffers）

---

## 9. 2026-11-19 上机定案：hook 的 9 重试就是根因

### 9.1 复现与第一条 abort

部署带探针的 `libEGL` 后，用
`settings put system user_rotation 1` 在运行中强制 90°，
systemui（pid 606）的 RenderThread 立即 SIGABRT。抓到的完整现场：

```
11:14:08.258  606  909 I libEGL : b8000wsegl delete-before win=0x9cd95008
                                   found=1 flag=1 rot=3 conn=0 anb=0x0 nodes=2
11:14:08.258  606  909 I libEGL : b8000wsegl DeleteDrawable -> 0 (list now: 2 nodes)
11:14:08.261  606  909 I libEGL : b8000wsegl create-before win=0x9cd95008
                                   found=1 flag=0 rot=3 conn=0 anb=0x0 nodes=2
11:14:08.261  606  909 I libEGL : b8000wsegl CreateWindowDrawable -> 3
11:14:08.262  606  909 F OpenGLRenderer: Failed to create EGLSurface for window
                                   0x9cd95008, eglErr = EGL_BAD_NATIVE_WINDOW
11:14:08.262  606  909 F libc   : Fatal signal 6 (SIGABRT) ... (RenderThread)
```

记录现场（`flag=1 rot=3 cachedW=48 cachedH=800`）是 SystemUI 的导航栏
（竖屏下 buffer 仍是 800x48 物理方向，transform=3）。

### 9.2 为什么 flag 会留成 1

原厂 IMGegl 在 `KEGLGetDrawableParameters` 里对 9 的处理是：

```
do {
    recreate drawable          // Create(flag=1 复用) -> Delete(flag=1 -> 清 0)
    ret = WSEGL GetDrawableParameters();
} while (ret == 9);
```

**这个握手才是清 flag 的地方。** 而我们的
`b8000_wsegl_hook.cpp` 在 `hookGetParams` 里把 9 截住了：

```cpp
int r2 = gGetParams(...);      // 自己再查一次
if (r2 == 0) r = 0;            // 直接把 9 吞掉
```

结果 IMGegl 永远看不到 9、永远不做握手，flag 保持 1；
旋转时 `eglDestroySurface` 的真实 Delete 看到 flag=1，
按原厂逻辑只清 flag、不摘链；紧接着同一 Surface 的
`eglCreateWindowSurface` 命中 `CreateWindowDrawable` 的
「已有记录且 flag==0」分支，返回 3，最终 abort。

### 9.3 修法

删掉 hook 里的手动重试，把 9 原样返回给 IMGegl：

```cpp
if (r == 9) {
    B8LOGI("b8000wsegl GetDrawableParameters -> 9 (pass to IMGegl)");
} else if (r != 0) {
    ...
}
return r;
```

### 9.4 上机验证（强制旋转，已通过）

- `libEGL.so` md5 `705da56fb54c396a7c3b3d226cff3776`
- framework-res 用 `config_forceDefaultOrientation=false`（md5
  `31aa2790ef9d7cd369742da7e10649a9`），开机直接 portrait；
- 连续 landscape → portrait → landscape → portrait，并打开设置、
  下拉状态栏、返回桌面；
- `logcat -b crash` 为空，SystemUI/Launcher 从开机起持续存活；
- 探针显示：

```
GetDrawableParameters -> 9 (pass to IMGegl)
create-before ... flag=1     -> Create 复用
delete-before ... flag=1     -> Delete 清 flag（握手）
...
delete-before ... flag=0     -> 真正销毁：摘链
create-before ... found=0    -> 新建记录，成功
```

`create-failed` 出现 0 次。

### 9.5 物理旋转与生产收尾

2026-11-19 下午补测：

- **物理旋转已通过**：`accelerometer_rotation=1`，转动 90° 再转回，
  `mCurrentOrientation` 跟着 3↔0 变化；`logcat -b crash` 为空；
  SystemUI（pid 599）和 Launcher（pid 8724）在旋转过程中都没有重启；
- 探针日志已改回受 `debug.b8000` 控制；
- `device/lenovo/b8000/overlay/.../config.xml` 已改为
  `config_forceDefaultOrientation=false`，重编的 framework-res
  md5 与设备上正在使用的 `31aa2790…` 一致；
- 生产版 `libEGL.so`（gated 日志 + 9 原样返回）md5
  `0670c576fd84c89a7ae0b22776075b62`，待 USB 恢复后通过 TWRP 部署。

> 已知无关现象：11:26:33 launcher 被杀、11:27:22 重启，发生在
> 重新插线之后、物理旋转之前；events 里没有 `am_crash`，是系统回收，
> 与旋转无关。
