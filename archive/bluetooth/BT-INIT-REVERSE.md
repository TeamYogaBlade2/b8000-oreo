# MT6628 原厂蓝牙初始化逆向（`libbluetooth_mtk.so`）

日期：2026-11-17

本文只做静态分析，不改设备。目标是弄清楚原厂 4.4.2 在
`BT_open` 之后、HCI Reset 之前到底发了什么，为什么我们的
AOSP 8.1 `libbt-vendor` 直接发 `0x0C03` 会超时。

## 0. 分析对象

从 4.4.2 eMMC dump 的 system 分区提取（`/lib/libbluetooth_mtk.so`）：

| 文件 | 大小 | md5 |
|---|---:|---|
| `libbluetooth_mtk.so` | 17596 | `e7e4440df63e2161c1d740ab74dc811e` |
| `libbluetoothdrv.so` | 9452 | `d41e218bc0a05147f62c7d707eea8db4` |
| `libbt-hci.so` | 21752 | `ca7c7c6bbc99e1b2af351228fbd0a79c` |

blob 内的源路径字符串：

```
mediatek/external/bluetooth/driver/combo/mtk.c
```

即 MTK 公开的 `external/bluetooth/driver/combo/mtk.c` 编译产物。

NEEDED：

```
libnvram.so  liblog.so  libcutils.so  libc.so  libstdc++.so  libm.so
```

导出的关键符号：

```
mtk()                0x0d18   主入口，返回 /dev/stpbt 的 fd，失败 -1
BT_InitDevice()      0x1198   GORM_Init 的包装，成功 1 / 失败 0
GORM_Init()          0x2314   跑 19 步初始化脚本
BT_SendHciCommand()  0x122c   组 H4 命令包并 write
BT_ReadExpectedEvent() 0x12ec 读 H4 包并校验 Command Complete
bt_read_nvram()      0x0a64   读 64 字节 NVRAM（失败回退 /data/BT_Addr）
bt_get_combo_id()    0x0c48   读 persist.mtk.wcn.combo.chipid
bt_init_script_6628  0x5004   19 个函数指针 + NULL
g_chipId             0x5054   .bss 里的 combo chip id
```

## 1. 调用链

原厂 4.4 的 vendor 层是 `libbluetoothdrv.so`：

```
bluedroid
  -> libbluetoothdrv.so: mtk_bt_op(...)
       op 0: BT_COLD_OP_GET_ADDR  (bt_get_combo_id + bt_read_nvram)
       op 2: dlopen("libbluetooth_mtk.so") + dlsym("mtk") + 调用 mtk()
```

`mtk()` 的流程（`0x0d18`）：

```
1. memset 两块 64 字节栈缓冲
2. fd = open("/dev/stpbt", O_RDWR|O_NOCTTY|O_NONBLOCK)   // 0x902
3. bt_read_nvram(buf64)
4. 如果 buf64 全 0 -> 报错返回 -1
5. 打印 BD 地址（buf64[0..5]）
6. bt_get_combo_id(&chipid)
7. BT_InitDevice(fd, buf64, 0, 0, 0)
8. 成功返回 fd；失败 close(fd) 返回 -1
```

打开 `/dev/stpbt` 会触发内核 `mtk_wcn_wmt_func_on(WMTDRV_TYPE_BT)`，
也就是我们 dmesg 里看到的：

```
BT_open: WMT turn on BT OK!
BT_open: STP is ready!
```

## 2. 64 字节 NVRAM 结构

结构体来自内核生成的头文件
`out/target/product/blade10/obj/CUSTGEN/custom/cgen/cfgfileinc/CFG_BT_File.h`：

```c
typedef struct {
    unsigned char addr[6];       // [0..5]   BD address（显示序，MSB first）
    unsigned char Voice[2];      // [6..7]
    unsigned char Codec[4];      // [8..11]
    unsigned char Radio[6];      // [12..17]
    unsigned char Sleep[7];      // [18..24]
    unsigned char BtFTR[2];      // [25..26]
    unsigned char TxPWOffset[3]; // [27..29]
    unsigned char CoexAdjust[6]; // [30..35]
    unsigned char Reserved...;   // [36..63]
} ap_nvram_btradio_struct;       // 64 字节
```

MT6628 默认值（`CFG_BT_Default.h` 与 blob `.rodata` 0x341e 一致）：

```
addr       00 00 46 66 28 01
Voice      60 00
Codec      63 10 00 00     <- blob 是 0x63（MERGE_INTERFACE）；内核默认头文件
                             在未定义 MTK_MERGE_INTERFACE_SUPPORT 时是 0x23
Radio      07 80 00 06 05 07
Sleep      03 40 1f 40 1f 00 04
BtFTR      80 00
TxPWOffset ff ff ff
CoexAdjust 00 00 00 00 00 00
其余       00
```

> 0x63 / 0x23 只影响 PCM/I2S codec 配置，A2DP 不受影响；SCO 语音如果
> 有问题，再在这两个值之间切换。

## 3. `GORM_Init` 与 19 步脚本

`GORM_Init(fd, 0, 0, 0, config, 0, 0, 0)`：

1. 把 `config`（64 字节 NVRAM）复制到 `.bss` 0x505c。
2. 看 `g_chipId`：
   - `0x6628` -> 使用 `bt_init_script_6628`（0x5004）；
   - 其它 -> 报错，初始化失败。
3. 按数组顺序执行 19 个函数，每个函数：
   - 在全局 H4 缓冲 0x50a0 里填 `opcode/plen/params`；
   - 调 `BT_SendHciCommand(fd, buf)`。
4. 每个函数返回后：
   - 返回 `1` -> 失败，退出；
   - 返回 `0x12` -> 跳过等待，直接下一步（当前 6628 脚本没有用到）；
   - 返回 `0` -> 调 `BT_ReadExpectedEvent(fd, buf, 256, 0x0E,
     &len, 1, opcode, 1, 0)` 等 Command Complete。
5. 全部成功返回 0；`BT_InitDevice` 再把它翻成 1。

`BT_ReadExpectedEvent` 的校验：

```
读一个 H4 包
要求 type == 0x04 (event)
要求 event code == 0x0E (Command Complete)
要求 event[4] | event[5]<<8 == 刚发的 opcode
要求 event[6] (status) == 0
```

每次 `read` 前 `select()` 超时 5 秒（`bt_receive_data` 里
`tv_sec=5, tv_usec=0`）。所以一条命令最多等约 5 秒。

## 4. 19 条命令（6628）

参数来源：`cfg[N]` 表示 64 字节 NVRAM 的第 N 字节；`BD` 表示
`cfg[0..5]`（显示序）。

| # | 函数名（日志） | opcode | plen | 参数 |
|---:|---|---:|---:|---|
| 0 | `GORMcmd_HCC_Set_Local_BD_Addr` | `0xFC1A` | 6 | `cfg[5],cfg[4],cfg[3],cfg[2],cfg[1],cfg[0]`（BD 反序） |
| 1 | `GORMcmd_HCC_Set_LinkKeyType` | `0xFC1B` | 1 | `01` |
| 2 | `GORMcmd_HCC_Set_UnitKey` | `0xFC75` | 16 | 全 `00` |
| 3 | `GORMcmd_HCC_Set_Encryption` | `0xFC76` | 3 | `00 02 10` |
| 4 | `GORMcmd_HCC_Set_PinCodeType` | `0x0C0A` | 1 | `00` |
| 5 | `GORMcmd_HCC_Set_Voice` | `0x0C26` | 2 | `cfg[6],cfg[7]` = `60 00` |
| 6 | `GORMcmd_HCC_Set_PCM` | `0xFC72` | 4 | `cfg[8..11]` = `63 10 00 00` |
| 7 | `GORMcmd_HCC_Set_Radio` | `0xFC79` | 6 | `cfg[12..17]` = `07 80 00 06 05 07` |
| 8 | `GORMcmd_HCC_Set_TX_Power_Offset` | `0xFC93` | 3 | `cfg[27..29]` = `ff ff ff` |
| 9 | `GORMcmd_HCC_Set_Sleep_Timeout` | `0xFC7A` | 7 | `cfg[18..24]` = `03 40 1f 40 1f 00 04` |
| 10 | `GORMcmd_HCC_Set_BT_FTR` | `0xFC7D` | 2 | `cfg[25],cfg[26]` = `80 00` |
| 11 | `GORMcmd_HCC_Set_OSC_Info` | `0xFC7B` | 5 | `01 01 14 0A 08`（6628；6620 时最后一字节是 05） |
| 12 | `GORMcmd_HCC_Set_LPO_Info` | `0xFC7C` | 10 | `01 FA 0A 02 00 A6 0E 00 40 00` |
| 13 | `GORMcmd_HCC_Set_PTA` | `0xFC74` | 10 | `C9 8B BF 00 00 52 0E 0E 1F 1B` |
| 14 | `GORMcmd_HCC_Set_BLEPTA` | `0xFCFC` | 5 | `16 0E 0E 00 07` |
| 15 | `GORMcmd_HCC_RESET` | `0x0C03` | 0 | — |
| 16 | `GORMcmd_HCC_Set_Internal_PTA_1` | `0xFCFB` | 15 | `00 01 0F 0F 01 0F 0F 01 0F 0F 01 0F 0F 02 01` |
| 17 | `GORMcmd_HCC_Set_Internal_PTA_2` | `0xFCFB` | 7 | `01 19 19 07 D0 00 01` |
| 18 | `GORMcmd_HCC_Set_RF_Reg_100` | `0xFCB0` | 6 | `64 01 02 00 00 00` |

H4 线上格式（`BT_SendHciCommand` 组包）：

```
01 <opcode_lo> <opcode_hi> <plen> <params...>
```

例如第 15 步 Reset 就是：

```
01 03 0C 00
```

## 5. BD 地址的特殊处理（第 0 步）

`GORMcmd_HCC_Set_Local_BD_Addr` 不是简单地发 `cfg[0..5]`：

1. 按 chip id 生成一个“默认 BD 地址”：
   `00 00 46 <chip_hi> <chip_lo> 01`（例如 6628 -> `00 00 46 66 28 01`，
   6620 -> `00 00 46 66 20 01`）。
2. 比较 `cfg[0..5]` 和这个默认值。
3. 如果相等（NVRAM 里还是默认地址）：
   - 发标准 HCI `0x1009`（Read BD_ADDR）；
   - 把返回的 BD 地址按显示序写回 `cfg[0..5]`。
4. 把 `cfg[0..5]` 写到 `/data/BT_Addr`（6 字节）并尝试写 NVM。
5. 发 `0xFC1A`，参数是 `cfg[5..0]`（反序，HCI 要 LSB first）。

所以 `cfg[0..5]` 始终是**显示序**（`00:08:22:9A:AA:FD`），
命令里才反成 `FD AA 9A 22 08 00`。

## 6. NVRAM 读取细节

`bt_read_nvram(buf64)`：

```
循环最多 10 次：
    property_get("nvram_init") == "Ready" ? break : usleep(500ms)
如果 10 次都不 Ready -> 返回 -1（不会回退 /data/BT_Addr）

NVM_GetFileDesc(..., isWrite=1, &recSize, &recNum, ...)
    fd < 0  -> 回退：
        open("/data/BT_Addr", O_RDONLY)
        read(fd, buf, 64)          // 不检查实际读了多少
        close(fd)
    fd >= 0 -> 要求 recNum==1、recSize==64，再 read 64 字节
```

`bt_get_combo_id(&chipid)`：

```
循环最多 10 次：
    property_get("persist.mtk.wcn.combo.chipid") 存在且 != "-1"
        -> strtoul(..., 16) 写入 *chipid
    否则 usleep(500ms)
10 次失败 -> 返回 -1
```

我们的设备：

```
persist.mtk.wcn.combo.chipid = 0x6628
```

## 7. 为什么我们的 8.1 栈会 HCI Reset 超时

原厂流程是：

```
WMT BT on (open /dev/stpbt)
  -> MTK VS 初始化 19 步（含 0xFC1A、0xFC75、0xFC7B ...）
  -> 0x0C03 Reset
  -> 更多 VS（PTA/RF）
  -> 之后 bluedroid 才发自己的 HCI Reset / Read Buffer Size 等
```

我们的 `libbt-vendor` 现在：

```
open /dev/stpbt
  -> 直接把 fd 交给 AOSP H4
  -> AOSP 第一件事就是 0x0C03
```

控制器在收到 MTK VS 初始化之前不响应标准 HCI 命令，所以
`0x0C03` 2 秒超时，随后 WMT 判定失败并 reset 整颗芯片。

BT-only 测试（不给 WiFi 上电）同样失败，说明不是 coexistence，
就是缺这段 BT 控制器初始化。

## 8. 两种实现方案

### 方案 A：直接调用原厂 blob

在 `libbt-vendor` 的 `open_bt_dev()` 里：

```c
fd = open("/dev/stpbt", O_RDWR|O_NOCTTY|O_NONBLOCK);
h = dlopen("libbluetooth_mtk.so", RTLD_NOW);
chipid = dlsym(h, "g_chipId");   *chipid = 0x6628;
init = dlsym(h, "BT_InitDevice");
init(fd, cfg64, 0, 0, 0);        // cfg64[0..5] = local_bdaddr
```

需要：

- 把 `libbluetooth_mtk.so` 放进 `/system/vendor/lib/`；
- 提供一个 stub `libnvram.so`：
  - `NVM_GetFileDesc(int *fd, ...)` 必须把 `*fd = -1` 再返回 -1
    （否则调用方会拿未初始化的 fd）；
  - `NVM_CloseFileDesc(...)` 返回 0。
- `g_chipId` 必须先写 `0x6628`，否则 `GORM_Init` 找不到脚本。

优点：行为与原厂完全一致，包含 BD 地址处理。
缺点：多一个 4.4 blob 和 stub 依赖。

### 方案 B：在 `libbt-vendor` 里重写 19 步

按第 4 节的表逐条发 H4 命令，每条等 Command Complete：

```c
send_cmd(fd, 0xFC1A, bd_reversed, 6);
send_cmd(fd, 0xFC1B, {1}, 1);
...
send_cmd(fd, 0x0C03, NULL, 0);
...
```

- BD 地址直接用 HAL 传进来的 `local_bdaddr`（显示序），
  第 0 步反序发送；
- 64 字节配置用第 2 节的 6628 默认值，`cfg[0..5] = local_bdaddr`；
- 不需要 `libnvram.so`、不需要 `/data/BT_Addr`、不需要 `nvram_init`；
- 可以加更宽松的事件循环（跳过无关 event），但原厂是严格匹配。

优点：纯源码、可读、可控、少依赖。
缺点：需要自己实现 H4 命令/事件同步（约 100 行）。

### 建议

先用 **方案 B**。19 条命令和参数已经全部确定，实现量不大，
而且失败时日志完全可控。如果方案 B 仍然超时，再用方案 A
对照，确认是不是 BD 地址/NVRAM 细节导致。

## 9. 尚未确认的点

1. 控制器在收到第 0 步 `0xFC1A` 之前是否已经完全就绪；
   这只能上机验证。
2. 设备实际 NVRAM 里的 `Codec[0]` 是 `0x63` 还是 `0x23`；
   先用原厂 blob 的 `0x63`。
3. 第 0 步读 `0x1009` 的分支在我们的场景不需要（我们给的是
   真实 BD 地址，不是默认值）。
4. `6620_launcher` 仍然是必需的：它负责 combo MCU patch 和
   UART 4 Mbaud；本初始化脚本只负责 BT 控制器侧。

## 10. 关键地址速查

```
mtk                 0x0d18
BT_InitDevice       0x1198
GORM_Init           0x2314
BT_SendHciCommand   0x122c
BT_ReadExpectedEvent 0x12ec
bt_send_data        0x1068
bt_receive_data     0x1094
bt_read_nvram       0x0a64
bt_get_combo_id     0x0c48
bt_init_script_6628 0x5004
默认 6628 配置      0x341e
H4 命令缓冲         0x50a0 (.bss)
全局 fd             0x51a4 (.bss)
g_chipId            0x5054 (.bss)
```
