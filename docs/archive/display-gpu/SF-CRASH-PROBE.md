# SurfaceFlinger 崩溃探针（libcrashpc）

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [../../PATHS.md](../../PATHS.md)。

设备：Lenovo YOGA Tablet 10 B8000-F（blade10，MT8389/MT6589）
最后更新：**2026-11-17**

## 0. 为什么需要它

这台机的 `SurfaceFlinger` 会随机 `SIGSEGV`（`fault addr 0x0`，见
`STATUS-PVR-8.1.md` bug #24）。崩溃后：

1. init 立刻重启 SF；
2. **SF 每次启动都会把 `service.bootanim.exit` 重置为 0**
   （`StartPropertySetThread`），而 WMS 只在开机时设一次 1
   → bootanim 被重新拉起且永不退出；
3. 更糟的是 **HWC/显示链不会恢复**：
   - `dumpsys SurfaceFlinger --list` 里 layer 都在；
   - HWC 统计 `n=1`（只合成过 1 帧）；
   - `screencap` 输出 1280×800 全黑；
   - 即使 `setprop service.bootanim.exit 1` + `am force-stop` launcher
     仍然黑屏。
   → **只有重启能恢复**。

同时 `crash_dump` 在这台机上拿不到栈：

```
F/libc: crash_dump helper failed to exec
crash_dump32: failed to attach to thread ...: Operation not permitted
```

`/data/tombstones` 没有对应的新 tombstone。所以需要一个用户态探针。

## 1. 探针是什么

源码：`b8000-work/shim/crashpc.c`（v5）
产物：`libcrashpc.so`（32-bit ARM，preload/DT_NEEDED 均可）

行为：

- `signal(SIGSEGV/SIGBUS/SIGILL/SIGABRT/SIGFPE)`，`SA_SIGINFO | SA_ONSTACK`，
  独立 `sigaltstack`，避免栈溢出时二次 fault；
- handler 里读 `ucontext`，打印
  `sig / si_addr / pc / lr / sp / r7 / fp / nmaps`，`pc`、`lr` 用 `dladdr`
  换算成 `模块+偏移`；
- 解析 `/proc/self/maps`，向上找 SP 所在的映射页，扫描重复的 40 字节栈帧
  （v1–v4 的结论：栈被 libEGL 的递归撑爆）；
- 结果**同时写 stderr 和 `/cache/sf-crash.log`**；
- 打印完 `_exit(97)`，避免在 handler 里递归崩溃。

源码里还有两个历史调试钩子：

- `B8000DEL`：interpose `operator delete`，抓 delete→dtor→delete 循环。
  **clean 版本已移除**——它会在 SF 启动时误判（同一个指针重复 delete 64 次）
  并 `_exit(95)`，导致 SF 起不来。
- `B8000CWS`：打印 `eglCreateWindowSurface` 的递归深度（正常打点，可忽略）。

## 2. 构建

clean 版 = `shim/crashpc.c` **去掉文件末尾的 `B8000DEL` interposer 段**
（保留到 `sigaction()` 安装完成为止；该段会误杀 SF）。当前装机版就是这么裁的。

```sh
GCC=$AOSP/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.9/bin/arm-linux-androideabi-gcc
SYS=$AOSP/prebuilts/ndk/r11/platforms/android-21/arch-arm
$GCC --sysroot=$SYS -std=gnu99 -march=armv7-a -mfloat-abi=softfp \
     -mfpu=vfpv3-d16 -shared -fPIC -O2 -g \
     -o libcrashpc.so crashpc_clean.c -llog -ldl
```

`crashpc_clean.c` 里还加了：

- `emit_len()`：所有输出同时写 stderr 和 `/cache/sf-crash.log`；
- `__attribute__((constructor)) shim_loaded()`：启动时写 `SHIM loaded pid=...`。

当前 clean 版：27,136 B，md5 `868b8f8bdb2f5ed63a719170a3716223`。

## 3. 安装（为什么不能只用 LD_PRELOAD）

**关键问题**：init 启动 SF 时 `AT_SECURE=1`（SF 的进程有 CapPrm=CAP_SYS_NICE，
内核置了 secureexec），bionic linker 在这种情况下**直接忽略 `LD_PRELOAD`**：

```
/proc/<sf>/environ  → LD_PRELOAD=/system/lib/libcrashpc.so   （环境变量在）
/proc/<sf>/maps     → 没有 libcrashpc.so                      （没加载）
```

所以改成把 shim 挂成 **DT_NEEDED**：

```sh
# 主机侧
# 变体命名：surfaceflinger.orig = 从设备拉下来的原文件，.patched = 打过补丁的版本
adb pull /system/bin/surfaceflinger surfaceflinger.orig
cp surfaceflinger.orig surfaceflinger.patched
patchelf --add-needed libcrashpc.so surfaceflinger.patched

# 设备侧（su 0）
mount -o rw,remount /system
stop surfaceflinger
cp /data/local/tmp/surfaceflinger.patched /system/bin/surfaceflinger
chmod 755 /system/bin/surfaceflinger
chown root:shell /system/bin/surfaceflinger
chcon u:object_r:surfaceflinger_exec:s0 /system/bin/surfaceflinger
cp libcrashpc.so /system/lib/libcrashpc.so
chmod 644 /system/lib/libcrashpc.so
chcon u:object_r:system_file:s0 /system/lib/libcrashpc.so
sync
# 重启（SF 已 stop；重启后 init 正常拉起）
```

`/system/etc/init/surfaceflinger.rc` 里也加了一句
`setenv LD_PRELOAD /system/lib/libcrashpc.so`，但因为 `AT_SECURE=1` 它不会
生效，留着只是记录；真正起作用的是 `DT_NEEDED`。

验证：

```sh
adb shell 'pidof surfaceflinger'
adb shell 'su 0 grep -c libcrashpc /proc/$(pidof surfaceflinger)/maps'   # >0
adb shell 'su 0 cat /cache/sf-crash.log'                                  # SHIM loaded pid=...
```

## 4. 日志格式

正常加载（每次 SF 启动都会追加一行）：

```
SHIM loaded pid=223
```

崩溃时：

```
B8000CRASH sig=11 addr=0x0 pc=0xb5xxxxxx(libxxx.so+0xNNNN) lr=0x... sp=0x... r7=... fp=... nmaps=...
  FPWALK[...] ...            # 若 fp 可走
    TR00 fp=... ret=...      # 递归的过渡区
```

**注意**：第一次抓到的日志只有

```
B8000CRASH no mapped stack above sp
```

因为当时寄存器行是直接 `write(2, ...)`（SF 的 stderr 是 `/dev/null`），
只有走文件的最后一句留下了。已修：handler 里所有输出统一走
`emit_len()`，同时写 stderr 和 `/cache/sf-crash.log`。下次崩溃会有完整
`pc/lr/sp`。

## 5. 已知结论

- SF 崩溃后 **HWC 不会重新初始化**，屏幕黑/冻结，只能重启；
  bootanim 复活只是表象。
- `crash_dump` 在本机不可用（exec/attach 都失败），tombstone 为空。
- 已抓到一次 SF 崩溃（`fault addr 0x0`），但寄存器行丢失；正在等下一次
  带 `pc/lr` 的崩溃来定位是 WSEGL / libEGL / HWC 的哪一处空指针。

## 6. 恢复原状

```sh
adb push surfaceflinger.orig /data/local/tmp/surfaceflinger.orig
adb shell 'su 0 sh -c "mount -o rw,remount /system; stop surfaceflinger; \
  cp /data/local/tmp/surfaceflinger.orig /system/bin/surfaceflinger; \
  chmod 755 /system/bin/surfaceflinger; chown root:shell /system/bin/surfaceflinger; \
  chcon u:object_r:surfaceflinger_exec:s0 /system/bin/surfaceflinger; sync"'
adb reboot
```

`/system/lib/libcrashpc.so` 和 rc 里的 `setenv` 可以保留（不生效，无副作用），
也可以一并删掉。

## 7. 相关

- `STATUS-PVR-8.1.md` — bug #24（WSEGL get hook 空指针）与 PVR 崩溃历史
- `DEVICE-NOTES.md` §2 — SF 重启会把 bootanim 重新拉起
- `shim/crashpc.c` — 探针源码
