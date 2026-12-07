# 项目工作规则（B8000 移植）

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [docs/PATHS.md](docs/PATHS.md)。

## 交互

- 回复用中文。
- 动手前先读 `b8000-work/docs/*.md`、`b8000-work/docs/archive/`（已结束项目，尤其 `docs/archive/video/VIDEO.md`）
  和 `device/lenovo/b8000/*.md`，
  不要重复已经验证过或已经排除的方向。

## 流程

- 源码优先：改代码 → 编译 → 上机验证，不要只给方案就当成完成。
- **禁止 push**。本地 commit 必须先得到用户明确确认（见下面「Git 规则」）。
- **禁止在 Android 运行时写 `/system`（p5）或 `mmcblk0` 的 boot/recovery**。
  system 改动一律走 TWRP：
  `adb reboot recovery` → `mount /system` → 分块 push 到 `/data/local/tmp` →
  busybox cat 合并 → cp → `sync; umount; reboot`。详见下面「刷机铁律」。
- **TWRP 往 `/system` 放文件后必须补 SELinux 标签**。TWRP 的 `cp` 会重建
  inode，文件标签退化成 `u:object_r:system_file:s0`；init 随后报
  `service <name> does not have a SELinux domain defined` 并拒绝启动该服务。
  2026-12-06 `healthd` 就是这样丢标签 → `batteryproperties` 没注册 →
  `BatteryService.onStart` NPE → `system_server` 每 ~8s 崩一次、卡开机动画。
  修复：TWRP 里 `mount /system` 后 `/sbin/chcon u:object_r:<x>_exec:s0 <path>`
  （TWRP 自带的 4.4 linker 跑不了 `/system/bin/toybox`）；正确标签用运行时的
  `restorecon -n -v <path>` 查（会打印 `Relabeling ... to u:object_r:..._exec:s0`）。
  批量核对：`restorecon -n -v -R /system/bin /system/lib /system/vendor` 应输出
  0 条 `Relabeling` 再重启。
  **2026-12-07 补充**：本设备的 `/system/vendor` 是 **system 分区内的真实目录**
  （`/vendor` 只是指向它的软链），不是独立分区。整镜像 `dd` 后
  `restorecon -R /system/vendor` 会报 ~265 条
  `Relabeling ... vendor_file -> system_file`——这是**正常现象**，不是标签丢失：
  镜像里的标签就是构建写入的 `vendor_file`/`vendor_shell_exec`（正确），
  只是按路径规则 `/system/vendor` 该是 `system_file`；本设备
  cmdline 固定 `androidboot.selinux=permissive`，两种标签都能跑。
  真正要确认的是 `/system/bin`、`/system/lib` **0 条**（手放文件丢标签会在这里暴露）。
- 截图必须 `screencap -p` 落盘，再 `adb pull`。
- **截图默认不入 git**（调试/取证用的设备截图、相册缩略图、录屏帧）：只放本地。
  `b8000-work/.gitignore` 与 `device/lenovo/b8000/.gitignore` 默认忽略
  `*.png`/`*.jpg`/`*.jpeg`/`*.webp`/`*.gif`/`*.bmp`（`overlay/**` 除外）。
  唯一例外：README 里要展示的实机截图，放 `b8000-work/docs/`、命名
  `screenshot-*.png`（`.gitignore` 已为该前缀开例外），提交前确认画面
  不含个人信息。
- 主机侧 dexpreopt（2026-12-07 已打通）：Linux >= 6.x 不采纳低于 `mmap_base`
  的 mmap 提示地址，`art/runtime/mem_map.cc` 在主机侧（`#ifndef __ANDROID__`）
  对 image loader 强制 `MAP_FIXED`；构建时 `export ANDROID_DATA=<可写目录>`。
  所以 `m systemimage -j8` 即可，不需要 `WITH_DEXPREOPT=false`，镜像自带
  boot image 和预置 odex。
- **每次修复/移植验证通过后，设备 + 源码 + 文档必须三处同步**：设备（部署到
  `/system` 并实机验证）、源码（`device/lenovo/b8000` 或 AOSP 树里能复现，
  `m systemimage` 产物里能找到该文件）、文档（`b8000-work/docs/*.md` /
  `device/lenovo/b8000/*.md` 记录现状、md5、回滚点）。只改设备不改源码，
  下次全量编译/刷机就会丢；2026-12-06 相机整条链（provider/proxy/host/
  硬编码器）就是差点只存在于设备上。

## Git 规则

- 只允许本地 `commit`；**禁止 `git push` / `repo upload` / 任何远端写操作**。
- 本地 commit 必须先得到用户明确确认；需要备份时用本地 branch/tag，
  或导出 `bundles/` 里的 git bundle。
- 仓库里不放二进制/隐私内容：截图（`*.png`/`*.jpg` 等）、分区 dump、
  备份镜像一律留本地（见「截图」与 `.gitignore`）。
- 文档里提到的文件名只能来自厂家官方或仓库内的文件（见 `docs/PATHS.md`）。

## 刷机铁律

1. **禁止在 Android 运行时写 `/dev/block/mmcblk0p5`（system）或 `mmcblk0`
   （boot/recovery）**。运行时 p5 正被挂载为 `/system`，在线覆盖会让动态
   链接器、`adbd`、`system_server` 一起崩；写一半掉电/重启就只能进 TWRP 救。
2. **只能进 TWRP 刷**：`adb reboot recovery`；或关机后按住 Vol+（Vol- 也行）
   再按电源键。
3. **每次写完都要回读 md5 校验**；传输阶段也要校验（断流会留下半截文件，
   `adb push` 报成功 ≠ 内容完整）。
4. **刷完清理设备上的临时脚本**，尤其 `/data/local/tmp/rootcmd.sh`：
   `b8000_rootcmd` 每次开机都会执行它一次，别把 `dd` + `reboot` 留在里面。
5. 分区位置：system 是 `/dev/block/mmcblk0p5`；boot/recovery 是 `mmcblk0` 的
   裸偏移（`0x2180000`/`0x2780000`，512 字节扇区），完整表见 README。
   传输与分块校验的细节见 `docs/FLASH-RULES.md`。

## Moonlight

- **需要启动 Moonlight / 进入串流时，停下来等用户操作，不要自己点。**
  可以准备好命令、抓日志、截图，但串流的启动和点击由用户完成。

## 当前硬解基线（2026-12-07 实机核对，见 `b8000-work/docs/archive/video/VIDEO.md` 第二部分 §13）

```
13a6ec10560db1c69aed7652b9b3cbbe  /system/lib/libstagefright.so
9b4f29c24b51a038488d61a3927511d1  /system/lib/libstagefright_omx.so
eb7666d1f80c8d7b86d3f527e2f83e13  /system/lib/libui.so   # 2026-12-06：+lockYCbCr YV12 回退（CameraX 扫码）
31db22b383bbec3a746d8b319b35d833  /system/lib/libhwui.so   # 2026-12-07 实机核对；含 9888e851 逐行上传。f91094bb 是已废弃的 pbuffer 构建（b8000-artifacts），不是当前源码构建值
39a4bbf5d9c6f653e9124fcc33e56158  /system/lib/libandroid_runtime.so   # 2026-12-06：Camera2 legacy 输出 sticky transform 置 0
6317faaf653a788dafa315fef847ceae  /system/etc/init/b8000-media.rc
fa19cfd79d512153a84d538c014766e6  /system/etc/media_codecs.xml   # 2026-12-04 相机/MTK 编码器；旧值 8715f6044cb763c1853713801d7bb1a2 已废弃
bc3b40d93485f46cea477d0cfb838247  /system/lib/libMtkOmxVdec.so
a5cc1bdeea151ef7509296af87e8aa95  /system/lib/libstagefrighthw.so
47adf88a0c1fe57d52ed4dc79470db67  /system/lib/libMtkOmxCore.so   # 2026-12-07：patchelf +DT_NEEDED libb8000_omxshim.so
5781f675f9e8763f44d4fd77c49620fa  /system/lib/libMtkOmxVenc.so   # 2026-12-07：patchelf +DT_NEEDED libb8000_omxshim.so
4649c96457dd0256b6c50ebb89434b66  /system/lib/libb8000_omxshim.so
f6deda9739c78d315ed6644e7d43be87  /system/vendor/lib/hw/camera.default.so
```

2026-12-06 更新：`libui` / `libandroid_runtime` 是 Camera2 legacy
（CameraX 扫码）修复后的实机值，原因和回滚点见 `docs/CAMERA-PORT.md` §0.2。

**2026-12-07 全量镜像**（含无蜂窝 + 硬解 shim 修复，TWRP `dd` 到 p5，
整盘回读校验一致）：`6bccfc1a5bb6fea14d211eef9ed96f8c  system.img`。
实机验证：开机 50 s 进桌面、`com.android.phone` 崩溃循环消失、无
`ANR in system`；`b8000-omxtest` 枚举出
`OMX.MTK.VIDEO.DECODER.AVC` + `OMX.MTK.VIDEO.ENCODER.AVC` 且
`makeComponentInstance` 返回 0；VLC 播 720p H.264 走 MTK 硬解，
`mediacodec` 进程 CPU 仅 ~6%，`FBD` 持续出帧。

**2026-12-08 清掉未使用 blob 后的全量镜像**（已 `dd` 到 p5，整盘回读一致，
实机验证通过）：`fea408185e54bc92289539cc22493ba2`。与上一版逐文件比对
只有两处不同：`build.prop`（构建号）和删除的 `/system/lib/libmtk_shim.so`。
实机确认 `/system/lib/libmtk_shim.so`、`/system/lib/liblog.so.new` 已不存在，
`hwcomposer.mt6589.so` 是自建的 29,060 B 版本；设备 `/system` 与镜像
**1796 个文件 md5 全一致**；开机 50 s、无崩溃/ANR、telephony 包为空、
硬解 2 组件、相机 1 个设备、WiFi 已连接、`/dev/gps` 正常。

**2026-12-07 文档/脚本清理后的全量镜像**（已 `dd` 到 p5，整盘回读一致）：
`0e6d6dd69729fb8d72a824b5e1907760`。逐文件比对上一个已刷入镜像
（`6bccfc1a`），1797 个普通文件里只有两处不同：`vendor/bin/b8000-postboot.sh`
（蓝牙 BD 地址从写死改成从 `wlan0` MAC 派生）和 `build.prop`（构建号/日期）。
注意：**全量重建（`installclean`）的 system.img md5 每次都会变**，因为
`build.prop` 带构建时间/构建号；md5 不是内容指纹，做内容比对要按文件逐个比。

实机验证（`0e6d6dd6`）：开机 50 s 进桌面；设备 `/system` 的 1797 个普通文件
与构建目录 **md5 全部一致**；telephony 包为空、无崩溃/ANR；`b8000-omxtest`
枚举 2 组件且 `makeComponentInstance`=0；`restorecon -R /system/bin /system/lib`
0 条；相机 1 个设备、WiFi 连上（IP 有）、`/dev/gps` 正常、振动/healthd/
mediacodec 服务 running；蓝牙 `persist.bluetooth.bdaddr` 与 `/data/BT_Addr`
保持原值（脚本只在缺失时写，不覆盖），部署后的脚本函数在设备上验证输出
`00:08:22:77:bd:19` 与正确的 8 字节。

关键架构（§13.3）：MTK AVC + Surface 走 ByteBuffer + `SoftwareRenderer`
解耦，组件 buffer 只读（DPB 安全）。VLC 等应用靠
`ACodec::queryCapabilities()` 补的 `COLOR_FormatSurface` + profile 才走硬解。

预置二进制的来源见 `device/lenovo/b8000/blob.md`（2026-12-08，只记实际使用的）：
65 个进镜像的 blob 里 48 个与 4.4.2/4.2.2 原厂 system.img 字节一致、4 个是
原厂 + `patchelf`、2 个是我们自己编译的相机桥；**11 个 GPU 库来自
`$BLOBS/gpu`（非本机原厂，PowerVR DDK 1.12 build 2824438）**。
替换/新增 blob 时按该文档的约定登记来源。

MTK OMX 硬解/硬编 blob 已进源码：`device/lenovo/b8000/prebuilt/omx44/`
（libstagefrighthw、libMtkOmxCore、libMtkOmxVdec、libvcodecdrv、libvcodec_oal、
libvcodec_utility、libmmprofile、libsched、libmp4enc_xa.ca7、libMtkOmxVenc、
libstagefright_memutil），由 `device.mk` 装到 `/system/lib`；
`libMtkOmxVdec.so`、`libMtkOmxCore.so`、`libMtkOmxVenc.so` 已 patchelf 加
`DT_NEEDED libb8000_omxshim.so`，shim 由
`media/omxshim.cpp` 构建（`PRODUCT_PACKAGES += libb8000_omxshim`）。
**2026-12-07**：只给 `libMtkOmxVdec` 加 shim 不够——`libMtkOmxCore` 的依赖链
`libvcodec_utility → libbwc.so` 要 `ifc_set_throttle`，缺它时
`dlopen(libMtkOmxCore.so)` 直接失败（`cannot locate symbol "ifc_set_throttle"
referenced by libbwc.so`），组件枚举 0 个（`OMX_ErrorUndefined`），硬解/硬编
全部不可用。三个 blob 都要加。注意 `dumpsys media.codec` 在 8.1 里
**本来就是空的**（`MediaCodecService` 没有实现 `dump()`），不能拿它判断硬解；
要用 `b8000-omxtest`（`device/lenovo/b8000/media/omxtest.cpp`，已进
`PRODUCT_PACKAGES`）。

无蜂窝：`BoardConfig.mk` 过滤掉 `TeleService`/`MmsService`/`Telecom`/
`TelephonyProvider` + `device.mk` 设 `ro.radio.noril=1`，overlay 关闭
voice/SMS 能力（见 `docs/DEVICE-NOTES.md` §8）。
**2026-12-07 更正**：在 `aosp_b8000.mk` / `device.mk` 里写
`PRODUCT_PACKAGES := $(filter-out ...)` **完全不生效**——8.1 的
`$(call inherit-product, ...)` 只给变量打 `@inherit:` 标签，真正展开在
`product_config.mk` 的 `import-products`；而安装用的是
`PRODUCTS.$(INTERNAL_PRODUCT).PRODUCT_PACKAGES`（`main.mk:794`），
不是全局 `PRODUCT_PACKAGES`（`get_build_var PRODUCT_PACKAGES` 是空/残值，
会误导）。正确过滤点在 **`device/lenovo/b8000/BoardConfig.mk`**（`envsetup.mk`
在 `product_config.mk` 之后引入它），过滤 node 变量 + `PRODUCT_SYSTEM_SERVER_APPS`。
不过滤的后果：`com.android.phone` 在开机时找不到 telephony provider →
`SecurityException` 崩溃循环 + `system_server` ANR（"Mobile Data has stopped"）。
另外 `installed-files.txt` 由 `fileslist.py` 遍历 `out/.../system` 实际目录生成，
过滤后必须 `m installclean` 清掉 staging 里残留的 APK，否则会被重新收进镜像。

传感器：光感 AL3320B 的内核驱动在
`android_kernel_lenovo_b8000-new/mediatek/custom/common/kernel/alsps/al3320x/al3320x.c`，
i2c-3 0x1c，走 MTK old-hwmsen。自动亮度 overlay 已开
（`config_automatic_brightness_available` + 20/90/350/1100/3500/5600/8700
档位，`config_screenBrightnessDark=10` 防最低亮度闪烁）。调试：
`/sys/bus/i2c/devices/3-001c/als_raw`。详见
`device/lenovo/b8000/SENSOR.md` 第二部分 §7-8。

振动：8.1 `VibratorService` 只走 HIDL `android.hardware.vibrator@1.0`
（`device.mk` 已加 service/impl，`rootdir/manifest.xml` 已声明），
HIDL impl 再打开 legacy `vibrator.default.so` →
`/sys/class/timed_output/vibrator/enable` → PMIC。
TWRP 手工部署时 rc 标签必须是 `vendor_configs_file`，二进制是
`hal_vibrator_default_exec`，否则 init 不加载服务（见 `device/lenovo/b8000/VIBRATOR.md` 第二部分）。

WiFi MAC：`/data/nvram/APCFG/APRDEB/WIFI` 由首次开机的
`b8000_wifi_mac` 服务用 eMMC CID 的 md5 前 6 位派生（10 字节，只给
MAC；短文件让 `glLoadNvram()` 继续走驱动默认值），每设备唯一。
WLAN probe 在 WMT 初始化后（约 60s）才跑，post-fs-data 已准备好。
删掉该文件后重启会按同一 CID 重新生成同一个 MAC。
详见 `device/lenovo/b8000/WIFI.md` 第二部分「十三、固定 WiFi MAC」。

摄像头：后置 A5142 的内核驱动/节点已就绪（`b8000-camera.rc` 把
`/dev/kd_camera_hw*`、`/dev/camera-*`、`/dev/CAM_CAL_DRV`、`/dev/FM50AF`
设成 `system:camera 0660`）。4.4.2 camera HAL 模块是 HAL3，但设备上报
`device_version=0x100`（HAL1）；它依赖 4.4 的
`libcamera_client`/`libgui`/`libui`/`libbinder`/`libskia`/`libmedia`，
不能直接进 8.1 vendor camera provider。`libcamdrv` 只是 sensor/ISP
寄存器层，自己重写 HAL 等于重写 ISP tpipe + 3A，不建议。
当前采用「4.4 HAL 独立进程 + 8.1 HAL1 桥」：8.1 provider 2.4 +
`/system/vendor/lib/hw/camera.default.so`（HAL1 proxy）+ 按需 exec 的
`/system/vendor/bin/camera44_host`（dlopen `/data/cam44/camera.default.so`，
4.4 依赖闭包在 `/data/cam44`）。

**2026-12-04 实机状态：相机 App 可用（预览/拍照/对焦/录像）** —— 预览正常、
拍照 2560×1920 JPEG、触控对焦正常、**720p（1280×720）H.264+AAC 录像可用**
（**4.4 MTK 硬编码器**，实测约 22 fps；软编码器仍可回退）；只有 Camera1
API，Camera2 只走 legacy（CameraX 预览/扫码已通，见下）。录像的关键点：
proxy 必须拒绝 `store_meta_data_in_buffers(true)`（否则编码器创建失败）；
`recording_enabled` 要用 proxy 自己的状态（MTK HAL 未录像也返回 1）；host
每帧拷完立刻调 4.4 HAL 的 `release_recording_frame(data->data)`（不还 buffer
时 HAL 发 10 帧就停、停止会 ANR）；proxy 的视频帧池是 A/B 两组、每次
`start_recording` 切换（停止时 encoder 未归还的帧会永久占住 slot，不切换
的话几轮录像后编码器启动流水线不够，puller 卡住 → ANR）；host 的
`get_memory` 必须 mmap `fd>=0`
的 ION/ashmem（忽略 fd 会得到全 0 帧 → 录像纯绿）；MTK 的 `yuv420p` 实际是
YV12，proxy 要交换 U/V 平面；录像对焦要补 `continuous-video`——4.4 HAL 的
`focus-mode-values` 没列它，但内部支持（mode 3/runAFC），proxy 在
`get_parameters()` 里追加进列表并原样透传，`continuous-picture` 仍改写成
`auto` 供照片点击对焦。硬编码器：用 `$WORK/44/system.img`
（2020 版，和 Vdec/vcodecdrv 同 ROM）里的 `libMtkOmxVenc.so` +
`libstagefright_memutil.so`（已备份到 `b8000-work/backups/omx44/`），`mtk_omx_core.cfg` 加
`OMX.MTK.VIDEO.ENCODER.AVC`，`media_codecs.xml` 把 MTK AVC 放在 google
include 之前；2014 年 kernel-source 镜像里的 Venc 是另一版、ABI 对不上。
录像方向：4.4 HAL 的 video 帧相对 preview 上下翻转 180°，`VideoCamera` 的
`setOrientationHint` 对后置相机无条件 +180（MP4 的 tkhd 矩阵变成 180°），
和拍照 EXIF 固定为 3 是同一套思路，不要转像素。
详见 `docs/CAMERA-PORT.md` §0.1，部署清单/md5 见 `docs/CAMERA-PORT.md` §0。
第三方 Camera2 legacy（CameraX，扫码）也已打通：`libui` 加 YV12
`lockYCbCr` 回退、`libandroid_runtime` 把 Camera2 legacy 输出 sticky
transform 置 0，详见 `docs/CAMERA-PORT.md` §0.2。
录像 ION 泄漏（2026-12-06 已修）：`camera44_host` 原来不回收
`get_memory(fd>=0)` mmap 的录像 buffer（每次会话 4–8 块 1.38 MB），
录多了会耗尽 ION/GPU 内存、launcher/相机进程反复被杀。现在
`host_data_ts` 标记视频 buffer，`stop_recording`/`close` 时统一
`munmap`；小 metadata/JPEG 仍保守不 free。详见 `docs/CAMERA-PORT.md` §0.3。

历史注意：`docs/CAMERA-PORT.md` §7.6、§8.7–§8.9 和
`b8000-work/poc/camera44/ROLLBACK.md` 写的是 2026-11-25「已完全回滚」的
状态，**已被后续重新部署和 AF 修复（§9–§15）取代，不要据此认为设备现在
没有相机**。两个老坑仍要避免：provider 路径下的连续 preview 曾破坏 MTK
HAL 堆（libcamalgo 的 drvb 校验路径）；私有 `liblog.so` 覆盖曾导致
`crash_dump32` 无限递归、整机卡死（回滚清单 §4/§5）。

对焦（2026-12-02 实机确认）：后置 A5142 + FM50AF VCM 已正常。内核三处缺一不可：
写格式 `{0xC4|((d>>8)&3), d&0xFF}`、允许重复打开 `/dev/FM50AF`、
`FM50AF_Open` 的开机 **4 条**命令 `94 46 / 9c 6e / a4 84 / 8c 63`（漏 `a4 84`
时 i2c 全 ACK、寄存器回显，但镜片不动）。`kd_lens_dev` 的 i2c 地址必须写 8 位
`0x18`，probe 内部 `>>1` 成 7 位 `0x0c`，不要直接写 `0x0c`。
工作 boot：`$BLOBS` 里的 boot 备份（6 MiB，md5 `19efd867…`）
（md5 `19efd86791a822116d9883bd28fe945e`），内核 commit `24707ea2ec8`。
详见 `docs/CAMERA-PORT.md` §13-15。

GPS（2026-12-02 已集成，framework 验证通过）：4.4 的 `gps.default.so`
（改名 `/vendor/lib/libmtk_gps44.so`）+ `mnld` + `libmnlp_mt6628` 已部署；
`device/lenovo/b8000/gps/wrapper.c` 是标准 legacy gps module。8.1 的
GNSS 是 passthrough，impl 加载在 system_server 里，所以 **HAL 的
init/start 必须非阻塞**：wrapper 立即返回，后台 worker 等
`wlan.driver.status=ok`（combo/WMT 就绪）后按 `MTK init → 填 EPO 槽
(base+0xc130) → MTK start` 的顺序执行。实测真实重启能进桌面，
`com.b8000.gpstest` 请求定位后 `mStarted=true`、libmnlp 起来、
App 持续收到 NMEA（室内无 fix 正常）。
关键坑：EPO 槽必须在 MTK init 之后填；别用 `open("/dev/stpgps")` 探测
combo（会干扰引擎，出现“引擎起但无 NMEA”）；8.1 init 会解析 init 目录
下**所有普通文件**（改后缀 `.disabled` 无效，必须移出目录）；service
必须给 `seclabel`；`/dev/gps` 权限走 `vendor/ueventd.rc`；8.1 init
没有 `mknod`（`/dev/stpgps` 由 oneshot service 建）。
最终采用 **passthrough**：`device.mk` 不打包
`android.hardware.gnss@1.0-service`（启用 service 会和 system_server
里的实例同时连 mnld，把引擎抢掉）。测试 App 源码在
`device/lenovo/b8000/gpstestapp/`（未进 PRODUCT_PACKAGES）。
详见 `device/lenovo/b8000/GPS.md` §6-§10，工具在 `b8000-work/poc/gps44/`。

AGPS 已于 2026-12-03 **暂停**：MTK 4.4 的 AGPS 依赖闭源 `mtk_agpsd` 的
私有 app 通道（framework 侧是 `MtkAgpsManagerService`，8.1 没有），且
`supl.google.com:7275` 不可达、千寻 7275 不稳定；EPO 文件也与 MT6628 引擎
格式不兼容。协议细节、证据和工具见 `GPS.md` §11 与
`b8000-work/poc/gps44/agps/README.md`。除非明确要求，不要再花时间在这条线。

传输：Android 运行时优先用网络 adb（设备 Wi-Fi IP + `adb tcpip 5555` /
`adb connect`），USB 传输大文件可能被截断，网络 adb 更稳；TWRP 没有
网络 adb，只能用 USB。不管走哪条通道，落盘后都要校验 md5
（见 `b8000-work/docs/FLASH-RULES.md` §2）。网络 adb 的 IP 会随 DHCP 变，
先 `ip addr show wlan0` 确认。

USB OTG：HID（键盘/鼠标）和 FAT32 GPT U 盘可用（2026-12-06）。内核
`mediatek/config/blade10/autoconfig/kconfig/project` 已开
`CONFIG_PARTITION_ADVANCED=y` + `CONFIG_EFI_PARTITION=y`；fstab 的
`usbdisk` 源是 `/devices/platform/mt_usb/musb-hdrc.0/usb*`（必须有
`mt_usb/`）。**exFAT 不支持**（内核无驱动），exFAT 盘先格 FAT32。
详见 `device/lenovo/b8000/STORAGE.md` §6。
