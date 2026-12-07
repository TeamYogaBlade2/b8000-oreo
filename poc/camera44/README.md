# 4.4.2 camera HAL bridge PoC（2026-11-25）

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [../../PATHS.md](../../PATHS.md)。
> 后续进展：桥已经实现并部署，相机 App 的预览 / 2560×1920 拍照 / 触控
> 对焦 / 720p（1280×720）H.264+AAC 硬编码录像可用；Camera2 legacy/CameraX
> 的预览 + 扫码也已通。当前状态见 `../../CAMERA-PORT.md` §0/§0.1/§0.2/§0.3；
> 本文只记录最初的 PoC 验证。

目标：证明原厂 4.4.2 HAL 可以在 **8.1 进程**里用私有 4.4 库加载、枚举并
`open` 后置 A5142，为独立进程桥做可行性验证。

## 结果

```
dlopen ok
module: id=camera name=MediaTek Camera Module api=513.256
calling get_number_of_cameras
cameras=1
calling get_camera_info(0)
camera 0: ret=0 facing=0 orientation=0 devver=0x100
methods=0xb6176004 open=0xb61723bd
No Customer Sensor Init File Exist
open(0): ret=0 dev=0xb6be6008 tag=0x48574454 version=0x100
rc=0
```

- `cameras=1`：后置 A5142；
- `facing=0`（BACK）；
- `device_version=0x100`（HAL1 device，HAL 模块本身是 3.0）；
- `open(0)` 返回 0，拿到 `camera_device_t`；
- 内核侧同时看到 CAM_CAL OTP 读取和 ISP 初始化。

## 1. 从原厂镜像提取依赖闭包

```sh
A=$FIRMWARE/all1
mkdir -p $WORK/dump44
dd if=$A of=$WORK/dump44/system.img bs=1048576 skip=71 count=1024
# md5 3db6aaf836323985622c696ce99a2ea4
python3 closure.py
```

`closure.py` 从 `system.img` 按 `DT_NEEDED` 递归抽出 62 个 4.4 库到
`$WORK/cam44lib`（约 18 MB），包括：

```
camera.default.so  libcam_platform.so  libcam.device1.so
libcam.camadapter.so libcam.campipe.so libcam.camshot.so
libcam.client.so libcam.paramsmgr.so libcam.utils.so
libcamdrv.so libcamalgo.so libcameracustom.so libcamera_client.so
libgui.so libui.so libbinder.so libutils.so libcutils.so
libskia.so libEGL.so libGLESv2.so libstlport.so libstdc++.so
libaed.so lib3a.so libnvram.so libJpgEncPipe.so ...
```

## 2. 三个必要补丁

### 2.1 `camera.default.so` 的 platform 路径

`camera.default.so` 里硬编码了 `/system/lib/libcam_platform.so`。把它
替换成同长度的 `/data/cam44/libcam_platform.so`（30 字节，刚好一样）：

```python
d = open('camera.default.so','rb').read()
old = b'/system/lib/libcam_platform.so'
new = b'/data/cam44/libcam_platform.so'
assert len(old) == len(new)
open('cam44lib/camera.default.so','wb').write(d.replace(old, new))
```

### 2.2 compat shim + 私有 `liblog.so`

`cam44_compat.c` 提供：

- `free` 保护：4.4 `String8::emptyString` 会释放静态 `SharedBuffer`，
  8.1 `free` 会 abort；`free` 里用 `dladdr` 跳过落在已加载 .so 内的指针；
- `ioprio_get/set`（8.1 libc 不再导出）；
- 3 个 old ARM C++ EH 符号（`__cxa_begin_cleanup/type_match/call_unexpected`）；
- `__android_log_print/vprint/write/assert` 静默实现。

**关键**：把 `cam44_compat.so` 复制成 `/data/cam44/liblog.so`。
4.4 的 `libutils`/`libcamera_client` 日志路径会把一个损坏的 `String8`
指针传进 8.1 `liblog`，在 `android_log_printLogLine` 里 SIGSEGV；
私有 `liblog.so` 让这些调用走到静默实现。

```sh
arm-eabi-gcc -shared -fPIC -nostdlib -o cam44_compat.so cam44_compat.c
cp cam44_compat.so cam44lib/liblog.so
```

### 2.3 `libGLES_trace` stub

4.4 `libEGL.so` NEEDED `libGLES_trace.so`，并引用 7 个符号：

```
GLTrace_stop/start/getGLHooks/eglMakeCurrent/eglSwapBuffers/
eglCreateContext/eglReleaseThread
```

原厂 trace 库在 8.1 属性数据上跳飞；`gles_trace_stub.c` 提供 no-op
（`getGLHooks` 返回 NULL），编译成 `libGLES_trace.so` 即可。

```sh
arm-eabi-gcc -shared -fPIC -nostdlib -o libGLES_trace.so gles_trace_stub.c
```

## 3. 构建 probe

`camera44_probe.c` 无 libc 头文件，直接声明 `dlopen/dlsym/printf`，
用 NDK 的 `crtbegin_dynamic.o` + 设备 8.1 `libc/libdl/liblog` 链接：

```sh
NDC=$AOSP/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.9
SYS=$AOSP/prebuilts/ndk/r13/platforms/android-24/arch-arm
LIBS=$AOSP/out/target/product/b8000/system/lib
$NDC/bin/arm-linux-androideabi-gcc -fPIE -pie -O2 -nostdinc -nostdlib \
  -Wl,--dynamic-linker=/system/bin/linker \
  -o camera44_probe camera44_probe.c \
  $SYS/usr/lib/crtbegin_dynamic.o -L$LIBS -lc -ldl -llog \
  $SYS/usr/lib/crtend_android.o
```

## 4. 部署与运行

```sh
# 打包 62 个库 + 3 个 stub/probe（约 6.4 MB gzip）
tar czf cam44.tgz -C $WORK cam44lib

# Android 运行时走网络 adb（TWRP 没有）
adb -s <设备IP>:5555 push cam44.tgz /data/local/tmp/
su 0 sh -c 'cd /data && rm -rf cam44 cam44lib &&
             tar xzf /data/local/tmp/cam44.tgz && mv cam44lib cam44'
su 0 sh -c 'cp /data/local/tmp/camera44_probe /data/cam44/ &&
             chmod 755 /data/cam44/camera44_probe'

su 0 sh -c 'cd /data/cam44 &&
  LD_LIBRARY_PATH=/data/cam44 \
  LD_PRELOAD=/data/cam44/cam44_compat.so \
  ./camera44_probe /data/cam44/camera.default.so'
```

## 5. 已知现象

- `No Customer Sensor Init File Exist`：HAL 没找到 customer sensor init
  文件，使用 `libcameracustom` 的默认参数；`open` 仍然成功。
  后续如果画质/参数异常，再补这个文件。
- `device_version=0x100`：这个 camera 走 HAL1 device
  （`libcam.device1`），8.1 camera provider 的 `camera.device@1.0`
  wrapper 正好支持。
- 内核侧：`S24CAM_CAL` 成功读 OTP，`ISP_EnableClock`/`ISP_release`
  正常，说明 `/dev/kd_camera_hw_bus2`、`/dev/camera-isp`、
  `/dev/CAM_CAL_DRV` 的权限和时序都对。

## 6. 下一步：真正的桥

PoC 证明了“4.4 HAL 能在独立进程里跑”。桥需要：

1. 一个常驻的 4.4 HAL host 进程，加载 `camera.default.so`，持有
   `camera_device_t`；
2. 8.1 侧实现 `camera_module_t`/`camera_device_t` HAL1 代理，通过
   Unix socket/binder 转发 `get_number_of_cameras`/`get_camera_info`/
   `open` 和 device ops；
3. preview/still 的 buffer 跨进程传递：host 侧 4.4 `ANativeWindow`/
   `camera_memory_t` 回调，8.1 侧转成 gralloc fd/`ANativeWindow`；
4. 先做 still capture，再做 preview。

PoC 的 `min` 版本已经覆盖 1 的加载部分；2/3 是下一步的主要工作量。
