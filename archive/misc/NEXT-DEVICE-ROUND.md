# 下一轮设备操作（需要设备时必须先问）

> **历史计划（2026-11）**：GPU 已经打通，本文的 shim 调试步骤只作记录；
> 现状见 `../display-gpu/STATUS-PVR-8.1.md`。

当前 shim：`shim/libcrashpc.so` **v5**（65,468 字节，已编译好）

## v5 做什么

1. 解析 `/proc/self/maps`（完整，512 条上限）；
2. 崩溃时打印 `sig / fault addr / pc / lr / sp`；
3. 从 SP 上方**第一个已映射页**开始扫描最多 **256 KB** 栈；
4. 检测栈上 **40 字节周期**的重复单元，找出**周期性在哪里停止**（`stop_at`）；
5. 打印停止点前后共 288 个字的窗口，每个字都解析成 `库名+偏移`；
6. 顺带拦截 `eglCreateWindowSurface`，在深度 1/2/3/100/1000 打印调用者
   （v4 那几个阈值都没触发过，这版连 depth=1 也打，用来确认拦截本身是否生效）。

**关键输出**：`stop_at` 位置。重复单元停止的地方就是递归的**最外层那一帧**；
它上面的几帧（v5 会一起打出来）就是**谁启动了这次递归**。

## 步骤（约 3 分钟）

```sh
adb exec-out screencap -p > logs/round3-before.png
adb root; adb remount
adb push shim/libcrashpc.so /data/local/tmp/
adb shell 'sh /data/local/tmp/gpu-on.sh'
adb shell 'stop surfaceflinger; \
  LD_PRELOAD=/data/local/tmp/libcrashpc.so /system/bin/surfaceflinger \
    > /data/local/tmp/sf-out8.log 2>&1 &'
sleep 9
adb pull /data/local/tmp/sf-out8.log logs/
# 恢复
adb shell 'sh /data/local/tmp/gpu-off.sh; \
  chcon u:object_r:surfaceflinger_exec:s0 /system/bin/surfaceflinger'
adb push $WORK/rst/system/vendor/lib/hw/hwcomposer.mt6589.so /system/vendor/lib/hw/   # 基线里有这个文件
adb reboot
```

注意：`b8000-work/scripts/gpu-off.sh` 会把 `hwcomposer.mt6589.so` 移走，而当前基线（11-07 备份）里**有**它，
恢复时要补回去（从 `backups/sysgraphics-20261107-132323.tgz` 解出来即可）。

## 判读

- `stop_at` 与窗口起点相差几百字节 → 递归很浅，可能是单次大栈分配；
- `stop_at` 距起点很远（接近 256 KB）→ 递归很深，继续加大窗口；
- `stop_at` 之后的那几行 `库名+偏移` 就是**启动递归的调用者**；
- 若 `B8000CWS depth=` 一行都没有 → PLT 拦截没生效，改用别的办法验证重入。

## 已知前提（前几轮实测）

- pc 稳定在 `libEGL.so+0xa52a`（`egl_context_t::~egl_context_t()`），`fault addr = sp-8`；
- 栈上 40 字节周期的单元：`0 0 <anon+0x1f008> libEGL+0xb649 <栈指针> 0 libEGL+0x28 <canary> libEGL+0xb5e1 0x3140`；
- `_Unwind_Backtrace` 在这个栈上打不出任何东西（v3、v6 都验证过）；
- v4 的 `eglCreateWindowSurface` 深度阈值（2/10/100/1000）一次都没触发。
