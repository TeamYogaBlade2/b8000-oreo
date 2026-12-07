# scripts/

本仓库的脚本分两类。除特别说明，都在主机上跑、通过 adb 操作设备。

## 主机侧

| 脚本 | 用途 |
|---|---|
| `pack-boot.py` | 把内核 `kernel_blade10.bin` + `ramdisk.img` 打成这台机器格式的 `boot.img`（MTK `KERNEL`/`ROOTFS` 头） |
| `screencap.sh` | 设备截图：`screencap -p` 落盘再 `adb pull`（不能 `adb exec-out`） |
| `fbgrab.py` | 直接读 `/dev/graphics/fb0` 抓帧（SurfaceFlinger 无法 screencap 时用） |
| `scc.py` | 串口控制台辅助脚本（配合 `srun.sh`） |
| `serial.py` | 通过串口控制台执行一条命令（`/dev/ttyACM0`，可用 `B8000_SERIAL_DEV` 覆盖） |
| `srun.sh` | `serial.py` 的包装：检查串口权限后执行 |
| `pushlib.sh` | 分块 push 一个 `.so` 到 `/system` 并补 SELinux 标签（临时调试用） |
| `stability-test.sh` | 长时间稳定性采样（每分钟一次，每 5 分钟一轮 UI 负载） |

## 设备侧（推到设备上执行）

| 脚本 | 用途 |
|---|---|
| `gpu-on.sh` / `gpu-off.sh` | 在设备上切换 GPU 栈（PVR ↔ AOSP）；历史工具，运行时会写 `/system`，现已不合规，仅作参考 |
| `install-pvr-window.sh` | 安装 PVR 窗口路径整套库（同上，历史工具） |
| `holdrun.sh` | 等 launcher 停在一个有效 gralloc handle 后启动 gdbserver（调试用） |

## 逆向脚本

`*.java` 是 Ghidra headless 脚本（`Decomp`、`XrefSym` 等），配合
`$TOOLS/ghidra_*/support/analyzeHeadless` 使用，输出在 `$WORK` 或 `logs/`。
