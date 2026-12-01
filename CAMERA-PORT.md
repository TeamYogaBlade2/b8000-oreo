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

### 7.6 当前状态（2026-11-25 收尾）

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
  真实应用的取景显示、Camera2 API（设备是 HAL1，本来就不支持）。

### 7.7 下次重来的顺序（每步都可单独回滚）

1. 只装 provider + `-impl` 库 + proxy（静态枚举，不开 4.4 HAL）→
   验证 `dumpsys` 认到 1 台、空转稳定。**这一步已验证通过**。
2. 装 host，去掉 `/data/cam44/liblog.so`，只测 `open/close`（不 preview）。
3. 再用真实 surface 的 preview 桥（proxy 从 8.1 窗口 dequeue，把
   gralloc fd 传给 host，host 构造 MTK private_handle 给 HAL），
   而不是让 HAL 写我们自建的 buffer。
4. 每步都要：核对 md5、盯 `logcat | grep -c crash_dump32`、
   盯 `free -m`，出问题立刻按 `poc/camera44/ROLLBACK.md` 回滚。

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
- 设备上有 `libmtk_shim.so`（AOSP 侧给 8.1 gralloc 补 MTK 扩展的 shim），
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

### 8.7 上机现状与判断（2026-11-26）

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

### 9.5 本轮 host 改动（`poc/camera44/bridge/camera44_host.c`，均未提交）
1. 启动时 `__system_property_set("debug.af_mgr.enable","1")`；
2. `do_open` 后预置 bridge preview window（修 start 早于 set_window）；
3. `start_preview`/`stop_preview`/`set_preview_window` 幂等；
4. `do_open` 后显式调用 `LensCustomInit()`；
5. 用 `FM50AF_getDefaultData` 取默认行程并 `SETINFPOS/SETMACROPOS`；
6. 诊断：读 `AfMgr+0x20/+0x24`（sensorDev/sensorId）。

下一步若继续 8.1 桥方向，重点查 8.1 cameraserver/桥与 HAL 交互中影响
VCM 供电或 I2C 访问时序的因素（预览 buffer/ION/m4u 分配方式），或确认
社区 7.1.2 移植在同一 4.4 HAL 下 AF 是否可用。
