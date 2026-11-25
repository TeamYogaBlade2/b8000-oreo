# B8000 后置摄像头移植调查（2026-11-25）

> 结论先说：内核和 sensor 驱动是齐的，但原厂 4.4.2 camera HAL 是 HAL3
> blob，深度依赖 4.4 的 framework 库，不能直接塞进 8.1 的 camera
> provider。真正可走的路只有“4.4.2 HAL 独立进程 + 8.1 HAL1 桥”，
> 这是一个大工程，未完成。

## 0. 当前状态

| 项目 | 状态 |
|---|---|
| 内核 camera/ISP/imgsensor 驱动 | ✅ 已内置（A5142 + ov9760 + CAM_CAL） |
| 设备节点 | ✅ `/dev/kd_camera_hw*`、`/dev/camera-*`、`/dev/CAM_CAL_DRV`、`/dev/FM50AF` |
| 节点权限 | ✅ `b8000-camera.rc` 设成 `system:camera 0660` |
| 8.1 camera provider | 🚧 AOSP 源码可编译，但未加入构建（桥未完成） |
| 4.4.2 camera HAL | ✅ 独立进程 PoC：`dlopen`/枚举 `cameras=1`/`open(0)` 全部成功 |
| 8.1 应用拍照/预览 | 🚧 需要 HAL1 桥（PoC 已验证 HAL 可用） |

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

从 `all1` 的 system 分区（0x4700000，1 GiB，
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

## 4. 可行路线（未实施）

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
- 8.1 camera provider 已验证可编译
  （`android.hardware.camera.provider@2.4-service`），但在有可用 HAL
  之前**不加入构建**，避免 init 重启循环；
- `USE_CAMERA_STUB` 在 8.1 里已经不起作用（provider/HAL 分离），
  保留它只是历史遗留。

## 6. 桥 PoC（2026-11-25，已通过）

按路线 A 先做了独立进程 PoC，完整步骤/源码见
`poc/camera44/README.md`。结果：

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

## 7. 下一步：真正的桥

PoC 证明了“4.4 HAL 能在独立进程里跑”。桥需要：

1. 常驻 4.4 HAL host 进程，加载 `camera.default.so` 并持有
   `camera_device_t`；
2. 8.1 侧实现 HAL1 `camera_module_t`/`camera_device_t` 代理，通过
   Unix socket/binder 转发枚举/open/device ops；
3. preview/still buffer 跨进程：host 侧 4.4 `ANativeWindow`/
   `camera_memory_t` 回调，8.1 侧转成 gralloc fd/`ANativeWindow`；
4. 先做 still capture，再做 preview。

在桥完成前，camera provider 仍不加入系统镜像。
