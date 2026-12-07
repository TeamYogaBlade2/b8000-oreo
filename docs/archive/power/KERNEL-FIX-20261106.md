# 2026-11-06 18:31 内核重建：恢复 PVR（本机实测）

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [../../PATHS.md](../../PATHS.md)。

## 现象
`SrvInit() -> 4`，`PVRSRVConnect failed`，
`PVRSRVBridgeCall: Failed to access device. Function ID:3223086861 (ret=-1, 14:EFAULT)`。
PVR 完全不可用（离屏/窗口都起不来），切 EGL 到 PVR 会导致 SF 起不来、卡开机动画。

## 证据链
- `/cache/svc-b8000_gpu_init.log`：历史 39 次 `SrvInit() -> 0`，最近只有 3 次 `-> 4`；
- 失败起点 = 17:31 那次内核构建；
- `.config` 与 11-05 版本 diff = 0；
- 源码自上次可用内核以来只多了一个 KPOC 改动（`board.c`）；
- 17:28 的构建日志首行：`Previous build is user build, and now is eng build`
  （`makeMtk.ini` 里写的是 `build_mode = user`）。

## 处理
```sh
cd $KERNEL
./makeMtk -t -o=TARGET_BUILD_VARIANT=user blade10 n k     # 干净重建，3-4 分钟
```
产物 `kernel_blade10.bin`：3,412,272 字节（eng 版是 3,432,184，**小 19,912 字节**）。

打包 boot（`b8000-work/scripts/pack-boot.py`，按备份镜像逆向出的 MTK 布局）：
ramdisk 沿用 `out/target/product/b8000/ramdisk.img`（与已刷入的一致）。

## 结果
```
刷入：mmcblk0 + 0x2180000，读取校验 md5 一致 (98b8ff2a…)
内核：3.4.67 #1 SMP PREEMPT Fri Nov 6 18:31:20 CST 2026
开机后：SrvInit() -> 0          ← 恢复正常
手动再跑：SrvInit() -> 129      ← 已初始化，文档里的正常签名
屏幕：logs/screen-after-kernel-fix.png（锁屏正常）
```

## 结论
**eng 模式增量构建产出的内核会让 PVR bridge 失配（ioctl EFAULT）。**
以后改内核一律用 `-o=TARGET_BUILD_VARIANT=user`，且不要在 user/eng 之间增量切换；
要换模式就 `n k` 干净重建。

---

## 更正（2026-11-06 20:13，恢复 #28 之后实测）

把备份的原始 boot（eng 构建的 #28 内核）写回去、重启后：

```
Linux version 3.4.67 ... #28 SMP PREEMPT Fri Nov 6 17:31:47 CST 2026
/cache/svc-b8000_gpu_init.log（本次 boot 写入）:  SrvInit() -> 0
累计计数: "-> 0" 45 次，"-> 4" 3 次（3 次是 19:0x/19:3x 那几轮）
```

**所以「eng 构建的内核导致 PVR 连不上」这个结论不成立。**
同一个 #28 内核现在 `SrvInit() -> 0`，说明当时那 3 次失败另有原因
（最可能是当时设备的临时状态：PVR 库正在被替换 / 服务未初始化 / 上一次实验残留），
而不是构建模式。

保留的教训（仍然有效）：改用 user 模式干净重建本身没问题，
`$BLOBS` 里 2026-11-06 的 boot 备份也是可用镜像；
但**不要再引用「eng 内核 = PVR 坏」这个因果**。
