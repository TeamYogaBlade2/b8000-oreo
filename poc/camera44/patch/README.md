# 4.4.2 相机 HAL blob 逆向结论 + 最小化补丁

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [../../../PATHS.md](../../../docs/PATHS.md)。

目标：尽量**只打 blob 补丁**，减少运行期 hack（环境变量、私有 liblog、
AOSP 侧改动）。分析对象是原厂 4.4.2 `system.img` 里的
`camera.default.so`（`sha256 5bdf4ff0b17d232cb1333c2a4ee16e184a51bc829dd58900920cb08e2c4b1dbc`）
及其依赖闭包。

## 1. 模块结构（静态观察）

`camera.default.so` 只有 25 KB / 220 个函数，是 MTK 的 **设备管理器薄层**：

```
NSCam::CamDeviceManagerImp          （平台相关：SensorHal + CamProfile）
        └── NSCam::CamDeviceManagerBase（通用：enum/open/close/info）
                 ├── getPlatform()      → dlopen("/system/lib/libcam_platform.so")
                 │                        + dlsym("getHandleToPlatform")
                 ├── enumDeviceLocked() → SensorHal::createInstance +
                 │                        MtkCamUtils::DevMetaInfo::add(...)
                 ├── getDeviceInfo(int, camera_info&)
                 ├── openDeviceLocked()/determineOpenDeviceVersionLocked()
                 └── attachDeviceLocked()/closeDeviceLocked()
```

关键证据（Ghidra，`ghidra 12.1.4`，证据 id 见文末）：

- `.rodata` 字符串：`/system/lib/libcam_platform.so`、`getHandleToPlatform`、
  `instantiate_camera_module`、`Unsupported version:0x%x >= CAMERA_DEVICE_API_VERSION_3_0`、
  `Force to change device version from 0x%x to 0x10`。
- `CamDeviceManagerBase::getPlatform`（`0x13c44`）：把
  `/system/lib/libcam_platform.so` **按固定长度复制到栈上**再 `dlopen`，
  然后 `dlsym("getHandleToPlatform")`，最后调用它取平台实例。
  因为是固定长度拷贝，**等长替换字符串最安全**（不需要动代码）。
- `CamDeviceManagerBase::getDeviceInfo`（`0x14014`）：
  `camera_info.device_version = platform_info+8`、`facing = +0x10`、
  `orientation = +0x14`、`static_camera_characteristics = +0xc`。
  也就是 device_version 完全由平台库决定（本机 = `0x100`）。
- `CamDeviceManagerBase::determineOpenDeviceVersionLocked`（`0x13a54`）：
  取平台里的版本；只有 `APP_MODE` 是 MTK ATV/VT 时才强制回 `0x100`。

## 2. 为什么只能走 HAL1（结论）

- 原厂 4.4 `system.img` 里**只有 `libcam.device1.so`，没有 `libcam.device3.so`**
  （`debugfs ls /lib` 已确认），所以平台库根本没有 HAL3 设备实现。
- 模块里对 `>= CAMERA_DEVICE_API_VERSION_3_0` 的版本是**直接报错拒绝**
  （字符串 `Unsupported version:0x%x >= CAMERA_DEVICE_API_VERSION_3_0`）。
- 即使能造出 HAL3.0/3.1，8.1 的 `camera.provider@2.4` 的
  `checkCameraVersion()` 只接受 `1.0 / 3.2 / 3.3 / 3.4`，3.0/3.1 会被拒。

⇒ **不存在"给 blob 打补丁就能上 HAL3"的路径**；HAL1 proxy 是唯一现实路线，
这也意味着直接 Camera2（HAL3）不可用（设备限制，不是我们改坏的）；
Camera2 legacy/CameraX 的预览 + 扫码可用，见 `../../../CAMERA-PORT.md` §0.2。

## 3. 补丁清单（`patch_blob.py`）

| 补丁 | 作用 | 去掉了什么 hack |
|---|---|---|
| `camera.default.so` 的 `/system/lib/libcam_platform.so` → `<libdir>/libcam_platform.so`（等长 30 字节） | 平台库从私有目录加载 | 无（原本就要，只是固化进脚本） |
| **`libcam_utils.so` 里同一字符串** | 该库也有一份 platform 路径，留着会去 `/system/lib` 找（潜在失败点） | 无（新发现，原方案漏了） |
| ~~全部 64 个 `.so` 加 `DT_RUNPATH=$ORIGIN`~~ | **已验证不可用，放弃** | — |

用法：

```sh
./patch_blob.py <closure_dir> --libdir /data/cam44
```

- 原地打补丁，首次会把原文件备份为 `*.orig`；可重复执行（幂等）。
- 依赖 `patchelf`；会把 `.so` 重排、体积略增（25 KB → 37 KB），功能不变。
- 校验：`readelf -d` 有 `RUNPATH $ORIGIN`；闭包里不再有
  `/system/lib/libcam_platform.so`；`DT_NEEDED` 里除 `libc/libm/libdl/liblog`
  （故意留给系统）外都能在本目录找到。

## 3.1 关于 DT_RUNPATH：实测不能用（2026-11-25）

上机验证发现两个问题，RUNPATH 方案作废：

1. **bionic 的 namespace accessibility 会拒绝 `/data` 下的 RUNPATH 结果**
   （`linker.cpp` 里 RUNPATH 命中后还要 `ns->is_accessible(realpath)`，
   不通过就继续走默认路径）。实测：`LD_LIBRARY_PATH` 里能找到的
   `libcutils.so`，换成 `DT_RUNPATH=$ORIGIN` 后反而加载了
   `/system/lib/libcutils.so`（8.1 版，没有 `set_process_name`/`__xlog_buf_printf`）
   → `dlopen failed: cannot locate symbol "set_process_name"`。
2. **`patchelf` 对这批 4.4 gold 链接的库不安全**：改写后符号值/代码位置
   出现错配（反汇编 0xd298 处符号名是 `SharedBuffer::acquire`，实际代码却是
   `release/reset`），运行期直接崩在 `liblog`（坏 String8）。

所以最终只保留**纯字节的等长字符串补丁**（不改 ELF 结构），
`LD_LIBRARY_PATH` 仍然需要。`patch_blob.py --no-runpath` 就是这个模式；
默认值也建议用它。

## 4. 仍然需要 compat 层的部分（无法用 blob 补丁替代）

`cam44_compat.so`（LD_PRELOAD）保留以下三个职责，其余都是历史包袱：

1. `free` 跳过落在已加载 `.so` 静态数据区的指针 —— 4.4 `String8::emptyString`
   的静态 `SharedBuffer` 会被 `SharedBuffer::release()` 释放，8.1 libc 的
   `free` 直接 abort。用 blob 补丁解决需要改 `libutils` 的 `release()`，
   但那是每次 String8 析构都走的路径，改不动（会泄漏）。
2. `ioprio_get/set`（8.1 libc 不再导出）。
3. 3 个 old ARM C++ EH 符号（`__cxa_begin_cleanup/type_match/call_unexpected`）。

**不再需要**：

- **私有 `liblog.so` 覆盖不能简单去掉**（2026-11-25 上机验证）：
  MTK 4.4 的 `libcutils.so` 里 `__xlog_buf_printf` 会通过函数指针绕过
  `__android_log_print` 直接进真 liblog，只 stub 4 个入口不够，
  会崩在 `liblog` 的 `android_log_printLogLine`（坏 `String8`，
  `fault=0x646e615c`）。因此影子 `liblog.so` 仍需保留，
  **但必须补齐 `crash_dump32` 需要的全部 liblog 符号**，
  否则会触发无限递归风暴（见 `../ROLLBACK.md` §4）。
  用 `check_logshim.sh` 机械校验（当前 10 个符号齐全）。
- `LD_LIBRARY_PATH` —— 已由 `DT_RUNPATH` 取代。
- `-nostdinc` 之类只影响构建，不影响运行。

## 5. 下一步（尚未上机验证）

1. 用补丁后的闭包替换 `/data/cam44`，宿主启动命令简化为：
   `LD_PRELOAD=/data/cam44/cam44_compat.so /vendor/bin/camera44_host`
   （不再需要 `LD_LIBRARY_PATH`，也不需要 `/data/cam44/liblog.so`）。
2. 先只做 `open/close`（不 preview），确认 4.4 库都能从 `$ORIGIN` 解析。
3. 验证一次**故意崩溃**后 `crash_dump32` 能正常链接（不再有
   `CANNOT LINK ... __android_log_is_debuggable`），确保风暴不会复现。
4. 之后再处理 preview（`libcam.client` 的 buffer 语义）。

## 6. 证据

- 目标：`$WORK/camera44/camera.default.so`，
  sha256 `5bdf4ff0…1dbc`，Ghidra 12.1.4。
- `list_strings` 证据 `ev_201ad68f72f47fe066d6e554c6ca4e4254a627e98808ac0919c228b01883af0a`
- `determineOpenDeviceVersionLocked` 伪代码 `ev_55742988350676c89b2ee4ca4e19aa8d6e211b242599ae1faeb3433179d57cc0`
- 闭包里 `/system/lib/libcam_platform.so` 的两处出现：
  `camera.default.so`、`libcam_utils.so`（字符串扫描）。
- 4.4 镜像 `/lib` 只有 `libcam.device1.so`（`debugfs` 枚举）。
