# B8000 后置摄像头移植调查（2026-11-25）

> 结论先说：内核和 sensor 驱动是齐的，但原厂 4.4.2 camera HAL 是 HAL3
> blob，深度依赖 4.4 的 framework 库，不能直接塞进 8.1 的 camera
> provider。真正可走的路只有“4.4.2 HAL 独立进程 + 8.1 HAL3 桥”，
> 这是一个大工程，未完成。

## 0. 当前状态

| 项目 | 状态 |
|---|---|
| 内核 camera/ISP/imgsensor 驱动 | ✅ 已内置（A5142 + ov9760 + CAM_CAL） |
| 设备节点 | ✅ `/dev/kd_camera_hw*`、`/dev/camera-*`、`/dev/CAM_CAL_DRV`、`/dev/FM50AF` |
| 节点权限 | ✅ `b8000-camera.rc` 设成 `system:camera 0660` |
| 8.1 camera provider | 🚧 AOSP 源码可编译，但未加入构建（没有可用 HAL） |
| 4.4.2 camera HAL | ❌ 不能直接加载（ABI/namespace 不兼容） |
| 8.1 应用拍照/预览 | ❌ 暂无 |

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

### 路线 A：4.4.2 HAL 独立进程 + 8.1 HAL3 桥（唯一现实路线）

1. 把 4.4.2 HAL 及全部 4.4 依赖放到私有目录（例如
   `/vendor/camera44/lib`），用独立进程 + 私有 linker namespace 运行；
2. 该进程 `dlopen` `camera.default.so`，实现 `camera_module_t` 的
   `open`/`get_number_of_cameras`/`get_camera_info`；
3. 8.1 侧实现一个 HAL3 `camera3_device_ops_t` 代理，把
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

## 6. 下一步建议

如果继续，先做路线 A 的 PoC：

1. 把 4.4.2 camera HAL + 依赖打包到设备私有目录（网络 adb 现在可用，
   传输不再是瓶颈）；
2. 写一个独立进程 `camera44_probe`，`dlopen` HAL、设置 MCLK/ISP、
   调用 `get_number_of_cameras`/`get_camera_info`，确认能拿到 A5142；
3. PoC 通过后再写 8.1 HAL3 代理和 buffer/metadata 转发。

在 PoC 成功前，不建议把 camera provider 加进系统镜像。
