# B8000 音频移植记录

设备：Lenovo YOGA Tablet 10 B8000-F（MT8389/MT6589，blade10，Android 8.1）

最后更新：2026-11-15

## 0. 现状

- **播放可用**：**44.1 kHz** / S16_LE / stereo（与原厂 primary output 一致），
  走内核 ALSA 驱动 + 一个很小的 legacy HAL；`tinyplay` 直写 ALSA 和
  AudioFlinger（`b8000-audiotrack`）两种路径都已试听正常。
- **最大音量破音已修复（2026-11-17）**：根因是 `AFE_I2S_CON1` 的 I2S
  格式/采样率位与 PMIC 不一致，见 §12。
- **录音可用**：48 kHz mono，`b8000-audiorecord`（shell uid 需要 `su 0`），
  见 §7 / §11。
- **耳机 / ACCDET 可用**：3 段耳机、SN2145B 静音切换，见 §7 / §11。
- **MediaPlayer 播放（铃声/音乐）也可用**：需要额外修好 media 栈，见 §6。
- 蓝牙 A2DP 已能用（AOSP 8.1 BT 栈 + `libbt-vendor`，见
  `../bluetooth/BLUETOOTH-PORT.md` §9）；FM 未做。

## 1. 路线选择：为什么不用原厂 4.4 HAL

> **2026-11-17 更正**：当时放进 `audio/prebuilt/` 的
> `libaudio.primary.default.so`（650,197 B，md5 `6a805e25…`）其实是
> **4.2.2** 的 stock HAL 经 `patchelf` 重排 `.dynsym/.dynstr`，不是 4.4.2。
> 真正的 4.4.2 HAL 在 eMMC dump `all1` 里：671,632 B，md5
> `8d49dc02cd3db743eeb6294547c65ee3`。固件位置、提取命令与全部 md5 见
> `FIRMWARE.md`。

原厂 4.4 的 `libaudio.primary.default.so`（AudioMTKHardware）通过
`/dev/eac` 和 MTK AudDrv 通信。我们做过完整的兼容层：

- wrapper `audio.primary.mt6589.so` + 25 个 4.4-only 符号的 stub；
- `patchelf --add-needed` 给真实 HAL 补依赖；
- 构造函数里 `android_set_application_target_sdk_version(22)`，让 8.1
  linker 接受 4.4 blob 的 text relocation。

结果：HAL 和 11 个依赖都能 dlopen，但 HAL 的 `open()` 在 `0x20` 处
SIGSEGV（疑似 NVRAM 校准数据/`nvram_daemon` 缺失，或 `IATVCtrlService`
stub 返回 null），`audio-hal` 与 `audioserver` 互崩，最终触发
system_server watchdog 重启。

这条实验路线仍保留在源码里（`audio/wrapper.c`、`audio/compat.cpp`、
`audio/prebuilt/`），但默认关闭：

```sh
B8000_ENABLE_MTK_AUDIO=false        # 默认
B8000_ENABLE_MTK_AUDIO=true m systemimage   # 排查时再打开
```

模块名已改成 `audio.primary.mt6589_44`，把
`audio.primary.mt6589` / `audio.primary.mt6589.so` 让给现在的 ALSA HAL。

现在的方案来自 Linux 移植
[kz-creator/lenovo-b8000h-linux](https://github.com/kz-creator/lenovo-b8000h-linux)：
`docs/sound-mt6589.md` + `linux-port/drivers/mt6589-audio/mt6589_audio.c`。
它绕开 MTK HAL/NVRAM/ATV，直接操作 AFE/PMIC/功放。

## 2. 内核驱动

源码：`mediatek/platform/mt6589/kernel/drivers/sound/b8000_alsa.c`
（3.4.67 vendor 内核，built-in）

`mediatek/platform/mt6589/kernel/drivers/sound/Makefile`：

```make
obj-$(CONFIG_MTK_SOUND) += b8000_alsa.o
```

（`CONFIG_MTK_SOUND=y`，因为要复用它的 `AudDrv_Clk_On()` /
`AudDrv_ANA_Clk_On()`，它们负责 CKM 里的 AFE gate 和 PMIC CLKSQ。）

### 2.1 硬件路径

| 项目 | 值 |
|---|---|
| AFE 物理基址 | `0x12070000` |
| INFRA CFG | `0x10001000`，`PDN_SET/CLR/STA` = `0x40/0x44/0x48`，audio = bit5 |
| 播放 DMA | `AFE_DL1_BASE/CUR/END` = `0x40/0x44/0x48` |
| 路由 | `AFE_CONN1[21]`（I05→O03）、`AFE_CONN2[6]`（I06→O04） |
| 48 kHz 编码 | `AFE_DAC_CON1[3:0] = 10`（vendor 表 `u4SamplingRateConvert`） |
| DAC 使能 | `AFE_DAC_CON0` bit0（AFE_ON）+ bit1（DL1_ON） |
| PMIC 访问 | `pwrap_read()/pwrap_write()`，寄存器与 vendor `AudDrv_Ana.h` 相同（`0x4000` 数字段、`0x0700` 模拟段） |
| 功放 | GPIO73（`GPIO_SPEAKER_EN_PIN`，SN2145B），拉高后延时 40 ms |
| 模拟序列 | 从原厂 4.4 HAL 的 48 kHz 播放路径还原，见 `b8k_analog_on()` |

### 2.2 ALSA 实现要点

- **coherent DMA 缓冲**：`SNDRV_DMA_TYPE_DEV` + `&pdev->dev`
  （`coherent_dma_mask = DMA_BIT_MASK(32)`）。
  AFE 直接按物理地址读 DRAM，不 snoop CPU cache；用
  `SNDRV_DMA_TYPE_CONTINUOUS`（`__get_free_pages`，可缓存）会听到
  严重爆音/破音 —— 这是移植过程中踩到的第一个坑。
- **会睡眠的操作放在 `hw_params()`/`hw_free()`**：
  `pwrap_write`、40 ms 功放预热、1 ms 模拟上电间隔都在这里；
  这两个回调 ALSA 在进程上下文调用。
- **`trigger` 只做原子操作**：START/RESUME 只写 `AFE_DAC_CON0`
  使能位并启动 hrtimer；STOP/SUSPEND 只清使能位。
  在 `trigger` 里 `msleep()` 会触发 `scheduling while atomic`。
- **period 推进**：2 ms hrtimer 轮询 `AFE_DL1_CUR`，按 period 序号
  变化调用 `snd_pcm_period_elapsed()`。缓冲区 16 KiB（4096 帧，
  period 1024 帧 × 4）。
- mixer：`Speaker Playback Volume` 0..7（`ZCD_CON2` 的
  `hp_gain_table`，默认 7 = 0x0000，满模拟增益）。

## 3. 用户态：tiny HAL + policy

### 3.1 HAL

源码：`device/lenovo/b8000/audio/hal_alsa.c`
（make 模块 `audio.primary.mt6589`，安装到
`/vendor/lib/hw/audio.primary.mt6589.so`）

- 输出：`pcm_open(0, 0, PCM_OUT | PCM_MONOTONIC)` + `pcm_write`，
  48 kHz / 2 ch / S16_LE / period 1024 帧 × 4；
- 输入：`pcm_open(0, 0, PCM_IN | PCM_MONOTONIC)` + `pcm_read`，
  48 kHz / 1 ch / S16_LE（detached policy 也声明 48 kHz mono）；
- 都是第一次 `write()`/`read()` 才打开 PCM，`standby` 关闭；
- 一个 500 ms 轮询线程读 `/sys/class/switch/h2w/state`，切换
  `Speaker Amp Switch` 和 `Capture Source`（见 §7.2）。

### 3.2 policy

**这个分支没有开 `USE_XML_AUDIO_POLICY_CONF`**（见
`frameworks/av/services/audiopolicy/managerdefault/AudioPolicyManager.cpp`
的 `#ifdef`），AudioPolicyManager 走 4.4 式的
`/system/etc/audio_policy.conf` 解析器，XML 配置根本不会被读取。
所以 `device/lenovo/b8000/audio/audio_policy.conf` 是 legacy 格式：

```
global_configuration {
  attached_output_devices AUDIO_DEVICE_OUT_SPEAKER|AUDIO_DEVICE_OUT_WIRED_HEADSET|AUDIO_DEVICE_OUT_WIRED_HEADPHONE
  default_output_device AUDIO_DEVICE_OUT_SPEAKER
  attached_input_devices AUDIO_DEVICE_IN_BUILTIN_MIC|AUDIO_DEVICE_IN_WIRED_HEADSET
}
audio_hw_modules {
  primary {
    outputs {
      primary {
        sampling_rates 48000
        channel_masks AUDIO_CHANNEL_OUT_STEREO
        formats AUDIO_FORMAT_PCM_16_BIT
        devices AUDIO_DEVICE_OUT_SPEAKER|AUDIO_DEVICE_OUT_WIRED_HEADSET|AUDIO_DEVICE_OUT_WIRED_HEADPHONE
        flags AUDIO_OUTPUT_FLAG_PRIMARY
      }
    }
    inputs {
      primary {
        sampling_rates 48000
        channel_masks AUDIO_CHANNEL_IN_MONO
        formats AUDIO_FORMAT_PCM_16_BIT
        devices AUDIO_DEVICE_IN_BUILTIN_MIC|AUDIO_DEVICE_IN_WIRED_HEADSET
      }
    }
  }
}
```

加载成功后 logcat 会打印：

```
APM::ConfigParsingUtils: loadAudioPolicyConfig() loaded /system/etc/audio_policy.conf
```

`dumpsys media.audio_policy` 里 primary output 的 sampling rates 应为
48000，且只有 SPEAKER。

### 3.3 开关

`device/lenovo/b8000/device.mk`：

```sh
B8000_ENABLE_ALSA_AUDIO ?= true
```

打开后会安装：

- `audio.primary.mt6589` → `/vendor/lib/hw/audio.primary.mt6589.so`
- `b8000-audiotrack` → `/vendor/bin/b8000-audiotrack`（测试用）
- `audio_policy.conf` → `/system/etc/audio_policy.conf`

和 4.4 实验一样，两者都占用
`/vendor/lib/hw/audio.primary.mt6589.so`，不能同时打开。

## 4. 构建、打包、刷机

### 4.1 内核

```sh
cd ~/source/android_kernel_lenovo_b8000-new
source ./mbldenv.sh
./mk -t -o=TARGET_BUILD_VARIANT=user blade10 r k
# zImage:
# out/target/product/blade10/obj/KERNEL_OBJ/arch/arm/boot/zImage
```

> MTK 的 `r k` 每次会重新合并 config，触发一次较大的增量重建，
> 单改一个文件也要等十几分钟，属正常。

打 boot.img（必须用 MTK 头，`RAMDISK_NAME=ROOTFS`）：

```sh
cd ~/source/lenovo_b6000-8000_kernel_source/twrp
RAMDISK_NAME=ROOTFS ./make-mtk-image.sh \
  <上面的 zImage> \
  ~/source/android-go/out/target/product/b8000/ramdisk.img \
  out/boot-b8000-alsaN.img
```

刷 boot：`dd if=boot.img of=/dev/block/mmcblk0 bs=512 seek=68608`
（`0x2180000 / 512`，不要加 `conv=notrunc`，toybox dd 不支持）。

### 4.2 system.img

```sh
cd ~/source/android-go
source env.sh && source build/envsetup.sh && lunch aosp_b8000-userdebug
m systemimage -j8 WITH_DEXPREOPT=false
```

刷写（**只在 TWRP 里**，见 `FLASH-RULES.md`）：

```sh
dd if=/data/local/tmp/system.img of=/dev/block/mmcblk0p5 bs=1048576 count=1024
sync
```

⚠ **绝不能在 Android 运行时写 `/dev/block/mmcblk0p5`**（2026-11-15 踩过，
2026-11-16 定为硬规则）：
在线覆盖整个 system 分区会破坏正在使用的 `/system`，`/system/bin/sh`、
libc++ 立刻加载失败，adbd/rootcmd 全部挂掉，只能进 TWRP 重刷。
system.img 一律在 **TWRP** 里刷；boot 分区可以从 Android 里写，但同样
建议在 TWRP 里做。刷完记得把 `/data/local/tmp/rootcmd.sh` 删掉。

⚠ **不要把刷机脚本留在 `/data/local/tmp/rootcmd.sh`**：
`b8000_rootcmd` 服务每次开机都会把 rootcmd.sh 完整执行一遍
（`last` 变量重启后为空）。如果脚本里有 `dd` + `reboot`，就会变成
"开机 → 重刷 system → 自动重启" 的假 bootloop。刷完把 rootcmd.sh
清空或删掉。

本次冷启动验证用的镜像：

- boot.img md5 `248a827515219348c3cddde9711d3646`（内核 `zImage-alsa2`）
- system.img md5 `ae010e48072efd28d2b81d57a1200b9f`

### 4.3 手工验证（不刷 system.img 时）

把 HAL / policy / 测试工具推到 `/data/local/tmp`，用 rootcmd 拷进
`/system`，然后：

```sh
stop audio-hal-2-0; start audio-hal-2-0
stop audioserver;   start audioserver
```

## 5. 验证记录（2026-11-15）

内核：`zImage-alsa2`，boot.img md5 `248a827515219348c3cddde9711d3646`

```
/proc/asound/cards:
 0 [B8000]: mt6589-audio - Lenovo B8000
              MT6589 AFE + MT6320 + SN2145B

/dev/snd: controlC0, pcmC0D0p, timer
```

- `tinyplay /data/local/tmp/sine440_a1500.wav`
  → `Playing sample: 2 ch, 48000 hz, 16 bit`，扬声器正常出声；
  `AFE_DL1_CUR` 推进速率 48000 帧/秒，`/proc/asound/.../status`
  无 xrun。
- `b8000-audiotrack 6`（AudioTrack → AudioFlinger → HAL → ALSA）
  → `b8000_alsa_hal: pcm opened: 48000 Hz, 2 ch, 1024 x 4 frames`，
  扬声器正常出声。
- HAL 加载日志：

```
vndksupport: Loading /vendor/lib/hw/audio.primary.mt6589.so ...
b8000_alsa_hal: b8000 ALSA audio HAL opened
b8000_alsa_hal: open_output_stream: devices=0x2 flags=0x2 rate=48000 fmt=0x1
AudioFlinger: Using module 10 as the primary audio interface
```

第二轮（媒体/铃声，同一套 ALSA 驱动）：

- boot.img `16a75d8c9a24fd20c2bfd7973ef077f2`（`zImage-alsa3`，
  含 §6.1 的 trigger 死锁修复）
- system.img `1a51b62afebf4fc763be9f672b57da52`（含 media 栈修复）
- `b8000-codeclist`：24 个 codec，包含 `OMX.google.vorbis.decoder`
- `b8000-mediaplay /system/media/audio/ringtones/ANDROMEDA.ogg`
  能正常出声
- 设置里连续点多个铃声/通知音，`mediaextractor` / `media.codec`
  保持 running，不再出现 ANR 或 Qwdt 复位

## 6. 媒体播放（铃声 / 音乐）

音频 HAL 通了以后，设置里的铃声仍然没声音。原因不在音频，而在 media
栈：AOSP 8.1 的 `mediaextractor` / `mediacodec` 两个服务在这棵树里是
`disabled`，没有任何东西启动它们：

```
E/MediaPlayerService: extractor service not available
E/MediaPlayerNative: Unable to create media player
```

选铃声时 `RingtonePickerActivity` 反复重试，最后 ANR（"Media Storage
isn't responding"）。另外还有两个坑：

1. **seccomp**：这两个服务的 `.rc` 会调用 `SetUpMinijail()`，但 3.4
   vendor 内核没有 `SECCOMP_MODE_FILTER`，`prctl(PR_SET_SECCOMP)` 返回
   EINVAL，libminijail 直接 abort：

   ```
   libminijail: prctl(seccomp_filter) failed: Invalid argument
   F/libc: Fatal signal 6 ... mediaextractor
   ```

   修法：`frameworks/av/services/minijail/minijail.cpp` 的
   `SetUpMinijail()` 在 3.4 内核上打一条警告并跳过沙箱。平台和 vendor
   两个变体（`libavservices_minijail.so` /
   `libavservices_minijail_vendor.so`）都要重新编，后者是
   `android.hardware.media.omx@1.0-service` 真正链接的那个。

2. **没有 media_codecs.xml**：`OMXStore` / `OmxInfoBuilder` 靠
   `/etc/media_codecs.xml`（`/etc` → `/system/etc`）枚举解码器。镜像里
   没有这个文件，`MediaCodecList` 就是 0 个 codec，`ACodec` 分配节点
   返回 `-2`：

   ```
   E/ACodec: Unable to instantiate a decoder for type 'audio/vorbis' with err 0xfffffffe
   ```

   修法：新增 `audio/media_codecs.xml`，Include `media_codecs_google_audio.xml`
   和 `media_codecs_google_video_le.xml`，三个文件都拷到 `/system/etc`。

还需要：

- `persist.media.treble_omx=false`（`device/lenovo/b8000/system.prop`）：
  device manifest 里没有 `android.hardware.media.omx`，HIDL 客户端会报
  "Cannot find entry ... in either framework or device manifest"，改走
  legacy 的 `media.codec` binder 服务。
- `rootdir/b8000-media.rc`：`on post-fs-data` 里
  `start mediaextractor` / `start mediacodec`。必须在 `on boot` 的
  `class_start main` 之前起来，否则 mediaserver 启动时拿到的 codec list
  是空的，而且会被缓存。

验证：

```
$ b8000-codeclist
24 codec(s)
  OMX.google.aac.decoder ...
  OMX.google.vorbis.decoder   decoder
  ...
$ b8000-mediaplay /system/media/audio/ringtones/ANDROMEDA.ogg 5
playing ... done            # 扬声器出声
```

### 6.1 频繁 start/stop 触发内核看门狗（Qwdt）复位

铃声预览是"点一下开、再点一下关"。这个场景曾直接把整机卡死，重启后
`/proc/last_kmsg` 显示是 MTK 平台看门狗（`Qwdt`）复位，CPU2 的栈：

```
hrtimer_cancel -> hrtimer_callback_running -> lock_hrtimer_base
              -> b8k_pcm_trigger
```

根因：`trigger(STOP)` 由 ALSA 在持有 PCM stream 自旋锁（关中断）时调用，
而 `b8k_timer` 回调里的 `snd_pcm_period_elapsed()` 要拿同一把锁。
在 trigger 里 `hrtimer_cancel()` 会等回调结束，回调又在等我们手里的锁
→ 自锁死，中断关闭，WDT 复位。

修法（`b8000_alsa.c`）：trigger 里只把 `running = false` 并关掉 DAC，
不再 `hrtimer_cancel()`；回调看到 `running` 为假会返回
`HRTIMER_NORESTART` 自己停下；真正的取消放在 `hw_free()` / `close()`
（进程上下文、不持 stream 锁）。

## 7. 录音与耳机（audio jack）

> 2026-11-16：这一节是**离线实现**：源码、内核和 system.img 都已编好，
> 但还没有在设备上试过。

### 7.1 录音（capture）

内核驱动（`b8000_alsa.c`）在同一个 PCM 上增加了 capture substream
（`/dev/snd/pcmC0D0c`），48 kHz、S16_LE、1 或 2 声道，16 KiB coherent
buffer，2 ms hrtimer 轮询 `AFE_VUL_CUR`。

寄存器路径（来自 MT6589 ASoC `mt_soc_pcm_capture.c` + 原厂 4.4 HAL）：

- AFE 上行：`AFE_VUL_BASE/END/CUR`（0x80/0x88/0x8c），`AFE_DAC_CON0`
  bit3 = VUL_ON，`AFE_DAC_CON1[19:16] = 10`（48 kHz），bit27 = mono；
- 连接：**I03→O09、I04→O10**，即 `AFE_CONN3` bit0 / bit3
  （MT6589 ASoC 连接表；同一张表里 I05→O03 / I06→O04 正是播放路径）；
- PMIC 数字上行（0x4000 段）：`TOP_CKPDN_CLR`、`0x400e = 0x1e`
  （UL freq code，48k）、`0x4000 = 0x7f`、`0x4010 = 0x0201`、
  `0x4020 = 0x004f`，随后按原厂 HAL 的方式 toggling `0x400e/0x4010`
  复位 UL SRC；
- PMIC 模拟 ADC（0x700 段，原厂 `AudioMachineDevice::AnalogOpen`
  DEVICE_IN_ADC1/2）：
  `0x718=0x000c`、`0x714=0x0d92`、`0x71a=0x9000`；
  `0x71c[4:2]/[7:5]` 选择 MIC 源（1=MIC1、2=MIC2），`0x71c[1:0]=3`；
  `0x71e=0x0093`（内置 MIC）或 `0x00b7`（耳机 MIC）；
  `0x72c=0x0180`、`0x736=(gain<<4)|gain`（默认 0x33 = 18 dB）。

mixer 控制：

- `Capture Source`：`Builtin`（ADC1/MIC1）或 `Headset`（ADC2/MIC2）；
- `Capture Volume`：0..7，写入 `AUDPREAMPGAIN_CON0`，默认 3（18 dB）。

用户态 HAL 用 tinyalsa 打开 `PCM_IN`，`AudioRecord` 可直接录音；
`b8000-audiorecord <out.wav> [秒]` 是测试工具（走 AudioFlinger）。

### 7.2 耳机（audio jack）

MTK ACCDET 驱动导出 `/sys/class/switch/h2w/state`：

| 值 | 含义 |
|---|---|
| 0 | 无设备 |
| 1 | 带麦克风耳机（4 段） |
| 2 | 耳机（3 段） |

HAL 里有一个 500 ms 轮询线程：

- 插入耳机（1/2）→ `Speaker Amp Switch = 0`，关闭 SN2145B，HP 缓冲直接
  驱动耳机；
- 拔出 → `Speaker Amp Switch = 1`，恢复扬声器；
- 插入带麦耳机（1）→ `Capture Source = Headset`（ADC2/MIC2），否则
  `Builtin`。

注意：目前**没有**调用 `AudioSystem::setDeviceConnectionState()`，
所以 framework/UI 仍然认为声音走 Speaker，音量曲线不变；实际听感路由
由 HAL 完成。后续要图标/音量曲线正确，再加这步。

### 7.3 待设备验证的点

1. 录音的 PMIC 数字上行序列是从原厂 HAL 反汇编还原的；AFE 侧的
   ADDA/NEWIF 寄存器没有单独配置（原厂 HAL 也没有直接写它们，可能在
   默认值下可用）。
2. 耳机麦克风假定在 ADC2/MIC2；板上实际接线未确认。录不到音时先试
   `Capture Source` 的另一个值。
3. 没有 framework 耳机通知；`AUDIO_DEVICE_IN_WIRED_HEADSET` 只在
   policy 里声明，实际由 HAL mixer 决定。
4. 录音与播放可以同时打开（AFE_ON 引用计数），但混合路径没有实测。

## 8. 已知限制 / 后续

1. 只有 48 kHz / S16_LE；播放固定 stereo，录音 mono/立体声；
   44.1k 及多声道由 AudioFlinger 软件重采样/下混。
2. 录音和耳机路由是离线实现，还没在设备上验证（见 §7.3）。
3. 耳机检测没有通知 framework（UI 图标/音量曲线仍是 Speaker）；
   没有 BT/FM 音频路由。
4. 模拟增益默认拉满（mixer 7）；Android 音量由软件 mixer 控制。
   如果觉得底噪/破音，可把 `Speaker Playback Volume` 调到 0..6。
5. 挂起/恢复没有专门处理：休眠时若 PCM 还在跑，AFE 寄存器状态
   依赖 vendor clock 驱动；目前验证的是屏幕点亮播放。
6. `USE_XML_AUDIO_POLICY_CONF` 没开，所以不要删
   `/system/etc/audio_policy.conf`。

## 9. 回滚

- 不想用 ALSA 音频：`B8000_ENABLE_ALSA_AUDIO=false` 重新编 system.img，
  或直接在设备上把
  `/system/vendor/lib/hw/audio.primary.mt6589.so` 改名并重启
  （没有 HAL 时 AudioPolicyManager 会 `setDefault()`，系统仍能启动，
  只是没有声音）。
- 4.4 实验路线：见 §1，记得同时把 `audio.primary.mt6589_44` 改回
  `audio.primary.mt6589`。

## 10. 相关文件

```
mediatek/platform/mt6589/kernel/drivers/sound/b8000_alsa.c   内核 ALSA 驱动
mediatek/platform/mt6589/kernel/drivers/sound/Makefile
device/lenovo/b8000/audio/hal_alsa.c                          tiny HAL
device/lenovo/b8000/audio/Android.mk                          HAL/测试工具模块
device/lenovo/b8000/audio/audiotrack_test.cpp                 AudioFlinger 测试
device/lenovo/b8000/audio/audio_policy.conf                   legacy 音频策略
device/lenovo/b8000/audio/media_codecs.xml                    解码器列表（铃声/音乐）
device/lenovo/b8000/audio/codeclist_test.cpp                  MediaCodecList 检查工具
device/lenovo/b8000/audio/mediaplay_test.cpp                  MediaPlayer 播放工具
device/lenovo/b8000/audio/audiorecord_test.cpp                AudioRecord 录音工具
device/lenovo/b8000/rootdir/b8000-media.rc                    启动 extractor/codec 服务
frameworks/av/services/minijail/minijail.cpp                  3.4 内核跳过 seccomp 沙箱
device/lenovo/b8000/audio/wrapper.c                           4.4 HAL 实验（默认关闭）
device/lenovo/b8000/audio/compat.cpp                          4.4 符号 stub
device/lenovo/b8000/audio/prebuilt/                           4.2.2 MTK HAL + 依赖（不是 4.4.2，见 FIRMWARE.md）
b8000-work/archive/audio/AUDIO-PORT.md                          本文
```

## 11. 设备验证：录音与耳机（2026-11-16/17）

新 system 镜像（含输入 HAL + policy + `b8000-audiorecord`）已在 TWRP
写入 p5：

```
system.img  md5 1c9cbda3ade7308c4a8a57619434cc8b
HAL         md5 8c862f675188739397775dcb8c046f6c  (open_input_stream)
policy      md5 5e33326368302313989db3c501ca10f1
```

### 11.1 录音：全零的根因是 AFE I2S ADC 没使能

现象：`b8000-audiorecord` 能打开输入流（`capture pcm opened:
48000 Hz, 1 ch`），但 WAV 数据全是 0（peak=0）。

根因：原厂 4.4 HAL 在采集前会：

```c
AudioDigitalControl::SetI2SAdcIn(...);      // AFE_I2S_CON2 配置
AudioDigitalControl::SetI2SAdcEnable(true); // AFE_I2S_CON2 bit0
```

我们的 `b8000_alsa.c` 只配了 PMIC ADC 和 VUL，没有使能 `AFE_I2S_CON2`
（0x0038），PMIC ADC 的数据根本进不了 AFE，VUL DMA 只能读到零。

修复：

```c
/* 16-bit, I2S format, 48 kHz, enable */
afe_update(a, AFE_I2S_CON2, 0x08000a09, 0xffffffff);
```

teardown 时清 bit0：

```c
afe_update(a, AFE_I2S_CON2, 0, 0x1);
```

验证（内核 `#15`）：

```
b8000-audiorecord /data/local/tmp/rec3.wav 5
peak=7613  rms=171.8   ← 有真实环境声
```

> `adb shell`（uid 2000）没有 `RECORD_AUDIO`，AudioFlinger 会
> `openRecord() permission denied`。测试工具必须用 **`su 0`** 运行。

### 11.2 耳机：ACCDET 中断 + 三段耳机兜底

两个问题：

1. `pmic_mt6320.c` 里 PMIC 的 ACCDET 中断被注释：
   `//upmu_set_rg_int_en_accdet(1);`，插拔只有 EINT 打印，
   `check_cable_type()` 不执行，`h2w` 永远 0。
2. `disable_accdet()` 会清 `INT_CON_ACCDET`，重新插入后 PMIC 中断
   不一定会再次触发。
3. 三段（无麦克风）耳机在这台机器的 jack 上 AB 读到 `3`（no device），
   仅靠 ACCDET 仍不会上报。

修复（`accdet.c` + `pmic_mt6320.c`）：

- 开机使能 PMIC ACCDET 中断；
- EINT 插拔回调里在 `enable_accdet()` 之后显式
  `queue_work(accdet_work)` 跑一次 `check_cable_type()`；
- 记录 EINT 的物理插入状态；若 `check_cable_type()` 仍判 `NO_DEVICE`，
  按 `HEADSET_NO_MIC`（state 2）上报，让 HAL 能切到耳机；
- `accdet_irq_handler()` 在 workqueue 未创建时直接返回，避免开机早期
  中断空指针。

验证：

```
插入三段耳机:
  /sys/class/switch/h2w/state = 2
  logcat: b8000_alsa_hal: jack state 2 (headphone)
  tinymix: Speaker Amp Switch = Off
  播放 440Hz → 耳机有声（用户确认）

拔出:
  h2w = 0
  Speaker Amp Switch = On
  logcat: jack state 0 (none)
```

插着耳机录音也正常（peak=7245，rms=221）。

> 四段带麦克风耳机的 `HEADSET_MIC`（state 1）路径未实测；
> 若 AB 仍读 3，会退回按普通耳机（state 2）处理。

### 11.3 镜像

```
boot-b8000-capfix.img  4,724,736 B  md5 c857a9fa44885c2fe240b7d0a35a8aba
  内核 3.4.67 #15 Tue Nov 17 00:13:25 CST 2026
system.img            1,073,741,824 B  md5 1c9cbda3ade7308c4a8a57619434cc8b
```

## 12. 最大音量破音：根因与修复（2026-11-17）

### 12.1 现象

- 0.9 FS / 0.5 FS 的 1 kHz 正弦，**扬声器和耳机都破**；-14 dBFS 干净。
- 把 `Speaker Playback Volume` 降到 0（ZCD_CON2 从 0x0606 到 0x0d0d）
  也不能消除 —— 说明削波发生在模拟 PA **之前**。

### 12.2 根因：`AFE_I2S_CON1` 少了 I2S 格式位

原厂 4.4.2 HAL（`blobs/dump44/libaudio.primary.default.so`，671,632 B，
md5 `8d49dc02cd3db743eeb6294547c65ee3`）的
`AudioMTKStreamOut::SetI2SOutDACAttribute()` →
`AudioDigitalControl::SetI2SDacOut()`（blob 0x55610）：

```
value = (rate<<8) | (INV_LRCK<<5) | (I2S_FMT=1 <<3) | (WLEN_16=0 <<1) | (LR_SWAP<<31)
rate  = SampleRateTransform(44100) = 9
      = 0x0908；SetI2SDacEnable(true) 再置 bit0 -> 0x0909
```

我们的驱动原来是：

```c
afe_update(a, AFE_I2S_CON1, (10 << 8) | 1, 0xf01);   /* rate=10(48k)，bit3 没写 */
```

mask `0xf01` 不包含 bit3，I2S 格式位保持复位值（EIAJ/左对齐），而 PMIC
按 I2S 收 → 帧内错 1 个 bit clock ≈ **+6 dB**：

- 0.9 FS（-0.9 dBFS）→ +5 dB 以上，严重削波；
- 0.5 FS（-6 dBFS）→ 约 0 dBFS，临界削波；
- -14 dBFS → -8 dBFS，听起来干净。

因为削波在 PMIC DAC 入口，ZCD_CON2 的模拟增益怎么降都没用。

### 12.3 修复

`mediatek/platform/mt6589/kernel/drivers/sound/b8000_alsa.c`：

```c
afe_update(a, AFE_DAC_CON1, 9, 0xf);                 /* DL1 44.1 kHz */
afe_update(a, AFE_I2S_CON1, (9 << 8) | 0x09, 0xf0f); /* 44.1k + I2S + 16bit + EN */
```

驱动每次 DAC on 会打一行回读：

```
b8k: I2S_CON1=0x909 DAC_CON1=0x9 ZCD_CON2=0x707 ZCD_CON5=0x707
```

### 12.4 验证（内核 #23）

- 耳机 0.9 FS：干净；0.5 FS：干净
- 扬声器 0.9 FS：干净；0.5 FS：干净
- 镜像：`boot-b8000-i2s.img` 4,724,736 B，
  md5 `64c085194dcbad4a22c117f61732035e`，
  内核 `3.4.67 #23 Tue Nov 17 03:41:36 CST 2026`

### 12.5 备注

- `ZCD_CON5`（AUDINTGAIN1/2）回读会随路径变化（扬声器 0x0607、
  耳机 0x0707，开机初值 0x0D0F），不是本次破音的根因。
- 原厂 4.4.2 还有 ACF（BesLoudness）和杜比 DS1；本次先把“不削波”
  修好。`/dolby/ds1-default.xml` 与 4.2.2 的 `ds1_default.xml` 逐字节
  相同（music profile `dvle=0`，没有固定 pregain），是否要照原厂补
  EQ/DRC 另开一节。
