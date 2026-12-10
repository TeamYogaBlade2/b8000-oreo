# GPS 最小验证（4.4 HAL + mnld 在 8.1 上跑）

> 本文中的 `$AOSP`/`$KERNEL`/`$WORK` 等变量含义见 [../../PATHS.md](../../docs/PATHS.md)。
> 2026-12-02。目标：在不动 system 的前提下，验证原厂 4.4 的
> `gps.default.so` + `mnld` 能不能在 8.1 进程里跑起来、打开 GPS 节点。

## 文件

从原厂 4.4 `system.img`（`$WORK/44/system.img`）抽出：

```
gps.default.so          /system/lib/hw/gps.default.so
mnld                    /system/xbin/mnld（已把 libmnlp 路径补丁到 /data/gps44）
libmnlp_mt6628          /system/xbin/libmnlp_mt6628（GPS 引擎，1.1 MB）
libnvram.so
libcustom_nvram.so
libnvram_sec.so
libnvram_platform.so
libstdc++.so            （4.4 的，5 KB 桩）
```

自写工具：

- `gps_hal_test.c`：dlopen `gps.default.so`，取 `gps__get_gps_interface`，
  填 `GpsCallbacks`，调 `init` / `start`，打印 NMEA/location/status。
  - **4.4 MTK 的 `GpsCallbacks` 里 `create_thread_cb` 在 index 9**
    （8.1 `gps.h` 是 index 8）；index 8/9/10 都要给有效指针，
    否则 `gps_state_init` 里 `get_condition()` 永远等不到线程信号。
  - `gps.default.so` 的 EPO 回调槽在 `base + 0xc130`（`DAT_0001c130`），
    不填的话 `gps_state_thread` 在 `uVar23==4` 时会 `blx 0` 崩溃。
- `mnld_launch.c`：模拟 4.4 init 的 `socket mnld stream 660 gps system`：
  bind `/dev/socket/mnld`，把 fd 放进 `ANDROID_SOCKET_mnld`，再 exec `mnld`。

## 运行

```sh
# 设备上
mknod /dev/stpgps c 191 0; chown gps:gps /dev/stpgps; chmod 660 /dev/stpgps
mkdir -p /data/gps44; cp libmnlp_mt6628 /data/gps44/
# 关键：adb push 出来是 666，必须给执行位，否则 mnld 的 execl 直接 EACCES
chmod 755 /data/gps44/libmnlp_mt6628
# mnld 靠它选芯片/引擎
printf '0x6628' > /data/misc/GPS_CHIP.cfg   # 不要换行
cd /data/local/tmp/gps44
LD_LIBRARY_PATH=/data/local/tmp/gps44 ./mnld_launch ./mnld > mnld.out 2>&1 &
# mnld 的 mt3326_start_daemon() 会等 init.svc.mnld == "running"；
# 手工跑时用循环 setprop 骗过它（真 port 应该加 init service）
while :; do setprop init.svc.mnld running; sleep 0.1; done &
LD_LIBRARY_PATH=/data/local/tmp/gps44 ./gps_hal_test ./gps.default.so
```

## 结果（2026-12-02 跑通）

```
calling init
init=0
base=... epo_slot=...
calling start
EPO_CB
$GPGGA,235944.000,8960.0000,N,00000.0000,E,0,0,,137.0,M,13.0,M,,*4E
$GPGSA,A,1,,,,,,,,,,,,,99.99,99.99,99.99*30
$GPRMC,235944.000,V,8960.0000,N,00000.0000,E,0.000,0.00,050180,,,N*40
$GPVTG,0.00,T,,M,0.000,N,0.000,K,N*32
STATUS 3
STATUS 1
$GPACCURACY,3162.1*3F
```

- `init=0`：HAL 成功打开 `/dev/gps`，连上 `/dev/socket/mnld`；
- `mnld` fork + `execl(/data/gps44/libmnlp_mt6628)` 成功；
- `libmnlp` 打开 `/dev/stpgps`，STP 通道有数据；
- `gps.default.so` 的 `nmea_reader_parse` / `mtk_gps_sys_nmea_output_to_app`
  正常解析，NMEA 回调有输出；
- 室内冷启动是 `V`（无 fix）、坐标占位，`STATUS 3→1→2/4` 周期重启；
  真正的定位 fix 要到室外看 `GPGGA` 的 fix quality 和 `LOC lat=...`。

## 结论（2026-12-02）

**4.4 GPS 整套栈在 8.1 上可以跑通并出 NMEA**，卡了很久的原因只是
`libmnlp_mt6628` 没有执行位（`666` → `execve` EACCES）。

之前怀疑的 firmware/NVRAM 都不是问题：

- firmware：`/system/etc/firmware/mt6628_patch_e2_*.bin` 等和 4.4 完全一致；
- NVRAM：MTK 是文件式 NVRAM，`libcustom_nvram.so` 的
  `stGPSConfigDefault`（36 字节，`/dev/stpgps` + 参数）就是默认值；
  `mnld` 第一次运行已经用 `NVM_ResetFileToDefault()` 生成了
  `/data/nvram/APCFG/APRDEB/GPS`（36B 默认 + 2B checksum `aa 2c`）。

剩下的是集成：8.1 GNSS HIDL service + 把 4.4 blobs 放进 system +
`/dev/stpgps` 的 init、`/data/misc/GPS_CHIP.cfg`。详见
`device/lenovo/b8000/GPS.md` §6。

## 集成到系统（2026-12-02，framework 验证通过）

- `device/lenovo/b8000/gps/wrapper.c`：标准 legacy gps module；
  8.1 是 passthrough，impl 加载在 system_server 里，所以 wrapper 的
  `init/start` 立即返回，后台 worker 等 `wlan.driver.status=ok`
  （combo/WMT 就绪）后再按 `MTK init → 填 EPO 槽(base+0xc130) →
  MTK start` 执行。
- `device/lenovo/b8000/gps/gpstest.cpp`：HAL 路径验证工具；
- `device/lenovo/b8000/gpstestapp/`：最小定位 App（请求 GPS + NMEA，
  写 `/sdcard/Android/data/com.b8000.gpstest/files/gpstest.txt`）；
- `device/lenovo/b8000/rootdir/b8000-gps.rc` +
  `b8000-gps-setup.sh` + `vendor-ueventd.rc`；
- 4.4 blobs 在 `device/lenovo/b8000/prebuilt/gps/`。

最终采用 passthrough（不打包 gnss service，避免和 system_server 里的
实例同时连 mnld）。验证结果：真实重启能进桌面；App 请求定位后
`dumpsys location` 的 `gps Internal State: mStarted=true`，
`libmnlp` 起来，App 持续收到 NMEA（室内无 fix 正常）。

三个容易出错的点：

1. EPO 槽（blob `base+0xc130`）必须在 MTK `init()` **之后**填；
   提前填 start 的引擎握手会失败（有引擎进程但无 NMEA）。
2. 不要用 `open("/dev/stpgps")` 探测 combo：open/close 会干扰引擎。
   用 `wlan.driver.status=ok`。
3. `libmnlp` 打开 `/dev/stpgps` 依赖 combo/WMT 已初始化；WiFi 初始化
   失败时 GPS 不启动，但不会卡开机。

细节见 `device/lenovo/b8000/GPS.md` §6-§10。

## AGPS（2026-12-03 暂停）

AGPS 的专项逆向（`mtk_agpsd` 私有协议、`MtkAgpsManagerService` 报文、
EPO 尝试）和结论都在本目录 `agps/`：

- `agps/README.md`：协议速查（命令号、ENABLE/CONFIG/NW_IPADDR 字节
  布局）、实测证据、两个硬阻塞（agpsd app 登记 + 网络）、现场清理；
- `agps/agpscfg.c`：最小 framework 模拟（可发 ENABLE/CONFIG/NW_IPADDR
  并读回包）；
- `agps/agpsd_launch.c`：模拟 4.4 init 给 `mtk_agpsd` 准备 socket；
- `agps/liblogshim.c`：`LD_PRELOAD` 截 `__android_log_print`（本机 logd
  起不来）；
- `agps/tcpprobe.c`：SUPL 服务器可达性探测；
- `agps/agps_profiles_conf2.xml`：4.4 agpsd 的 v2 schema 模板
  （布尔值是 yes/no）。

结论：保持 standalone，不再投入 AGPS；只有明确要求时才重启这条线。

