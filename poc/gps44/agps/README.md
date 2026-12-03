# B8000 AGPS 逆向与试验（2026-12-03，暂停）

> 结论：**暂不做 AGPS，保持 standalone。** GPS 本身已经能用（室外可定
> 位），AGPS 在这台机器上同时受「闭源 agpsd 的私有 app 通道」和「网络可
> 达性」两个硬条件限制，继续投入收益很低。本文把已经确认的协议、证据和
> 阻塞点留下来，方便以后重启这条线。

相关内容：`device/lenovo/b8000/GPS.md` §11、`../README.md`。

## 1. 结论摘要

- MTK 4.4 的 AGPS 不是标准 `AGpsInterface`：framework 侧是
  `mediatek-framework.jar` 里的 `MtkAgpsManagerService` / `MtkAgpsIO`，
  通过 `/dev/socket/agpsd` 用私有协议控制 `mtk_agpsd`；8.1 AOSP 没有这个
  服务。
- 4.4 `gps.default.so` 的 `set_position_mode()` 是空桩（源码注释
  “only standalone supported for now”），所以 8.1 framework 就算选
  MSB/MSA 也传不到引擎。
- 试验证明：只要把 framework 的 `ENABLE + CONFIG(siMode=1)` 重放给
  agpsd，**引擎真的会发起 SUPL**（编码出 `SUPL_START`），但 agpsd 停在
  `GET_DNS`，等 framework 的 app 通道下发网络信息；我们复现的连接会被它
  判成 `unknown fd=NN` 并进入死循环。
- 网络侧：`supl.google.com:7275` SYN 超时（被墙）；`supl.qxwz.com:7275`
  超时，**7276（非 TLS）可达**。
- EPO 备选方案也不通：`epodownload.mediatek.com/EPO.DAT` 下载成功、MD5
  与官方一致，但 2014 年的 MT6628 引擎报
  `EpoLoad,HOST_EPO,BAD_Load,ffffffff,0,0`（截断 7/9/15 天同样失败，是
  EPO 格式版本不兼容；服务器其它 EPO 变体都是 403）。

## 2. 链路与现场

```
App/framework (8.1)
  └─ gnss@1.0 passthrough (system_server)
       └─ gps.default.so (B8000 wrapper) → 4.4 mtk HAL blob
            └─ mnld (4.4, init service) → libmnlp_mt6628 (引擎)
                 ⇅ /data/agps_supl/mnl_to_agps, mnl2supl, profile2mnl (DGRAM)
               mtk_agpsd (4.4, 手工启动)
                 ⇅ /dev/socket/agpsd (SOCK_STREAM, framework 侧)
               MtkAgpsManagerService (4.4) —— 8.1 没有，需要模拟
```

引擎侧开关：`/data/misc/mnl.prop` 的 `SUPL_enabled=1` / `SUPLSI_enabled=1`
在 mnld 启动时读入，运行中改文件不生效。`SUPL_enabled=0` 时
`mtk_gps_sys_agps_disaptcher_callback()` 直接返回错误，引擎不会请求 AGPS，
`AGPSMode` 一直是 -1。

## 3. agpsd 协议速查（从 mediatek-framework.jar 还原）

- 连接：`AF_UNIX` + `SOCK_STREAM`，路径 `/dev/socket/agpsd`。
- 所有整数 **小端 int32**（MTK 的 `writeInt` = 低 16 位 + 高 16 位）。
- 通用消息头：`[cmd][d1][d2][d3][d4]`，未用的填 `-1`。
- 命令号（`MtkAgpsManagerService` 静态字段实测值）：

| 值 | 名称 | 值 | 名称 |
|---|---|---|---|
| 1 | AGPS_CMD_ENABLE | 18 | AGPS_CMD_RESET_AGPSD |
| 2 | AGPS_CMD_DISABLE | 20 | AGPS_CMD_START_SUPL2_SESSION |
| 3 | AGPS_CMD_PROFILE | 21 | AGPS_CMD_SET_3PARTY_MSISDN |
| 4 | AGPS_CMD_CONFIG | 22 | AGPS_CMD_SET_SILR_MSISDN |
| 5 | AGPS_CMD_RESP | 23 | AGPS_CMD_UPDATE_CDMA_PROFILE |
| 6 | AGPS_CMD_CELLINFO | 26 | AGPS_CMD_UPDATE_EPC_MORL_LPP_PAYLOAD |
| 7 | AGPS_CMD_NI_REQ | 30/31/32 | AGPS_CMD_DATA_CONN_OPEN/CLOSED/FAILED |
| 8 | AGPS_CMD_GPS_STATE | 16 | AGPS_CMD_NW_IPADDR |
| 9 | AGPS_CMD_EMERGENCY_STATE | 17 | AGPS_CMD_WIFI_DATA_CONN |

### 3.1 ENABLE（cmd 1）

```
[1][tls][port][strlen(name)][strlen(addr)] + name 原始字节 + addr 原始字节
```
`tls` 是 0/1；`name`/`addr` 来自 SUPL profile。

### 3.2 CONFIG（cmd 4）

头之后固定 37 个 int，再一个 targetAreaCount，再两个字符串。strace 实测
agpsd 读 152 字节（=37 int + count）+ 13 + 13。

```
siMode(1) setId(0) qopHacc(22) qopVacc(0) qopAge(0) qopDelay(0)
notifyTimeout(8) verifyTimeout(8) niEnable(1) agpsProtocol(0)
extAddressEnable(0) mlcNumEnable(0) suplPosProtocol(0) cpMolrType(0)
niIot(0) logFileMaxSize(10) simIdPref(1) roaming(0) caEnable(0)
eCidEnable(1) supl2file(0) pmtk9975(0) gpevt(0)
extAddressLen mlcNumLen suplVersion(2) enable3Party(0) posMethod(1)
periodicNumOfFix(50) periodicInterval(60) periodicStartTime(30)
eventStartTime(30) eventStopTime(240) eventType(0) eventInterval(60)
eventMaxNumReport(6) evdoAgpsPrefer(0) targetAreaCount(0)
+ extAddress 原始字节 + mlcNum 原始字节
```
`siMode`：0=MA，1=MB，2=Standalone（framework 默认 1）。

### 3.3 网络信息（framework 用来喂 DNS 结果）

```
NW_IPADDR (16):   [16][strlen(ip)][-1][-1][-1] + ip 点分字符串
WIFI_DATA_CONN(17): [17][1][-1][-1][-1]
```
framework 是自己在 Java 层 `getaddrinfo`，把解析结果用上面这条发给 agpsd。

## 4. 已经跑通的证据

`mtk_agpsd` 的日志（用 `liblogshim.so` 截 `__android_log_print` 得到；
这台机器的 logd 起不来，logcat 完全不可用）：

```
[SUPL][FSM] session: ..., event: SUPL_EVENT_MMI_SI_REQ
[SUPL][FSM] ... -> SUPL_SESSION_STATE_WAIT_SEND_CNF
[SUPL][ULP] Version: 2.0.0
[SUPL][ULP] SET Session ID: 1, SET ID type: SUPL_SET_ID_IMSI
[SUPL][ULP] ULP message: SUPL_ULP_MSG_SUPL_START
[SUPL][ULP] Position Method: SET_BASE
[SUPL][ULP] QoP(HorAcc:22, VerAcc:0, Age:0, Delay:0)
[SUPL][ASN] Encoded len: 48
[SUPL][CONN] setting. slp_addr: ..., port: 7276, tls: 0
[SUPL][CONN_FSM] ... -> SUPL_CONN_STATE_GET_DNS
[SUPL][Timer] expired. type: SUPL_TIMER_CONN   (20s)
```
说明：SI 触发、SUPL profile、ASN.1 编码、QoP 都是对的，只差建连。

## 5. 阻塞点

### 5.1 agpsd 的 app 客户端登记

往 `/dev/socket/agpsd` 发消息后 agpsd 反复输出：

```
[agps] ERR: [AGPS] unknown fd=23
```
（23 就是我们的连接 fd；strace 里它会 100ms 一次重试到 socket 写满
EAGAIN）。也就是说 agpsd 的 app 层只认它自己登记的客户端，登记动作在
`MtkAgpsManagerService` 私有逻辑里，AOSP 8.1 没有。它是闭源二进制，
`[app] add client fd=%d` / `unknown fd=%d` 就在 `mtk_agpsd` 里。

### 5.2 网络可达性（2026-12-03 实测）

| 目标 | 结果 |
|---|---|
| supl.google.com:7275 | SYN 超时 |
| supl.google.com:443 | 超时 |
| supl.qxwz.com:7275 (TLS) | 超时 |
| **supl.qxwz.com:7276 (非 TLS)** | **可连** |
| supl.nokia.com / 移动 / 联通 | 域名不解析 |
| epodownload.mediatek.com:80 | 可连 |

## 6. 工具

编译都用工程里的 GCC + NDK r10 sysroot：

```
CC=$ANDROID_BUILD_TOP/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.9/bin/arm-linux-androideabi-gcc
SYS=$ANDROID_BUILD_TOP/prebuilts/ndk/r10/platforms/android-21/arch-arm
$CC --sysroot=$SYS -std=gnu99 -fPIE -pie -O2 -o agpscfg agpscfg.c
$CC --sysroot=$SYS -std=gnu99 -fPIE -pie -O2 -o agpsd_launch agpsd_launch.c
$CC --sysroot=$SYS -fPIC -shared -O2 -o liblogshim.so liblogshim.c
```

- `agpsd_launch.c`：模拟 4.4 init 的 `socket agpsd/agpsd2/agpsd3`，
  `bind+listen+chmod 0660 gps:system` 后 `execv` mtk_agpsd。
  注意 8.1 的 init 没有 `mknod`，但这里只是 socket，不需要。
- `agpscfg.c`：最小 framework 模拟。用法：
  `agpscfg <siMode> <enable> <name> <addr> <port> <tls> <loop秒> [cfgfirst]`
  - `cfgfirst`：先 CONFIG 再 ENABLE（framework 构造函数的顺序）；
  - 有 loop 时会同时读 agpsd 的回包并 hexdump（`RX ...`），方便看它到底
    发了什么。
- `liblogshim.c`：`LD_PRELOAD` 拦截 `__android_log_print` 等，写文件；
  这台机器 logd 崩溃（缺 `CAP_SETGID/CAP_SYSLOG/CAP_AUDIT_CONTROL`），
  没有它 agpsd/mnld 的日志全丢。
- `tcpprobe.c`：`tcpprobe host port`，非阻塞 connect + 3s 超时，用来测
  SUPL 服务器可达性。

启动 agpsd 的典型命令（私有库放在 /data/local/tmp/agps44）：

```
LD_PRELOAD=/data/local/tmp/liblogshim.so LOGSHIM_OUT=/data/local/tmp/agpsd.log \
LD_LIBRARY_PATH=/data/local/tmp/agps44 \
/data/local/tmp/agps44/agpsd_launch /data/local/tmp/agps44/mtk_agpsd &
```

`mtk_agpsd` 的 NEEDED：`libcutils liblog libcrypto libssl libssladp libdl
libicuuc libstlport libc libstdc++ libm`，其中 4.4 的 `libicuuc` 还依赖
`libgabi++.so`，必须和 8.1 的系统库隔离（`LD_LIBRARY_PATH`）。

## 7. 试过但没用的

- agpsd 自带的 `debug_enabled` + `/data/agps_supl/log/mtk_agps_dbg_*.log`
  没有产生日志，`supl_log="yes"` 也没有 `A-GPS.LOG`；只能用 logshim。
- 把 SUPL `addr` 直接写成 IP 字面量（`39.105.240.30`）仍然停在
  `GET_DNS`，说明这个状态等的是 app 通道而不是域名解析。
- 用「每次消息新开一条连接」的方式发 `NW_IPADDR` 会让 agpsd 直接退出
  （`app client disconnected` 路径），不要这么做。
- EPO：`EPO.DAT` / `EPO.MD5` 下载校验通过，放 `/data/misc/` 引擎仍
  `BAD_Load`；`EPO_GR_3_1.DAT`、`QG_R.DAT` 等变体服务器返回 403。

## 8. 如果以后还要做

1. 移植 `MtkAgpsManagerService`（`MtkAgpsIO` + `ApnHandler` + profile
   管理 + telephony 依赖）。最彻底，但依赖一堆 MTK 私有类。
2. 逆向 `mtk_agpsd` 的 app 登记协议（`[app] add client fd=` 那段），
   搞清楚首包/字段条件后用 C 复现。比 1 小。
3. 不建议再走 EPO：文件格式与 2014 引擎不兼容，除非能找到旧版 EPO。

## 9. 现场清理清单

试验结束后已恢复（2026-12-03）：

- 杀掉所有 `mtk_agpsd`，删掉 `/data/agps_supl/` 下的
  `soc_* agps_mgr mnl2supl mnl_to_agps profile2mnl agps_to_mnl`
  和 `agps_profiles_conf2.xml`、`log/*`；
- `/data/misc/mnl.prop` 还原为
  `EPO_enabled=0 BEE_enabled=0 SUPL_enabled=0 SUPLSI_enabled=0`；
- 删除 `/data/misc/EPO.DAT`、`EPO.MD5`、`EPOHAL.DAT` 和
  `gpsdebug.log.*`；
- agpsd 没有做成 init service，也没有往 /system 放任何 AGPS 文件。
