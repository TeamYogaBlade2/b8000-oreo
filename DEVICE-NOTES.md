# 设备操作规则（血的教训，2026-11-06）

## 1. 每一步都要抓屏幕，不要靠属性推断

```sh
adb exec-out screencap -p > logs/screen-$(date +%H%M%S).png
```
`getprop init.svc.surfaceflinger=running`、`sys.boot_completed=1`、`mCurrentFocus=Launcher`
**都不能证明屏幕正常**——今天就出现过三者全绿、`screencap` 却是整屏纯黑/开机动画的情况。

## 2. 重启 SF 会让开机动画复活（本机核实）

- `frameworks/native/services/surfaceflinger/StartPropertySetThread.cpp:33`
  每次 SF 启动都 `property_set("service.bootanim.exit", "0")`；
- `frameworks/base/services/core/java/com/android/server/wm/WindowManagerService.java:3528`
  WMS 只在**开机时那一次**把它设成 `1`（有 `mBootAnimationStopped` 一次性保护）。

结论：**开机完成后再 `start surfaceflinger`，bootanim 会被重新拉起且永不退出**，
表现就是「明明 boot_completed=1，屏幕却一直停在开机动画」。

修复：

```sh
adb shell setprop service.bootanim.exit 1     # bootanim 退出
```
彻底恢复用 `adb reboot`（正常开机流程里 WMS 会自己设 1）。

## 3. 换 `/system/vendor/lib/egl/` 之前先确认 PVR 能连上

```sh
adb shell '/system/vendor/bin/b8000-gpu-init; echo rc=$?'   # 期望 SrvInit() -> 0
tail -c 200 /cache/svc-b8000_gpu_init.log
```
`SrvInit() -> 4` / `PVRSRVInitSrvConnect: PVRSRVConnect failed` 时**不要**切 EGL，
否则 SF 起不来，直接卡开机动画（今天就踩了）。

## 4. 覆盖 `/system/bin|lib` 之后必须 chcon

```sh
adb shell 'ls -Z /system/lib/libgui.so'   # 期望 u:object_r:system_file:s0
```
`/system/bin/surfaceflinger` 必须是 `u:object_r:surfaceflinger_exec:s0`。
`b8000-work/scripts/gpu-off.sh` 里的 `cp surfaceflinger.real surfaceflinger` 会丢 label，必须补 chcon。

## 5. `pkill -f` 会杀掉自己（今天又踩了一次）

```sh
adb shell 'pkill -f "/system/bin/surfaceflinger"; ... 后续命令 ...'
```
`pkill -f` 匹配的是**整条 `adb shell '…'` 命令行**，于是后面所有命令都没执行
（gpu-off.sh 没跑，设备停在 PVR 的 EGL 状态、屏幕卡住）。
恢复办法：单独再跑一次 `b8000-work/scripts/gpu-off.sh` + `reboot`。

不要用 `pkill -f`；用 `kill <pid>`，或 `stop surfaceflinger`。

## 6. 抓崩溃现场（可用）

`shim/libcrashpc.so`（LD_PRELOAD，sigaltstack，6 KB）会打印
`sig / fault addr / pc / lr / sp`（带 dladdr 的库名+偏移），然后 `_exit(97)`。

```sh
adb push shim/libcrashpc.so /data/local/tmp/
adb shell 'stop surfaceflinger; LD_PRELOAD=/data/local/tmp/libcrashpc.so \
           /system/bin/surfaceflinger > /data/local/tmp/sf-out.log 2>&1 &'
```
注意：栈已经耗尽时，处理器里那段「按 SP 读栈」的十六进制 dump 会二次 fault，
所以目前只有第一行有效。要拿到栈内容必须从**有效一侧**（页对齐后向上）读。

## 7. Android 8.1 init 没有 `mknod` 内建命令（2026-11-21）

在 `.rc` 的 `on post-fs-data` 里直接写：

```
mknod /dev/Vcodec c 160 0
```

在 8.1 上**不会执行**（init 解析时忽略未知命令），设备节点不会出现。
正确做法是 oneshot service：

```
service b8000-devnodes /system/bin/sh -c "mknod /dev/Vcodec c 160 0; chmod 0666 /dev/Vcodec; ..."
    class core
    user root
    group root
    oneshot
    seclabel u:r:init:s0

on post-fs-data
    start b8000-devnodes
```

本轮因此多花了一次重启：节点缺失时 MTK OMX 的
`SetParameter(PortDefinition)` 会返回 `BadParameter(-22)`，看起来像
“configure 失败”，实际是 `/dev/devmap`/`/dev/Vcodec` 不存在。

## 8. 无蜂窝网络配置（2026-11-25）

B8000-F 没有 modem：`getprop | grep -i ril` 为空，TelephonyRegistry 一直
是 `OUT_OF_SERVICE`。但 `com.android.phone`（模块名 `TeleService`）是
persistent 进程，会一直起来等 RIL；`Telecom` 的 `TelecomService` 跑在
system_server 里，每次开机都会卡住，触发
`ANR in system ... executing service com.android.server.telecom/.components.TelecomService`。

源码级处理（`device/lenovo/b8000`）：

- **过滤必须写在 `BoardConfig.mk`**（2026-12-07 更正）：

  ```make
  # BoardConfig.mk
  _B8000_NO_TELEPHONY := TeleService MmsService Telecom TelephonyProvider
  PRODUCTS.$(INTERNAL_PRODUCT).PRODUCT_PACKAGES := \
      $(filter-out $(_B8000_NO_TELEPHONY),$(PRODUCTS.$(INTERNAL_PRODUCT).PRODUCT_PACKAGES))
  PRODUCTS.$(INTERNAL_PRODUCT).PRODUCT_SYSTEM_SERVER_APPS := \
      $(filter-out Telecom,$(PRODUCTS.$(INTERNAL_PRODUCT).PRODUCT_SYSTEM_SERVER_APPS))
  ```

  在 `aosp_b8000.mk` / `device.mk` 里写
  `PRODUCT_PACKAGES := $(filter-out ...)` **不生效**：8.1 的
  `$(call inherit-product, ...)` 只打 `@inherit:` 标签，真正展开在
  `product_config.mk`；安装用的是
  `PRODUCTS.$(INTERNAL_PRODUCT).PRODUCT_PACKAGES`（`main.mk:794`）。
  详见 `AGENTS.md` 无蜂窝段落。

- `device.mk`：

  ```make
  PRODUCT_PROPERTY_OVERRIDES += ro.radio.noril=1
  ```

- overlay `config.xml`：

  ```xml
  <bool name="config_voice_capable">false</bool>
  <bool name="config_sms_capable">false</bool>
  ```

- `TelephonyProvider` 也一起剔除（2026-12-07）：它虽然按需启动，但
  `com.android.phone` 已不在，留着无意义；剔除后 `pm list packages`
  里 `telecom|telephony|mms` 全为空。

- 改完必须 `m installclean` 再 `m systemimage`：`installed-files.txt` 由
  `fileslist.py` 遍历 `out/.../system` 实际目录生成，staging 里的残留
  APK 会被重新收进镜像。

单机部署（TWRP，替代整镜像）：

- `framework-res.apk`（overlay）→ `/system/framework/framework-res.apk`
- `build.prop`（`ro.radio.noril=1`）→ `/system/build.prop`
- 删除 `/system/priv-app/{TeleService,MmsService,Telecom,TelephonyProvider}`

验证：开机后 `pm list packages | grep -iE "telecom|telephony|mms"` 为空；
`ps` 没有 `com.android.phone`/`telecom`；`/data/anr` 不再新增；
`getprop ro.radio.noril` = 1；Wi-Fi 正常。2026-12-07 全量镜像实测：
开机 50 s 进桌面，crash buffer 无 `com.android.phone`，无 `ANR in system`。

注意：`pm disable-user` 拦不住 persistent 的 `com.android.phone`，
必须从镜像/APK 层面移除。
