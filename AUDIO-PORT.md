# B8000 音频移植记录（2026-11-14）

当前状态：**没有音频**，系统稳定；MTK 4.4 audio HAL 的移植是实验性的，
默认不编进镜像（`B8000_ENABLE_MTK_AUDIO=false`）。

---

## 1. 现状

内核侧：

- `CONFIG_MTK_SOUND=y`，驱动在
  `mediatek/platform/mt6589/kernel/drivers/sound/`（`AudDrv_*`）；
- 注册的是私有 misc 设备 **`/dev/eac`**（`misc_register`，name="eac"），
  走 MTK AFE ioctl，**不是 ALSA/ASoC**（`CONFIG_SND_SOC is not set`），
  所以 tinyalsa/通用 HAL 用不上；
- `/proc/asound/cards` 为空是正常的。

用户态：

- 8.1 的 `android.hardware.audio@2.0-service` / `-impl` 在跑；
- 原来的 `audio.primary.default.so` 是 AOSP 的 5KB stub
  （`Default audio HW HAL`），不会出声；
- 系统里原本连 `audio_policy_configuration.xml` 都没有。

原厂 4.4 系统（`~/source/lenovo_b6000-8000_kernel_source/target_bin/system.img`，
sparse，`simg2img` 转 raw 后可用 `debugfs` 查看）里：

```
/lib/libaudio.primary.default.so      536936  <- 真正的 MTK HAL (AudioMTKHardware)
/lib/hw/audio.primary.default.so        5348  <- AOSP stub，不是 MTK HAL
/lib/libblisrc.so                       83172
/lib/libnvram.so                        42076
/lib/libcustom_nvram.so                 39040
/lib/libmtk_drvb.so                     11980
/lib/libspeech_enh_lib.so              197864
/lib/libspeexresampler.so               18948
/lib/libaudiocustparam.so               44436
/lib/libaudiosetting.so                  5060
/lib/libbessound_mtk.so                 79080
/lib/libaudiocompensationfilter.so      40384
/etc/audio_policy.conf                   3244  <- 4.4 legacy policy（8.1 不用）
```

这些 4.4 blob 已经放进 `device/lenovo/b8000/audio/prebuilt/`。

---

## 2. 实验方案（route 1：blob + 兼容层）

目标：让 8.1 的 `audio@2.0-impl` 通过 `hw_get_module()` 加载 4.4 MTK HAL。

### 2.1 wrapper

`device/lenovo/b8000/audio/wrapper.c`，编译成
`/vendor/lib/hw/audio.primary.mt6589.so`（`ro.hardware=mt6589`，loader
会先找这个 variant，再找 `audio.primary.default.so`）。

`open()` 时：

1. `dlopen("/vendor/lib/libb8000_audio_compat.so", RTLD_GLOBAL)`；
2. 依次 dlopen 11 个 MTK 依赖（`/vendor/lib/` 平铺，不能放子目录，
   vendor 命名空间不允许绝对路径 `/vendor/lib/b8000-audio/...`）；
3. dlopen 真实 HAL `/vendor/lib/libaudio.primary.default.so`；
4. 把 `open()` 转发给真实 HAL 的 `HMI`。

### 2.2 text relocation

`libmtk_drvb.so`、`libblisrc.so`、`libspeech_enh_lib.so`、
`libbessound_mtk.so` 都带 `DF_TEXTREL`。8.1 的 32-bit linker 只在
进程 targetSdk < M（23）时才允许 text relocation。wrapper 里加了：

```c
extern void android_set_application_target_sdk_version(unsigned int);
__attribute__((constructor)) static void b8000_lower_target_sdk(void) {
    android_set_application_target_sdk_version(22);
}
```

### 2.3 25 个 4.4-only 符号

用 8.1 的 libmedia/libutils/libbinder/libaudioclient/libaudioutils/libc/
libstdc++ 等 + 搬过来的 MTK 库做差集，真实 HAL 只剩 25 个缺失符号：

```
VectorImpl::reservedVectorImpl1..8
SortedVectorImpl::reservedSortedVectorImpl1..8
AudioSystem::startVoiceUnlockDL / stopVoiceUnlockDL / ...
IATVCtrlService::asInterface
```

`audio/compat.cpp` 给它们打了空实现（`device/lenovo/b8000/audio/compat.cpp`），
编译成 `/vendor/lib/libb8000_audio_compat.so`。

另外用 `patchelf` 给真实 HAL 加了一个 DT_NEEDED，保证 compat 在它的
local group 里可见：

```sh
patchelf --add-needed libb8000_audio_compat.so \
    device/lenovo/b8000/audio/prebuilt/libaudio.primary.default.so
```

（prebuilt 里保存的就是打过这个 NEEDED 的版本，
md5 `6a805e2590220a652ac28374580c626c`。）

### 2.4 audio policy

8.1 用 XML。复制 AOSP 的 legacy 2.0 primary 配置：

```
frameworks/av/services/audiopolicy/config/audio_policy_configuration_generic.xml
    -> /system/etc/audio_policy_configuration.xml
primary_audio_policy_configuration.xml
r_submix_audio_policy_configuration.xml
audio_policy_volumes.xml
default_volume_tables.xml
```

`primary` 模块：Speaker + Built-In Mic，44.1kHz stereo，与 4.4 HAL 匹配。

---

## 3. 结果：HAL 能加载，但 open() 崩溃

所有依赖和真实 HAL 都 dlopen 成功：

```
b8000-audio: compat /vendor/lib/libb8000_audio_compat.so: ok
b8000-audio: /vendor/lib/libmtk_drvb.so: ok
... 11 个依赖全部 ok
```

但 HAL 的 `open()` 之后：

```
F/libc (8981): Fatal signal 11 (SIGSEGV), code 1, fault addr 0x20
  tid 8999 (HwBinder:8981_1), pid 8981 (audio@2.0-servi)
F/libc (8984): Fatal signal 6 (SIGABRT) ... audioserver
```

`audio-hal-2-0` 和 `audioserver` 每 60 秒互崩一次，最后：

```
W/Watchdog(427): *** WATCHDOG KILLING SYSTEM PROCESS:
    Blocked in handler on main thread (main)
```

system_server 被杀 → zygote 重启 → 开机动画循环。

### 3.1 已确认的中间结论

- loader、text relocation、25 个符号、vendor 命名空间都已经解决；
- 崩溃发生在真实 HAL 的 `open()` 里，fault addr 0x20 = 空对象 + 0x20；
- 在崩溃前还能看到：

```
AudioYusuParam: Get nvram restore ready retry cc=20
AudioYusuParam: checkNvramReady fail
```

`libaudiocustparam.so` 导出了 `android::checkNvramReady()`，它等
`nvram_init=Ready`（4.4 的 init.rc 里有 `on property:nvram_init=Ready`）。
8.1 没有 `nvram_daemon`，也没有 `/data/nvram` 的校准数据。

### 3.2 两个可疑点

1. **NVRAM**：需要补 `/system/bin/nvram_daemon`、`/data/nvram`
   （APCFG/APRDCL 校准文件）和 `nvram_init=Ready`；否则 HAL 的音频参数
   全是空的；
2. **ATV stub**：`IATVCtrlService::asInterface` 返回 null，HAL 某条初始化
   路径可能直接解引用（0x20 很像 `this + 0x20`）。

---

## 4. 当前恢复方式

设备上把实验文件改名禁用：

```
/system/vendor/lib/hw/audio.primary.mt6589.so  -> .disabled
/system/etc/audio_policy_configuration.xml      -> .disabled
...
```

然后 `reboot`。系统回到“没有音频”的稳定状态。

源码里默认也不启用：

```sh
# 默认 false，不会编进镜像
m systemimage

# 排查音频时再打开
B8000_ENABLE_MTK_AUDIO=true m systemimage
```

手动推送/回滚的脚本和文件在 `/tmp/opencode/audio-stage`、
`/tmp/opencode/install-audio*.sh`（临时目录，重启会丢）。

---

## 5. 下一步

1. **gdbserver attach 到 `audio-hal-2-0`**，复现 0x20 时抓 native 栈，
   确认是 NVRAM 参数空指针还是 ATV stub 空指针；
2. 如果是 NVRAM：从 4.4 的 `userdata.img`（root 权限可读）或设备
   NVRAM 分区恢复 `/data/nvram`，并跑 `nvram_daemon`；
3. 如果是 ATV：把 `IATVCtrlService::asInterface` 的 stub 换成一个
   非空假对象（需要知道 vtable 布局，可能要反汇编 HAL）；
4. 每次实验前先备份 `/vendor/lib/hw/audio.primary.mt6589.so`，
   保留 `.disabled` 回滚路径。

## 6. 相关文件

```
device/lenovo/b8000/device.mk                 B8000_ENABLE_MTK_AUDIO 开关
device/lenovo/b8000/Android.bp                wrapper/compat 模块
device/lenovo/b8000/audio/wrapper.c           hw module wrapper
device/lenovo/b8000/audio/compat.cpp          25 个符号 stub
device/lenovo/b8000/audio/prebuilt/           4.4 MTK HAL + 依赖
rev-work/AUDIO-PORT.md                        本文
```
