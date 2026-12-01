# B8000-F 原厂固件索引（4.2.2 工厂包 / 4.4.2 eMMC dump）

设备：Lenovo YOGA Tablet 10 **B8000-F**（`blade10_prc_wifi`，MT8389/MT6589）
最后更新：**2026-11-17**

本文是原厂固件与 eMMC dump 的**唯一索引**。以后凡是“原厂 blob / 原厂行为 /
原厂音量”之类的对照，先在这里确认版本，不要把 4.2.2 和 4.4.2 混用。

---

## 0. 结论（速查）

| 版本 | 位置 | 形态 | build | 日期 |
|---|---|---|---|---|
| **4.2.2** | `~/source/lenovo_b6000-8000_kernel_source/target_bin/` | 完整工厂包（preloader/lk/boot/recovery/system/scatter…） | `B8000_A422_000_085_140402_CN_WIFI`（JDQ39，SDK 17） | 2014-04-02 |
| **4.4.2** | `/media/sf_BaiduNetdiskDownload/all1`（VirtualBox 共享，主机侧） | **eMMC dump 第一部分**，单个 3.75 GiB 文件 | `B8000_A442_001_024_140911_CN_WIFI`（KOT49H，SDK 19） | 2014-09-11 |

> 设备实际原厂系统是 **4.4.2**。`target_bin/` 里的 4.2.2 是更早的工厂包，
> 两者音频 blob **不是同一份**（4.4.2 的 HAL 为 671,632 B，4.2.2 为 536,936 B）。
>
> `device/lenovo/b8000/audio/prebuilt/libaudio.primary.default.so` **不是 4.4.2**：
> 它与 `stock42-hal.so` 的 `.text/.rodata/.data/.rel.dyn/.plt` 逐字节相同，
> 只是被 `patchelf` 重排了 `.dynsym/.dynstr`（多一个 `PT_LOAD`，所以 650,197 B）。
> 真正的 4.4.2 HAL 见 §4。

---

## 1. 访问 4.4.2 dump（vboxsf 权限）

`/media/sf_BaiduNetdiskDownload` 是 VirtualBox 共享，属主 `root:vboxsf`、权限 770。
当前用户 `aa` 不在 `vboxsf` 组时连列目录都会被拒：

```sh
ls -ld /media/sf_BaiduNetdiskDownload         # root vboxsf 770
ls /media/sf_BaiduNetdiskDownload/all1         # Permission denied
```

一次性授权（不需要重启/重新登录，之后用 `sg` 读）：

```sh
sudo usermod -aG vboxsf aa
sg vboxsf -c 'ls -l /media/sf_BaiduNetdiskDownload/'
```

撤销：

```sh
sudo gpasswd -d aa vboxsf
```

**只读**：`all1` 是唯一的原厂 4.4.2 证据，任何情况下都不要往里写。

---

## 2. `all1` 的结构与偏移

```sh
ls -l /media/sf_BaiduNetdiskDownload/all1
# 4026531840 字节 = 0xF0000000 = 3.75 GiB
```

- 文件开头是 `EMMC_BOOT` 头（`45 4d 4d 43 5f 42 4f 4f 54`），不是从 0 开始的裸 eMMC；
- 但**内部偏移与 B8000-F 的 scatter 对得上**（已实测）：
  - `0x2780000` → `ANDROID!`（boot）
  - `0x2D80000` → `ANDROID!`（recovery）
  - `0x4700000` → ext4 superblock，magic `0xEF53`，UUID
    `57f8f4bc-abf4-0000-675f-946fc0f9f25b`，`Last mounted on: /system`
- system 文件系统大小：262144 个 4 KiB 块 = **1 GiB**。

B8000-F scatter 关键项（`target_bin/MT6589_Android_scatter_emmc.txt`）：

| 分区 | 偏移 | 本次是否提取 |
|---|---:|---|
| `BOOTIMG` | `0x2780000` | ✅ 6 MiB |
| `RECOVERY` | `0x2D80000` | ✅ 6 MiB |
| `ANDROID`（system） | `0x4700000` | ✅ 1 GiB |
| `CACHE` | `0x44700000` | — |
| `USRDATA` | `0x4c500000` | —（dump 里是加密数据） |

> 注意：B8000-H（3G）的 scatter 里 `ANDROID` 在 `0x10F80000`，与 B8000-F 不同，
> 不要把两份 scatter 混用。

### 2.1 `all1`/scatter 偏移 → eMMC 物理偏移（关键）

`all1` 与 scatter 用的是**带 6 MiB `EMMC_BOOT` 头**的偏移，eMMC 上的真实物理
偏移比它小 `0x600000`（6 MiB）。实测：`all1[0x600000]` 的 md5 与
`eMMC[0x0]` 完全一致（`54ec88302fde7a8d6f065024427f9df8`）。

**写回 eMMC 时必须用物理偏移**（不能用 all1/scatter 的偏移）：

| 分区 | all1/scatter 偏移 | eMMC 物理偏移（写这里） |
|---|---:|---:|
| boot | `0x2780000` | **`0x2180000`** |
| recovery | `0x2D80000` | `0x2780000` |
| system (p5) | `0x4700000` | **`0x4100000`** |

设备侧以 `sysfs` 为准（`/sys/block/mmcblk0/mmcblk0p5/start` 等）。本机实测
p5=`0x4100000`、p6=`0x44100000`、p7=`0x4bf00000`，与 scatter 各减 `0x600000`
后完全一致（**4.4 与 8.1 的分区布局一致**，之前误判为不一致是漏了这个偏移）。

#### 把 4.4 的 system/boot 写回 eMMC（TWRP，2026-11-30 实测可启动、对焦正常）

镜像放外置 SD（`/external_sd`）：`system44.img`（md5 `3db6aaf...`，1 GiB）、
`boot44.img`（md5 `5bccd01f...`，6 MiB）。

```sh
# boot：eMMC 物理 0x2180000 / 512 = 68608
dd if=/external_sd/boot44.img of=/dev/block/mmcblk0 \
    bs=512 seek=68608 conv=notrunc
# system：写到 system 分区 p5
dd if=/external_sd/system44.img of=/dev/block/mmcblk0p5 bs=1M
sync

# 校验（必须一致，否则起不来）
dd if=/dev/block/mmcblk0 bs=512 skip=68608 count=12288 | md5sum  # 5bccd01f...
dd if=/dev/block/mmcblk0p5 bs=1M | md5sum                       # 3db6aaf...
```

> **踩过的坑**：早期从 all1 的 `0x4bf00000` 取 "system" 是**错误的偏移**——
> 那不是 system 分区（system 在 `0x4700000`）。写进 p5 后 4.4 启动不了；
> boot 也用了错误偏移。按上表用 eMMC 物理偏移 + 校验 md5，4.4 即可正常
> 启动，**自动对焦正常**（见 `CAMERA-PORT.md` §9）。

---

## 3. 已经提取到文件的分区（2026-11-17）

提取前已核对：本机**没有** 4.4.2 的分区文件。`../device/lenovo/b8000/WIFI.md` 第二部分 §3.2 里记录的
`/tmp/sys71.img`（当时只为取 `/etc/firmware`）已经不存在；`/tmp/opencode/stock-system.img`
与 `stock44-system.img` 都是 4.2.2（见 §6）。

### 3.1 本次提取结果

| 文件 | 来源偏移 | 长度 | md5 |
|---|---:|---:|---|
| `/tmp/opencode/dump44/system.img` | `0x4700000` | 1,073,741,824 | `3db6aaf836323985622c696ce99a2ea4` |
| `/tmp/opencode/dump44/boot.img` | `0x2780000` | 6,291,456 | `5bccd01fe54e2aacd430367db27637e1` |
| `/tmp/opencode/dump44/recovery.img` | `0x2D80000` | 6,291,456 | `539f71f88cf7476e5408934389b32f33` |

校验：

```sh
xxd -l 16 /tmp/opencode/dump44/boot.img       # 414e 4452 4f49 4421 ("ANDROID!")
debugfs -R "cat /build.prop" /tmp/opencode/dump44/system.img | head
```

### 3.2 提取命令（可复现）

```sh
A=/media/sf_BaiduNetdiskDownload/all1
mkdir -p /tmp/opencode/dump44

# system: 0x4700000 = 71 MiB, 1 GiB
sg vboxsf -c "dd if=$A of=/tmp/opencode/dump44/system.img \
    bs=1048576 skip=71 count=1024"

# boot: 0x2780000 / 512 = 80896, 6 MiB
sg vboxsf -c "dd if=$A of=/tmp/opencode/dump44/boot.img \
    bs=512 skip=80896 count=12288"

# recovery: 0x2D80000 / 512 = 93184, 6 MiB
sg vboxsf -c "dd if=$A of=/tmp/opencode/dump44/recovery.img \
    bs=512 skip=93184 count=12288"

chgrp aa /tmp/opencode/dump44/*.img
md5sum /tmp/opencode/dump44/*.img
```

实测读速约 17 MB/s（1 GiB 用了约 62 s）。

> `/tmp` 重启即清空；需要长期保留时按上面命令重新提取即可。
> 4.4.2 的音频 blob 已另存一份到 `b8000-work/blobs/dump44/`（`blobs/` 为 gitignore）。

---

## 4. 4.4.2 系统内容（音频相关）

`build.prop` 关键行：

```
ro.build.id=KOT49H
ro.build.display.id=B8000_A442_001_024_140911_CN_WIFI
ro.build.version.release=4.4.2
ro.build.version.sdk=19
ro.build.date=Thu Sep 11 18:09:14 CST 2014
ro.product.model=Lenovo B8000-F
ro.product.board=blade10_prc_wifi
```

> 文件系统里大部分文件的 mtime 是 **2020-07-24**（2020 年刷/恢复过这套系统），
> 但 build 本身是 2014-09-11；判断版本以 `build.prop` 为准。

### 4.1 `audio_policy.conf`

- primary output：**44100 Hz / stereo / PCM_16_BIT**（与 4.2.2、与我们的 8.1 policy 一致）
- primary input：`8000|16000|32000|44100|48000`，mono/stereo
- 另有 a2dp / usb / r_submix

### 4.2 `audio_effects.conf`

```
libraries: bundle / reverb / visualizer / downmix /
           loudness_enhancer -> libldnhncr.so
           pre_processing
           ds -> libdseffect.so
effects:   ... loudness_enhancer (uuid fa415329-2034-4bea-b5dc-5b381c8d1e2c)
           dsplus (uuid 9d4921da-8225-4f29-aefa-39537a04bcaa)
```

与 4.2.2 相比：**4.4.2 没有 `mtkloudness`**，新增了 AOSP 的 `loudness_enhancer`
（`libldnhncr.so`）；杜比仍然是 `dsplus` + `libdseffect.so`。

### 4.3 原厂 blob（从 `all1` 提取）

| 文件 | 大小 | md5 |
|---|---:|---|
| `lib/libaudio.primary.default.so` | 671,632 | `8d49dc02cd3db743eeb6294547c65ee3` |
| `lib/libaudiocompensationfilter.so` | 43,636 | `2d0864ea77c25f61ffc1bf1fcf71eac7` |
| `lib/libaudiocustparam.so` | 55,876 | `6be1036aa77a57a430486a2c2a9378a7` |
| `lib/libbessound_mtk.so` | 74,960 | `0a7e3e334df8862f1beff06924b8a7d2` |
| `lib/libbessound_hd_mtk.so` | 25,812 | `ed477ffd5e91a0d1399c6edad827ffeb` |
| `lib/soundfx/libdseffect.so` | 437,880 | `786ced33b592ad13adde1afc40b1c128` |
| `app/Ds.apk` | 373,181 | `7b1117c1edd4f1c0576201498efab5a5` |
| `app/DsUI.apk` | 15,167,794 | `311c04d3a77759954b445d4a96e67a09` |
| `etc/audio_effects.conf` | 5,626 | `957daba6bee1e88b39327aa6738dd208` |
| `etc/audio_policy.conf` | 3,421 | `2fdbcb6c64994a1f9f5a614d60564be4` |
| `dolby/ds1-default.xml` | 5,223 | `b748c7386da870ecbd0af2bb968f7400` |

已复制到：`b8000-work/blobs/dump44/`（gitignore，不入库）。

`libaudio.primary.default.so` 里仍有完整的 ACF 符号：

```
AudioMTKStreamOut::StreamOutCompFltProcess / SetStreamOutCompFltStatus
AudioCompensationFilter::Process / SetWorkMode / Start / Stop
```

### 4.4 默认音量（4.4.2）

`libaudiocustparam.so` 的 `audio_custom_default`（0x7FDC，1040 B）里，
0xABC0 处仍是和 4.2.2 相同的 6 个一组默认值：

```
80 80 80 80 80 80   normal      = 128
84 84 84 84 84 84   headset     = 132  -> (160-132)/4 = 7  -> +1 dB
88 88 88 88 88 88   speaker     = 136  -> (160-136)/4 = 6  -> +2 dB
84 78 84 84 84 84 ...              132/120（headset_speaker）
07 07 07 07 07 07 07 07 07         模式/level 表
```

即 **4.4.2 的默认音量与 4.2.2 相同**：128 / 132 / 136。

### 4.5 杜比配置

`/dolby/ds1-default.xml` 与 4.2.2 的 `/etc/ds1_default.xml`
**逐字节相同**（md5 `b748c738…`），music profile 仍是
`ieon=1, iea=10, iebt=ieq_open, dvle=0, vmon=0, plb=48, vmb=64, vspe=2`，
`<constant> dvli=dvlo=-320, dvmc=0`。

也就是说：4.4.2 的杜比默认参数没有变化，仍然**没有固定 -6 dB pregain**。

---

## 5. 4.2.2 vs 4.4.2（音频）

| 项 | 4.2.2（`target_bin`） | 4.4.2（`all1`） |
|---|---|---|
| `libaudio.primary.default.so` | 536,936 / `b99755ea86e840f09198a7c5da8955e8` | 671,632 / `8d49dc02cd3db743eeb6294547c65ee3` |
| `libaudiocompensationfilter.so` | 40,384 / `76a98c3d628f3d7158000de608b04ba4` | 43,636 / `2d0864ea77c25f61ffc1bf1fcf71eac7` |
| `libaudiocustparam.so` | 44,436 / `6c828ff4e77d0a2bade452406db2c445` | 55,876 / `6be1036aa77a57a430486a2c2a9378a7` |
| `libbessound_mtk.so` | 79,080 / `896cc25b663c31566d1870b020266603` | 74,960 / `0a7e3e334df8862f1beff06924b8a7d2` |
| `libbessound_hd_mtk.so` | — | 25,812 / `ed477ffd5e91a0d1399c6edad827ffeb` |
| `libdseffect.so` | 416,692 / `c8767c379aad5f76495212d0644583f5` | 437,880 / `786ced33b592ad13adde1afc40b1c128` |
| `Ds.apk` | 361,942 / `7a516aa0623dc902ed0b7086354aa5cb` | 373,181 / `7b1117c1edd4f1c0576201498efab5a5` |
| `DsUI.apk` | 21,565,322 / `da6434b58a4a7194067bb640ac41bfc0` | 15,167,794 / `311c04d3a77759954b445d4a96e67a09` |
| `audio_effects.conf` | 5,221 / `9c5474871df88accce93600031c68271` | 5,626 / `957daba6bee1e88b39327aa6738dd208` |
| `audio_policy.conf` | 3,244 / `709a29eba9b8da53504c1fb1beaa477a` | 3,421 / `2fdbcb6c64994a1f9f5a614d60564be4` |
| 默认音量 normal/headset/speaker | 128 / 132 / 136 | 128 / 132 / 136 |
| primary output | 44100 / 16-bit / stereo | 44100 / 16-bit / stereo |
| 杜比 profile | `ds1_default.xml` | `ds1-default.xml`（内容相同） |

结论：**4.2.2 和 4.4.2 的音频策略、默认音量、杜比 profile 基本一致；
真正变化的是 HAL / ACF / BessSound / DSP 这些 blob 本身。**
做“原厂行为”对照时，优先用 4.4.2 的 `8d49dc02…` HAL。

---

## 6. 本机其它 stock/构建镜像（避免混淆）

| 文件 | 说明 | md5 |
|---|---|---|
| `~/source/lenovo_b6000-8000_kernel_source/target_bin/system.img` | 4.2.2 **sparse** 原厂 system | `809c33d67a1e6b3855ea5edc002375c9` |
| `/tmp/opencode/stock-system.img` | 上述 sparse 经 `simg2img` 转 raw（1 GiB） | `2b727086b1e4a23764171d99a112a480` |
| `/tmp/opencode/stock44-system.img` | 同上，重复转换 | `2b727086b1e4a23764171d99a112a480` |
| `/tmp/opencode/dump44/system.img` | **4.4.2** eMMC dump 提取（1 GiB） | `3db6aaf836323985622c696ce99a2ea4` |
| `b8000-artifacts/system-nov4.img` | 我们自己的 **8.1** 构建 | — |
| `/home/aa/Downloads/stock-recovery-backup.img` | 6 MB bootimg（stock recovery 备份） | — |

> 文件名里的 `stock44` 是历史命名，内容是 **4.2.2**，不要被名字误导。

---

## 7. 复现/校验命令汇总

```sh
# 列表与 md5
sg vboxsf -c 'ls -l /media/sf_BaiduNetdiskDownload/all1'
md5sum /tmp/opencode/dump44/*.img

# boot/recovery 头
xxd -l 16 /tmp/opencode/dump44/boot.img
xxd -l 16 /tmp/opencode/dump44/recovery.img

# system 版本
debugfs -R "cat /build.prop" /tmp/opencode/dump44/system.img | head -20

# 从 system.img 里取任意文件（不改镜像）
debugfs -R "dump -p /lib/libaudio.primary.default.so /tmp/x.so" \
        /tmp/opencode/dump44/system.img

# boot.img 解包（ramdisk 为 gzip+cpio；kernel 前 0xa00 是 MTK 头）
# 见 §3.2 的 boot/recovery 偏移
```

---

## 8. 注意事项

1. **不要往 `all1` 写**；它只用于读取。
2. **不要用 4.4.2 的 boot/system 覆盖 8.1 的移植**——NVRAM/分区布局虽然同源，
   但 boot 里的 3.4.67 内核与 8.1 的 ramdisk 不配套。
3. 提取出来的 `/tmp/opencode/dump44/*.img` 重启即失效；本文的 md5 与命令就是
   “提取记录”，需要时按 §3.2 重建。
4. `b8000-work/blobs/` 已被 `.gitignore` 排除；大文件不要入库。
5. 做音频对照时，先确认用的是 `8d49dc02…`（4.4.2），不是 `b99755ea…`（4.2.2）；
   `device/lenovo/b8000/audio/prebuilt/` 是后者。

---

## 9. 相关文档

- `../device/lenovo/b8000/WIFI.md` 第二部分 §3 — 第一次使用该 dump 取 WiFi 固件（`0x4700000` 定位过程）
- `archive/audio/AUDIO-PORT.md` — 音频移植（注意其中沿用“原厂 4.4”的旧称，实际 blob 为 4.2.2）
- `FLASH-RULES.md` — 刷机硬性规则（p5 只能在 TWRP 写）
- `../FLASH-GUIDE.md` — 刷机速查
