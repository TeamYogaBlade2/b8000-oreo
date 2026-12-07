# B8000 后置摄像头移植（HAL1 桥）—— 维护手册与历史记录

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [PATHS.md](PATHS.md)。
> 最后更新：2026-12-06
>
> **当前状态：相机已可用（预览 / 拍照 / 对焦 / 录像 / 第三方扫码）。**
> 8.1 provider 2.4 + HAL1 桥 + 按需 fork 的 4.4 HAL 宿主；预览、
> 2560×1920 JPEG、触控对焦、720p（1280×720）H.264 + AAC 硬编码录像都已
> 实机验证；Camera2 只走 legacy，CameraX 的预览 + ImageAnalysis（扫码）
> 已通（见 §0.2）。录像的实现细节见 §0.1（720p 走 MTK 硬编码器，实测
> 约 22 fps）；录像 ION 泄漏已修，见 §0.3。
>
> 文中 §7.6、§8.7–§8.9 和 `b8000-work/poc/camera44/ROLLBACK.md` 是 2026-11-25 的
> 回滚历史，已被 §9–§15 取代，**不要当成现状**。
>
> 背景：内核和 sensor 驱动是齐的，但原厂 4.4.2 camera HAL 是 HAL3 blob，
> 深度依赖 4.4 的 framework 库，不能直接塞进 8.1 的 camera provider；
> 真正可走的路只有「4.4.2 HAL 独立进程 + 8.1 HAL1 桥」。

## 0. 当前状态（2026-12-04 实机）

| 项目 | 状态 |
|---|---|
| 内核 camera/ISP/imgsensor 驱动 | ✅ 已内置（A5142 + ov9760 + CAM_CAL） |
| 设备节点 | ✅ `/dev/kd_camera_hw*`、`/dev/camera-*`、`/dev/CAM_CAL_DRV`、`/dev/FM50AF` |
| 节点权限 | ✅ `b8000-camera.rc` 设成 `system:camera 0660` |
| 8.1 camera provider 2.4 + HAL1 桥 | ✅ 已部署并运行 |
| 应用预览 | ✅ Camera App 取景正常 |
| 应用拍照 | ✅ 2560×1920 JPEG（2026-12-04 设备实拍，1006670 B） |
| 触控对焦 | ✅ 2026-12-02 修好内核 FM50AF（详见 §15） |
| 录像 | ✅ 720p（1280×720）H.264 + AAC，**MTK 硬编码器**（2026-12-04；实测约 22 fps，见 §0.1） |
| Camera2 API | ⚠️ HAL1 legacy：CameraX 预览 + ImageAnalysis（扫码）已通；见 §0.2 |

部署文件（2026-12-04 实机 md5）：

```
/system/vendor/bin/hw/android.hardware.camera.provider@2.4-service  be515893690568db036731f2b68ab1f8
/system/vendor/lib/hw/android.hardware.camera.provider@2.4-impl.so   4d9b71ad13c5c65bce64d3eb8eabf3dd
/system/vendor/lib/hw/camera.default.so                              f6deda9739c78d315ed6644e7d43be87   (HAL1 proxy)
/system/vendor/lib/camera.device@1.0-impl.so                         5e9fe7cf947a9231cbd917328eabd07c
/system/vendor/lib/camera.device@3.2-impl.so                         e20c17ea3dd9d4340d52018401080a90
/system/vendor/lib/camera.device@3.3-impl.so                         d77054eab7bdaf2b383ca774dcf7a4ef
/system/vendor/bin/camera44_host                                      a184e8b4327d1ecf179766c64a68604b
/system/etc/media_profiles.xml                                        d93380cb068bfc2354cc0ab9a4343313
/system/lib/libMtkOmxVenc.so                                          dd1f1033b252d7cf874e2ea03f55e817   (4.4 硬编码器)
/system/lib/libstagefright_memutil.so                                 a202e9ddb38b3d3bc9ee2a9b934883ec
/system/etc/mtk_omx_core.cfg                                          73a6107882541080394a0f220074ac61
/system/etc/media_codecs.xml                                          fa19cfd79d512153a84d538c014766e6
/system/etc/init/camera-provider-2-4.rc
/system/vendor/etc/init/android.hardware.camera.provider@2.4-service.rc   (AOSP 模块自带，已改 stune + seclabel)
/system/vendor/manifest.xml                                          + ICameraProvider/legacy/0
/data/cam44/                                                         4.4 依赖闭包 + camera.default.so（真 HAL）
```

> **2026-12-07 起上面除 `/data/cam44/` 外的文件已全部进源码**，不再依赖
> TWRP 手工部署：
> - provider service/impl 与 `camera.device@1.0/3.2/3.3-impl` 由 `device.mk`
>   的 `PRODUCT_PACKAGES` 构建；
> - `camera.default.so`、`camera44_host`、`libMtkOmxVenc.so`、
>   `libstagefright_memutil.so` 作为 prebuilt 放在
>   `device/lenovo/b8000/prebuilt/{camera,omx44}/`；
> - `ICameraProvider/legacy/0` 在 `device/lenovo/b8000/rootdir/manifest.xml`；
> - 3.4 内核没有 `camera-daemon` cpuset，`hardware/interfaces` 里的
>   `android.hardware.camera.provider@2.4-service.rc` 已改成
>   `writepid /dev/stune/foreground/tasks` + `seclabel u:r:init:s0`
>   （所以设备上是 `/system/vendor/etc/init/...` 而不是旧的
>   `/system/etc/init/camera-provider-2-4.rc`）。
>
> `m systemimage` 产物已包含这些文件，md5 与上表一致（2026-12-07 核对）。
> `/data/cam44/` 仍在 /data，刷 `system.img` 不会动它。

注意：`/data/cam44/camera44_host`（`5ca4d9c5…`）和
`/data/cam44/camera_proxy.so`（`1f4f53a4…`）是早期拷贝，**当前不使用**。
运行时用的是 `/system/vendor/bin/camera44_host`（proxy 里写死
`/vendor/bin/camera44_host`）和 `/system/vendor/lib/hw/camera.default.so`。

### 0.1 录像实现（2026-12-04 实机验证通过）

**状态：** Camera App 可以录像并正常停止，生成可解码的 mp4：
- 480p（640×480）：`VID_20261204_101651.mp4` 等，HAL 约 17 fps；
- 720p（1280×720）：`VID_20261204_104425.mp4`，HAL 出 1,382,400 B/帧，
  软编码器约 9–10 fps，`moov` 完整，抽帧与预览画面/颜色一致。
同一会话里连续 4 次录像（含一次约 2 分钟）、以及录完再拍照都正常。

**数据流：**

```
4.4 HAL data_timestamp_callback(0x20, camera_memory_t)
  → host_data_ts(): mmap 的 HAL 帧 → 拷进 socket 事件
  → 立即 release_recording_frame(data->data) 还给 MTK HAL
  → proxy EVT_DATA_TS: 4 个 buffer 的池 → YV12→I420 交换色度平面
  → g_data_ts_cb() → 8.1 CameraSource::dataCallbackTimestamp
  → MediaCodecSource 送 OMX.google.h264.encoder
  → CameraSource::signalBufferReturned → releaseRecordingFrame
  → proxy px_release_recording_frame → 池 buffer 复位
```

**这次补的 7 个点（缺一个都录不成）：**

1. `media_profiles.xml`：`device/lenovo/b8000/audio/media_profiles.xml`
   打包到 `/system/etc/media_profiles.xml`（qcif/qvga/cif/480p/720p 条目），
   否则 `CamcorderProfile.get()` 直接抛异常。App 的默认质量是
   `QUALITY_720P`(5)（`pref_video_quality_default=5`），所以给 `720p`
   条目后默认就录 1280×720；`h264` 的 `VideoEncoderCap` 上限也同步放到
   1280×720/8 Mbps。
2. proxy 补 `CMD_START_RECORDING` / `CMD_STOP_RECORDING` /
   `CMD_RECORDING_ENABLED` / `CMD_RELEASE_RECORDING_FRAME` 四个 RPC；
   host 调 4.4 HAL 的 `start_recording` / `stop_recording`。
3. `recording_enabled()` 必须由 proxy 自己回答：MTK 4.4 HAL 在**没录像时
   也返回 1**。`CameraClient::startRecordingMode()` 看到 1 就直接返回，
   永远不调 `start_recording`；热相机路径里 `CameraClient::unlock()` 还会
   因为 `recordingEnabled()` 为 1 拒绝解锁，导致后续 `reconnect` 拿不到
   相机。proxy 用 `g_recording`（start 成功才置 1、stop 清 0、每次
   `set_callbacks` 清 0）回答，并把它作为 `start_recording` 的返回值。
4. `store_meta_data_in_buffers(true)` 必须拒绝（返回 `-1`）。8.1 的
   CameraSource 会先试 `VIDEO_BUFFER_MODE_BUFFER_QUEUE`（CameraClient 直接
   拒），再试 `DATA_CALLBACK_METADATA`；proxy 一旦答应 metadata，编码器会
   被配成 native-handle 输入，`setupVideoEncoder()` 直接失败
   （`OMX.google.h264.encoder`，`0x80001001` / `b/77486542`）。
   拒掉之后 framework 回落到 `DATA_CALLBACK_YUV`，和我们传的裸 YUV 一致。
5. host 必须把 4.4 HAL 的录像 buffer 还回去：
   `host_data_ts()` 里拷完就调
   `g_dev->ops->release_recording_frame(g_dev, data->data)`。4.4 framework
   的 `releaseRecordingFrame()` 传的就是 `IMemory::pointer()`（即
   `data->data`）。不还的话 MTK HAL 的录像 ring 用满（实测正好 10 帧）后
   不再回调，CameraSource 永远等不到帧；此时点停止，
   `StagefrightRecorder::stop()` 的 `setStopTimeUs()` 会同步等 puller，
   而 puller 卡在 `CameraSource::read()` 等帧 → **ANR（Camera isn't
   responding）**。
6. `host_get_memory(fd, size, num)` 必须处理 `fd >= 0`：MTK 4.4 HAL 的
   预览/录像 buffer 都是它自己分配好、把 ION/ashmem fd 交给 framework
   映射的。老代码忽略 fd、另 malloc 一块，HAL 往自己的映射里写，我们读到
   的全 0 —— 现象就是录像解码出来**纯绿**（Y=U=V=0）。现在 `fd >= 0`
   时 `mmap(size*num, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0)`，`fd < 0`
   才 malloc。日志 `host: get_memory fd=80 ... mapped ...` 可确认。
7. 颜色：MTK 的 `video-frame-format=yuv420p` 实际是 **YV12（Y V U）**，
   8.1 按 `OMX_COLOR_FormatYUV420Planar`（I420，Y U V）喂编码器，
   橙/蓝会整体对调。proxy 在 `EVT_DATA_TS` 里把两个色度平面交换
   （`ys = n*2/3, cs = n/6`），得到正确颜色。

**录像对焦（2026-12-04）：**

- 4.4 HAL 的 `focus-mode-values` 里**没有** `continuous-video`（只有
  auto/macro/infinity/continuous-picture/manual/fullscan），LegacyCamera 的
  录像模式只有在支持列表里看到它才会 `setFocusMode(CONTINUOUS_VIDEO)`，
  所以以前录像一直停在 `auto`，只做一次 AF、不会跟踪。
- proxy 现在在 `get_parameters()` 里把 `continuous-video` 追加进
  `focus-mode-values`，并且只把 `continuous-picture` 改写成 `auto`（照片
  点击对焦要一次完整扫描）；`continuous-video` 原样透传，4.4 HAL 走内部
  mode 3 / `runAFC` 的连续对焦。
- 实机日志已确认 host 收到 `focus-mode=continuous-video`，并回
  `notify type=0x4 ext1=0/1`（AF 状态变化）；跟焦效果由用户目测。

**录像方向（2026-12-04，与拍照 EXIF 同一思路）：**

- 4.4 HAL 的 **video 帧相对 preview 上下翻转 180°**（sensor 倒装；拍照的
  JPEG EXIF 由 proxy 的 `jpeg_fix_exif_orientation()` 固定为 3）。视频不能
  转像素，应该写 **MP4 的旋转元数据**。
- `packages/apps/LegacyCamera/src/com/android/camera/VideoCamera.java` 里
  `mMediaRecorder.setOrientationHint(rotation)` 原来在设备平放
  （`mOrientation == ORIENTATION_UNKNOWN`）时 rotation=0。已改成：后置相机
  无条件 `rotation = (rotation + 180) % 360`（UNKNOWN 时默认 180）。
- 验证：录出的 mp4 视频轨 `tkhd` 矩阵为 `a=e=-65536`（180°），Gallery
  MovieActivity 播放画面与预览/拍照方向一致。
- App 是 `/data/app` 的 LegacyCamera（testkey 签名），源码在
  `packages/apps/LegacyCamera`。本机 `make LegacyCamera` 在 host `dex2oat`
  阶段会 core dump（`art::GetAndroidDir`/`PruneDalvikCache`），所以流程是：
  `make LegacyCamera` 生成 `classes.dex` + `package.apk.unsigned` → 手动
  把 dex zip 进 APK → zipalign → jarsigner（testkey.p12）→ `adb install -r`。
  大包安装建议走网络 adb：USB adb 流式安装大 APK 可能中途断开。

**帧内存（A/B 双池）：**

- proxy 侧每个池 8 个 `camera_memory_t`（`vpool_acquire/release`），避免每帧
  `g_get_memory()` 把 provider 的 `mMemoryMap` 撑爆；池满时丢帧。
- **每次 `start_recording` 在 A/B 两组池之间切换**。停止录像时 encoder
  里可能有若干帧来不及归还（`MediaCodecSource` 停的时候会丢掉未处理的
  输入），这些 slot 会永久留在 `in_use`。如果下次录像继续用同一组，可用
  slot 变少；实测只剩 3 个时，Google H.264 软编码器凑不够启动流水线，
  一帧输出都没有，puller 卡在 `CameraSource::read()`，停止时
  `setStopTimeUs()` 同步等 puller → 又 ANR（和“HAL 不还 buffer”是同一类
  死锁，只是这次是桥自己的池把帧扣住了）。
- 切到另一组后，旧会话迟到的 `releaseRecordingFrame` 指向旧组内存，
  `vpool_release()` 只扫描当前组，直接忽略，不会把新会话在用的 slot 误标
  为空闲。旧组内存不释放（provider 的 `mMemoryMap` 仍持有），两组轮流复用。
- 实测同一会话连续 4 次录像（含一次约 2 分钟）全部能停止、mp4 正常
  finalize，`P:vf pool full` 计数为 0。
- host 侧不再对视频帧 malloc；`fd >= 0` 的映射由 4.4 HAL 的 buffer 提供。

**硬件编码器（2026-12-04，已打通）：**

- 4.4 原厂 ROM（`$WORK/44/system.img`，2020 版，和当前设备
  的 Vdec/vcodecdrv blob 同一 ROM）里有 `libMtkOmxVenc.so`（186020 B，
  md5 `dd1f1033…`）和它需要的 `libstagefright_memutil.so`；两个文件已
  备份到 `b8000-work/backups/omx44/`。解码器移植
  用的 2014 年 `lenovo_b6000-8000_kernel_source/target_bin/system.img`
  里的 Venc 是另一版（54652 B），`DpBlitStream::setSrcBuffer` 等 ABI
  对不上，**不能用**。
- 部署：`/system/lib/libMtkOmxVenc.so`、`/system/lib/libstagefright_memutil.so`；
  `/system/etc/mtk_omx_core.cfg` 加
  `OMX.MTK.VIDEO.ENCODER.AVC   video_encoder.avc   libMtkOmxVenc.so`；
  `/system/etc/media_codecs.xml` 在 google include **之前**加
  `<MediaCodec name="OMX.MTK.VIDEO.ENCODER.AVC" type="video/avc">`。
- 组件在 8.1 的 OMX 服务里能直接 `makeComponentInstance` 成功；8.1 的
  `ACodec`/`OMXNodeInstance` **不需要**为编码器打补丁，它接受
  `OMX_COLOR_FormatYUV420Planar` 的字节流输入（camera 的 I420）。
- `MediaCodecList` 现在默认选 `OMX.MTK.VIDEO.ENCODER.AVC`；720p 录制时
  `media.codec` 基本不占 CPU（对比软编码的 ~175%）。30fps profile 实测
  HAL 出 ~27 fps、编码 ~22 fps、代理 0 丢帧。
- `media_profiles.xml` 的 720p 已恢复原厂参数：1280×720 / 8 Mbps / 30fps。
- 软编码器 `OMX.google.h264.encoder` 仍在列表里作回退（把 MTK 条目移到
  include 之后即可）。

**已知限制 / 后续可做：**

- 720p 编码器输入/输出都是 **1280×720**（stride 1280、slice 720、I420，
  `nBufferSize=1382400`），没有降采样；4.4 HAL 的 720p 视频模式实际出帧
  **~16.7 fps**（编码器输入时间戳间隔 60 ms），VBR 实际码率 ~3.5–4 Mbps。
  若主观仍觉得“软”，可把 720p profile 的 `bitRate` 提到 12–16 Mbps 再对比。
- 720p 实测编码约 13–16 fps（受 HAL 的 720p 视频模式限制）；`media.codec`
  已不占 CPU，瓶颈在 HAL 出帧率/预览拷贝。
- 480p（640×480）也走硬编码器，CPU 更低。
- 1080p 没开：App 设置里选 1080p 会因为没有对应 profile 抛异常（历史行为）。
- 录像停止偶发“点一次没反应”：LegacyCamera 的快门在点击后 500ms 内
  disabled、以及 stop/finalize 期间主线程忙，点击会被吞；再点一次即可。
  不是桥的死锁（此时 `P:vf rel` 仍在增长）。真正的桥死锁（HAL 不还
  buffer / 池被占满）已通过 release + A/B 池 + 看门狗处理。
- host 的 mmap **没有回收**：每次录像 MTK HAL 会重新要 ~10–12 个
  `fd >= 0` 的 buffer（480p 每个 460800 B，720p 1,382,400 B，约
  5–16 MB/次）。host 进程是故意常驻的（`px_release` 不做 teardown，
  见 §7.8 的 ANR 原因），所以多次录像会累积虚拟/物理内存，重启才释放。
  要彻底解决需要按 fd 去重缓存，或在 `CMD_CLOSE` 后统一 munmap
  （不能直接挂在 `host_mem_release` 上：MTK 会 release 后继续复用同一块
  memory，见 §7.4/§7.5）。
- host 日志每帧打一行 `host: data_ts ...`，长录像会让
  `/data/misc/camera/camera44-host.log` 持续增长（O_APPEND、不轮转）。
- 调试时 proxy 会打 `P:vf in/fwd/drop/rel`（每 30 帧一次）和一次性
  `P:vframe first16`，并把第一帧 dump 到
  `/data/misc/camera/vframe_proxy.bin`；host 源码里也有一次性的
  `/data/local/tmp/vframe_host.bin` dump，但 host 以 cameraserver 运行、
  写不了 `/data/local/tmp`（实际看 proxy 那份）。稳定后可以删掉。

**部署（TWRP，2026-12-04 实机）：**

```
/system/vendor/lib/hw/camera.default.so   f6deda9739c78d315ed6644e7d43be87
/system/vendor/bin/camera44_host          a184e8b4327d1ecf179766c64a68604b
/system/etc/media_profiles.xml            d93380cb068bfc2354cc0ab9a4343313
/system/lib/libMtkOmxVenc.so              dd1f1033b252d7cf874e2ea03f55e817
/system/lib/libstagefright_memutil.so     a202e9ddb38b3d3bc9ee2a9b934883ec
/system/etc/mtk_omx_core.cfg              73a6107882541080394a0f220074ac61
/system/etc/media_codecs.xml              fa19cfd79d512153a84d538c014766e6
```

回滚点：旧 proxy（无录像修复）留在
`/data/local/tmp/camera.default.so.old-d80770ff`（md5 `d80770ff…`）。

### 0.2 第三方 Camera2 legacy（CameraX）支持（2026-12-06 实机验证）

**背景：** v2rayng 的扫码页（`com.v2ray.ang.ui.ScannerActivity`）用的是
**CameraX → Camera2 legacy**（设备是 HAL1，`INFO_SUPPORTED_HARDWARE_LEVEL_LEGACY`）。
之前有两个问题：预览上下颠倒 180°，并且打开几秒后 App 必崩。

**闪退根因（已修）：**

```
LegacyCameraDevice.produceFrame() 对 YUV_420_888 缓冲区调 lockYCbCr()
  → 4.4 的 gralloc.mt6589.so 没有 lock_ycbcr（模块版本 < 0.3）
  → GraphicBufferMapper::lockAsyncYCbCr 只走 HIDL mapper，返回 -2 (ENOENT)
  → GL 线程抛 UnsupportedOperationException
  → camera state ERROR → CameraAccessException(CAMERA_ERROR) → App 崩
```

4.4 gralloc 的私有 handle 里 format 实际存的是 `0x32315659`（YV12），
普通 `lock()` 是好的，只是没有 `lockYCbCr`。修法：

- `frameworks/native/libs/ui/GraphicBuffer.cpp`：
  `lockYCbCr()` / `lockAsyncYCbCr()` 对 `YV12` / `YCbCr_420_888` 先走普通
  `lock()`，再按 YV12 填 `android_ycbcr`：
  `Y` 起始、`Cr`=Y+stride*height、`Cb`=Cr+ALIGN(stride/2,16)*(height/2)，
  `chroma_step=1`。
- 单测：`device/lenovo/b8000/media/gralloctest.cpp`（`b8000-gralloctest`）
  对 0x23 buffer 的 `lockYCbCr` 从 `-2` 变为 `0`，布局
  `ystride=1280 cstride=640 step=1`。

**预览颠倒根因（已修）：**

Camera2 legacy 的 GL renderer 已经用输入 SurfaceTexture 的 transform 把
sensor 方向转正；`LegacyCameraDevice_nativeSetSurfaceOrientation()` 又把
同一个 sensor 方向设成**输出 buffer 的 sticky transform**，于是 180°+180°
= 360° 又倒回来。修法：

- `frameworks/base/core/jni/android_hardware_camera2_legacy_LegacyCameraDevice.cpp`：
  `nativeSetSurfaceOrientation()` 把输出 sticky transform 固定为 0
  （保留输入侧 GL 旋转）。

**验证（2026-12-06）：**

- 原始 HAL 预览帧 dump（proxy 临时抓帧）确认：Camera1 的 800×600 和
  Camera2 的 800×480 都是 **180° 倒的**（木盒在右上、PCB 在左、袋子在下）。
  所以 Camera1 的 `info.orientation=180`、JPEG EXIF=3、录像矩阵 +180
  都仍然正确，**没有改**。
- 修完后 v2rayng 扫码预览与拍照/录像方向一致（木盒左下、PCB 右、袋子在上），
  ScannerActivity 持续运行不闪退，`produceFrame/lock ycbcr` 错误消失。
- Camera2 仍是 legacy；只验证了 CameraX 的预览 + `ImageAnalysis`（扫码），
  Camera2 的拍照/录像等其它路径没有专门验证。

**部署（TWRP）：**

```
/system/lib/libui.so                  eb7666d1f80c8d7b86d3f527e2f83e13
/system/lib/libandroid_runtime.so     39a4bbf5d9c6f653e9124fcc33e56158
/system/vendor/lib/hw/camera.default.so  f6deda9739c78d315ed6644e7d43be87
```

回滚点（都在 `/data/local/tmp/`）：

```
libui.so.old                  8299fc483a4349d456ac06ec76b9ac7b
libandroid_runtime.so.old     f315aff15289e5d8b8fab70b41ceba19
camera.default.so.old         f6deda9739c78d315ed6644e7d43be87
```

### 0.3 录像 ION buffer 泄漏修复（2026-12-06 实机验证）

**现象：** 每次录像会话后 `camera44_host` 的 mmap ION buffer 不回收；
录几次后 ION/GPU 内存耗尽，launcher/相机进程反复被杀（12-04 的
“进不了桌面、闪烁”）。

**根因：** `host_get_memory(fd>=0)` 把 4.4 HAL 的 ION/ashmem fd mmap 进来，
但 `host_mem_release()` 是故意空实现（4.4 HAL 会重复 release / release 后
继续用同一块 `camera_memory`，32B metadata 每帧都这样）。小 metadata/JPEG
泄漏可接受，但录像 buffer 是 720p 1.38 MB × 4–8 块/会话，不能不管。

**修法：** `camera44_host.c` 增加 mmap 记录表：

- `host_get_memory(fd>=0)` 成功后 `mmap_add(ptr, total)`；
- `host_data_ts()` 把该 buffer 标记为 video（只标记，不在 release 里
  munmap，避免 MTK HAL 复用/重复 release 时踩空）；
- `CMD_STOP_RECORDING` 调完 4.4 HAL 的 `stop_recording` 后
  `mmap_free_video()` 统一 `munmap` 录像用的大块 buffer；
- `CMD_CLOSE` 再 `mmap_free_all()` 兜底。
  小 metadata/JPEG 仍按原策略不 free。

**验证（2026-12-06）：** 连续录 4 段 720p（每段约 5 s），`camera44_host`
的 RSS 稳定在 10.1 MB → 11.1 MB → 11.3 MB（修复前每会话会涨 5–11 MB）；
4 个 `VID_20261205_2007/09/10*.mp4` 都正常生成。

**部署：**

```
/system/vendor/bin/camera44_host   a184e8b4327d1ecf179766c64a68604b
```

回滚：`/data/local/tmp/camera44_host.old`（`f407ee2f08af5bd7119832e24f950dbe`）。


## 1. 内核侧

`ProjectConfig.mk`：

```
CUSTOM_HAL_IMGSENSOR      = a5142_mipi_raw ov9760_mipi_raw ov9726_mipi_raw
CUSTOM_KERNEL_MAIN_IMGSENSOR = a5142_mipi_raw
CUSTOM_KERNEL_MAIN_LENS      = fm50af
CUSTOM_KERNEL_SUB_IMGSENSOR  = ov9760_mipi_raw
CUSTOM_KERNEL_SUB_LENS       = dummy_lens
```

内核 System.map 里有 `A5142MIPI*`、`CAM_CAL_*`、`ISP_*`，启动后节点：

```
/dev/kd_camera_hw_bus2   238,0
/dev/kd_camera_hw        239,0
/dev/kd_camera_flashlight 250,0
/dev/camera-sysram       235,0
/dev/camera-isp          236,0
/dev/camera-pipemgr      233,0
/dev/CAM_CAL_DRV         246,0
/dev/FM50AF              237,0
```

原厂 4.4.2 system 的 `libcameracustom.so` 里只有
`a5142mipiraw` / `SENSOR_DRVNAME_A5142_MIPI_RAW`，确认后置 sensor 是
**A5142**（5MP MIPI RAW）。

### 1.1 直接 ioctl 探测结果

写了一个最小 `camprobe`（`T_CHECK_IS_ALIVE`）：

```
SET_DRIVER -> -5
CHECK_IS_ALIVE -> -5
SENSOR_DRVNAME_A5142_MIPI_RAW power on
A5142MIPIGetSensorID: i2c address is 6c
[CAMERA SENSOR] I2C send failed!!, Addr = 0x0
A5142MIPIGetSensorID: sensor_id is 0
No Sensor Found
```

电源日志显示 VCAMA 已使能（`dct_pmic_VCAMA_enable 1`），
VGP1/VGP2/VGP3（VCAMD/VCAMIO/VCAMAF）也走了 `hwPowerOn`
（`NOP(x)` 只是第一次调用的初始 `mod_name`，不是失败）。

I2C 仍失败的原因是测试**绕过了 HAL 的 MCLK/ISP 上电时序**：
4.4.2 HAL 在 `SensorOpen` 前会打开 `/dev/camera-isp`、设置 MCLK PLL，
然后才读 sensor ID。`ISP_MCLK1_EN` / `ISP_MCLK2_EN` 只导出、没有被
camera 驱动直接调用，说明它是由 HAL 通过 ISP ioctl 打开的。
所以这个 ioctl 测试**不能证明 sensor 坏**，只能说明“裸驱动”不够。

## 2. 原厂 4.4.2 camera HAL

从 `$DUMP1` 的 system 分区（0x4700000，1 GiB，
md5 `3db6aaf836323985622c696ce99a2ea4`）提取：

```
/lib/hw/camera.default.so          25876
/lib/libcam.device1.so             50356
/lib/libcam.camadapter.so         750876
/lib/libcam.campipe.so             54492
/lib/libcam.camshot.so            148660
/lib/libcam.client.so             427460
/lib/libcam.paramsmgr.so          108836
/lib/libcam.utils.so               46352
/lib/libcamalgo.so               2155136
/lib/libcamdrv.so                 314732
/lib/libcameracustom.so          3918984
/lib/libcam.exif.so                34124
/lib/libcam_utils.so              206264
/lib/libimageio.so                448396
/lib/libfeatureio.so              563360
/lib/libdpframework*.so
/lib/libm4u.so
...
```

`camera.default.so` 的 `DT_NEEDED`：

```
libcamera_client.so libcam_utils.so libcam.utils.so libcamdrv.so
libutils.so libcutils.so liblog.so libdl.so libstdc++.so libm.so
```

`libcam.device1.so` / `libcam.camadapter.so` / `libcam.client.so` 继续依赖：

```
libgui.so libui.so libbinder.so libskia.so libmedia.so
libjpeg.so libion.so libhardware.so libstlport.so libaed.so lib3a.so
libnvram.so libJpgEncPipe.so libmpo.so libbwc.so ...
```

### 2.1 HAL3 分层（逆向）

`camera.default.so` 不是简单的 HAL1 shim，而是 MTK 的 HAL3 manager：

- 导出 `NSCam::CamDeviceManagerImp`、
  `CamDeviceManagerBase::open/getNumberOfDevices/getDeviceInfo`，
  以及 `android::MtkCamUtils::DevMetaInfo`；
- 字符串里有 `CAMERA_DEVICE_API_VERSION_3_0`、
  `instantiate_camera_module`；
- `openDeviceLocked()` 通过 `NSCam::ICamDevice` 和
  `/system/lib/libcam_platform.so` 找到平台实现。

平台实现再往下：

```
camera.default.so (HAL3 manager, 25 KB)
  -> libcam_platform.so
  -> libcam.device1.so (Cam1Device) / libcam.camadapter.so
  -> libcam.campipe.so / libcam.camshot.so / libcam.camadapter
  -> libcamdrv.so (sensor/CSI2/ISP/ION 寄存器层)
  -> libcamalgo.so (AE/AWB/AF) + libfeatureio.so
```

`libcamdrv.so` 的导出（相对干净的一层）：

```
SensorHalImp::initSensor/searchSensor/getSensorInfo/setCSI2Config
ImgSensorDrv / AtvSensorDrv
SeninfDrvImp::setTg1InputCfg / setTg1SensorModeCfg
IspDrvImp / IspDrvVirImp::readReg/writeReg/waitIrq
IMemDrvImp (ION/M4U)
tpipe_main_platform / tpipe_*
```

它**不依赖** `libgui`/`libbinder`/`libcamera_client`，但真正决定“能出图”
的 ISP tpipe 配置、buffer 管理、JPEG 编码和 3A 在
`libcam.camadapter`/`camshot`/`campipe`/`libcamalgo` 里，而这些正是深度
依赖 4.4 framework libs 的部分。

所以“自己写一个 HAL”如果直接用 `libcamdrv`，等于重写 MTK 的 ISP
tpipe + 3A + buffer 管线；工作量比“4.4 HAL 独立进程 + 桥”更大，也更难
验证。**不建议自己重写 HAL。**

## 3. 为什么不能直接放进 8.1 provider

8.1 的 `android.hardware.camera.provider@2.4-service` 是 **vendor**
进程，用 `hw_get_module("camera")` 加载 `/vendor/lib/hw/camera.default.so`。
它自己链接 8.1 的 `libbinder`、`libutils`、`libhidlbase` 等。

4.4.2 HAL 需要的是 **4.4 的** `libgui`/`libui`/`libbinder`/`libskia`/
`libmedia`/`libcamera_client`，而且这些库在 8.1 里 ABI 已经变了
（例如 4.4 的 `android_atomic_inc/dec/and` 已从 bionic 移除）。

如果把它们放进 `/vendor/lib`：

- provider 自己会优先加载 4.4 的 `libbinder`/`libutils`，直接崩；
- 即使把它们放私有目录，同一进程里出现两套 `libbinder`/`ProcessState`
  也会冲突；
- HAL 的 `ANativeWindow`/`Surface`/`GraphicBuffer` 是 4.4 `libgui` 的对象，
  8.1 framework 传进来的 `ANativeWindow` 布局/函数表不同，preview 会崩。

因此**同进程加载不可行**。

## 4. 可行路线（路线 A 已实施）

> 这一节是 2026-11-25 的方案分析。**路线 A 已经实现并部署**
> （provider 2.4 + HAL1 proxy + 独立 host，见 §0/§6–§7），下面保留原文。

### 路线 A：4.4.2 HAL 独立进程 + 8.1 HAL1 桥（唯一现实路线）

1. 把 4.4.2 HAL 及全部 4.4 依赖放到私有目录（例如
   `/vendor/camera44/lib`），用独立进程 + 私有 linker namespace 运行；
2. 该进程 `dlopen` `camera.default.so`，实现 `camera_module_t` 的
   `open`/`get_number_of_cameras`/`get_camera_info`；
3. 8.1 侧实现一个 HAL1 `camera_device_ops_t` 代理，把
   `set_preview_window`/`set_callbacks`/`start_preview`/`take_picture`
   转发到 4.4 进程；
4. preview 缓冲：4.4 进程分配 gralloc buffer，通过 fd 传给 8.1 侧，
   8.1 侧包装成 `ANativeWindow`；JPEG/raw 回调同理。

工作量：大（跨进程 buffer/callback、MCLK/ISP 时序、HAL 生命周期），
不是一次会话能完成的。

### 路线 B：重编 MTK camera HAL

开源包里没有 `vendor/mediatek/proprietary/hardware/mtkcam` 源码，
只有 kernel。没有源码就无法为 8.1 重编 HAL。

### 路线 C：写通用 V4L2 HAL

MTK camera 不是 V4L2 接口（是 `/dev/kd_camera_hw_bus2` 私有 ioctl +
ISP），要写 V4L2 桥等于重写内核 camera 驱动，工作量更大。

## 5. 已落地的部分

- `device/lenovo/b8000/rootdir/b8000-camera.rc`：
  按原厂 4.4 `init.rc` 把 camera 节点设成 `system:camera 0660`；
- `device.mk` 复制该 rc；
- 8.1 camera provider 2.4 已验证可编译。**当前没有进 `device.mk` 的
  构建**，设备上是按 §7.3 用 TWRP 手工部署的（已在运行，见 §0）。
  注意：重新刷 `system.img` 会丢掉这些相机文件，需要重新部署；`/data/cam44`
  在 /data，刷 system 不受影响，但恢复出厂/格式化 data 会没。
- `USE_CAMERA_STUB` 在 8.1 里已经不起作用（provider/HAL 分离），
  保留它只是历史遗留。

## 6. 桥 PoC（2026-11-25，已通过）

按路线 A 先做了独立进程 PoC，完整步骤/源码见
`b8000-work/poc/camera44/README.md`。结果：

```
dlopen ok
module: id=camera name=MediaTek Camera Module api=513.256
cameras=1
camera 0: ret=0 facing=0 orientation=0 devver=0x100
No Customer Sensor Init File Exist
open(0): ret=0 dev=0xb6be6008 tag=0x48574454 version=0x100
rc=0
```

关键补丁：

- `camera.default.so` 里 `/system/lib/libcam_platform.so` 补丁成
  `/data/cam44/libcam_platform.so`（同长度）；
- `cam44_compat.c`：`free` 跳过静态 `String8` 指针、`ioprio_*`、
  3 个 old ARM C++ EH 符号、静默 `__android_log_*`；
- 把 compat 复制成私有 `liblog.so`：4.4 `libutils/libcamera_client`
  的日志会把坏 `String8` 指针传进 8.1 `liblog`，导致
  `android_log_printLogLine` SIGSEGV；
- 空 `libGLES_trace.so` stub：4.4 `libEGL` 只引用 7 个 trace 符号，
  原厂 trace 库在 8.1 属性数据上跳飞。

内核侧同时看到 `S24CAM_CAL` 读 OTP、`ISP_EnableClock/ISP_release`，
说明 sensor/ISP/CAM_CAL 时序都对。`No Customer Sensor Init File Exist`
表示 HAL 用默认参数，`open` 仍成功。

## 7. 桥实现（2026-11-25，still capture 已打通）

实现放在 `device/lenovo/b8000/camera44/`（`build.sh` 可复现构建）：

```
Camera1 应用 / cameraserver (8.1)
   → camera-provider-2-4 (provider 2.4, /system/vendor/bin/hw)
   → camera.default.so  = HAL1 proxy（module_api_version=1.0）
   → Unix socket /data/cam44/host.sock（控制 + 事件）
   → camera44-host（私有 4.4 库环境）→ 原厂 MTK 4.4.2 HAL
   → /dev/kd_camera_hw_bus2、/dev/camera-isp、/dev/CAM_CAL_DRV
```

因为设备上报 `device_version=0x100`，provider 走内置 HAL1 wrapper，
cameraserver 只允许 **Camera1 API**（Camera2 API 返回 `ERROR_DEPRECATED_HAL`）。
（2026-12-06 更新：Camera2 legacy/CameraX 的预览 + ImageAnalysis 已通，
见 §0.2；这里保留早期 bring-up 时的描述。）

### 7.1 已验证

`proxy_test capture`（直接 dlopen proxy，不经过 provider）一次完整的
拍照流程，`rc=0`：

```
test: cameras=1
test: camera 0 facing=0 orient=0 devver=0x100
test: open=0
camera44-proxy: get_parameters -> 3044 bytes
test: set picture-size=640x480
camera44-proxy: host set_preview_window=0
test: start_preview=0
test: take_picture=0
test: data 0x100 index=0 size=221237
test: first bytes ff d8 ff e1
test: jpeg=1 size=221237
```

JPEG 是合法的 2560x1920（当时镜头朝下，所以图像全黑；换成朝光处即可）。
取出 `picture-size` 没生效（只 set 了两个 key，HAL 会重算参数），
即默认按 sensor 全尺寸拍照。

### 7.2 关键坑

1. **HAL1 关闭只能调 `hw_device_t::close()`**。`ops->release()` 再调
   `close()` 会 double free，host 直接崩（4.4 MTK HAL 里两者都释放
   sensor/ISP）。
2. **MTK 私有 msg type**：JPEG 走 `0x80000000`，payload 是
   「8 字节头 + 完整 JPEG + padding」，缓冲区大小不等于 JPEG 长度。
   proxy 里按 SOI/EOI 找出真实 JPEG，再以标准
   `CAMERA_MSG_COMPRESSED_IMAGE` 交给 8.1 wrapper。
   `0x40000000` 是 MTK 另一个 notify（ext1/ext2 = 17/16），暂时忽略。
3. **拍照必须先 start_preview**：MTK HAL 在非 preview 状态
   `take_picture` 返回 `-EPIPE`。因此 host 侧必须提供
   `preview_stream_ops`。
4. **preview buffer 必须是真实 MTK gralloc handle**：MTK 直接把
   `buffer_handle_t` 当 `private_handle_t` 读字段、拿 ion fd；用
   malloc 的假 handle 会在 `libcam.client` 里跳飞（PC 跳到小整数）。
   现在 host 里 `dlopen("/system/vendor/lib/hw/gralloc.mt6589.so")`
   + `HMI->methods->open("gpu0")` + `alloc()` 分配真实 buffer。
5. **`GraphicBufferMapper::lock` 是 C++ 成员函数**：mangled 名字
   `_ZN7android19GraphicBufferMapper4lockEPK13native_handleiRKNS_4RectEPPv`
   第一个参数是 `this`。少写一个参数会写坏调用者的栈（我们踩过）。
   非本进程 handle 一律转发给真正的 4.4 `libui.so`（`dlopen` +
   `dlsym`），否则会破坏 HAL 自己 buffer 的 lock。
6. **host 里不要用 `__sync_*` 内建**（要 libatomic），用
   `pthread_mutex_lock` 即可。
7. 崩溃自救：host 装了 SIGSEGV/SIGABRT/SIGBUS 处理器，把
   PC/LR/fault + `/proc/self/maps` 写到 stderr（host.log）后
   `_exit(9)`。否则这台机器 `crash_dump32` fork 时遇上低内存会
   触发 `Kernel panic - not syncing: Out of memory and no killable
   processes`，整机重启。

### 7.3 部署文件（TWRP；最终设计）

```
/system/vendor/bin/camera44_host                                   0755 vendor_file
/system/vendor/bin/hw/android.hardware.camera.provider@2.4-service 0755 vendor_file
/system/vendor/lib/hw/camera.default.so                            0644 vendor_file
/system/vendor/lib/hw/android.hardware.camera.provider@2.4-impl.so 0644 vendor_file
/system/vendor/lib/camera.device@1.0-impl.so                       0644 vendor_file
/system/vendor/lib/camera.device@3.2-impl.so                       0644 vendor_file
/system/vendor/lib/camera.device@3.3-impl.so                       0644 vendor_file
/system/etc/init/camera-provider-2-4.rc                            0644 system_file
/system/vendor/manifest.xml                 + ICameraProvider/legacy/0
```

说明：

- provider 的 `-impl` 库**必须一起装**，否则 service 只编译了
  `service.cpp`（16 KB），passthrough 注册会失败、进程 `rc=1` 直接退出。
- **只有 provider 有 init 服务**（`class hal` + `seclabel u:r:init:s0`）；
  `camera44_host` 由 proxy 在第一次 `open()` 时 fork/exec
  （`/vendor/bin/camera44_host`），不在开机启动。
- 进程间用**抽象 Unix socket** `@camera44`（不走文件路径，
  避免 /data 目录权限/标签问题）。
- `/data/cam44` 里是 4.4 依赖闭包（62 个 .so）+ 打过补丁的
  `camera.default.so` + `cam44_compat.so`。
  **不要再复制成 `liblog.so`**（原因见 §7.4）。
- `camera-provider-2-4.rc` 里 `writepid` 用 `/dev/stune/foreground/tasks`
  （3.4 内核没有 `/dev/cpuset/camera-daemon`）。

### 7.4 整机卡死的根因（2026-11-25，已定位并验证）

现象：设备用一段时间后整机卡死（adbd 能握手，`adb shell` 无响应），
`/proc/last_kmsg` 里是：

```
crash_dump32 >> failed to lock i_mmap_mutex in try_to_unmap_file <<
sh           >> failed to lock i_mmap_mutex in try_to_unmap_file <<
kswapd0      >> failed to lock i_mmap_mutex in try_to_unmap_file <<
```

**根因链（已用现场日志 + /proc/<pid>/environ 证实）**：

1. 4.4 HAL 宿主进程用
   `LD_PRELOAD=/data/cam44/cam44_compat.so LD_LIBRARY_PATH=/data/cam44`
   启动（符号覆盖 + 私有 4.4 库），早期还把 compat 复制成
   `/data/cam44/liblog.so` 来静默 4.4 的日志。
2. bionic 的崩溃处理器用 **`execl()`**（`system/core/debuggerd/handler/
   debuggerd_handler.cpp:331`）exec `/system/bin/crash_dump32`，
   **继承 environ**，于是 crash_dump32 也拿到
   `LD_LIBRARY_PATH=/data/cam44`，加载了我们的私有 `liblog.so`。
3. 这个 stub 只有 4 个日志函数，没有 crash_dump32 需要的
   `__android_log_is_debuggable` / `android_logger_list_*` 等 →
   `CANNOT LINK EXECUTABLE "crash_dump32"` → SIGABRT。
4. crash_dump32 自己的崩溃又触发一次 crash_dump（递归），
   **无限自我复制**。实测一次故障后 `pgrep -c crash_dump32` 达到 **273** 个，
   1 GB + zram 用尽的机器上 kswapd 与 crash_dump32 在
   `i_mmap_mutex` 互等 → 整机卡死（开机也会立刻复发，因为风暴从开机就自持）。
5. 设备上的 `/system/bin/crash_dump32`、`/system/lib/liblog.so`
   与构建产物 md5 **完全一致**（导出 `__android_log_is_debuggable`），
   设备本身没问题；裸跑 `crash_dump32`（无污染环境）能正常链接。

**两条修法（都必要）**：

1. **不要再覆盖系统 liblog**：4.4 库实际只 import 4 个日志符号
   （`__android_log_print/vprint/write/assert`），compat 里已经全部 stub，
   `liblog.so` 走系统 8.1 的即可。这样即使有进程带污染环境崩溃，
   crash_dump32 也能正常链接，递归风暴无法成立。
   （已验证 4.4 闭包对 liblog 的需求仅这 4 个符号。）
2. 宿主 `main()` 开头 `unsetenv("LD_PRELOAD")` / `unsetenv("LD_LIBRARY_PATH")`，
   配合已有的 SIGSEGV/SIGABRT/SIGBUS 自救处理器（记 PC/LR/fault + maps
   后 `_exit(9)`，不产生 crash_dump）。
   ⚠️ 注意 `unsetenv` 只影响之后 exec 的子进程；`/proc/<pid>/environ`
   仍显示初始环境，排查时不要被它误导。

**止血手段（临时）**：`su 0 sh -c "stop tombstoned; killall -9 crash_dump32"`
——风暴会立刻自持，必须先停掉 tombstoned 再杀进程，否则边杀边生。

### 7.5 第二个坑：长时间 preview 会让 MTK HAL 堆损坏

去掉风暴后，用 OpenCamera（Camera1 API）实测：

- `open` → `enable_msg` → `start_preview` → 连续 preview 正常；
- 每帧有 `data type=0x80000000 size=32`（MTK 的 3A metadata）和
  `notify 0x800/0x4`（focus 相关）；
- 约十几秒后 host 崩溃，崩溃日志（我们自己的 handler 落的）：

```
HOST_CRASH pc=ddeeaadc lr=b51b0a78 sp=b4408878 fault=ddeeaadc
  lr -> /data/cam44/libcamalgo.so +0x62a78   (= drvb_error)
HOST_CRASH pc=b6c77756 lr=b6c97f39 ... fault=ddeeb161   (close 时, libc 内)
```

`libcamalgo.so+0x62a78` 反汇编是 MTK 的 `drvb_error`：里面有
`movw r1,#0xaadd; movt r1,#0xddee`（哨兵值 `0xddeeaadd`），
PC 正好落在 `0xddeeaadc` —— **MTK 自己的 drvb 堆校验被触发**，
说明 host 进程堆已损坏。

最可能的破坏源：我们给 HAL 的 `camera_memory_t::release` 真的 `free()`
了，而 MTK 4.4 对每帧 32 字节的 metadata 缓冲会重复 release /
release 后继续使用。已把它改成"只记录、不释放"（泄漏可接受），
但**还没验证**（改完这次设备又卡了，随后整体回滚）。

### 7.6 当前状态（2026-11-25 收尾）【历史】

> **历史状态（2026-11-25）**：下面是当时的回滚收尾。设备后来重新部署了
> 相机桥，并在 2026-12-02 修好对焦（§15）；**当前状态见 §0**，不要按本节
> 判断设备有没有相机。

- **设备已完全回滚到移植前**：`/system` 无相机文件、`manifest.xml` 原始
  （md5 `e686a22d540e8c417e8f592bce32d7fd`）、`/data/cam44`、
  `/data/misc/camera` 已删、OpenCamera 的 SharedPreferences 已还原；
  `dumpsys media.camera` = 0 台相机，长时间空转稳定。
- `device/lenovo/b8000` 与 HEAD `96fe42d` 一致（`git status` 干净）。
- 全部源码/脚本/文档保留在 `b8000-work/poc/camera44/`（未跟踪）。
- 已验证可用的部分：8.1 provider 2.4 + HAL1 proxy 能让 cameraserver
  认到 1 颗后置相机；手工模式下 `take_picture` 能拿到合法的
  2560×1920 JPEG。
- **不可用/未验证**：provider 路径下的连续 preview（会崩）、
  真实应用的取景显示、Camera2 API（设备是 HAL1；2026-12-06 已通过
  Camera2 legacy/CameraX 支持预览 + 扫码，见 §0.2）。

### 7.7 下次重来的顺序（每步都可单独回滚）

1. 只装 provider + `-impl` 库 + proxy（静态枚举，不开 4.4 HAL）→
   验证 `dumpsys` 认到 1 台、空转稳定。**这一步已验证通过**。
2. 装 host，去掉 `/data/cam44/liblog.so`，只测 `open/close`（不 preview）。
3. 再用真实 surface 的 preview 桥（proxy 从 8.1 窗口 dequeue，把
   gralloc fd 传给 host，host 构造 MTK private_handle 给 HAL），
   而不是让 HAL 写我们自建的 buffer。
4. 每步都要：核对 md5、盯 `logcat | grep -c crash_dump32`、
   盯 `free -m`，出问题立刻按 `b8000-work/poc/camera44/ROLLBACK.md` 回滚。

### 7.8 早期"init 服务不生效"的原因（已解决）

现象：rc 文件放对了目录、标签也改了，但 `init.svc.camera44-host` /
`init.svc.camera-provider-2-4` 一直是空的。

根因：init 的 `Service::Start()`（`system/core/init/service.cpp`）在 rc 里
**没有写 `seclabel`** 时会调用
`ComputeContextFromExecutable()`：它用 `getfilecon()` 取可执行文件的
SELinux 标签，再 `security_compute_create(init, <file>, process)` 算域；
算不出来就 `return false`，服务被**静默禁用**（连 `init.svc.*` 都不出现，
kmsg/logcat 里也看不到错误）。我们手工用 TWRP 拷进去的二进制标签是
`vendor_file`，这条路径在这台设备的策略上算不出域。

修法：rc 里显式写

```
seclabel u:r:init:s0
```

（全机 SELinux 是 permissive，用 init 域不影响功能）。加上之后两个服务
立刻正常起来。这个和服务名、中文注释、`setenv`、解析顺序都无关——
当时用 camtest/zz1/zz2 等最小 rc 做过对照实验排除过。


## 8. 逆向：MTK preview 的真实数据流（2026-11-26）

对象：`libcam.client.so`（`sha256 565e291c…3a1e`）、
`libcam.camadapter.so`（`sha256 9b2d58db…8b9a`），Ghidra 12.1.4。

### 8.1 `DisplayClient::dequePrvOps`（`libcam.client.so+0x51e64`）

```c
dequeue_buffer(window, &handle, &stride);          // preview_stream_ops[0]
window->lock_buffer(window, handle);               // preview_stream_ops[+0x24=36]
GraphicBufferMapper::lock(handle, usage=0x102, &vaddr);
gralloc_extra_getIonFd(handle, &idx, &num);        // MTK 私有：取 ion fd
fd = handle->data[idx];                            // native_handle 布局（不是 private_handle_t）
new StreamImgBuf(imgInfo, stride, vaddr, handle, fd, 0);
```

关键点：

- `gralloc_extra_getIonFd` 是 **MTK 静态链进 `libcam.client.so` 的**
  （`GraphicBufferExtra` 单例 → 调 **已安装的 gralloc 模块** 的
  `perform(GRALLOC_EXTRA_*)`）。所以 **preview buffer 必须由这个 gralloc
  分配**，否则 `perform` 解析 handle 会错位。
- fd 取的是 `native_handle_t::data[idx]`（标准布局），不是 MTK
  `private_handle_t` 的字段；真正依赖 private_handle 布局的是
  `StreamImgBuf`/`ImgInfo`。
- 实测：用 8.1 `gralloc.mt6589.so` 分配时 MTK 崩在
  `libcam.client.so+0x44001`（`StreamImgBuf` 的 `[obj+24]` 为 NULL）；
  用 4.4 的 `gralloc.default.so` 分配则不崩，但 `gralloc_extra` 走的是
  8.1 模块 → handle 错位 → 后续 `lock` 走不到。

### 8.2 `NSMtkDefaultCamAdapter::CamAdapter::onHandleStartPreview`（`libcam.camadapter.so+0x82fe4`）

```c
HwBuffProvider->query();                 // 决定 preview 模式 2 或 4
mIspDrv->start(mode);                    // 失败 -> 0x79
mIspDrv->wait(mode, 3000ms);             // 失败 -> 0x80
mSensor->sendCommand(0, 2);              // 失败 -> 0x88
mSensor->sendCommand(1, 2);              // 失败 -> 0x91
mSensor->sendCommand(2, 1);              // 失败 -> 0x99
return 0;
```

实测 `start_preview` 返回 **0**，说明 **ISP 已经 start+wait 成功、sensor
的三条命令也都成功**。也就是说"没起 ISP"的判断是错的 —— ISP 起来了，
卡的是之后的**显示线程取帧/回队**（`DisplayClient::onThreadLoop` /
`enquePrvOps`）或 ISP 的帧完成回调。

### 8.3 `DisplayClient::onThreadLoop`（`libcam.client.so+0x52c50`）

```c
prepareAllTodoBuffers(this, &provider);     // 内部走 dequePrvOps 填满管线
if (prepare != 0 && provider->vtable+0x10() != 0) {
    for (;;) {
        waitAndHandleReturnBuffers(this, &provider);   // 等 ISP/ImgBufProvider 回队
        if (this->vtable+0x2c() == 0) break;
        prepareAllTodoBuffers(this, &provider);
    }
}
```

实测只看到 1 次 dequeue（`prepareAllTodoBuffers`），之后没有任何
enqueue —— 即卡在 **`waitAndHandleReturnBuffers`**：ISP/ImgBufProvider
一直没有把 buffer 交回来（没有帧）。

结合 8.2（ISP start/wait 都成功、sensor 三条命令也成功），结论是：
**ISP 已经启动，但没有产生帧**（sensor 没有真正出数据，或 ISP 输出
通路没配好），不是"ISP 没起来"。

### 8.4 硬件层验证：后置 sensor 是好的（2026-11-26）

抓一次完整 dmesg 得到的决定性证据：

```
[kd_sensorlist] kdSetDriver :[0][1][1][a5142mipiraw][32]      ← socket 1 = 后置
[CAMERADB] kdCISModulePowerOn 223 : SensorIdx=1,currSensorName=a5142mipiraw
[SENSOR_DRVNAME_A5142_MIPI_RAW] power on
A5142MIPIGetSensorID: i2c address is 6c
A5142MIPIGetSensorID: sensor_id is 4800
[kd_sensorlist] Sensor found ID = 0x4800                    ← ✅ A5142 正确识别
...
[kd_sensorlist] kdSetDriver :[0][1][2][a5142mipiraw][32]    ← socket 2 = 前置(未装)
i2c i2c-1: I2C_ACKERR addr 6c
A5142MIPIGetSensorID: sensor_id is 0
[kd_sensorlist] No Sensor Found                              ← 前置不存在（用户说不管）
[kd_sensorlist] ERROR:adopt_CAMERA_HW_CheckIsAlive(), No imgsensor alive
```

**结论**：后置 A5142（socket 1）硬件、I2C、驱动、ID 读取全部正常。
"No imgsensor alive" 是 socket 2（板上没装的前置）造成的，跟后置无关。
preview 没帧不是硬件问题，仍然要在桥/HAL 层找原因。

另外：`kd_sensorlist.c` 的 `adopt_CAMERA_HW_CheckIsAlive()` 是**遍历所有已注册
socket**，任一失败就打印 "No imgsensor alive"（但 `err` 会被下一个 socket 覆盖，
最终返回值取决于最后一个 socket）。内核配置（`mediatek/config/blade10/
ProjectConfig.mk`）注册了 `a5142 + ov9760 + ov9726` 三颗 sensor。

### 8.5 MVA / gralloc_extra 分析（2026-11-26）

- `GraphicBufferExtra` 单例构造（`libcam.client.so+0x40114`）：
  `hw_get_module("gralloc", &module)` → `module->methods->open(...)` →
  把 device 存进单例；`getMVA()` 用 `module->perform`（gralloc_module_t
  偏移 **0x50**）拿 IOMMU 地址。
- `dequePrvOps` 在 dequeue/lock 后调
  `gralloc_extra_getIonFd(handle, &idx, &num)`，再从
  `native_handle_t::data[idx]` 取 ion fd 交给 ISP。
- **8.1 的 `gralloc.mt6589.so` 不导出 `perform`/MVA 符号**，
  只有 `gralloc_mtk_private_getPrivateModule` / `gralloc_extra_setup`；
  4.4 的 `gralloc.default.so` 反而导出
  `gralloc_getMVAP(extra_device_t*, handle, void**)`。
- 设备上当时放过一个 `libmtk_shim.so`（给 8.1 gralloc 补 MTK 扩展的实验 shim；
  2026-12-08 已确认无人引用并删除，符号现在由 `liblog`/`libcutils` 提供），
  以及一个现成的探针 `device/lenovo/b8000/media/extratest.cpp`
  （`dlopen("libMtkOmxVdec.so")` 拿 `GraphicBufferExtra::getInstance`+
  `getIonFd`，对 YV12 buffer 探测）。

推论：preview 不出帧的最可能原因是 **ISP 需要的 ion fd / MVA 没拿到**：
buffer 用哪个 gralloc 分配、哪个 gralloc 执行 `perform(getIonFd/getMVA)`，
两者必须是"认识彼此 handle 布局"的一对。当前 4.4 HAL 走
`hw_get_module("gralloc")` 拿到的是 8.1 模块，与 4.4 buffer 不匹配。

可能的解法（按代价）：
1. 让 4.4 HAL 的 `hw_get_module("gralloc")` 解析到 **4.4 的
   `gralloc.default.so`**（把 4.4 版本放到私有目录，并在 compat 里给
   `hw_get_module` 打补丁/别名）；preview buffer 也用 4.4 gralloc 分配。
   —— 这样 getIonFd/MVA 都在 4.4 语义里，最自洽。
2. 反过来：preview buffer 用 8.1 gralloc 分配，并让 MTK 的
   `StreamImgBuf`（`private_handle_t` 布局）能在 8.1 handle 上工作 ——
   之前实测会崩在 `libcam.client.so+0x44001`，需要 blob patch 或 shim。

### 8.6 hw_get_module 搜索路径（静态确认）

4.4 `libhardware.so` 里 `hw_get_module` 的搜索路径字符串：

```
/vendor/lib/hw
/system/lib/hw
/system/lib
```

**不搜 `/data/cam44`**。所以 4.4 `GraphicBufferExtra` 的
`hw_get_module("gralloc")` 一定拿到 8.1 `gralloc.mt6589.so`。
试过在 compat 里 LD_PRELOAD 拦截 `hw_get_module`（`gralloc_override.c`），
上机后拦截日志没出现、预览仍 0 帧 —— 说明 8.1 linker 下这个跨 so 符号
拦截不可靠（或 MTK 走的是别的路径）。此路暂时搁置。

### 8.7 上机现状与判断（2026-11-26）【历史】

> **历史状态（2026-11-26）**：本节记录的「preview 不出帧」后来已经解决，
> 当前相机 App 预览/拍照/对焦都正常（§0）。下面保留为排查过程的记录。

wnd_test（/data-only，带假窗口）的最新结果：

```
host open=0, start_preview=0
set_parameters=-22（MTK 拒绝我们拼的参数串）
dq 1（只 dequeue 一次，无 enqueue、无帧）
```

后置 sensor 硬件确认正常（§8.4），ISP 在 open 阶段会 init（dmesg 有
ISP_open/EnableClock），但 preview 一直不出帧。

**已经排除**：crash_dump 风暴（已根治）、gralloc 崩（用 4.4 gralloc 后不崩）、
sensor 硬件（后置 ID 正确）、ISP start 返回值（0=成功）。

**仍未定位**：preview 不出帧的确切原因。有两个候选：
1. MVA/ion fd 拿不到（§8.5/§8.6），需要让 4.4 HAL 真正用上 4.4 gralloc
   的 perform（LD_PRELOAD 拦截不行，得靠 **blob patch** 直接改
   `libcam.client.so` 的 `GraphicBufferExtra` 构造）。
2. `set_parameters=-22` 说明我们的参数串有问题，preview-size/format
   没真正设上，ISP 不知道该输出什么格式/尺寸到我们的 buffer。

### 8.8 决定性对照：still 能出帧，preview 不能（2026-11-26）

在同一个 wnd_test 进程里，start_preview（0 帧）之后紧接着 take_picture：

```
test: set_parameters(orig)=0       ← 用 HAL 返回的完整原串，set 成功
test: start_preview=0
test: frames=0 stride=640 ...      ← preview 无帧
test: take_picture=0
test: data 0x100 size=493323       ← ✅ still 拿到合法 JPEG
```

**这推翻了前面几个假设**：

- 4.4 HAL、sensor、ISP、MVA、gralloc **整条硬件链都是好的**
  （否则 still 出不了 JPEG）。所以 §8.5/§8.6 的 "MVA/gralloc 不匹配
  导致无帧" 是**错的**，不再是方向。
- `set_parameters=-22` 是我们自造短串的问题；用 `get_parameters` 的
  原串 set 返回 0，参数没问题。
- 前置 sensor 缺失（"No imgsensor alive"）无害——原厂 4.4 在同样
  无前摄的机器上相机正常。

**唯一差异**：still 走 `take_picture`（走 CamShot/拍照通路，不经过
`DisplayClient::onThreadLoop`）；preview 走
`start_preview → onThreadLoop → dequePrvOps → waitAndHandleReturnBuffers`，
卡在等 ImgBufProvider 回帧。

### 8.9 still 通路在真实 app 下也会崩（2026-11-26）

用 OpenCamera 走 provider 路径（`start_preview` 返回 0、能连上、参数
103 项），点快门后 host 崩溃：

```
host: cmd=16 (auto_focus), cmd=5/6 (get/set params) × 多次
HOST_CRASH pc=b6cd55ca lr=b4d1e50b fault=ddeeaadd
```

`0xddeeaadd` 是 `libcamalgo.so` 的 `drvb_error` 里 MTK 自己写的堆哨兵
（`movw r1,#0xaadd; movt r1,#0xddee`）。**哨兵被破坏 = 有内存越界写了
MTK 的堆**。这和 wnd_test（纯 /data）里 `take_picture` 能成功不同 ——
app 路径会额外走 auto_focus / 反复 set_parameters / 真实 preview 窗口，
触发了越界。

### 8.10 下一步（按优先级，已收敛）

1. 反编译 `waitAndHandleReturnBuffers` / `enquePrvOps`（`0x41bf0`）
   以及 ISP 驱动侧的回调注册，确认"帧完成"事件由谁触发。
2. 在 host 的 `preview_stream_ops` 上给每个 op（lock_buffer / enqueue /
   cancel / set_*）加计数日志，确认 MTK 到底走到哪一步（当前只看到
   `dq 1`，连 `lock_buffer`/mapper lock 都没看到）。
3. 把 `__xlog_buf_printf` 的签名确定下来（dump bufid/tag/fmt 三个寄存器），
   拿到 MTK 的完整日志。

## 9. 对焦问题结案（2026-11-30）

### 9.1 现象
8.1 + 4.4 HAL 桥下，点按对焦马达完全不动；原厂 4.4 系统上对焦正常
（可见明显马达动作）。NVRAM 在救砖时丢失，但**不影响原厂 4.4 对焦**
（4.4 用 blob 内编译的默认校准，不依赖 NVRAM）。

### 9.2 8.1 桥下已确认“全链路通”（全部返回成功）
- `debug.af_mgr.enable=1`（host 启动时设置）后 `AfMgr` 开始扫描，
  `moveMCU` 位置 120→788 全行程；
- `AfMgr sensorDev=1 sensorId=0x4800`，`lensSearch` 正确匹配
  `LensList[1]`(FM50AF)，lensId=1；`m_pMcuDrv` 非 NULL；
- `FM50AF_getDefaultData` 默认行程 `infPos=120 / macroPos=1023` 已由
  `SETINFPOS/SETMACROPOS` 写入驱动；
- `/dev/FM50AF` ioctl 正常：`GET_MOTORINFO`/`MOVETO`/`SETINFPOS`/
  `SETMACROPOS` 全返回 0，`MOVETO` 后位置回读精确跟随（120→500→900）；
- kernel `FM50AF.c` 的 `moveFM50AF`/`s4FM50AF_WriteReg`/`g_sr` 与原厂一致；
- 电源正常：`VGP3(VCAMAF)=2.8V`、`VCAMA=2.8V`、`VGP1/VGP2=1.8V`；
- I2C1 上 A5142 通信正常，FM50AF(1-0018) 已绑定。

**但 VCM 音圈物理上不动、画面不变清晰。** `moveFM50AF` 无论 I2C 写成功
与否都 `return 0`，位置回读只是驱动内部缓存（开环），“ioctl 成功”不能
证明 VCM 真被驱动。

### 9.3 对照实验：写回原厂 4.4 system/boot 后对焦正常
按 `FIRMWARE.md` §2.1 用 eMMC 物理偏移写回原厂 4.4 的 system
（md5 `3db6aaf...`）和 boot（md5 `5bccd01f...`），设备启动 4.4 后
**自动对焦正常**（用户实测，马达有明显动作）。

### 9.4 结论
- 硬件、kernel、4.4 HAL、VCM 电源/I2C 均正常；
- 差异在 **8.1 userspace/桥**：同一 4.4 HAL 在 8.1 的 cameraserver+RPC
  host 环境下 AF 流程全部“成功”但 VCM 不响应，4.4 framework 下正常；
- **不是 NVRAM**（4.4 无 NVRAM 也能对焦）；**不是 property 未设**（已设 1
  并确认扫描）；**不是缺 lens 校准**（已补 infPos/macroPos）。

### 9.5 本轮 host 改动（`b8000-work/poc/camera44/bridge/camera44_host.c`，均未提交）
1. 启动时 `__system_property_set("debug.af_mgr.enable","1")`；
2. `do_open` 后预置 bridge preview window（修 start 早于 set_window）；
3. `start_preview`/`stop_preview`/`set_preview_window` 幂等；
4. `do_open` 后显式调用 `LensCustomInit()`；
5. 用 `FM50AF_getDefaultData` 取默认行程并 `SETINFPOS/SETMACROPOS`；
6. 诊断：读 `AfMgr+0x20/+0x24`（sensorDev/sensorId）。

下一步若继续 8.1 桥方向，重点查 8.1 cameraserver/桥与 HAL 交互中影响
VCM 供电或 I2C 访问时序的因素（预览 buffer/ION/m4u 分配方式），或确认
社区 7.1.2 移植在同一 4.4 HAL 下 AF 是否可用。

## 10. 对焦定位（2026-12-01，本轮新证据）

§9 的结论“全链路都返回成功”是**错的一半**：返回成功不代表 VCM 被驱动。
本轮用两个新工具把事实钉死，并找到一个一直没人看的地方。

### 10.1 工具（都在 `b8000-work/poc/camera44/`，不刷机、不改 /system）

| 工具 | 作用 |
|---|---|
| `lens_mod/` | 内核模块 `b8000_lens.ko`，起一个 `/proc/b8000_lens`，**绕过 /dev/FM50AF、直接 I2C 读写镜头**，还能开关 PMIC LDO / GPIO |
| `lens_mod/myinsmod` | 自带的 `init_module()` 调用器（8.1 的 toybox `insmod` 在这个 3.4 内核上会 `EFAULT`，不能用） |
| `bridge/focus_test` | 通过 8.1 HAL1 proxy 用指定 `focus-mode` 拍照（`/data/local/tmp/f_<mode>.jpg`） |
| `bridge/lens_ctl` | 直接 `/dev/FM50AF` ioctl（MOVETO / GET_MOTORINFO），要 root |

模块编译（用内核自己的 4.7 工具链 + 已准备好的 KERNEL_OBJ）：

```sh
make -C $KERNEL/kernel \
     M=$AOSP/b8000-work/poc/camera44/lens_mod \
     O=$KERNEL/out/target/product/blade10/obj/KERNEL_OBJ \
     ARCH=arm CROSS_COMPILE=$KERNEL/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.7/bin/arm-linux-androideabi- \
     TARGET_PRODUCT=blade10 PROJECT=blade10 modules
```

加载：`myinsmod /data/local/tmp/b8000_lens.ko`（root，SELinux 是 Permissive）。
`echo "cmd" > /proc/b8000_lens`，`cat /proc/b8000_lens` 看最近输出。

### 10.2 事实一：镜头真的不动（客观测量）

- `focus_test infinity` 与 `focus_test macro` 两张 2560x1920 照片**逐像素几乎一样**
  （平均差 1.48/255，边缘能量 3.62 vs 3.65）——如果 VCM 动了，两张的清晰度会差一个数量级。
- 用模块把 DAC 从 0 扫到 1023（两种写格式都试过），预览画面**完全不变**
  （中心区域边缘能量 1.57→1.62，帧间差 0.6~1.9 = 噪声）。
- 结论：DAC 写进去，镜片不动。

### 10.3 事实二：VCM 其实在 **I2C 0x0c**，不是 0x18

`FM50AF.c` 的 probe 里有一行关键代码：

```c
g_pstFM50AF_I2Cclient = client;
g_pstFM50AF_I2Cclient->addr = g_pstFM50AF_I2Cclient->addr >> 1;   /* 0x18 -> 0x0c */
```

4.4 和 8.1 源码都有这一行（板级信息写的是 `I2C_BOARD_INFO("FM50AF", 0x18)`）。
所以内核驱动实际访问的是 **0x0c**。预览时扫总线（模块 `scan`）：

```
found 0x0c (echo)
found 0x36 (A5142 sensor)
0x18 → NACK（根本没有器件）
```

写 0x0c 会 ACK 并且回读 = 写入的字节，寄存器是通的。
**所以“写成功”是真的写到了 0x0c，但镜片不动。**

### 10.4 事实三：原厂 4.4 内核的写格式和源码树**不一样**

把 `$WORK/44/boot.img` 的 XZ 内核解出来（`0x4534` 起），
反汇编 `FM50AF` 的写函数（`0xc0463c64`）：

```asm
ubfx r3, r0, #8, #2        ; (data>>8)&3
mvn/and/mvn  → 0xC4 | 高 2 位
strb r0, [fp,#-0xd]        ; byte1 = data & 0xFF
strb r3, [fp,#-0xe]        ; byte0 = 0xC4 | ((data>>8)&3)
bl   i2c_master_send
```

即原厂格式是 **`{0xC4|((data>>8)&3), data&0xFF}`**（2+8 位）；
而 4.4/8.1 的**源码树**里是 `{data>>4, ((data&0xF)<<4)|g_sr}`（6+4 位）。
原厂的读回解码（`0xc04640b8`）还是 `(b0<<4)|(b1>>4)`——原厂自己读写格式就不一致。
原厂 `FM50AF_Open`（`0xc0463d74`）还会在打开时连写 3 条 2 字节命令
（表在 `0xc0716360`，镜像里是 0），源码版没有。

**但**：用模块按原厂 `0xC4` 格式写 0x0c，镜片依然不动（10.2 已测）。
所以格式不是唯一问题，但这是一个必须修的差异（见 §10.6）。

### 10.5 事实四：电源看起来是开的，但仍然不动

- PMIC（`/sys/devices/platform/mt-pmic/`，读的是真寄存器）：
  `LDO_VGP3_STATUS=1, VOLTAGE=2800`（VCAM_AF = VGP3，原理图 LDO 表确认）；
  VCAMA=2800、VGP1/VGP2=1800、VGP4=2800、VGP6=1800 全开，只有 VGP5=0。
- 模块里 `pmicoff 8` + `pmic 8 2800`（VGP3 断/上电）、`pmic 8 3000`（3.0V）、
  把 VGP4/VGP5/VGP6/VEMC 全部打开、以及 `gpio 94/88/212/211` 各种组合，
  预览画面**都没有变化**（gpio211/212 会让 sensor 复位/熄灭，说明这两个脚确实
  控制 sensor 电源，但不是“镜头电源”开关）。
- 4.4 与 8.1 的 `kdCISModulePowerOn` 对 A5142 的电源顺序基本一致，唯一差别：
  **VCAM_D(VGP1) 原厂 4.4 是 `VOL_1200`，8.1 是 `VOL_1800`**（`kd_camera_hw.c`）。
  这一条和 AF 关系待确认（VCAM_D 是 sensor DVDD，不是 VCM 的 VM）。

### 10.6 现在能确定/不能确定的

确定：
1. 镜片物理不动（客观图像测量）；
2. 驱动写到了对的地址（0x0c），VCM 寄存器 ACK + 回显；
3. AF 算法、ISP 统计、AE、sensor、ISP 整体都是好的（AE 一直在调增益）；
4. PMIC 里所有相机 LDO 的使能/电压寄存器都正常。

不能确定：**为什么线圈没有电流**。剩下的可能只有两类：
- (a) 模块的 AF-VDD（VCM 的 VM）在 8.1 下没真正上电/被别的脚拉低，
  需要万用表量模组 AF-VDD 对地电压（4.4 下应是 2.8V）；
- (b) 这个 VCM 还需要原厂 `FM50AF_Open` 里那 3 条初始化命令（镜像里表是 0，
  但运行时可能被 NVRAM/校准填过）。

### 10.7 下一步（按性价比）

1. **把原厂 4.4 的写格式 + open 初始化搬到 8.1 内核**（`FM50AF.c`），
   重新编译 boot 上机；这是唯一还没试过的“真差异”，不改就永远有个坑。
   模块已经把格式验证手段准备好了（`w4`）。
2. 若格式修好仍不动：**开机进原厂 4.4，用本模块（vermagic 都是 3.4.67，
   可能能直接 insmod）测 `w4`/`w2` 哪个能让镜片动，同时 dump PMIC/GPIO**，
   一次 A/B 就能把“模拟/协议”两类原因分开。
3. 硬件侧：量模组 25 脚(AF-VDD)/AF 供电对地电压（4.4 vs 8.1）。

### 10.8 4.4 实机 A/B 与“黄金对照”（2026-12-01 晚）

#### 10.8.1 刷机与验证

用 `/external_sd/system.img`（md5 `3db6aaf836323985622c696ce99a2ea4`）+ `boot.img`
（md5 `5bccd01fe54e2aacd430367db27637e1`）写回，只写 boot（`mmcblk0` @ `0x2180000`，
`bs=512 seek=68608`）和 system（`mmcblk0p5`），写后回读 md5 一致。

4.4 起来后：`ro.build.fingerprint = Lenovo/LenovoB8000-F/B8000:4.4.2/KOT49H/B8000_A442_001_024_140911_CN_W`；
相机 App 是 **`com.android.gallery3d`**，代码路径 `/system/priv-app/CameraGalleryLite.apk`
（`am start -a android.media.action.STILL_IMAGE_CAMERA` 即可）。
截图中心区域边缘能量 **5.31**（同一场景 8.1 只有 1.4~1.7）——**AF 确实正常**。

#### 10.8.2 运行时电源对照（PMIC 真寄存器）

| LDO（相机预览中） | 4.4 | 8.1 |
|---|---|---|
| `LDO_VGP1` = VCAM_D | **status=0（关）** | **status=1 @1800** |
| `LDO_VGP2` = VCAM_IO | 1 @1800 | 1 @1800 |
| `LDO_VGP3` = VCAM_AF | 1 @2800 | 1 @2800 |
| `LDO_VGP4` | 1 @2800 | 1 @2800 |
| `LDO_VGP5` | 0 @1200（电压设置是 1200） | 0 @2800 |
| `LDO_VGP6` | 1 @1800 | 1 @1800 |
| `LDO_VCAMA` | 1 @2800 | 1 @2800 |

**唯一的实打实差异：VCAM_D(VGP1) 4.4 不打开，8.1 打开到 1.8V。**

（重启后复测一次，数值一致：`VGP1=0`、`VGP2=1@1800`、`VGP3=1@2800`、`VCAMA=1@2800`，
同场景预览中心边缘能量 4.93，AF 正常。）

#### 10.8.3 原厂 4.4 的 `kdCISModulePowerOn`（反汇编，`$WORK/44/kernel`）

`$WORK/44/boot.img` 从 `0x4534` 起是 XZ 压缩的内核，解出来 10 MB，
装载基址 `0xc0008000`。`kdCISModulePowerOn` 在 `0xc04568xx`，其中 hwPowerOn 的调用：

```
c0456800: mov r0, #0xa        ; 10 = VGP5        c0456804: mov r1, #0x4b0  ; 1200 mV
c045680c: bl  hwPowerOn       ;                  （VGP5 先上）
c0456978: mov r0, #7          ; 7  = VGP2 (VCAM_IO/D2)
c045697c: movw r1, #0x708     ; 1800 mV
c0456984: bl  hwPowerOn
c04569b4: mov r0, #0x17       ; 23 = VCAMA（模拟 LDO）
c04569b8: mov r1, #0xaf0      ; 2800 mV
c04569c0: bl  hwPowerOn
c04569d8: mov r0, #8          ; 8  = VGP3 (VCAM_AF)
c04569dc: mov r1, #0xaf0      ; 2800 mV
c04569e4: bl  hwPowerOn
```

关机路径按 VGP5 → VCAMA → VGP2 → VGP3 的顺序 `hwPowerDown`。
**注意：4.4 出货内核把“1.2V 数字电源”放在 VGP5，而不是源码里的 VGP1**——
又一次证明源码树 ≠ 出货二进制。

#### 10.8.4 两边写寄存器格式的硬对照（关键证据）

原厂 4.4 内核 `s4FM50AF_WriteReg` @ `0xc0463c64`：

```
ubfx r3, r0, #8, #2      ; (data >> 8) & 3
strb r0, [fp, #-0xd]     ; buf[1] = data & 0xFF
mvn  r3, r3 ; and r3,#0x3b ; mvn r3,r3   → 0xC4 | ((data>>8)&3)
strb r3, [fp, #-0xe]     ; buf[0] = 0xC4 | hi2
bl   i2c_master_send     ; 2 字节
```

8.1 内核（`KERNEL_OBJ/.../lens/FM50AF.o` 里 `s4FM50AF_WriteReg` 反汇编）：

```
lsr  r0, r0, #4          ; data >> 4
strb r0, [fp, #-22]      ; buf[0] = data>>4
add  ip, r4, ip, lsl #4  ; ip = g_sr + (data<<4)
strb ip, [fp, #-21]      ; buf[1] = ((data&0xF)<<4) | g_sr
bl   i2c_master_send
```

即：**4.4 发 `{0xC4|hi2, lo8}`（2+8 位），8.1 发 `{data>>4, (data&0xF)<<4|sr}`（6+4 位）**。
后者的首字节永远落在 0x00~0x3F，不是芯片认识的无条件命令（芯片要求 0b110001xx），
所以 DAC 寄存器不会更新——这正好解释“I2C 全 ACK、寄存器回显、镜片不动”。

其余两处 4.4 行为（都从反汇编确认）：

- `FM50AF_i2c_probe` @ `0xc046418c`：`ldrh r3,[client+2]; lsr r3,#1; strh r3,[client+2]`
  → **地址 0x18 >> 1 = 0x0c**（和 8.1 一样，芯片在 0x0c）。
- `moveFM50AF` 的读回解码 @ `0xc04640b8`：`(b0 << 4) + (b1 >> 4)`（原厂自己读写格式不一致，
  这个读回值不可信；4.4 实测 `Init Pos 2246`，8.1 实测 64）。
- `FM50AF_Open` @ `0xc0463d74` 在打开时还会连发 **4 条 2 字节命令**（值取自
  `0xc0716360` 的静态表：`94 46 / 9c 6e / a4 84 / 8c 63`），8.1 驱动完全没有这段。
  （这里最初只记了 3 条，漏掉的 `a4 84` 就是镜片不动的根因，见 §14.2 / §15。）

#### 10.8.5 在 4.4 上做“哪种格式能让镜片动”的对照：做不到

- 4.4 内核 `vermagic` 与 8.1 完全一致（`3.4.67 SMP preempt mod_unload ARMv7`，
  见 `$WORK/44/kernel` @ `0x6b9d78`），`CONFIG_MODULES=y`、`MODULE_UNLOAD=y`、
  无模块签名、`/proc/sys/kernel/modules_disabled=0`。
- iovyroot 拿到的 shell：`uid=0`、`CapEff=ffffffffffffffff`，但 `init_module`
  仍返回 `EPERM`（SELinux 是 Permissive，`u:r:shell:s0`），**`b8000_lens.ko` 加载不进去**。
- 4.4 也没有 `/dev/i2c-*`，`/sys/bus/i2c/devices/1-0018/` 只有 name/modalias/uevent，
  没有可以注入的入口。
- 副作用警告：iovyroot 连续跑会让 adb 掉线，**本轮两次直接把机器搞重启了**，
  以后用它要一次性把要做的事写进脚本，别反复起进程。

#### 10.8.6 结论 / 待验证的修复

4.4 拿到的全部证据指向两个**必须修**的差异（按可能性排序）：

1. **`FM50AF.c` 的写格式**（确定性 bug）：8.1 发的字节不是芯片命令格式。
   改成原厂格式：

   ```c
   char puSendCmd[2] = {(char)(0xC4 | ((a_u2Data >> 8) & 0x03)),
                        (char)(a_u2Data & 0xFF)};
   ```

   并补上 `FM50AF_Open` 里那 3 条初始化命令（0x4694 / 0x6e9c / 0x638c）。
2. **`kd_camera_hw.c` 的 VCAM_D**：8.1 把 VGP1 拉到 1.8V，原厂 4.4 根本不打开；
   改成不 power（或对齐 4.4 的 VGP5@1200）。

验证方法（8.1 侧）：改完编 boot 刷回，`lens_mod` 的 `w4`/预览截图已经在 §10.1/§10.2
写好，直接按“DAC 扫描 + 截图像素差”判定即可。

### 10.9 8.1 内核补丁验证（2026-12-02，**成功**）

按 §10.8.6 改了三处并编 boot 上机（boot md5 `9cb0256f646291006dd6579ec971cdc3`）：

1. `FM50AF.c` `s4FM50AF_WriteReg` → 原厂格式 `{0xC4|((d>>8)&3), d&0xFF}`；
2. `FM50AF_Open` 补 3 条初始化命令（`0x94 0x46` / `0x9c 0x6e` / `0x8c 0x63`）；
3. `kd_camera_hw.c` A5142：1.2V 改用 **VGP5@1200**、**不再打开 VCAM_D(VGP1)**、
   上电改成 RST 先拉、PDN 后拉（对齐 4.4）。

**补丁确实生效（逐项核对）**：

| 检查 | 结果 |
|---|---|
| 驱动写出的字节 | dmesg `[FM50AF] wr 620 -> c6 6c`、`wr 120 -> c4 78`（0xC4 格式）✅ |
| 打开时初始化 | dmesg `[FM50AF] Init Pos   2246`——和 4.4 **完全一致**（= 第三条初始化命令 `8c 63` 的回显）✅ |
| PMIC（相机预览中） | `VGP1=0`、`VGP5=1@1200`、`VGP2=1@1800`、`VGP3=1@2800`、`VCAMA=1@2800`——和 4.4 **完全一致** ✅ |
| 芯片是否收到 | 模块 `rd2 12` 读到 `c4 78`（正是 AF 刚写的 120）✅ |
| I2C 失败 | `dmesg | grep "I2C send failed"` = 0 ✅ |

**修复后的实测（2026-12-02 00:36）**：

| 指标 | 修复前 | 修复后 |
|---|---|---|
| 相机 App 预览（中心边缘能量） | 1.31 | **6.89**（原厂 4.4 同场景 4.93~5.31） |
| `focus_test auto` 的 5 MP 照片 | 335 KB，边缘 1.97 | **1 721 096 B，边缘 43.40** |
| AF 行为 | 固定 `moveMCU=120`、`[H]`≈0~49 | 全行程扫描 `418→438→…→788`，再回扫 `620→470→320→220→120` 落点 |
| 手动直写 DAC（模块） | 0..1023 无变化 | 0 = 无限远、1023 = 最近，可听到马达声、画面跟着变 |

**教训（写在这里避免下次再踩）**：

1. §10.9 之前那版“负结果”是**过早结论**：当时镜头恰好停在 AF 评价函数≈0 的位置
   （画面极度离焦 → FV 无信号 → AF 不扫描），再加上取景窗口经桥只有 640×480
   放大会显得更糊，所以“画面没变化”被误读成“镜片不动”。真正判据是**5 MP 照片的
   边缘能量/文件大小**，不是截图。
2. 验证对焦一定要用 `focus-mode=auto`（会做全行程扫描）；continuous-picture 只做
   小步长搜索，镜头离合焦点太远时容易看起来“没反应”。
3. 根因就是 §10.8.4 的写格式：8.1 源码树的 `{d>>4, (d&0xF)<<4|sr}` 首字节
   0x00~0x3F，不是这颗芯片的命令格式（芯片要 `0b110001xx`），所以 DAC 寄存器
   一直没被更新——I2C 全 ACK、读回有回显、但镜片不动。

## 11. 原厂对焦逻辑（需求基线）与 8.1 桥的差距（2026-12-02）

### 11.1 原厂 4.4 的行为（用户实测描述）

**每次点击取景框（触摸对焦）都会重新做一次全焦点扫描**：
从最远端扫到最近端（或反向），在**点击位置对应的 AF 窗口**上计算对焦评价值（FV），
扫描结束后**直接把镜头跳到最清晰的那个位置**，而不是在当前焦点附近做小步长微调。

要点：

1. 触发是“每次点击”，不是只在场景变化时；
2. 搜索范围是**全行程**，不是局部；
3. 评价对象是**点击点**（AF 窗口跟随点击位置），不是固定中心窗口；
4. 结果是“跳到最佳点”，落点与扫描过程中的中间位置无关。

### 11.2 现在 8.1 桥里的差别

| 项目 | 原厂 4.4 | 现在 8.1 桥 |
|---|---|---|
| 触发 | 每次点击都扫 | `autoFocus` 时 HAL 认为“已稳定”就直接回 `notify 0x4 ext1=1`，**不扫** |
| 范围 | 全行程 | 局部（日志里常见 `120→135→150…` 或 `320→220→120` 的小范围） |
| 评价窗口 | 点击位置 | 使用 HAL 下发的 AF 窗口，但与点击的映射未验证 |
| 落点 | FV 峰值 | 停在“FV 稳定”的位置（实测出现停在 DAC=120、FV 只有峰值的 1/5 的情况） |

### 11.3 已确认的事实（本轮实测，供后续对照）

1. **镜头/驱动链路本身是通的**：
   - 内核写格式改成原厂 `{0xC4|((d>>8)&3), d&0xFF}` 后，模块直写 DAC 能让镜片动
     （0 = 无限远端、1023 = 最近端；用户通过取景框+声音确认）；
   - `camera44_host` 长期占着 `/dev/FM50AF` 导致后续会话 `open` EBUSY、`m_pMcuDrv=NULL`、
     AF 完全不动作；内核已改成**允许重复打开**（commit `ce39d78`），现在 root 直开返回 `open=3`。
2. **AF 的 FV 是可用的**：模块扫 DAC 时同步抓 `af_mgr` 的 `[H]`，两个不同场景分别得到
   `DAC≈600 med=1 543 010` 和 `DAC≈768 med=380 863` 的清晰峰，而 AF 停留位置只有 7 万~13 万。
3. **MTK HAL 的 AF 状态机会短路**：`ext1=1` 只是回调，不能证明镜片动过；
   用户观察为准——多次实验中对焦动作并未发生。
4. **已知崩溃**：AF 路径跑起来后，宿主会崩在 `fault=ddeeaadd`（libcamalgo 的 drvb 堆哨兵），
   两个 `camera44_host` 变僵尸、相机 App 闪退；重启后不复现（随机性，属 §8.9 记录的老问题）。

### 11.4 要做的（按原厂逻辑）

目标：**每次对焦请求 = 一次全行程扫描 + 跳到点击窗口的最清晰位置**。

实现路径（按优先级）：

1. **让 HAL 自己做全行程扫描**：确认是不是参数/状态导致的短路
   （`focus-mode` 取值、AF NVRAM 表、`AfMgr::init` 的 `m_bAFStable` 初值）。
   代理里把 **`continuous-picture`** 改写成 `auto`（照片点击对焦需要一次
   完整扫描）；**`continuous-video` 不再改写**，并且 proxy 在
   `get_parameters()` 里把它追加进 `focus-mode-values`（4.4 HAL 的列表里
   没有，但内部映射表支持，见 §12.2 的 mode 3）。这样 LegacyCamera 录像
   模式才会真的 `setFocusMode(CONTINUOUS_VIDEO)`，走 MTK 的 CAF。
   历史尝试：`autoFocus` 前下发 `macro → auto` 踢一脚，效果不稳定
   （受场景/光照影响）。
2. **在桥里自己实现扫描**：`autoFocus` 时由 host 驱动镜头遍历 DAC（例如 0→1023）
   并在每一步读 AF 统计（`AfMgr::getAFBestPos/AF_DEBUG_INFO_T` 或 ISP 的 AFO 统计），
   取峰值位置后再 `moveMCU` 过去，最后按 HAL1 语义回 `CAMERA_MSG_FOCUS`。
   这条不依赖 MTK 的 AF 状态机，能严格复刻“点击→全扫→跳到最佳”。
3. **点击位置 → AF 窗口**：验证 `setAFArea` 的坐标映射（当前日志里点击后窗口是
   `[X]524 [Y]364 [W]231 [H]231`），确保 FV 是在点击区域上算的。

### 11.5 验证判据（由用户判断，不用日志代替）

- 每次点击后：镜片**有可见/可听的动作**，且动作是“走一遍再回来/跳过去”的形态；
- 点击近处物体后画面变清、点击远处后也变清（说明扫的是全行程并跟随点击位置）；
- 以上由用户观察确认，日志只作为辅助（`moveMCU` 序列、`[H]` 曲线、`HOST_CRASH`）。

## 12. 静态逆向原厂 4.4 AF（libfeatureio.so / lib3a.so，2026-12-02）

本节全部来自**原厂 4.4 blob 的静态反汇编**（未改一行代码），并用现有 8.1 桥
实机跑日志做了对照。用的库：
`$WORK/cam44lib/libfeatureio.so`（AF 管理层，带完整动态符号）、
`lib3a.so`（AF 算法）、`libcameracustom.so`（客户定制）、
`libcam.paramsmgr.so`（参数映射）。
反汇编工具：`prebuilts/gcc/.../arm-linux-androideabi-objdump -d --demangle`
（Thumb-2，注意 `nm` 里函数地址最低位是 Thumb 标志，反汇编要 `&~1`）。

### 12.1 两条链路（谁在管 AF）

```
CameraParameters("focus-mode=...")
  -> libcam.paramsmgr (ParamsManager) -> Param_T.i4AFMode
  -> libfeatureio: NS3A::Hal3A::setParams()
       -> NS3A::AfMgr::setAFMode(arg)          @0x3ce90
  -> NS3A::AfMgr::autoFocus()                  @0x3faa0  (只置位，不直接扫)
  -> NS3A 状态机 StateCameraPreview::sendIntent(INTENT_AF=14)  @0x397dd
       -> AeMgr::IsDoAEInPreAF() == 1 ? 等 AE : AfMgr::triggerAF() @0x3ce78
  -> 每帧 AfMgr::doAF() -> IAfAlgo::handleAF(AF_INPUT_T)  @ lib3a:0x1e5e9
       -> 按 LIB3A_AF_MODE_T 分派到 runAFC / runVideoAFC / runMatrixAFS /
          runMF / runAFFullScan ...
       -> 算法把目标位置写进 AF_OUTPUT_T；AfMgr 再下发 LensDrv::moveMCU
```

关键点：**`autoFocus()` 本身不扫**。真正开始扫焦的是 3A 状态机在
`StateCameraPreview` 里收到 `INTENT_AF(14)` 后调 `AfMgr::triggerAF()`；
如果 AE 正在做 pre-AF（`IsDoAEInPreAF()==1`），会推迟到 AE 完成。

### 12.2 模式映射（本次逆向最关键的发现）

`NS3A::AfMgr::setAFMode(int)`（0x3ce90）用一张 TBB 跳表把外部
focus-mode 序号映射成内部 `LIB3A_AF_MODE_T`（1..8）：

| 外部 focus-mode | 外部序号 arg | 内部 LIB3A mode |
|---|---|---|
| continuous-picture | 0 | 2 |
| auto | 1 | 1 |
| continuous-video | 2 | 3 |
| macro | 3 | 4 |
| infinity | 4 | 5 |
| manual | 5 | 6 |
| fullscan | 6 | 8 |

证据：0x3ceb6 的 TBB 表（字节 `04 10 06 08 0a 0c 0e`）+ 0x3ceda..0x3ced6
的 `movs r0,#1/2/3/4/5/6/8`。外部序号的顺序与原厂相机 App 里
`focus-mode-values=auto,continuous-picture,continuous-video,macro,infinity,manual,fullscan`
一致（该串来自 `$WORK/CameraGalleryLite.apk` 的 classes.dex）。

内部 mode 在 `AfAlgo::handleAF`（0x1e5e9）里再分派一次（TBB @0x1ea0e，
表字节 `04 16 1a 04 22 22 25 28`），vtable 基址 0x33b70、对象 vptr=0x33b78：

| 内部 mode | 调用的算法（vtable 偏移） |
|---|---|
| 1 / 4 | `runMatrixAFS`(+0x58) 或 `runVideoAFC`(+0x5c)（看 +0x1940 标志） |
| 2 | `runAFC`(+0x60) 或 `runVideoAFC`（看 +0x1944） |
| 3 | `runAFC` |
| 5 / 6 | `runMF`(+0x64)（手动对焦，直接给位置） |
| 7 | `runAFCalibration`(+0x68) |
| 8 | **`runAFFullScan`(+0x6c)** |

所以：

- `focus-mode=auto` → 内部 1（`runMatrixAFS` / `runVideoAFC`）
- `focus-mode=continuous-picture` → 内部 2（`runAFC`）
- `focus-mode=manual` → 内部 6（`runMF`，不动镜头）
- **`focus-mode=fullscan` → 内部 8（`runAFFullScan`，真正的全行程扫描）**

### 12.3 `AfAlgo::runAFFullScan()`（0x1a3c1）实现

状态机在 `[algo+0x21c0+0x2c]`：

1. 状态 1：调 `isAFMotorStop`（vtable+0x50），马达没停就等；
2. 从当前内部位置 `[algo+0x2200+0x0c]` 开始，每次加一个步长；
3. 步长固定为 **1**（0x1a3fc 处 `str 1`；只有内部上限 >1022 时才变 2）；
4. 上限 `[algo+0x4200+0x7c]`（大于 1022 时按 1022）；
5. 每步等待马达停 → 读 FV → 记录；
6. 到上限后（状态 4）算 `getGMR`/最佳点，`setAFParam(10, bestpos, 0)`，
   状态 6 结束。

**实测扫描速度**：`focus_test fullscan`（改完 `/dev/FM50AF` 重复打开之后）
镜头位置 120 → 431，约 5.6 DAC/s（≈0.18 DAC/帧），因为每步都要等马达停。
扫完 120..1022 需要 ~160 s，是**工程全扫**，不适合每次点击。

`AfMgr::setFullScanstep(int)`（0x3d631）把步长存到 `AfMgr+0x48`，由
`Hal3A::setParams` 从 `Param_T+0x30` 灌进去；对应
`eng-focus-fullscan-frame-interval`，但实测设 1 / 30 都不改变扫描速度
（`runAFFullScan` 用的是写死的 1，这个参数在 4.4 这条路径上没被用）。

### 12.4 调试开关（`AfAlgo::handleAF` 每帧 property_get）

原厂 blob 里每帧读这些属性（字符串在 lib3a.so `.rodata` 0x2c009 起）：

| 属性 | 作用 |
|---|---|
| `debug.af.trigger` | 变化时执行 `setAFMode(1)` + `triggerAF()`（命令行强制 AF） |
| `debug.af.frame` | 帧计数 |
| `debug.af.scan` | 扫描模式/调试路径（`runVideoAFC` 里 `==1` 时走 30 步的调试分支） |
| `debug.af.inf` | 无穷远位置 |
| `debug.af.enable` | AF 总开关 |
| `debug.aftuning.enable/TH0/TH2/minth/gmr1/gmr2/gmr3/gsthr/fvthr` | 调阈值/GMR |

### 12.5 原厂 AF 的日志（可以作为“到底扫没扫”的硬证据）

`__xlog_buf_printf` 的格式串（lib3a.so）：

```
[AfAlgo][handleAF]Mode=%d,Status=%d,StatusC=%d,AFSTrigger=%d,
    AFC_FirstTime=%d,StepPos=%d,PreRunCnt=%d,IsMonitorFV=%d,AFMark=%d,AFCounter=%d
[AfAlgo][INIT ][pos]%4d [fv]%lld ...        (老式单次 AF 状态机)
[AfAlgo][WAIT2]/[SEEK ]/[PRRUN]/[FOCUS_POS]
[AfAlgo][MAIN_THRES]%d [SUB_THRES]%d ...
[AfAlgoC]AFing[Idx]%d:[Pos]%4d [H]%lld ...
[AfAlgoC][(DIRCHG)no peak and stop]
[AfAlgoC][CurrPos]/[PosIdx]
[AppVAFC][AF_SCANMODE][Step]%d
```

`Mode=` 就是 12.2 表里的内部模式；`AFSTrigger=1` 表示 3A 状态机已经把
trigger 送进算法。

### 12.6 实机对照（2026-12-02，provider 重启后）

1. **模式映射验证**（`focus_test <mode>`，只 set_parameters + preview）：
   - `auto` → `handleAF Mode=1`
   - `continuous-picture` → `Mode=2`
   - `manual` → `Mode=6`（位置固定在 120 不动）
   - `fullscan` → `Mode=8`，位置 120→431 缓慢上扫
2. **点击取景框（触控对焦）**：
   - `handleAF Mode=1 ... AFSTrigger=1 ... IsMonitorFV=0`
   - 算法确实扫了：`[AfAlgoC]AFing[Idx]0..19`，
     `[Pos] 120 135 150 170 194 218 232 264 296 328 368 418 438 488 538 588 638 688 738 788`
   - 但整段 `[H]` 都在 355k 左右（几乎不变），最后
     `[AfAlgoC][(DIRCHG)no peak and stop]`、`[PosIdx]4 [Cur]788 [Target]120`
     ——算法把镜头从 788 拉回 120（无穷远）后停止。
3. **同一时刻用模块直写 DAC 扫 FV**（`/proc/b8000_lens wb 12`，
   0/200/400/600/800/1000 各停 3 s，取 `[H]` 中位）：
   401502 / 401177 / 402520 / 401138 / 400255 / 400464 —— **整条曲线是平的**。

结论（事实层面）：在这个场景里 FV 与镜头位置无关，算法判“无峰值”是正确的；
不是算法没跑。要让 AF 有意义，必须对着有纹理/有景深的物体测。

### 12.7 与“原厂每次点击全扫”的对应关系

原厂确实有两条“扫”的路径：

- `focus-mode=auto`（内部 1）→ `runMatrixAFS` / `runVideoAFC`：这是
  相机默认路径，点击时做一次搜索（日志里就是 12.6 的 `AFing[Idx]` 序列），
  找到峰就停在峰上；
- `focus-mode=fullscan`（内部 8）→ `runAFFullScan`：固定步长 1 的
  **全行程**工程扫描，慢（~160 s 全程）。

原厂相机 App 的 `focus-mode-values` 里同时暴露了 `manual` 和 `fullscan`，
但默认是 `auto`；用户看到的“每次点击重新扫”对应的是 `auto` 路径的
一次完整搜索（`AFing[Idx]` 从 120 一路往上走），不是 `runAFFullScan`。

### 12.8 下一步（按优先级）

1. **在有纹理的场景重新测 `auto` 点击对焦**：现在 `AFSTrigger=1` 已经
   证实通路是通的，缺的只是 FV 曲线有峰。若对着近物（30~50 cm）能出现
   `[H]` 明显上升并停在某个 Pos，就说明原厂逻辑本身已经工作。
2. 如果峰的判定仍不对，调 `debug.aftuning.fvthr / minth / TH0 / TH2` 或
   `debug.af.scan`，对照 `[AfAlgoC]AFing` 的 `[Thr]` 与 `[H]`。
3. 如果需要的正是“每次点击全行程”，再考虑把 `focus-mode=fullscan`
   接进点击路径（但它 ~160 s，必须先让 `runAFFullScan` 的步长可调，
   或者在桥里按 FV 自己扫）。

## 13. 原厂相机 App 的 AF 流程（classes.dex 静态逆向，2026-12-02）

对象：`$WORK/CameraGalleryLite.apk`（原厂 4.4 `com.android.gallery3d`）。
工具：AOSP `out/host/linux-x86/bin/dexdump -d`（JADX 不可用），按
`com.android.camera.*` 的类/方法逐条看 Dalvik。

### 13.1 点击取景框（触控对焦）

```
Camera.onSingleTapUp(x,y)
  -> FocusManager.onSingleTapUp(II)
       1) 若 mFocusArea 存在且 mState 为 1/3/4，先 cancelAutoFocus()
       2) calculateTapArea(...) 生成 focus area（系数 1.0）和
          metering area（系数 1.5），并更新对焦框 UI
       3) mListener.stopFaceDetection()
       4) mListener.setFocusParameters()
       5) 若 mFocusAreaSupported -> private autoFocus()
             -> mListener.autoFocus()   // 真正调 Camera.autoFocus()
             -> mState = STATE_FOCUSING(1)
```

`PhotoActor.setFocusParameters()` -> `Camera.applyParameterForFocus(true)`
（post 到 `Camera$12.run`）-> `SettingChecker.applyFocusCapabilities(true)`：

```
setAutoExposureLock(FocusManager.getAeLock())
setAutoWhiteBalanceLock(FocusManager.getAwbLock())
setFocusAreas(FocusManager.getFocusAreas())
setMeteringAreas(FocusManager.getMeteringAreas())
CameraActor.handleFocus()
setFocusMode(FocusManager.getFocusMode())     // <-- 关键
applyContinousCallback()
```

`FocusManager.getFocusMode()`（0xd98b8）逻辑：

1. `mOverrideFocusMode != null` -> 直接返回（视频/场景会强制
   continuous-video / infinity / macro 等）；
2. `mFocusAreaSupported && mFocusArea != null`（即刚点过屏幕）-> **"auto"**；
3. 否则用 `mContinousFocusMode`（continuous-picture）；
4. 否则从 `mDefaultFocusModes` 里挑第一个受支持的。

### 13.2 快门

```
onShutterDown():
   - 若需要，锁 AE/AWB
   - setFocusParameters()
   - needAutoFocusCall() ? autoFocus() : 不调用
onShutterUp():
   - 若正在对焦 -> cancelAutoFocus()
   - 解锁 AE/AWB，setFocusParameters()
doSnap():
   - readyToCapture() ? (needAutoFocusCall()? capture() : 若 FOCUSING 则
     STATE_FOCUSING_SNAP_ON_FINISH) : ...
```

`needAutoFocusCall()` 只在 focus-mode 为 `infinity` / `fixed` / `edof`
时返回 false；`auto`/`continuous-*`/`macro` 都返回 true。

### 13.3 结论

**原厂 App 从头到尾没有设置过 `focus-mode=fullscan` 或 `manual`**（这两个值
只出现在 `focus-mode-values` 支持列表里，属于工程/调试模式）。点击和快门
用的都是 `focus-mode=auto`：

- 点击：`setFocusAreas` + `setFocusMode("auto")` + `autoFocus()`；
- 快门：先 `autoFocus()`（除非 infinity/fixed/edof），再 capture。

所以用户看到的“每次点击重新扫”= 原厂 HAL 在 `auto` 模式下的 AF 搜索
（`[AfAlgoC]AFing[Idx]` 从 120 一路往上走），不是 App 层调了 fullscan。

## 14. 4.4 内核 FM50AF 的静态对照（修正 §10.8.4 / §10.8.6）

用两份 4.4 内核做对照：
`$WORK/44/vmlinux`（3.4.5，带符号）和
`$WORK/44/kernel`（3.4.67，装载基址 0xc0008000，出货 4.4 boot）。

### 14.1 i2c 地址：board info 必须写 0x18，不能写 0x0c

4.4 `FM50AF_i2c_probe`（`$WORK/44/vmlinux` @0xc03a0590）：

```
c03a05ac: ldrh r3, [r6, #2]    ; client->addr = 0x18
c03a05b8: lsr  r3, r3, #1      ; >> 1 -> 0x0c
c03a05c0: strh r3, [r6, #2]    ; 回写
```

8.1 源码 `FM50AF_i2c_probe()` 里也是同一句：

```c
g_pstFM50AF_I2Cclient->addr = g_pstFM50AF_I2Cclient->addr >> 1;
```

即：`kd_lens_dev` 的 `addr` 是 **8 位写地址 0x18**，probe 再右移成 7 位 0x0c，
`mt_i2c_xfer` 最后 `addr << 1` 上总线（wire 0x18）。

**教训**：2026-12-02 曾把 board info 直接改成 0x0c，结果 probe 再右移成
0x06，i2c 全部 NACK（dmesg 里 `FM50AF: I2C send failed!!`）。
这与“模块直写 0x0c ACK”不矛盾：模块的 `i2c_msg.addr=0x0c` 也会被
`addr << 1` 成 wire 0x18。board info 已改回 0x18。

### 14.2 开机的 4 条命令：之前漏了 `a4 84`

4.4 `FM50AF_Open` @0xc0463d74 从静态表 `0xc0716360` 依次发 **4 条** 2 字节命令：

```
表内容: 94 46 00 00 | 9c 6e 00 00 | a4 84 00 00 | 8c 63 00 00
发送顺序: 94 46 -> 9c 6e -> a4 84 -> 8c 63
```

（代码：`ldrh` 取表中 4 个 halfword，分别写入栈上 4 个 2 字节缓冲，
再连调 4 次 `i2c_master_send(..., 2)`。）

§10.8.4 当时只抄了 3 条（`94 46`、`9c 6e`、`8c 63`），**漏了 `a4 84`**。
这条很可能就是 VCM 进入工作模式/伺服使能的关键：缺了它，i2c 仍然 ACK、
寄存器回显正常，但镜片不动（与用户观察完全一致）。
已在 `FM50AF.c` 里补上，顺序与 4.4 一致。

### 14.3 `moveFM50AF` 的其余逻辑与 8.1 源码一致

4.4 `FM50AF_Ioctl` 的 MOVETO 分支（`$WORK/44/kernel` @0xc0463fa8）：

```
if (pos > MACRO || pos < INF) return -EINVAL;
if (Opened == 1) { 读回 InitPos;  Curr = InitPos;  Opened = 2; }
if (Curr == pos) return 0;
g_u4TargetPosition = pos;
s4FM50AF_WriteReg(pos);      // 只有写成功才 Curr = Target
```

与 8.1 源码一致。写格式 §10.8.4 已核对为 `{0xC4|((d>>8)&3), d&0xFF}`。

## 15. AF 修复完成（2026-12-02，实机确认）

### 15.1 最终根因

原厂 4.4 `FM50AF_Open` 会发 **4 条**开机命令：

```
94 46 → 9c 6e → a4 84 → 8c 63
```

8.1 驱动/之前的补丁只有 3 条，漏了 `a4 84`。缺它时：

- i2c 每次写都 ACK；
- DAC 寄存器能回读（`rd2` 回显刚写的字节）；
- 但 **VCM 不进入工作模式，镜片不动**；
- `AfMgr::doAF()` 的 `moveMCU` 位置只是软件变量，所以日志里的
  `[moveMCU] 120→788→120` 是“假的位置”。

补上 `a4 84` 后，AF 扫描时镜片真实移动，点击/快门对焦正常（用户实机确认）。

### 15.2 内核最终状态

`android_kernel_lenovo_b8000-new`：

```
24707ea2ec8 camera: send the 4th FM50AF open command (a4 84) so the VCM actually moves
ce39d78fb69 camera: allow re-opening /dev/FM50AF so AF survives a second camera session
727587eebb4 camera: write the FM50AF DAC in the vendor 4.4 format so AF works
```

要点（三处缺一不可）：

1. 写格式 `{0xC4|((d>>8)&3), d&0xFF}`（`727587e`）；
2. 允许重复打开 `/dev/FM50AF`（`ce39d78`）；
3. 开机 4 条命令，含 `a4 84`（`24707ea`）。

`kd_lens_dev` 必须是 8 位地址 `0x18`：`FM50AF_i2c_probe()` 会 `addr >>= 1`
成 7 位 `0x0c`，`mt_i2c_xfer` 再 `<<1` 上总线（wire 0x18）。写成 `0x0c` 会
变成 0x06，i2c 全 NACK（见 §14.1）。

### 15.3 工作 boot

- `$BLOBS` 里的 boot 备份（6 MiB，md5 `19efd86791a822116d9883bd28fe945e`）
- md5 `19efd86791a822116d9883bd28fe945e`

### 15.4 桥/App 侧

- 原厂 App 触控/快门都是 `focus-mode=auto` + `focus-areas` +
  `autoFocus()`，不设置 `fullscan`/`manual`（§13）；
- 之前 proxy 里的 `macro → auto` “踢一脚”实验**已从源码移除**
  （`b8000-work/poc/camera44/bridge/camera_proxy.c` 已恢复为直接
  `autoFocus`）；最终修复只在内核，proxy 不需要额外动作。

### 15.5 复现/验证步骤

1. 刷这份 boot 备份（`boot.img`，mmcblk0 @0x2180000，
   `bs=512 seek=68608 count=12288`）；
2. 打开相机，点取景框；
3. `dmesg | grep FM50AF` 应看到 `wr 120/135/150/.../788/...`；
4. 镜片应有可见/可听动作，画面在点击位置附近变清晰（由用户判断）。
