# 路径约定

文档和脚本里不写死任何主机绝对路径，统一用下面这些变量。含义固定，
具体位置由运行环境决定：

| 变量 | 含义 |
|---|---|
| `$AOSP` | AOSP 源码树根（`build/envsetup.sh` 所在目录） |
| `$KERNEL` | 该设备的内核源码树根 |
| `$FACTORY` | 原厂固件包目录（preloader/lk/boot/recovery/system/scatter 等） |
| `$TWRP44` | 4.4 的 TWRP 源码树（`system/core/include` 等） |
| `$WORK` | 任意可写的临时工作目录（放 dump、中间产物、日志） |
| `$TOOLS` | 本地工具安装目录（Ghidra、反编译工具等） |
| `$FIRMWARE` | 放原厂镜像 dump 的目录（只读） |
| `$SRC` | 各源码仓库共同的父目录（AOSP、内核、TWRP 等都在它下面） |
| `$NDK` | Android NDK 安装目录 |
| `$FACTORY_RAW` | 原厂完整源码/固件包解压目录 |
| `$TWRP_OVERLAY` | 设备侧 TWRP overlay（device tree）目录 |
| `$TWRP_MANIFEST` | TWRP 4.4 的 repo manifest 目录 |

Shell 脚本里的约定：

- 需要 AOSP 树根时，脚本从 `$1` 或 `$ANDROID_BUILD_TOP` 取，取不到就报错，
  不猜默认值；
- 临时文件一律用 `mktemp` / `$TMPDIR`，不写死 `/tmp` 路径；
- 设备侧路径（`/system`、`/data/local/tmp` 等）是 Android 固定路径，
  正常写，不需要变量化。

设备身份（序列号、MAC、IP、SD 卷标、SSID 等）同理：文档里一律用
`<设备MAC>`、`<设备IP>`、`<SD卡卷标>`、`<SSID>` 这样的占位符；
代码里不要写死某一台设备的值，优先从设备自身读取或派生
（例如 BT 地址取 `wlan0` MAC 末字节 +1，WiFi MAC 由 eMMC CID 派生）。
