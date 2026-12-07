# B8000 H.264 硬解（MTK VCODEC / OMX）—— 维护手册与逆向记录（合并版）

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [../../PATHS.md](../../PATHS.md)。
> 最后更新：2026-12-07（§14：shim 只挂 Vdec 导致硬解消失的修复）
>
> 2026-12-06 更新：`libui.so` 现在是
> `eb7666d1f80c8d7b86d3f527e2f83e13`（CameraX 扫码的 `lockYCbCr` YV12
> 回退），`libandroid_runtime.so` 是
> `39a4bbf5d9c6f653e9124fcc33e56158`（Camera2 legacy 输出 sticky
> transform 置 0）。文中 §12.6/§12.7 的 `8299fc...` 是 2026-11 的历史值；
> 当前基线以 `AGENTS.md` 和 `CAMERA-PORT.md` §0.2 为准。
>
> 本文由 `device/lenovo/b8000/VIDEO.md`（维护手册）与
> `b8000-work/VIDEO-DECODE.md`（逆向/移植记录）**合并**而成，原两个文件已删除。
> - 第一部分：当前可用状态、部署、验证、回退（优先看）
> - 第二部分：完整逆向与移植历史

## 1. 使用的栈

```
MediaCodec / NuPlayer / Gallery
  -> libstagefright (ACodec)
  -> media.codec 服务 (OMXNodeInstance)
  -> libstagefrighthw.so        (4.4 OMX plugin)
  -> libMtkOmxCore.so
  -> libMtkOmxVdec.so           (OMX.MTK.VIDEO.DECODER.AVC)
  -> libvcodecdrv.so / libvcodec_oal / libvcodec_utility
  -> /dev/Vcodec, /dev/devmap, /proc/M4U_device
```

`media_codecs.xml` 里 MTK AVC 必须排在 google include **之前**，否则
NuPlayer 仍会选 `OMX.google.h264.decoder`。

编码（2026-12-04 打通，详见 `b8000-work/docs/CAMERA-PORT.md` §0.1）：

```
MediaRecorder / MediaCodec (camera 录像)
  -> media.codec 服务
  -> libstagefrighthw.so -> libMtkOmxCore.so
  -> libMtkOmxVenc.so          (OMX.MTK.VIDEO.ENCODER.AVC)
  -> libvcodecdrv.so / libvcodec_oal / libvcodec_utility
  -> /dev/Vcodec
```

`libMtkOmxVenc.so` 必须用和 Vdec/vcodecdrv 同一 ROM 的版本
（`$WORK/44/system.img`，186020 B，md5 `dd1f1033…`）；
2014 年 `lenovo_b6000-8000_kernel_source/target_bin/system.img` 里的
54 KB 版本 `DpBlitStream` 等 ABI 对不上。编码器不需要给
ACodec/OMXNodeInstance 打补丁，720p 约 22 fps、`media.codec` 几乎不占 CPU。

## 2. 当前部署

`/system/lib`：

| 文件 | md5 |
|---|---|
| `libstagefright.so` | `13a6ec10560db1c69aed7652b9b3cbbe` |
| `libstagefright_omx.so` | `9b4f29c24b51a038488d61a3927511d1` |
| `libui.so` | `eb7666d1f80c8d7b86d3f527e2f83e13`（2026-12-06；历史值 `8299fc483a4349d456ac06ec76b9ac7b`） |

`/system/etc`：

| 文件 | md5 |
|---|---|
| `media_codecs.xml` | `8715f6044cb763c1853713801d7bb1a2` |
| `init/b8000-media.rc` | `6317faaf653a788dafa315fef847ceae` |

4.4 OMX/VCODEC blob 在 `/system/lib`：`libstagefrighthw.so`、
`libMtkOmxCore.so`、`libMtkOmxVdec.so`、`libvcodecdrv.so`、
`libvcodec_oal.so`、`libvcodec_utility.so`、`libion.so`、
`libm4u.so`、`libbwc.so`、`libmp4enc_xa.ca7.so` 等；
`/system/etc/mtk_omx_core.cfg` 已配置 AVC 组件。

## 3. 设备节点

`b8000-media.rc` 用 oneshot service 创建（8.1 init 没有 `mknod` 内建命令）：

```
service b8000-devnodes /system/bin/sh -c "mknod /dev/Vcodec c 160 0; chmod 0666 /dev/Vcodec; mknod /dev/devmap c 196 0; chmod 0666 /dev/devmap"
```

重启后检查：

```sh
ls -l /dev/Vcodec /dev/devmap      # crw-rw-rw- 160,0 / 196,0
getprop init.svc.b8000-devnodes    # stopped（oneshot 已执行完）
getprop init.svc.mediacodec        # running
```

`/proc/M4U_device` 由内核驱动创建，不要手工 mknod。

## 4. 自测

```sh
# 只解码（ByteBuffer，不渲染）：720p 约 150 fps，1080p 约 50 fps
adb shell 'cd /data/local/tmp; \
  B8000_CODEC=OMX.MTK.VIDEO.DECODER.AVC \
  ./codec -v /sdcard/test720s.mp4'

# 完整渲染路径（de-tile + Surface）：720p ~53 fps，1080p ~43 fps
# 注意：只加 -S 不加 -R 不会渲染，也就不会走 de-tile
adb shell 'cd /data/local/tmp; \
  B8000_CODEC=OMX.MTK.VIDEO.DECODER.AVC \
  ./codec -v -S -R /data/local/tmp/mp4/test1080.mp4'

# 能力声明（VLC 等应用走硬解的前提）
adb shell '/data/local/tmp/capsprobe'

# 真实显示
adb shell 'am start -n com.android.gallery3d/com.android.gallery3d.app.MovieActivity \
  -a android.intent.action.VIEW -d file:///sdcard/test720s.mp4 -t video/mp4'
```

`codec`/`b8000-*` 探针在 `/data/local/tmp`，不属于 system 镜像。

## 5. 关键点（排错先看这里）

1. **MTK 输出是 UFO tile**：Y 16x32；chroma 8x16 且**像素级 UV 交织**
   （u,v,u,v…），不是普通 YV12。
2. **输出端口解耦**：MTK AVC + Surface 时，`ACodec` 强制 ByteBuffer 输出
   （`usingSwRenderer`），组件用 `OMX_AllocateBuffer` 分配自己的 ION
   buffer；`SoftwareRenderer` 做 UFO -> YV12 并写进 Surface。
   **绝不能原地改组件 buffer**：4.4 VDEC 把它当 DPB 参考帧，改了会
   花屏/色块（详见本文第二部分 §13）。
3. **ByteBuffer 模式要接受 `0x7F000001`**：`ACodec::setSupportedOutputFormat()`
   把 MTK 私有格式当 legacy 格式，否则 configure 返回 `-ENODATA(-61)`。
4. **VLC 等按能力筛选的应用**：`ACodec::queryCapabilities()` 给 MTK AVC
   补 `COLOR_FormatSurface` 和 Baseline/Main/High profile，否则它们会
   回退 libavcodec 软解（1080p 必卡）。用 `b8000-capsprobe` 核对。
5. `media_codecs.xml` 把 MTK AVC 放在 include 之前，否则 NuPlayer/Gallery
   会继续选 `OMX.google.h264.decoder`。
6. 旧的 `useAndroidNativeBuffer` v1 / `nSliceHeight` / `0x33` cached usage
   只对「把 Surface buffer 交给组件」的旧路径有意义；MTK AVC 现在不再
   走那条路。

## 6. 回退

备份文件用后缀区分变体（`<原名>.stock` = 原厂/回滚基线，`<原名>.current` = 当时的在用版本），
都以文件旁边的 md5 为准。`b8000-work/backup/` 里有：

- `libui.stock.so`
- `libstagefright_omx.stock.so`
- `libstagefright.fe72.so`（硬解可用、但无 UFO de-tile 的中间版本）

回退时用 TWRP 写回 `/system/lib`，并把 `media_codecs.xml` 的 MTK 条目
移回 include 之后（或换回原文件）。

## 7. 已知限制

- 所有 H.264 默认优先 MTK；10-bit/4K 等不支持的流需要播放器自己回退到
  `OMX.google.h264.decoder`。
- 1080p 渲染路径约 43 fps（de-tile 约 11ms）；30fps 片源有余量，60fps
  片源不够。
- UFO 布局、de-tile 和 uncached Surface 行为依赖 MTK 4.4 VDEC + gralloc，
  换内核/gralloc 要重新核对。
- 能力声明是补出来的，profile/level 以 1080p 为准。

---

# 第二部分：逆向与移植历史

> 以下为原 `b8000-work/VIDEO-DECODE.md` 全文。

# B8000 硬件视频解码（MTK VCODEC / OMX）逆向与移植

> 2026-11-20。目标：H.264 硬解。
> 结论先说：**PowerVR 不做解码；硬解在 MT6589 的 VCODEC 里。
> 4.4 原厂 OMX 栈可以整体搬到 8.1，缺口只有 2 个符号 + 设备节点权限。**

---

## 0. 现状

| 路径 | 状态 |
|---|---|
| GPU（PowerVR SGX544MP） | ❌ 没有视频解码单元，只做 3D/合成 |
| AOSP 软件解码（`OMX.google.h264.decoder`） | ✅ 可用，但 4×A57? 不，4×Cortex-A7 1.2 GHz，性能不可接受 |
| MTK VCODEC 硬解 | ✅ 硬件和内核驱动都在，**userspace 4.4 OMX 栈未接** |
| 当前 `media_codecs.xml` | 只有 `media_codecs_google_*`，没有 MTK 硬解条目 |

---

## 1. 4.4 原厂硬解栈

从 `$WORK/44/system.img`（4.4.2 eMMC dump）提取：

| 文件 | 大小 | 作用 |
|---|---:|---|
| `libstagefrighthw.so` | 9,332 | 4.4 OMX plugin（`createOMXPlugin`） |
| `libMtkOmxCore.so` | 13,524 | MTK OMX core，读 `/system/etc/mtk_omx_core.cfg` |
| `libMtkOmxVdec.so` | 202,596 | H.264/H.263/MPEG4/HEVC 视频解码 component |
| `libvcodecdrv.so` | 391,304 | VCODEC 驱动封装（H.264 解析 + 寄存器） |
| `libvcodec_oal.so` | 9,408 | `/dev/Vcodec` 的 OS 抽象层 |
| `libvcodec_utility.so` | 46,256 | M4U/BWC/CPU 控制等工具 |
| `libsched.so` | 5,132 | `mt_sched_{set,get,exit}affinity` |
| `libmmprofile.so` | 5,084 | MTK 性能 profile |
| `libmp4enc_xa.ca7.so` | 201,620 | MPEG4 编码器（`libvcodecdrv` 的 DT_NEEDED，解码也要在场） |

`/system/etc/mtk_omx_core.cfg`（4.4 原厂）把组件名映射到库：

```
OMX.MTK.VIDEO.DECODER.AVC   video_decoder.avc   libMtkOmxVdec.so
...
```

`libstagefrighthw.so` 只做三件事：`dlopen("libMtkOmxCore.so")`、dlsym
`Mtk_OMX_*`、实现 4.4/8.1 完全相同的 `OMXPluginBase` 接口。

---

## 2. 内核侧（已经在）

- `CONFIG_MTK_VIDEOCODEC_DRIVER=y`，`videocodec_kernel_driver.c` 编进内核；
- 设备节点 **不是** 驱动自动创建的（只有 `register_chrdev_region` +
  `cdev_add`，没有 `class_create`）：
  - 4.4 `init.rc`：`mknod /dev/Vcodec c 160 0`，
    `chmod 0660`，`chown system media`；
- M4U 驱动会 `class_create` + `device_create`：
  - 节点 `/dev/M4U_device`，major **188**；
  - 8.1 需要 ueventd 规则给它权限；
- VCODEC 的 `libvcodec_oal` / `libm4u` 都直接 open 这两个节点。

---

## 3. ABI 兼容性核查（本机 readelf，核心结论）

把 8.1 的 `out/target/product/b8000/system/{lib,vendor/lib}`、
已有的 4.4 prebuilt、以及本次要带上的 4.4 lib 全部作为符号提供者，
逐个检查 4.4 库的 undefined：

| 库 | 缺失符号 |
|---|---|
| `libstagefrighthw.so` | **0** |
| `libMtkOmxCore.so` | **0**（`eVideoVcodecSetCpuOppLimit` 由 `libvcodec_utility` 提供） |
| `libMtkOmxVdec.so` | **2** |
| `libvcodecdrv.so` | **0** |
| `libvcodec_oal.so` | **0** |
| `libvcodec_utility.so` | **0**（带 `libsched.so` 后） |

两个缺口：

### 3.1 `GraphicBufferMapper::lock` 的 int → uint32_t

```
4.4: _ZN7android19GraphicBufferMapper4lockEPK13native_handleiRKNS_4RectEPPv
8.1: _ZN7android19GraphicBufferMapper4lockEPK13native_handlejRKNS_4RectEPPv
```

Itanium ABI 里 `int`=`i`、`uint32_t`=`j`，符号名不同。`libMtkOmxVdec`
用旧签名，BIND_NOW 加载时直接失败。

### 3.2 `AwesomePlayer::mtk_omx_get_current_time`

```
_ZN7android13AwesomePlayer24mtk_omx_get_current_timeEPx
```

MTK 加在 4.4 `AwesomePlayer` 上的访问器；8.1 没有。
反汇编（4.4 `libstagefright.so @0x85aa8`）读 `this+0xd4`/`this+0xf0`/
`this+0x200`，是播放器调试路径；解码器只可能在一个可选路径里调用。
用返回 0 的 stub 即可（不 deref `this`）。

### 3.3 shim 实现

`device/lenovo/b8000/media/omxshim.cpp`（已加进 `Android.bp`，
模块 `libb8000_omxshim`）：

- 旧 `GraphicBufferMapper::lock` → 转发 8.1 的 `j` 版本；
- `AwesomePlayer::mtk_omx_get_current_time` → `*out = 0`。

用 `patchelf --add-needed libb8000_omxshim.so libMtkOmxVdec.so`
把 shim 放进 component 自己的 linker group。音频 HAL 已经用过同样的
套路（`libb8000_audio_compat`）。

---

## 4. 组件能力（字符串/导出确认）

`libMtkOmxVdec.so` 支持：

- `OMX.google.android.index.enableAndroidNativeBuffers`
- `OMX.google.android.index.useAndroidNativeBuffer`
- `OMX.google.android.index.getAndroidNativeBufferUsage`
- `OMX.google.android.index.prepareForAdaptivePlayback`
- `mStoreMetaDataInBuffers`
- `libion`（`ion_open/import/share/mmap`）
- `GraphicBufferExtra` / `gralloc_extra_*`（自带实现，调 vendor gralloc）
- `libm4u`（`eVideoAllocMVA` / `MTKM4UDrv`）
- `libbwc`（带宽压缩）

所以 8.1 的 `ACodec` 用 Android native buffer 输出、metadata 输入这条
标准路径是能对上的。

---

## 5. 8.1 侧接入点

1. **OMX plugin**：8.1 `OMXMaster::addVendorPlugin()` 会
   `dlopen("libstagefrighthw.so")`，和 4.4 ABI 完全一致，直接放
   `/system/lib` 即可。
2. **mediacodec 服务**：`persist.media.treble_omx=false` 已设，走 legacy
   `media.codec` binder；服务 rc 是
   `user mediacodec / group camera drmrpc mediadrm`。
3. **ld.config**：本机是 legacy（pre-O）变体，没有 sphal namespace，
   vendor 服务可以 dlopen `/system/lib` 的 4.4 blob。
4. **media_codecs.xml**：加一条
   `OMX.MTK.VIDEO.DECODER.AVC`（4.4 的 quirk `wants-NAL-fragments`
   8.1 不认，先不加）。
5. **mtk_omx_core.cfg**：只需要列出要用的组件；第一版只放 AVC。
6. **节点权限**：
   - `/dev/Vcodec`：init rc `mknod c 160 0` + `chmod 0660` +
     `chown system media`（或 0666 做首测）；
   - `/dev/M4U_device`：ueventd 规则（major 188，`class_create` 自动建节点）。

---

## 6. 首测方案（不碰 /system）

把 4.4 libs + shim + 测试程序放到 `/data/local/tmp/omxstage/`：

- `libMtkOmxCore.so` 里的 cfg 路径用等长字符串补丁改成
  `/data/local/tmp/omx.cfg`（原串 28 字节，新串 23 字节 + 5 个 NUL）；
- `libMtkOmxVdec.so` 已 `patchelf --add-needed libb8000_omxshim.so`；
- `b8000-omxtest`（本轮新增，`device/lenovo/b8000/media/omxtest.cpp`）
  直接 `dlopen` plugin、枚举组件、`makeComponentInstance`。

运行（需要先补节点）：

```sh
adb shell su 0 mknod /dev/Vcodec c 160 0
adb shell su 0 chmod 0666 /dev/Vcodec
adb shell su 0 chmod 0666 /dev/M4U_device 2>/dev/null || true
adb shell su 0 sh -c 'LD_LIBRARY_PATH=/data/local/tmp/omxstage \
    /data/local/tmp/omxstage/b8000-omxtest \
    /data/local/tmp/omxstage/libstagefrighthw.so'
```

期望输出：

```
dlopen(...libstagefrighthw.so) ok
createOMXPlugin found
  component[0] = OMX.MTK.VIDEO.DECODER.AVC
enumerate end: 0x80001005 after 1 component(s)   # OMX_ErrorNoMore
makeComponentInstance(OMX.MTK.VIDEO.DECODER.AVC) -> 0x00000000 comp=0x...
```

然后才是完整 MediaCodec 测试（TWRP 把 libs/cfg/media_codecs.xml 放进
`/system`，重启 mediacodec，`b8000-codeclist` + 720p/1080p 播放）。

测试素材（本机 GStreamer 生成，H.264 Constrained Baseline 4:2:0）：

- `test720.mp4`：1280x720@30，10 s，约 3.7 MB
- `test1080.mp4`：1920x1080@30，5 s，约 3.8 MB
- 另从 4.4 原厂 system 提了 `gen30.mp4`（64x64 High，20 s），用于
  最小化验证。

---

## 7. 本轮 staging 产物 md5

```
af27eaad7de16179efad3c3cad246fcf  b8000-omxtest
8a69344ee991c1b1a675e19622d30780  libb8000_omxshim.so
59c9dda1fee2b9e67f194821581ba751  libMtkOmxCore.so   (cfg 路径已补丁)
bc3b40d93485f46cea477d0cfb838247  libMtkOmxVdec.so   (已 add-needed shim)
a5cc1bdeea151ef7509296af87e8aa95  libstagefrighthw.so
e440b2d33889a7e0f3bfbb6abe532083  libvcodecdrv.so
d43a5504b68877a23906aa0a62318878  libvcodec_oal.so
a93c5d4ee4ea6f32a04213ec86fe70b5  libvcodec_utility.so
1b59da3ffd1da4c681fddfac03539620  libmmprofile.so
6c6e524acf7fc53952c7cd01a270e5db  libmp4enc_xa.ca7.so
a209e4fbcc855f7f053d6841e11fb44f  libsched.so
```

---

## 8. 风险 / 待验证

1. `libMtkOmxVdec` 在 8.1 `libstagefright` 上运行时，`Vector`/`String8`/
   `Singleton` 的对象布局是否完全兼容（符号都能解析，布局要靠实测）。
2. 8.1 `ACodec` 对 4.4 OMX component 的 profile/level/参数顺序兼容性；
   如果 MediaCodec 路径失败，先用 `b8000-omxtest` + 手写
   `EmptyThisBuffer/FillThisBuffer` 验证组件本身。
3. `/dev/M4U_device` 的权限与 SELinux 标签；
4. `gralloc_extra_getMVA` 在本内核上是否可用（GPU 时代曾出现
   `getMVA failed`，但那是 MTK HWC 的路径，VCODEC 走 ioctl + ion fd，
   不一定同源）。
5. 1080p 的带宽/时钟（BWC 是否生效）。

---

## 9. 2026-11-20 上机进展（记录，非最终方案）

### 9.1 4.4 OMX 栈在 8.1 上加载成功

- 4.4 `libstagefrighthw.so` → `libMtkOmxCore.so` → `libMtkOmxVdec.so`
  全部 dlopen 成功；
- `/system/etc/mtk_omx_core.cfg` 解析出
  `OMX.MTK.VIDEO.DECODER.AVC`；
- `b8000-codeclist` 已能看到该 codec；
- `makeComponentInstance` 返回 0，Vdec 线程/OMX core 正常。

### 9.2 `/dev/devmap` 是 864x480 限制的根因

`libvcodecdrv` 的 `eVDecDrvQueryCapability(VIDEO_FORMAT)`：

- 打开 `/dev/devmap`（devinfo，major 196），ioctl `0x80046401`；
- 节点不存在时 fallback 到 **864x480**；
- 补上 `mknod /dev/devmap c 196 0` 后，1280x720 被接受。

内核里 `devinfo.c` 的 `DEV_NAME="devmap"`、`MAJOR_DEV_NUM=196`，
stock 4.4 `init.rc` 也是 `mknod /dev/devmap c 196 0; chmod 0440; chown root system`。

### 9.3 输出色彩格式：0x7F000001 → YV12

4.4 组件报告 `OMX_COLOR_Format` = `0x7F000001`（MTK 私有 YUV420 planar）。
8.1 `ACodec` 直接把它传给 `native_window_set_buffers_format`，
MTK gralloc 返回 `-EINVAL`。

`b8000-gralloctest` 实测（1280x720）：

| format | usage 0x2900/0x900/0xb00/0x133/0x33 |
|---|---|
| `0x7F000001` | 全部 `-EINVAL` |
| `0x32315659` YV12 | 全部成功，stride 1280 |
| `0x23` YCbCr_420_888 | 全部成功 |
| `0x11` NV21 | 全部 `-EINVAL` |

在 `SurfaceUtils.cpp` 加映射 `0x7F000001 → HAL_PIXEL_FORMAT_YV12` 后，
gralloc 分配成功，进入 OMX buffer 注册。

### 9.4 当前卡点：`OMX useBuffer` 返回 -9

```
B8000 useBuffer gb=... handle=... numFds=1 fd0=14
B8000 useBuffer -> -9
registering GraphicBuffer 0 with OMX IL component failed: -9
Failed to allocate buffers after transitioning to IDLE state (error 0xfffffff7)
```

`-9 = -EBADF`，不是 OMX 错误码。

---

## 10. -9 的静态分析（未闭环，下一步）

### 10.1 已经排除

1. **组件自身不返回 -9**
   - `libMtkOmxVdec.so` / `libMtkOmxCore.so` / `libstagefrighthw.so` 里
     没有任何 `0xfffffff7` 常量；
   - `UseBuffer` 的失败返回是 OMX 错误：
     - `0x80001005` BadParameter（`eVideoAllocMVA` 失败）
     - `0x80001018` PortUnpopulated
     - `0x8000101b` BadPortIndex
   - 4.4 `SetParameter` 的 `useAndroidNativeBuffer` 分支同样返回
     `0x80001001/0x80001005`。
2. **8.1 `OMXNodeInstance` 不会返回 -9**
   - `useBuffer`/`useBuffer_l`/`useGraphicBuffer_l`/
     `useGraphicBuffer2_l` 的所有错误都经过 `StatusFromOMXError`，
     得到 `BAD_VALUE/NO_MEMORY/INVALID_OPERATION/UNKNOWN_ERROR`；
   - 没有 `-EBADF` 分支。
3. **本地 YV12 buffer 的 fd 是好的**
   - `b8000-gralloctest`：`numFds=1 fd0=10`，
     `fcntl(10,F_GETFD)=1`，`dup(10)=11`；
   - `b8000-extratest` 调 4.4 `GraphicBufferExtra::getIonFd`
     对 YV12 返回 `0 idx=0 fd=1`。

### 10.2 剩下的唯一 -9 来源

客户端 `ACodec` 调用的是
`BpOMXNode::useBuffer`：

```
status_t err = omxBuf.writeToParcel(&data);
if (err != OK) return err;          // <-- 可能是 -EBADF
remote()->transact(USE_BUFFER, data, &reply);
err = reply.readInt32();
```

`OMXBuffer::writeToParcel` 的 `kBufferTypeANWBuffer` 分支：

```
parcel->write(*mGraphicBuffer);     // GraphicBuffer::flatten
```

`Parcel::write(Flattenable)` 对每个 fd 调
`writeDupFileDescriptor()`：

```
int dupFd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
if (dupFd < 0) return -errno;       // <-- 唯一的 -EBADF 计算点
```

也就是说：**-9 最可能是要传给 OMX 服务的那块 Surface buffer，
它的 handle->data[0] 在 `useBuffer` 时刻已经不是一个可 dup 的 fd**，
或者 binder 事务在 fd 展开时失败。

### 10.3 为什么 fd 会失效（两个候选）

1. **Surface/BufferQueue 的 buffer 与本地 `GraphicBuffer` 不同**
   - ACodec 的 buffer 来自 `mNativeWindow->dequeueBuffer()`，
     不是 `b8000-gralloctest` 里 `new GraphicBuffer()` 的 buffer；
   - `dequeueBuffer` 返回的 `ANativeWindowBuffer::handle` 可能是
     BufferQueue 的 slot handle（fd 由 BufferQueue 管理），
     在 `useBuffer` 前被 close/回收；
   - 日志里 `fd0=14` 只是**读到的字段**，没有验证
     `fcntl(14,F_GETFD)`。
2. **handle 布局/所有权问题**
   - MTK `private_handle_t` 的 `fd` 在 `native_handle->data[0]`；
   - 如果 ACodec 拿到的是 **gralloc.default** 或 **HIDL mapper**
     包装出来的 handle，`data[0]` 可能不是可 dup 的 fd。

### 10.4 下一步（全部离线/本地，不上机）

1. **静态核对 Surface 路径**
   - `Surface::dequeueBuffer` → `GraphicBuffer::getSelf()` →
     `ANativeWindowBuffer::handle` 的所有权；
   - `BufferQueueProducer::dequeueBuffer` 在 client 进程的 allocator
     路径（是否始终走 b8000 gralloc0）；
   - `GraphicBuffer::flatten` / `Parcel::write` 对 `numFds` 的处理。
2. **写一个本地单元测试（先不跑）**
   - 用 `SurfaceComposerClient` 创建一个 Surface；
   - `dequeueBuffer` 后立即 `fcntl(fd,F_GETFD)` + `dup(fd)` +
     `Parcel::write(GraphicBuffer)`；
   - 与 `new GraphicBuffer()` 的结果对比。
3. **服务侧探针（等 2 有结论后再上机）**
   - 在 `OMXNodeInstance::useBuffer` 打印
     `mBufferType/mPortMode` 和 `useGraphicBuffer_l` 的返回；
   - 在 `BpOMXNode::useBuffer` 打印
     `writeToParcel` 的返回和 `handle->data[0]` 的 `fcntl` 结果。

> **当前不继续上机测试**，直到 10.4 的 1/2 给出 fd 失效的确切原因。

### 10.5 新增的本地探针（已编译，未上机运行）

`device/lenovo/b8000/media/surfacetest.cpp`，模块 `b8000-surfacetest`：

- `SurfaceComposerClient` 创建 1280x720 Surface；
- 设置 `YV12` + `usage=0x2900`（与 ACodec 视频输出一致）；
- `ANativeWindow_dequeueBuffer()`；
- 打印 `handle->numFds/numInts/data[0]`；
- 对 `data[0]` 做 `fcntl(F_GETFD)` / `dup()`；
- 调 `Parcel::write(*GraphicBuffer)`，直接复现
  `BpOMXNode::useBuffer` 的 fd 展开路径。

构建：

```
m b8000-surfacetest
# out/target/product/b8000/system/bin/b8000-surfacetest
```

> 这个探针就是 §10.4 第 2 步，**目前只编译，没有推到设备运行**。
> 等确认要下结论时再执行一次即可区分「Surface buffer fd 失效」还是
> 「Parcel/ binder 层」。

### 10.6 探针结果（2026-11-20，已确认）

`b8000-surfacetest` 实测：

```
api_connect -> 0
dequeueBuffer -> 0 anb=0xb3a99148
gb=0xb3a99140 handle=0xb3b2f560 numFds=1 numInts=19 fd0=11
fcntl(F_GETFD)=-1 errno=9
dup=-1
Parcel::write(GraphicBuffer) -> -9
```

对照：直接 `new GraphicBuffer(1280,720,YV12,0x2900)`：

```
handle=... numFds=1 fd0=10
fcntl(10,F_GETFD)=1
dup(10)=11
```

**结论：`-9` 已定案。** 不是 OMX 组件、不是 OMX core、不是
`OMXNodeInstance`，而是 **BufferQueue 分配的 Surface buffer**：

- `handle->numFds=1`、`data[0]=11`；
- 但这个 `11` 在客户端进程里 **不是有效的 Linux fd**
  （`fcntl` 返回 `EBADF`）；
- `Parcel::write(GraphicBuffer)` 在 `writeDupFileDescriptor(11)` 处
  返回 `-EBADF`；
- `BpOMXNode::useBuffer` 原样把这个 `-9` 返回给 `ACodec`。

同一个 MTK gralloc 模块、同样的 YV12 + usage 0x2900，
`new GraphicBuffer()` 直接分配的 buffer fd 正常；只有
**BufferQueue/Surface 路径**拿到的 handle fd 无效。问题范围因此从
OMX/代码编解码缩小到 **BufferQueue 的 Surface buffer 分配/传递**。

### 10.7 根因与修复（2026-11-20）

根因不在 SurfaceFlinger/BufferQueue，而在我们自己的
`GraphicBufferMapper::importBuffer()` 补丁：

```cpp
// 旧代码：克隆 handle，但不 dup fd
memcpy(clone, rawHandle, hbytes);
*outHandle = clone;
```

而 `GraphicBuffer::unflatten()` 在 import 之后会：

```cpp
native_handle_close(handle);           // 关闭 binder 传来的原始 fd
native_handle_delete(handle);
handle = importedHandle;               // 克隆里的 fd 数字已失效
```

所以 Surface buffer 的 `handle->data[0]` 只是一个**已被关闭的 fd 编号**：
`fcntl()` 返回 `EBADF`，`Parcel::write()` 在
`writeDupFileDescriptor()` 处返回 `-EBADF`（即 `-9`）。

直接 `new GraphicBuffer()` 不经过 `unflatten()`，fd 一直有效，
所以之前 `b8000-gralloctest` 看不到问题。

修复（`frameworks/native/libs/ui/GraphicBufferMapper.cpp`）：

- `importBuffer()` 改用 `native_handle_clone()`，fd 会被 `dup`；
- `freeBuffer()` 对克隆执行 `native_handle_close()` + `native_handle_delete()`，
  与 dup 平衡，不会泄漏 fd。

验证（仅把 `libui.so` 放 `/data/local/tmp`，用 `LD_LIBRARY_PATH` 跑，
未改 system）：

```
dequeueBuffer -> 0 anb=...
handle=... numFds=1 numInts=19 fd0=12
fcntl(F_GETFD)=0 errno=2 dup=5
Parcel::write(GraphicBuffer) -> 0
```

下一步（未做）：
- 用 TWRP 把修好的 `libui.so` 部署到 `/system/lib`（app 进程与
  mediaserver 都需要）；
- 重新跑 H.264 硬解 720p/1080p。

---

## 11. 2026-11-20 硬解打通（720p / 1080p）

### 11.1 fd 修复之后暴露的第二个问题：v2 native buffer

`-9` 消失后，`OMX_UseBuffer` 返回 `-22`：

```
ACodec: B8000 useBuffer gb=... fd0=15
MtkOmxVdec: UB port (0x0), idx[9] ... mInputUseION(0)
M4U_L: ioctl MTK_M4U_T_ALLOC_MVA fail! 14, Bad address
MtkOmxVdec: [ERROR][M4U][eVideoAllocMVA] LINE : 11485
OMXNodeInstance: useBuffer(... Output:1 1413120@0xb5707f60) ERROR: BadParameter
```

原因：

- 8.1 `OMXNodeInstance::useGraphicBuffer_l()` 先探测
  `OMX.google.android.index.useAndroidNativeBuffer2`；
- 4.4 MTK 组件对这个名字也返回成功；
- v2 的约定是“`pBuffer` 就是 `native_handle_t*`”，
  但 `MtkOmxVdec::UseBuffer()` 把 `pBuffer` 直接当作**用户态 VA**
  传给 `eVideoAllocMVA()`；
- `m4u_alloc_mva()` 里 `m4u_fill_pagetable()` → `m4u_get_pages()` 对
  这个指针做 `get_user_pages()`，越过 handle 后进入未映射区，返回
  `EFAULT(14)`，组件最终返回 `OMX_ErrorBadParameter`。

4.4 的 OMX 服务没有 v2，只有 v1（`useAndroidNativeBuffer`）：
组件自己 `ion_import` + `ion_mmap`，把映射后的 VA 存进 header，
所以 `MtkOmxVdec` 拿到的 `pBuffer` 是有效 VA。

修复（`OMXNodeInstance.cpp`）：对 MTK 组件跳过 v2，强制走 v1。

验证（`b8000-v1test`，只创建组件 + 一个 Surface buffer）：

```
GetExtensionIndex(enable) -> 0
SetParameter(enable) -> 0
GetExtensionIndex(use v1) -> 0
SetParameter(use v1) -> 0 header=... pBuffer=0xb27ad000 nAllocLen=1382400
```

### 11.2 第三个问题：输出 buffer 数 21 vs 5

v1 之后所有输出 buffer 都注册成功：

```
buffer_handle_t(...), ionFd(0x30)
pBuffer(0xb151c000), ion_buf_handle(1), mIsClientLocally(1)
UB port (0x1), idx[0] ... mOutputUseION(1)
ACodec: B8000 useBuffer -> 0
```

但只注册了 5 个，随后 `Loaded -> Idle` 永远不完成
（组件命令线程卡在 `MtkOmxVdec::HandleStateSet`）。

静态反汇编 `MtkOmxVdec::SetParameter`（端口定义）发现 4.4 组件：

```
MaxDPBNumber = min(16, 0x4380000 / (w*h*3/2))
[this+0x1f4] = MaxDPBNumber + 5      // 720p -> 21
```

即组件**忽略** app 传来的 `nBufferCountActual`，坚持等 21 个输出
buffer 才 `sem_post(mOutPortAllocDoneSem)`。

8.1 的 `configureOutputBuffersFromNativeWindow()` 用
`nBufferCountMin + minUndequeued + extra` 算成 5；4.4 的 ACodec
用的是组件自报的 `nBufferCountActual`。两者语义不一致导致死锁。

修复（`ACodec.cpp`）：把组件的 `nBufferCountActual` 当作下界。

### 11.3 第四个问题：nAllocLen 小于实际 slice

之后每帧都报：

```
onFillBufferDone(... 0 [1382400@0xb... (0..+1413120) ...]) ERROR: BadParameter
```

- 组件用 GraphicBuffer 的**名义高度** 720 算 `nAllocLen = 1382400`；
- 它按 32 行对齐的 slice 736 填充，`nFilledLen = 1413120`；
- MTK gralloc 的 ion 分配本身按 32 行对齐（736），所以内存够，
  只是 header 的 `nAllocLen` 元数据偏小，8.1 的
  `nOffset + nFilledLen > nAllocLen` 检查因此每帧报错。

修复（`OMXNodeInstance.cpp`，仅 MTK v1 路径）：把 header 的
`nAllocLen` 提升到端口 `nBufferSize`（组件算出的 PicSize）。

### 11.4 最终结果

系统内（不是 `LD_LIBRARY_PATH`）跑：

```
B8000_CODEC=OMX.MTK.VIDEO.DECODER.AVC ./codec -v -S <file>
```

| 分辨率 | 帧数 | 速度 | onFillBufferDone 错误 |
|---|---|---|---|
| 1280x720 | 151 | 110.8 fps | 0 |
| 1920x1080 | 151 | 68.9 fps | 0 |

> 这里是**还没接显示/de-tile**时的纯解码速度；最终带 UFO->YV12
> de-tile 和 GPU 合成的数字见 §12.7（720p 69~80 fps、1080p 34~38 fps）。

`M4U` / `eVideoAllocMVA` 错误均为 0。

### 11.5 本轮改动清单（未 commit）

- `frameworks/native/libs/ui/GraphicBufferMapper.cpp`
  - `importBuffer()` 用 `native_handle_clone()` dup fd；
  - `freeBuffer()` 对 clone 做 `native_handle_close/delete`。
- `frameworks/av/media/libstagefright/omx/OMXNodeInstance.cpp`
  - MTK 组件跳过 `useAndroidNativeBuffer2`，走 v1；
  - v1 成功后把 `header->nAllocLen` 对齐到端口 `nBufferSize`。
- `frameworks/av/media/libstagefright/ACodec.cpp`
  - 输出 buffer 数使用 `max(组件 nBufferCountActual, min+extra)`。
- `device/lenovo/b8000/rootdir/b8000-media.rc`
  - `on post-fs-data` 里创建 `/dev/Vcodec`、`/dev/devmap`。
- 新增探针：`b8000-surfacetest`、`b8000-v1test`。

部署记录：

- `/system/lib/libui.so` → `8299fc483a4349d456ac06ec76b9ac7b`
- `/system/lib/libstagefright_omx.so` → `9b4f29c24b51a038488d61a3927511d1`
- `/system/lib/libstagefright.so` → `fe72964436e2426cc5c5ed8505b6cb30`
- 备份：`b8000-work/backup/libui.stock.so`、
  `libstagefright_omx.stock.so`、`libstagefright.current.so`

---

## 12. 2026-11-20 UFO 输出布局与 ACodec de-tile（最终方案）

### 12.1 为什么还需要 de-tile

4.4 MTK VDEC 的 `OMX_COLOR_Format` 是 `0x7F000001`。它并不是普通的
YUV420 planar，而是 MTK 的 **UFO（Universal Format Organization）tile**
布局。4.4 原厂显示路径由 MTK HWC/OVL 直接扫描 UFO；本移植的 HWC 是
软件 2D（`B8000 HWC1 (software 2D)`），所有层走 GPU 合成，所以必须
在 `queueBuffer` 之前转成线性 YV12。

尝试过让组件输出 `OMX_COLOR_FormatYUV420Planar (0x13)`：

- 组件接受 `SetParameter(PortDefinition)` 和
  `SetParameter(VideoPortFormat)`，`GetParameter` 也回 0x13；
- 但硬件仍然输出 UFO（`Y` 按 16x32、chroma 按 8x16 交织）；
- 而且 ACodec 会报 `BAD CODEC: Output format changed unexpectedly`。

所以最终保留组件的 `0x7F000001`，只在 ACodec 里做 de-tile。

### 12.2 实测布局（1280x720，slice=736）

从 media.codec 的映射里抓完整 1413120 字节，离线比对 GStreamer 解码的
参考帧：

| 平面 | 布局 | 尺寸 | 偏移 |
|---|---|---|---|
| Y | 16x32 tile，行优先 | 1280x736 | 0 |
| UV | 8x16 tile，U/V 交织（U 在前） | 640x368 | 942080 (=stride*slice) |

用上述布局重组后与参考帧比较：

```
Y MAD 0.0
U MAD 0.0
V MAD 0.0
```

（1080p 同理：1920x1088，UV 偏移 1920*1088。）

解码器只写 `height/2` 向下对齐到 16 的 chroma 行：720p 只写 352 行，
1080p 只写 528 行；底部缺失的 chroma 用最后一行复制，避免绿边。

### 12.3 Surface buffer 高度必须是 slice 高度

最初 Surface buffer 仍按 `nFrameHeight`（720）分配。app 侧
`GraphicBuffer::lock()` 的映射只有 1,384,448 字节，而解码器的 chroma
要到 1,413,120（`stride*slice*1.5`）；前两帧可能踩到相邻映射，第三帧
就 SIGSEGV。

修法：MTK 组件把 native window 高度设为 `nSliceHeight`（720 -> 736，
1080 -> 1088），gralloc/ion 分配 1,413,120/3,133,440 字节，lock 映射
完整覆盖。显示 crop 仍是 `nFrameHeight`（720/1080），多余的行被裁掉。

### 12.4 性能：cached 软件映射

直接对 ion（uncached）做 16 字节 tile 读非常慢：

- 720p：~69 fps
- 1080p：~8.6 fps

在 `ACodec` 的 Surface usage 里给 MTK 加
`GRALLOC_USAGE_SW_READ_OFTEN | SW_WRITE_OFTEN`（usage `0x2900 -> 0x2933`），
让 MTK gralloc 分配可缓存 buffer；vendor lock/unlock 负责 decoder M4U
写入后的 cache invalidate 和 CPU 写回后的 flush。最终：

- 720p：**79.9 fps**
- 1080p：**37.0 fps**

de-tile 实现（`ACodec.cpp`）：先 `memcpy` 整块源到 cached scratch，
在 scratch 上 de-tile，再整块 `memcpy` 回 Surface buffer。逐 tile 直接
读写 uncached ion 会慢一个数量级。

### 12.5 显示验证

- `codec -S` 720p/1080p：151 帧，Y/U/V 与参考帧 MAD=0；
- Gallery `MovieActivity` 播放 `test720s.mp4` / `test1080.mp4`：
  SMPTE 彩条锐利、颜色正确、无绿边、无横向条纹；
- `/sdcard/Movies/274401174-1-208.mp4`（1920x1080，63 MB）：
  MTK 解码，单帧 9~16 ms；画面中的方块是低码率源本身的压缩伪影，
  几何/颜色正确。

### 12.6 本轮最终改动

- `frameworks/av/media/libstagefright/ACodec.cpp`
  - MTK 输出 buffer 数取 `max(组件 nBufferCountActual, min+extra)`；
  - MTK native window 高度用 `nSliceHeight`；
  - MTK Surface usage 加 `0x33`（cached SW 映射）；
  - `onOutputBufferDrained()` 里做 UFO -> YV12 de-tile；
    `B8000_NO_DETILE=1` 可关闭，`B8000_DUMP_YUV=<path>` 可 dump 一帧。
- `frameworks/av/media/libstagefright/omx/OMXNodeInstance.cpp`
  - MTK 跳过 `useAndroidNativeBuffer2`，走 v1（组件自己 import ion）；
  - v1 成功后把 `header->nAllocLen` 提到端口 `nBufferSize`（slice 对齐）。
- `frameworks/native/libs/ui/GraphicBufferMapper.cpp`
  - `importBuffer()` 用 `native_handle_clone()` dup fd；
  - `freeBuffer()` 关闭 clone 的 fd。
- `frameworks/av/media/libstagefright/SurfaceUtils.cpp`
  - `0x7F000001` / `0x13` -> `HAL_PIXEL_FORMAT_YV12`。
- `device/lenovo/b8000/audio/media_codecs.xml`
  - MTK AVC 条目放在 google include 之前（否则 NuPlayer 仍选软解）。
- `device/lenovo/b8000/rootdir/b8000-media.rc`
  - 8.1 init 没有 `mknod` 内建命令，改用 oneshot service
    `b8000-devnodes`（`sh -c "mknod ...; chmod ..."`），在
    `post-fs-data` 启动；部署到 `/system/etc/init/`，重启后
    `/dev/Vcodec`、`/dev/devmap` 自动出现。

部署的 system 库：

```
640763c95c3f366e5ffcd72a69b67ad1  /system/lib/libstagefright.so
9b4f29c24b51a038488d61a3927511d1  /system/lib/libstagefright_omx.so
8299fc483a4349d456ac06ec76b9ac7b  /system/lib/libui.so
```

备份：`b8000-work/backup/libstagefright.fe72.so`、
`libstagefright_omx.stock.so`、`libui.stock.so`。

### 12.7 最终部署 / 复验（2026-11-21）

`/system` 最终状态：

```
640763c95c3f366e5ffcd72a69b67ad1  /system/lib/libstagefright.so
9b4f29c24b51a038488d61a3927511d1  /system/lib/libstagefright_omx.so
8299fc483a4349d456ac06ec76b9ac7b  /system/lib/libui.so
6317faaf653a788dafa315fef847ceae  /system/etc/init/b8000-media.rc
8715f6044cb763c1853713801d7bb1a2  /system/etc/media_codecs.xml
```

重启后（节点由 init 自动创建，`init.svc.b8000-devnodes=stopped`）：

```
crw-rw-rw- /dev/Vcodec 160,0
crw-rw-rw- /dev/devmap 196,0
init.svc.mediacodec = running
```

系统库下 `codec -S`（无 LD_LIBRARY_PATH）：

| 分辨率 | 帧数 | 速度 |
|---|---|---|
| 1280x720 | 151 | 68.9 ~ 79.8 fps |
| 1920x1080 | 151 | 34.0 ~ 37.8 fps |

Gallery `MovieActivity` 播放 720p/1080p 均正常；`onFillBufferDone`
错误 0。实际 1080p 影片（63 MB）单帧解码 9~16 ms。

### 12.8 已知限制

- `media_codecs.xml` 把 MTK AVC 放在最前，所有 H.264 都会优先走硬解；
  10-bit/4K 等 MTK 不支持的流需要播放器自行回退到
  `OMX.google.h264.decoder`（框架不会自动换 codec）。
- 1080p de-tile 后约 34~38 fps，余量不大；UI 同时高负载时可能掉帧。
- UFO 布局/缓存行为依赖 MTK 4.4 VDEC + MTK gralloc；换内核/gralloc
  需要重新核对。

## 13. 2026-11-22 花屏/色块：原地 de-tile 与 DPB 冲突（已修复）

> 本节修正 §12 的设计缺陷。§12 的 UFO 布局、de-tile 算法、性能记录仍然
> 有效；被推翻的是「在 Surface buffer 上原地 de-tile」这一步。

### 13.1 现象

| 场景 | 720p | 1080p |
|---|---|---|
| Gallery 拖动进度条 / seek 后首帧 | 有彩色块，较轻 | 彩色块更重 |
| Moonlight 串流 | 花屏（首帧正常） | 花屏（首帧正常） |

### 13.2 根因

4.4 MTK VDEC 把 `useBuffer` 注册的输出 buffer **同时当作参考帧（DPB）**。
4.4 原厂显示路径（MTK HWC/OVL）只读这块 UFO buffer，从不改写，所以硬件
设计上没有考虑「解码中途 buffer 内容被改」。

在 `onOutputBufferDrained` 里原地 de-tile = 把参考帧改写成线性 YV12：

- IDR 帧不参考其它帧 → 第一帧正常；
- 后续 P/B 帧参考到已被改写的 buffer → 彩色宏块；
- Gallery seek 后到下一个 IDR 之间帧数少，只闪一下；
- Moonlight 是长 GOP 连续 P 帧，持续花屏。

`fillBuffer()` 里「归还前恢复 UFO」只能覆盖预填充，无法覆盖解码器内部
其它 DPB slot（诊断日志 `B8000 restore found=0` 已证明），所以不可能靠
时机补丁修好。

### 13.3 修复：输出端口解耦（ByteBuffer + SoftwareRenderer）

让组件的输出 buffer 永远保持 UFO，显示用另一块 buffer：

1. `ACodec.cpp`
   - `setupVideoDecoder()` 的 `setSupportedOutputFormat()` 接受 MTK 私有
     格式 `0x7F000001`。之前 ByteBuffer 模式在这里返回 `-ENODATA(-61)`，
     所以这条路从未通过。
   - MTK AVC + Surface 时强制 `usingSwRenderer`：输出端口切
     `kPortModePresetByteBuffer`，组件用 `OMX_AllocateBuffer` 分配自己的
     ION buffer，Surface buffer 不再交给组件。
2. `SoftwareRenderer.cpp/.h`
   - 新增 `0x7F000001`（UFO）分支：`resetFormatIfChanged()` 按 YV12
     配置 surface，`render()` 把 UFO de-tile 后**直接写进 lock 到的
     Surface buffer**。
   - 组件 buffer 只被读，永不改写 → DPB 安全。
3. ACodec 里旧的原地 de-tile 代码保留，但 ByteBuffer 模式下
   `info->mGraphicBuffer == NULL`，不会命中。

### 13.4 UFO 布局精确化（实测 MAD=0）

用 `codec -v`（不带 `-S`，ByteBuffer 输出）dump 组件输出，与
`OMX.google.h264.decoder` 解出的参考帧逐平面比较：

| 平面 | 布局 | 结果 |
|---|---|---|
| Y | 16x32 tile，行优先 | MAD 0.000 |
| UV | 8x16 tile，**像素级 UV 交织**（u,v,u,v…） | U/V MAD 0.000 |

UV 平面在 `stride * slice` 处，每个 8x16 tile 256 字节。§12.2 写的
「U/V 交织（U 在前）」有歧义，实际是**每个像素的 u、v 相邻**。

### 13.5 性能（1080p）

`codec -v -S -R`（真正走 render/de-tile）：

| 版本 | 渲染路径 |
|---|---|
| 最初 sw-renderer（整帧中转 + 标量） | ~30 fps |
| 3 趟 + NEON | 32 fps |
| **最终：直接读 codec buffer + 行序写 + prefetch** | **43.5 fps** |

最终实现要点：

- **不再整帧中转**：de-tile 直接读 codec buffer（映射足够快），省掉
  3.1MB 读 + 3.1MB 写（约 5.7ms）。
- 输出按行连续写（Surface 是 uncached，连续写才能被写合并）。
- 跨 512 字节读用 `__builtin_prefetch` 预取。
- 色度用 NEON `vld2_u8` 一次解交织 8 个像素。

试过并否决：

- 4 线程并行 de-tile：16.8ms（单线程 13.8ms），访存受限，线程只增加
  竞争。
- 按 tile 行流式 + 小 staging：24ms，34 段 uncached memcpy 太慢。
- 直接写 `lin` 再整帧 memcpy 到 Surface：多 5ms。

720p 渲染路径 52.8 fps（受 vsync 上限）。

### 13.6 VLC 1080p 卡顿：不是解码器问题

VLC 日志：

```
E/VLC-std: [h264 @ 0xac355200] number of reference frames (0+7) exceeds max (6; ...)
W/VLC    : libvlc decoder: More than 11 late frames, dropping frame
```

`[h264 @ ...]` 是 libavcodec **软解**，VLC 进程 CPU 268%，logcat 里没有任何
`OMX.MTK`。原因是 MTK 组件的能力声明不满足 VLC 的硬解条件：

- 只广告私有格式 `0x7F000001`，没有 `COLOR_FormatSurface(0x7F000789)`；
- 没有实现 `OMX_IndexParamVideoProfileLevelQuerySupported`，profile 列表为空。

修复在 `ACodec::queryCapabilities()`，只影响能力声明，不改数据路径：

```cpp
if (!isEncoder && !strcmp(name, "OMX.MTK.VIDEO.DECODER.AVC")) {
    caps->addColorFormat(0x7F000789 /* COLOR_FormatSurface */);
    // Baseline / Main / High @ level 4.0 / 4.1 / 4.2
}
```

验证：`b8000-capsprobe` 输出

```
color-formats: 0x7f000001 0x7f000789
profile-levels: 1/2048 1/4096 1/8192 2/2048 2/4096 2/8192 8/2048 8/4096 8/8192
```

VLC 随后走 `OMX.MTK.VIDEO.DECODER.AVC`：25~45 秒零 `too late`、零
libavcodec 日志，CPU 268% → 50%。

### 13.7 部署与验证（2026-11-22）

```
13a6ec10560db1c69aed7652b9b3cbbe  /system/lib/libstagefright.so
```

| 项目 | 结果 |
|---|---|
| Gallery 1080p 连续 seek | 干净（多轮截图无彩色块） |
| Gallery 720p / 1080p 显示 | 正确 |
| `codec -S -R` 1080p | 43.5 fps |
| VLC 1080p（硬解） | 25~45 秒 0 丢帧 |
| Moonlight 串流 | 正常（用户实测） |

### 13.8 已知限制

- 1080p de-tile 约 11ms；30fps 片源有余量，60fps 片源不够。
- de-tile 是纯 CPU 的块置换，UFO 布局依赖 MTK 4.4 VDEC；换内核/gralloc
  要重新核对。
- 能力声明是补出来的：组件实际能解的 profile/level 以 1080p 为准。

## 14. 2026-12-07 全量镜像后硬解「消失」：shim 只挂了 Vdec（已修复）

### 14.1 现象

全量 `m systemimage` 出镜像并整盘刷入后，硬解完全不可用：

- `b8000-omxtest`：`enumerate end: 0x80001001`（`OMX_ErrorUndefined`），
  枚举 0 个组件；
- `logcat`：`dlopen failed: cannot locate symbol "ifc_set_throttle"
  referenced by "/system/lib/libbwc.so"`；
- 表现是「VLC 里所有 H.264 都走软解」，但 `media.codec` 服务本身正常。

### 14.2 根因

`libstagefrighthw.so` 的 `createOMXPlugin` 会 `dlopen("libMtkOmxCore.so")`。
`libMtkOmxCore.so` 的依赖链是：

```
libMtkOmxCore.so
  -> libvcodec_utility.so
     -> libbwc.so            (需要 ifc_set_throttle)
```

`ifc_set_throttle` 是 4.4 的 `libbwc` 导出、8.1 没有的符号，早就由
`media/omxshim.cpp`（模块 `libb8000_omxshim`）实现，但 2026-11 只把
`DT_NEEDED libb8000_omxshim.so` 打在了 `libMtkOmxVdec.so` 上。
`libMtkOmxVdec` 是 `libMtkOmxCore` **之后**才加载的，所以
`dlopen(libMtkOmxCore.so)` 先失败 → 插件拿不到 `Mtk_OMX_*` 符号 →
组件枚举 0 个。

编码器同理：`libMtkOmxVenc.so` 也走同一条 `libvcodec_utility -> libbwc`
链，补丁前 `makeComponentInstance(ENCODER.AVC)` 返回
`0x80001003`（`ComponentNotFound`）。

### 14.3 修复

```sh
cd device/lenovo/b8000/prebuilt/omx44
patchelf --add-needed libb8000_omxshim.so libMtkOmxCore.so
patchelf --add-needed libb8000_omxshim.so libMtkOmxVenc.so
readelf -d libMtkOmxCore.so | grep -c libb8000_omxshim   # 1
readelf -d libMtkOmxVenc.so  | grep -c libb8000_omxshim   # 1
```

`libMtkOmxVdec.so` 之前已有这一条，三个 blob 都要有。补丁后 md5：

| 文件 | md5 |
|---|---|
| `libMtkOmxCore.so` | `47adf88a0c1fe57d52ed4dc79470db67`（原 `59c9dda1…`） |
| `libMtkOmxVenc.so` | `5781f675f9e8763f44d4fd77c49620fa`（原 `dd1f1033…`） |
| `libb8000_omxshim.so` | `4649c96457dd0256b6c50ebb89434b66` |

### 14.4 实机验证（2026-12-07，全量镜像 `6bccfc1a…`）

```
/system/bin/b8000-omxtest
  direct dlopen(libMtkOmxCore.so) -> ok
  direct enum[0] -> 0x00000000 name=OMX.MTK.VIDEO.DECODER.AVC
    component[0] = OMX.MTK.VIDEO.DECODER.AVC
    component[1] = OMX.MTK.VIDEO.ENCODER.AVC
  enumerate end: 0x8000100e after 2 component(s)
  makeComponentInstance(OMX.MTK.VIDEO.DECODER.AVC) -> 0x00000000
```

VLC 播 720p H.264（`crab_rave_720p.mp4`）：

- logcat 出现 `[OMX.MTK.VIDEO.DECODER.AVC] setting surface generation`、
  `MtkOmxVdec: mCropWidth : 1280 , mCropHeight : 720`，`FBD` 持续输出
  1413120 字节（1280×720×1.5，YV12）；
- `top`：`mediacodec` 进程 ~6% CPU（软解不可能这么低），
  `surfaceflinger` ~24%（已知的 YV12 上传路径开销）。

### 14.5 不要再用 `dumpsys media.codec` 判断硬解

8.1 的 `MediaCodecService` 没有实现 `dump()`，`dumpsys media.codec`
**本来就是空的**，不代表硬解坏了。判据只有两个：

1. `/system/bin/b8000-omxtest`（源码 `device/lenovo/b8000/media/omxtest.cpp`，
   已进 `PRODUCT_PACKAGES`）；
2. 实际播放后看 `logcat` 有没有 `OMX.MTK.VIDEO.DECODER.AVC` 和 `FBD`。
