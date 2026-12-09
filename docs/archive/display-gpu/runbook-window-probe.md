# 窗口路径诊断探针 —— 操作手册

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [../../PATHS.md](../../PATHS.md)。

目标：拿到 `Surface::dequeueBuffer` **第一次失败的真实返回码**，以及是**哪个 consumer** 的 surface。
这是目前窗口路径唯一缺的数据（见 `PORTING-MATRIX.md` §2）。

补丁：`patches/0001-libgui-dequeue-probe.patch`
（在 `Surface::dequeueBuffer` 里 IGBP 调用之后插入一条 `ALOGE`；
失败必打，成功只打前 6 次，带 `consumer=` 用来区分 SF 自己的 display surface 和应用的 surface）

## 0. 前提检查（都别跳过）

```sh
cd $AOSP
pgrep -af 'ninja|soong_ui' && echo "有构建在跑，先等它结束"
git -C . status --short frameworks/native/libs/gui/Surface.cpp   # 必须是干净的
adb devices                                                       # 设备在线
```

**注意**：这是共用的编译树。构建前确认另一个 session 没在编，构建期间不要重复触发。

## 1. 打补丁

```sh
cd $AOSP
git apply --check b8000-work/patches/0001-libgui-dequeue-probe.patch \
  && git apply b8000-work/patches/0001-libgui-dequeue-probe.patch && echo APPLIED
```

## 2. 编译

```sh
cd $AOSP
source build/envsetup.sh 2>/dev/null
m libgui            # 只重编 libgui，几十秒
ls -l out/target/product/b8000/system/lib/libgui.so
```

## 3. 部署（含 SELinux label）

> **历史命令**：2026-11-16 起 /system 改动必须走 TWRP，不要用下面的
> `remount,rw` + push；见 `b8000-work/docs/FLASH-RULES.md`。

```sh
adb root; adb remount || adb shell "mount -o remount,rw /system"
# 先记录原 label 和备份
adb shell 'ls -Z /system/lib/libgui.so; cp -n /system/lib/libgui.so /system/lib/libgui.so.bak'
adb push out/target/product/b8000/system/lib/libgui.so /system/lib/libgui.so
# 关键：cp/push 会带错 label，必须 chcon 回原值
adb shell 'LABEL=$(ls -Z /system/lib/libgui.so.bak | awk "{print \$1}"); \
           chcon $LABEL /system/lib/libgui.so; ls -Z /system/lib/libgui.so*'
```

> 这条规则来自一次故障：`GPU-REVERSING.md` §I 里 SF 卡 logo 就是覆盖二进制后丢了 label。

## 4. 抓日志

```sh
adb shell 'stop surfaceflinger; start surfaceflinger'
sleep 8
adb logcat -d -b all | grep -E 'B8000 DEQUEUE|IMGSRV|Fatal signal' | tail -60
```

## 5. 判读

| `res=` | 含义 | 下一步 |
|---|---|---|
| `0` 但随后仍有 IMGSRV 报错 | 失败的不是 dequeue | 转去查 `perform(SET_BUFFERS_DIMENSIONS)` / `query` |
| `-19` NO_INIT | surface 未连接 / 已 abandoned | 查 `api_connect` 时序：8.1 的 libEGL 会在 eglCreateWindowSurface 里做 connect |
| `-22` BAD_VALUE | 宽高只有一个为 0，或 format=0 | 打印会同时给出 w/h/fmt，可直接对 |
| `-32` DEAD_OBJECT | SF 已死 | 说明是果不是因，回到「先崩的是谁」 |
| `-110` TIMED_OUT | 生产端不回收 buffer | 查 4.4 客户端是不是只 queue 不 cancel |

`consumer=` 字段用来判断失败发生在 **SF 自己的显示 surface** 上，还是**某个应用的 surface** 上——
这两种情况的修法完全不同。

## 6. 回滚

```sh
adb shell 'cp /system/lib/libgui.so.bak /system/lib/libgui.so; \
           sync; stop surfaceflinger; start surfaceflinger'
cd $AOSP && git checkout -- frameworks/native/libs/gui/Surface.cpp
```

## 7. 记录

把 `logcat` 那 60 行贴进 `logs/window-probe-$(date +%H%M).txt`，
并在 `PORTING-MATRIX.md` §2 的表里换成实测值。
