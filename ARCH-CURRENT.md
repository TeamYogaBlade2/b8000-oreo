# 当前 GPU/显示架构（2026-11-07，由另一 session 提供，本 session 仅记录）

```
App (HWUI)
 ├─ wrap.* 的 App（settings/launcher/systemui）
 │    → PowerVR SGX544MP（4.4 blob，/data/local/tmp/pvr）
 │    → HWUI 渲染到 pbuffer（HWUI_PVR_PBUFFER=1）
 │    → glReadPixels（42–76ms）→ lock → queueBuffer（buffer 标 FLIP_V）
 │
 └─ 其他 App
      → SwiftShader（CPU GLES）

        ↓ BufferQueue（gralloc.default 分配）

SurfaceFlinger
 ├─ HWC1 = 自写 /vendor/lib/hw/hwcomposer.mt6589.so（24,848 字节）
 ├─ 正常：所有 layer 标 HWC_OVERLAY
 │    → CPU 2D memcpy/alpha blend（支持 crop/FLIP_V）到 fb 后缓冲
 │    → FBIOPUT_VSCREENINFO + FB_ACTIVATE_VBL 翻页
 ├─ 有 DimLayer/不支持图层：SF 用 SwiftShader 合成到 client target
 │    → presentClientTarget() 锁 target → memcpy 到 fb → VBL 翻页
 ├─ set() 返回 sw_sync retire fence（DispSync 才会开 HW vsync）
 └─ hasSyncFramework=false + 补 mPrimaryDispSync.init() → 60Hz vsync

        ↓

fb0：1280x800 / 32bpp RGBA / line_length 5120 / 双缓冲（yres_virtual=1600）
```

要点：
- 只有 wrap.* 三个 App 用 PVR，且**渲染到 pbuffer 后回读**，不是窗口表面；
- 合成由**自写 HWC1（CPU 2D blit）**完成，不是 SwiftShader，也不是 MTK HWC；
- 用 `gralloc.default`，没有 HWC2/HIDL composer；
- vsync 来自自写 HWC 的 60Hz 线程 → DispSync，关键是补了 HWC1 版 SF 漏掉的
  `mPrimaryDispSync.init()`；
- 翻页：写 fb0 后缓冲 + `FB_ACTIVATE_VBL`（用 NOW 会停帧）；
- 瓶颈：`glReadPixels` 42–76 ms/帧；未 wrap 的 App 仍是 SwiftShader；
- 缺：HWC2、EGLImage 零回读、PVR 窗口表面、内置导航栏（SystemUI inflate 崩溃）。

## 与本 session（逆向/打补丁）的关系

1. `/system/vendor/lib/hw/hwcomposer.mt6589.so` 那个 **24,848 字节**的文件是**他们自写的 HWC shim**，
   不是 MTK 原厂（原厂是 257,553 字节）。11-07 备份里保留的就是这个自写版。
2. 我这一轮复现的崩溃（切 MTK PVR EGL 后 SF 在 `Layer::onDraw` 阶段爆栈）
   正属于他们**刻意避开**的那条路：PVR 窗口表面。
   一旦修好，`glReadPixels` 的 42–76 ms 就可以整段去掉。
3. 他们已经在改 AOSP 源码（SF 的 `mPrimaryDispSync.init()`、自写 HWC），
   所以「改 libEGL 源码」这条路在工程上是被接受的——而这正是我当前定位到的崩溃点。
