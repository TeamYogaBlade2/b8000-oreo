# 当前 GPU/显示架构（2026-11-07，由另一 session 提供，本 session 仅记录）

> **历史文档**：这里的「当前」指 2026-11-07 那天的混合方案（部分 App 走
> PVR pbuffer + glReadPixels）。后来统一为 4.4 PVR blob + 最小 HWC1，
> 见 `STATUS-PVR-8.1.md` / `SUCCESS-WINDOW-PATH.md`；设备现状以
> `b8000-work/README.md` 为准。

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

---

## 补充：视频解码路径（2026-11-21）

上面是 GPU/显示栈的旧快照；视频解码本次已经打通，单独补一段：

```
Gallery / MediaCodec / NuPlayer
  -> ACodec (libstagefright)
       - MTK 输出 buffer 数取 max(组件 nBufferCountActual, min+extra)
       - native window 高度用 nSliceHeight（720->736, 1080->1088）
       - Surface usage 0x2900 -> 0x2933（SW_READ|SW_WRITE，cached ion）
       - onOutputBufferDrained(): MTK UFO -> 线性 YV12 de-tile
  -> media.codec (OMXNodeInstance)
       - MTK 跳过 useAndroidNativeBuffer2，走 v1
       - v1 header 的 nAllocLen 对齐到端口 nBufferSize
  -> libstagefrighthw / libMtkOmxCore / libMtkOmxVdec
  -> libvcodecdrv / libvcodec_oal / M4U
  -> /dev/Vcodec, /dev/devmap, /proc/M4U_device
```

- MTK VDEC 实际输出是 **UFO**：Y = 16x32 tile，chroma = 8x16 tile、
  U/V 交织；不是标准 YV12。
- 软件 HWC 走 GPU 合成，所以必须在 ACodec 里 de-tile；4.4 原厂是
  MTK HWC/OVL 直接扫描 UFO。
- 性能：720p 69~80 fps，1080p 34~38 fps（`codec -S` 151 帧）。

细节和排错见 `../video/VIDEO.md`、
`../video/VIDEO.md` 第二部分 §10–§12。
