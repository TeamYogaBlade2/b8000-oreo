# 摄像头桥（4.4.2 MTK HAL → 8.1 HAL1 proxy）

设备：Lenovo B8000-F（MT6589），8.1 系统里跑原厂 4.4.2 的 camera HAL。

```
Camera1 应用 / cameraserver (8.1)
        │  ICameraDevice (HIDL 1.0)
        ▼
camera-provider-2-4  (8.1, /system/vendor/bin/hw)
        │  hw_get_module("camera") → HAL1
        ▼
camera.default.so    (本目录 camera_proxy.c，HAL1 proxy，module_api_version=1.0)
        │  抽象 Unix socket @camera44（控制 + 事件两条连接）
        ▼
camera44-host        (本目录 camera44_host.c，私有 4.4 库环境)
        │  dlopen /data/cam44/camera.default.so（原厂 HAL）
        ▼
原厂 MTK 4.4.2 HAL：libcam.device1 → camadapter → campipe/camshot → libcamdrv
        ▼
/dev/kd_camera_hw_bus2, /dev/camera-isp, /dev/CAM_CAL_DRV, /dev/FM50AF
```

## 为什么必须两个进程

原厂 HAL 依赖 4.4 的 `libutils/libbinder/libgui/libui/libcamera_client/libskia`
等库，它们的 C++ ABI 与 8.1 的同名库不兼容；直接塞进 provider 进程会符号
串味崩掉。宿主进程只用私有 4.4 库 + 8.1 libc，8.1 侧只保留一份薄 proxy。

## 关键点

- 原厂 HAL 是 HAL3 **模块**，但设备上报 `device_version=0x100`（HAL1），
  所以 provider 走内置的 HAL1 wrapper；cameraserver 只允许 **Camera1 API**，
  Camera2 只走 legacy（CameraX 的预览 + ImageAnalysis/扫码已通，见
  `../../../CAMERA-PORT.md` §0.2）。
- `camera.default.so`（4.4）里 `libcam_platform.so` 的加载路径被补丁成
  `/data/cam44/libcam_platform.so`（同长度替换）。
- `cam44_compat.so`（LD_PRELOAD）：
  - `free` 跳过落在 .so 静态数据区的指针（4.4 `String8::emptyString`）；
  - `ioprio_get/set`、3 个 old ARM C++ EH 符号；
  - 日志入口全部静默（`cam44_logshim.c`）。**`/data/cam44/liblog.so`
    必须存在**（MTK 的 `__xlog_buf_printf` 会绕过 `__android_log_print`
    直接进真 liblog，只 stub 4 个入口不够），而且必须
    **符号齐全**：crash_dump32 需要的那 10 个 liblog 符号一个都不能少，
    否则崩溃会演变成无限递归风暴（见 `../ROLLBACK.md` §4）。
    用 `../patch/check_logshim.sh` 校验；
  - 4.4 `preview_stream_ops` 假窗口：MTK 不跑 preview 就不给拍照，
    真实 buffer 用 8.1 gralloc（`/system/vendor/lib/hw/gralloc.mt6589.so`）
    分配，MTK 要读 private_handle 字段和 ion fd；
  - `GraphicBufferMapper::lock/unlock`、`GraphicBuffer::lock/unlock`
    转发给真正的 4.4 `libui.so`（注意是 C++ 成员函数，第一个参数是 this）。
- MTK 私有 msg type：JPEG 走 `0x80000000`，内容是「8 字节头 + 完整 JPEG
  + 填充」；proxy 会找出 SOI/EOI 并转成标准的
  `CAMERA_MSG_COMPRESSED_IMAGE`。

## 构建

```sh
./build.sh            # 产物在 ./out
```

## 部署（当前手工流程）

宿主侧（`/data/cam44`）是原厂 4.4 依赖闭包（62 个 .so，约 18 MB），
见 `b8000-work/poc/camera44/closure.py`。系统侧需要：

```
/system/vendor/bin/camera44_host                        0755
/system/vendor/bin/hw/android.hardware.camera.provider@2.4-service 0755
/system/vendor/lib/hw/camera.default.so                 0644
/system/etc/media_profiles.xml                          0644
/system/vendor/etc/init/camera44-host.rc                0644
/system/vendor/etc/init/camera-provider-2-4.rc          0644
/system/vendor/manifest.xml（加 ICameraProvider/legacy/0 条目）
```

只有 **provider** 有 init 服务（`class hal`，必须写
`seclabel u:r:init:s0`，否则 init 算不出 SELinux 域会静默禁用服务，
见 `../../../CAMERA-PORT.md` §7.8）。`camera44_host` 不在开机启动：proxy 在
第一次 `open()` 时 fork/exec 它（带 `LD_LIBRARY_PATH/LD_PRELOAD`），
宿主 `main()` 立刻 `unsetenv` 这两个变量（避免污染 crash_dump32）。

## 当前状态（2026-12-04）

**已部署并可用**：provider 2.4 + 本 proxy + `/system/vendor/bin/camera44_host`
+ `/data/cam44` 的 4.4 闭包 + `/system/etc/media_profiles.xml`。
Camera App 的预览、2560×1920 拍照、触控对焦、720p（1280×720）H.264+AAC
录像都正常（见 `../../../CAMERA-PORT.md` §0/§0.1）；Camera2 legacy/CameraX
的预览 + ImageAnalysis（扫码）也已通（见 §0.2）。720p 已走 4.4 MTK
硬编码器（`libMtkOmxVenc.so`，实测约 22 fps，CPU 占用极低）；软编码器
`OMX.google.h264.encoder` 仍在列表里可回退。

**录像要点**（细节和踩坑记录见 `../../../CAMERA-PORT.md` §0.1）：

- proxy 的 `start/stop/recording_enabled/release_recording_frame` 已改成
  RPC 到 host；`recording_enabled` 用 proxy 自己的 `g_recording` 回答
  （MTK HAL 未录像时也返回 1）。
- proxy 的视频帧池是 **A/B 两组、每组 8 个**，每次 `start_recording` 切换
  一组。停止时 encoder 里没归还的帧会永久占住 slot；不切换的话，几轮录像
  后可用 slot 不够编码器启动流水线，puller 会卡在 `CameraSource::read()`，
  停止时 `setStopTimeUs()` 同步等 puller → ANR。旧组迟到的 release 指向
  旧内存，当前组不匹配，直接忽略。
- proxy 必须拒绝 `store_meta_data_in_buffers(true)`，让 8.1 回落到
  `DATA_CALLBACK_YUV`；否则编码器被配成 native-handle 输入，创建就失败。
- host 每帧拷完立刻调 4.4 HAL 的 `release_recording_frame(data->data)`；
  不还 buffer 的话 MTK HAL 发 10 帧就停，停止录制会 ANR。
- host 的 `get_memory` 必须 mmap `fd >= 0` 的 ION/ashmem（MTK 4.4 的
  video/preview buffer 都是它分配好传 fd 过来的）；忽略 fd 会得到全 0 帧
  （录像纯绿）。大块录像 buffer 在 `stop_recording`/`close` 时统一
  `munmap`（见 `../../../CAMERA-PORT.md` §0.3），不回收会泄漏 ION。
- MTK 的 `yuv420p` 实际是 YV12，proxy 在转发前交换两个色度平面成 I420，
  颜色才对。
- 录像对焦：4.4 HAL 的 `focus-mode-values` 不含 `continuous-video`，而
  LegacyCamera 只有看到它才会设置；proxy 在 `get_parameters()` 里把它追加
  进列表并原样透传（`continuous-picture` 仍改写成 `auto` 给照片点击对焦），
  录像才会走 MTK 的 CAF（内部 mode 3 / runAFC）。

> 2026-11-25 的历史状态是「未部署、设备已回滚」，那一轮的记录见
> `../ROLLBACK.md`，不要当成现状。

## 测试

```sh
# 直接测 proxy（不需要 provider）
su 0 sh -c 'cd /data/cam44 && LD_LIBRARY_PATH=/data/cam44 \
  ./proxy_test /data/cam44/camera_proxy.so capture'
# 或 enum / open 两种模式：只枚举 / 打开+参数
```
