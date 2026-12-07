# WSEGL 跳表 / IMGegl 契约 —— 实测记录（b8000-work）

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [../../PATHS.md](../../PATHS.md)。
> 全部结论来自本地二进制 + 本地 AOSP 源码，未接触设备。
> 工具：`$TOOLS/ghidra_12.1.4_PUBLIC/support/analyzeHeadless`（JDK 25），
> 工程 `b8000-work/ghidra1214`，脚本 `b8000-work/scripts/*.java`，
> 原始输出 `b8000-work/logs/`。

## 1. 目标与校验和

```
libpvrANDROID_WSEGL.so  sha256 3a6eafb9bb0b2373888affc491aef49e3e1e10e71cfe25ebc4217279011d9862
libIMGegl.so            md5    805a21621db1ddb475e75e629912a538   (A820 cm-12.1, 1.12@2824438)
```

Ghidra 给 ELF32 的 image base 是 **0x10000**，所以
`Ghidra 地址 = 文件偏移 + 0x10000`（例：跳表 `0x13e50` = 文件 `0x3e50`）。

## 2. `WSEGL_GetFunctionTablePointer`（文件 0x1c00）

```asm
1c00: 4801  ldr r0, [pc, #4]   ; r0 = 0x224a      (Ghidra: ldr r0,[0x11c08])
1c02: 4478  add r0, pc
1c04: 4770  bx lr
1c08: .word 0x224a
```

`0x1c06 + 0x224a = 0x3E50` = `.data.rel.ro.local` 起点。
Ghidra 反编译独立得到 `return &DAT_00013e50;`，与手工计算一致。

> 文档 F.1 写的「该函数在 `.text 0x66c..0x1c0c`」是**段范围**，不是函数位置；
> 0x66c 其实是 `.fini_array` 里的析构函数。函数本身只有 8 字节 + 一个字面量。

## 3. 跳表内容（`.data.rel.ro.local`，0x40 字节）

前 4 字节是常量 `4`（无重定位，疑似表版本号，**未证实**），
其后 15 个字在 `.rel.dyn` 里是 `R_ARM_RELATIVE`（addend 在文件里就是函数偏移 | thumb 位）。

| # | 槽位 | 值 | 函数 | 身份依据 |
|---|---|---|---|---|
| 0 | 0x3e50 | `4` | — | 常量，无重定位 |
| 1 | 0x3e54 | 0x106f5 | 0x106f4 | `movs r0,#0; bx lr` 空实现（选/弃显示占位） |
| 2 | 0x3e58 | 0x11a61 | 0x11a60 | `hw_get_module("gralloc")`、`"gpu0"`、`WSEGL_InitialiseDisplay` |
| 3 | 0x3e5c | 0x119fd | 0x119fc | `WSEGL_CloseDisplay`、销毁互斥量/释放显存表 |
| 4 | 0x3e60 | 0x117b5 | 0x117b4 | **CreateWindowDrawable**：magic `_wnd` 校验 → `query(2)` 取 FORMAT → `incRef`（vtbl+0x18）→ `calloc(1,0x58)` |
| 5 | 0x3e64 | 0x1148d | 0x1148c | CreatePBufferDrawable（60 字节实现体） |
| 6 | 0x3e68 | 0x11919 | 0x11918 | `WSEGL_DeleteDrawable` |
| 7 | 0x3e6c | 0x118cd | 0x118cc | `WSEGL_SwapDrawable` |
| 8 | 0x3e70 | 0x11711 | 0x11710 | `WSEGL_SwapControlInterval` |
| 9 | 0x3e74 | 0x114c9 | 0x114c8 | `WSEGL_WaitNative` |
| 10 | 0x3e78 | 0x107a1 | 0x107a0 | `WSEGL_CopyFromDrawable`（"Unimplemented"） |
| 11 | 0x3e7c | 0x10771 | 0x10770 | `WSEGL_CopyFromPBuffer`（"Unimplemented"） |
| 12 | 0x3e80 | 0x10cb9 | 0x10cb8 | **`WSEGL_GetDrawableParameters`**（1730 字节，含 dequeue/map 全部错误路径） |
| 13 | 0x3e84 | 0x11659 | 0x11658 | `WSEGL_ConnectDrawable` |
| 14 | 0x3e88 | 0x115e1 | 0x115e0 | `WSEGL_DisconnectDrawable` |
| 15 | 0x3e8c | 0x11539 | 0x11538 | `WSEGL_FlagStartFrame` |

**纠正**：第 4 项的 `ValidateWindowConfigFormat` 是我第一遍按字符串推断错的。
按行为（`query(FORMAT)` + `incRef` + `calloc(0x58)` + 链表挂载）以及
`KEGLRecreateDrawable` 用 `table+0x10` 建窗口 drawable（见 §4），
它实际是 **CreateWindowDrawable**，格式校验只是它内部的一段。
教训：一个函数若引用多个 rodata 字面量，「%s」用的那个名字不能只按出现顺序认。

## 4. IMGegl 侧契约（`KEGLGetDrawableParameters` @0x15d1c，964 字节）

```c
iVar9 = (**(code **)(*(int *)(iVar6 + 0x20) + 0x30))(iVar9, &local_178, local_d0, 0);
```
- `iVar6` = `*(param_1+0x58)`（EGL 连接对象），`*(iVar6+0x20)` = **WSEGL 跳表指针**
- `+0x30` = **第 12 项** = `GetDrawableParameters` ✔ 与 §3 一致
- 参数：`(drawable, drawableParams*, renderParams*, 0)`；两个输出结构各 `0xA8` 字节

`KEGLRecreateDrawable`（= `FUN_00016124`，490 字节）用：
- `table+0x10`（第 4 项）建窗口 drawable，`table+0x14`（第 5 项）建 pbuffer drawable
- 成功后再调 `KEGLGetDrawableParameters`（此时 renderParams 传 `NULL`→0）

### 返回码语义（IMGegl 侧实测分支）

```c
if (ret != 0) {
    if ((unsigned)(ret - 3) < 2)        /* ret == 3 或 4 */
        print("KEGLGetDrawableParameters: Native %s is invalid",
              ret == 3 ? "window" : "pixmap");
    else
        print("KEGLGetDrawableParameters: Can't get drawable params");
}
```
并且外层 `do { ... } while (ret == 9);` —— **9 = 重试**。

### WSEGL 侧哪个分支返回 3

`WSEGL_GetDrawableParameters`（0x10cb8）窗口路径里，下列任何一步失败都 `return 3`：

| 步骤 | ANativeWindow 调用 | 失败时的日志 |
|---|---|---|
| 1 | `query(8)` TRANSFORM_HINT | `%s: Failed to query TRANSFORM_HINT` |
| 2 | `query(6)` DEFAULT_WIDTH | `%s: Failed to query DEFAULT_WIDTH` |
| 3 | `query(7)` DEFAULT_HEIGHT | `%s: Failed to query DEFAULT_HEIGHT` |
| 4 | `perform(8, w, h)` SET_BUFFERS_DIMENSIONS | `%s: Failed to set buffer dimensions` |
| 5 | **`dequeueBuffer(&buf, &fence)`** | `%s: Failed to de-queue buffer` |
| 6 | fence ≥ 0 时 `calloc(1,0x18)` 同步对象 | `%s: Mapping buffer failed` 等 |
| 7 | buffer 的 FORMAT(`+0x2c`) 映射为 `0xFF` | `%s: Buffer pixel format was invalid` |

→ **设备上那句 `DequeueBufferWrapper: Failed to de-queue buffer` 就是第 5 步**，
随后 `ret=3`，IMGegl 于是打印 `Native window is invalid`。
两条日志是同一事件的因果，不是两个问题。（对应文档 §E.2 的未解项。）

## 5. 排除项：ANativeWindow ABI 没有漂移

blob 是 Android 5.x 时代编的，但按本地 `frameworks/native/libs/nativewindow/include/system/window.h`
（8.1）逐字段算偏移：

```
common(android_native_base_t) 0x00..0x1f   (magic,version,reserved[4],incRef,decRef)
flags 0x20  minSwapInterval 0x24  maxSwapInterval 0x28  xdpi 0x2c  ydpi 0x30
oem[4] 0x34..0x43
setSwapInterval 0x44  dequeueBuffer_DEPRECATED 0x48  lockBuffer_DEPRECATED 0x4c
queueBuffer_DEPRECATED 0x50
query 0x54   perform 0x58   cancelBuffer_DEPRECATED 0x5c
dequeueBuffer 0x60   queueBuffer 0x64
```

WSEGL 实际用的正是 `+0x54`(query) / `+0x58`(perform) / `+0x60`(dequeueBuffer)，
还有 `incRef = +0x18`、`decRef = +0x1c`。**完全对齐**，可以排除「调错槽位」这一假设。

## 6. libIMGegl.so 的递归普查（找 §E.1 的爆栈源）

对 287 个函数建直接调用图，求强连通分量（`b8000-work/scripts/FindRecursion.java`），
**只有 3 处**存在环：

| 环 | 函数 | 判断 |
|---|---|---|
| 自递归 | `FUN_000127e8` | 引用计数释放（递归子节点后 free），深度=对象树深度 |
| 自递归 | `FUN_0001d564` | **qsort**（递归快速排序），深度 O(log n) |
| 双环 | `KEGLGetDrawableParameters` ↔ `KEGLRecreateDrawable` | 唯一在绘制路径上的环 |

`KEGLRecreateDrawable(drawable, recreate)` 里只有 `if (recreate != 0)` 才回调
`KEGLGetDrawableParameters(drawable, stack, NULL)`，而嵌套那层 `recreate == 0`，
所以**直接调用链上深度是有界的（2 层）**。

结论：爆栈若真发生在绘制路径，**必然经过函数指针**（跳表 / EGL dispatch 表），
因为直接调用图里没有能无限增长的自环。这与文档 §E.1 的推测方向一致，
但现在至少把「不是直接调用」这一点证实了。

## 7. 复现命令

```sh
G=$TOOLS/ghidra_12.1.4_PUBLIC
export JAVA_HOME=$G/jdk-25.0.5+8 PATH="$JAVA_HOME/bin:$PATH"
cd $AOSP/b8000-work

# 跳表全量（建函数 + 反编译 + 引用字符串）
$G/support/analyzeHeadless $PWD/ghidra1214 b8000 -process libpvrANDROID_WSEGL.so \
  -noanalysis -scriptPath $PWD/scripts -postScript MapWseglTable.java

# 指定函数反编译
$G/support/analyzeHeadless $PWD/ghidra1214 imgegl -process libIMGegl.so \
  -noanalysis -scriptPath $PWD/scripts -postScript Decomp.java 0x15d1c 0x16124

# 递归普查
$G/support/analyzeHeadless $PWD/ghidra1214 imgegl -process libIMGegl.so \
  -noanalysis -scriptPath $PWD/scripts -postScript FindRecursion.java
```

---

# 第二轮：间接调用 / 递归普查（2026-11-06）

前提更正（用户确认）：这套 blob 是**安卓 4.4 时代**编的，MT6589 无官方 5.1，
GPU 驱动源码从未公开。二进制 `.comment` 为 `GCC: (GNU) 4.7`，与 4.4 一致。

## 8. libIMGegl.so 的间接调用普查

`b8000-work/scripts/CallInd.java`：遍历 287 个函数，共 **215 处** `COMPUTED_CALL/JUMP`。
集中在 `IMGeglMakeCurrent_impl`(12)、`IMGeglCreateImageKHR`(11)、
`KEGLRecreateDrawable`(8)、`IMGeglCopyBuffers`(7)、`IMGeglSwapBuffers`(5)。

绘制路径上的间接调用点及其来源：

| 调用点 | 指令 | 目标来源 |
|---|---|---|
| `0x15d6e` | `blx r6` | `ldr r6,[r2,#0x30]` → WSEGL 表 **[12] GetDrawableParameters** |
| `0x15dee` | `blx r6` | 同上（重试循环内） |
| `0x161a0` | `blx r12` | `ldr r12,[lr,#0x10]` → WSEGL 表 **[4] CreateWindowDrawable** |
| `0x1620e` | `blx r12` | `ldr r12,[lr,#0x14]` → **[5] CreatePBufferDrawable** |
| `0x161b4` / `0x16220` | `blx r3` | `[conn+0x58]→+0x20→+0x18` → **[6] DeleteDrawable** |
| `0x16176`/`0x162b2`/`0x162ce` | `blx r3` | `[ctx+0x30]+0x890/0x8c4/0x900` → 其余内部表项 |

**结论：这些间接调用全部指向「向下」的 WSEGL 表项，没有一条回到 IMGegl 自己。**
配合 §6 的强连通分量结果（只有 3 个环，且绘制路径上那个深度有界），
**在 libIMGegl 内部不存在能造成爆栈的环——含「不经 PLT 的直接跳转」这种情形**。
文档 §E.1 里「递归发生在 libIMGegl 内部」的推测，到此可以判定为**不成立**。

## 9. 逐库递归普查（直接调用图）

| 库 | 函数数 | 自递归/环 |
|---|---|---|
| `libIMGegl.so` | 287 | `FUN_127e8`（引用计数释放）、`FUN_1d564`（qsort）、`KEGLGetDrawableParameters ↔ KEGLRecreateDrawable`（深度 2） |
| `libGLESv2_mtk.so` | 970 | `FUN_14950`、`FUN_18400`、`FUN_15c74`、`FUN_15680`（均自递归） |
| `libpvrANDROID_WSEGL.so` | 52 | 无 |

`FUN_14950`（GLES2 侧，**栈帧恰好 40 字节**、自递归）是设备显存分配器：

```c
if (node == 0) {                       /* 没有可用块 */
    PVRSRVAllocDeviceMem(..., 0x8000, ...);   /* 新增 32KB 池块 */
    ... 挂入链表 ...
    return FUN_00014950(param_1, aligned_size);   /* ← 自递归重试 */
}
```

调用者是 `glBufferData` / `glBufferSubData` / `FUN_17a7c` 等。
**它符合「40 字节帧 + 完全相同栈帧」的爆栈特征，但与 drawable/首帧路径无关**，
除非崩溃前 SF 正在上传顶点/纹理数据。目前只能算「候选，未证实」。

## 10. 40 字节帧扫描（`b8000-work/scripts/FrameScan.java`）

按「帧 = push 寄存器数×4 + sub sp」统计：

| 库 | 帧=40 的函数数 | 其中 push 恰好 2 个寄存器的 |
|---|---|---|
| libIMGegl | 10 | **0** |
| libGLESv2_mtk | 51 | **0** |
| libpvrANDROID_WSEGL | 1（CreateWindowDrawable） | **0** |

因为 SIGSEGV 落在 `sp-8`，若来自压栈则 prologue 应为 `push {r4,lr}`（2 个），
但**三个库里没有任何 40 字节帧的函数是 push 2 个寄存器**。
→ 「40 字节帧」这个特征不足以唯一定位；也可能爆栈发生在
**libsrv_um.so / libEGL.so(AOSP) / libc** 里，或 sp-8 的含义不是简单压栈。

## 11. 下一步（按可行性）

1. **跨库调用环**：目前所有 SCC 都是**单库内**算的，跨库的 PLT 边不可见。
   把 4 个库的导出符号 ↔ PLT 目标按**符号名**接起来，再求一次 SCC，
   才能检验「SF → libEGL → IMGegl → GLESv2 → … → 回到 libEGL」这种跨库环。
2. **对 `libsrv_um.so`（238KB）做同样的递归普查**——它至今没查过，
   而 `PVRSRVDebugPrintf` / 设备内存管理都在里面。
3. **设备侧一行补丁**（最直接，但要用设备）：把 WSEGL
   `"%s: Failed to de-queue buffer"` 改成带 `%d`，读出真实返回码；
   或给 `FUN_14950` 的递归入口加计数器，确认它是否真的跑飞。

## 12. 跨库调用图（6 个库，纠正后的实现）

第一版实现有 bug：Ghidra 把 PLT 桩当成本程序内的普通函数，
`getCalledFunctions()` 返回的 callee `isExternal()` 也是 false，
于是 5744 条边**全被标成 internal**，跨库边一条都没建。判据改成

> callee 名以 `FUN_` 开头 或 出现在本库 `readelf` 定义符号表里 → internal，
> 否则按导出表解析到别的库 → external

后重新统计：

```
节点 1933   边 3726   跨库边 635   未能解析的外部名 2005
SCC>1 : 1
   libIMGegl.so  KEGLRecreateDrawable ↔ KEGLGetDrawableParameters   （已知，深度 2）
```

**六个库（libIMGegl / libGLESv2_mtk / libpvrANDROID_WSEGL / libEGL_mtk /
libsrv_um / AOSP libEGL）之间没有任何跨库调用环。**
`libsrv_um.so` 也一并进了图，没有自环。

限制（必须记住）：
- 2005 个未解析名 = 指向 libc / libgui / libui / libhardware / libsync 等**未加载库**的调用；
- 函数指针调用（跳表、ANativeWindow vtable、EGL dispatch）**不是边**，图上完全不可见。

所以「爆栈是递归」若成立，只可能来自
①间接调用环，或②上面这些没进图的库（libgui/Surface 等）。
