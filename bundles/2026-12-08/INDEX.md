# AOSP 修改仓库的 git bundle（2026-12-08）

本目录把**改过的 AOSP 工程**各自打成一个 git bundle，方便在没有网络/
不想直接共享仓库时按需取回。生成时的基线是 AOSP 8.1.0_r81 标签
`refs/tags/android-8.1.0_r81`。

## 怎么用

以 `frameworks/base` 为例（前提：接收方已有同一个 AOSP 8.1.0_r81 树的该工程）：

```sh
cd <AOSP>/frameworks/base
git bundle verify /path/to/2026-12-08/frameworks-base.bundle
git fetch /path/to/2026-12-08/frameworks-base.bundle HEAD
git log --oneline -3 FETCH_HEAD      # 确认是我们提交的那几条
git checkout -b b8000 FETCH_HEAD     # 或按需 cherry-pick
```

bundle 里只有 `HEAD` 一个引用（因为 repo 检出是 detached HEAD），
所以用 `HEAD` 或 `FETCH_HEAD` 取。

如果接收方的仓库不是同一个基线，`verify` 会报缺少前置 commit；
那就把整个工程重新 `repo sync` 到 android-8.1.0_r81 再取。

## 清单

| 工程 | 本地提交数 | HEAD | bundle | 大小 |
|---|---|---|---|---|
| `art` | 1 | `ce5ff17d3d` | `art.bundle` | 1207 B |
| `external/swiftshader` | 1 | `3e0cd4ebce` | `external-swiftshader.bundle` | 2376 B |
| `frameworks/av` | 3 | `1e5f38ef66` | `frameworks-av.bundle` | 12096 B |
| `frameworks/base` | 7 | `ec8ae42fde` | `frameworks-base.bundle` | 13055 B |
| `frameworks/native` | 5 | `1764733bbc` | `frameworks-native.bundle` | 28969 B |
| `frameworks/opt/net/wifi` | 1 | `6df5b42972` | `frameworks-opt-net-wifi.bundle` | 1120 B |
| `hardware/interfaces` | 4 | `5c07d96121` | `hardware-interfaces.bundle` | 6890 B |
| `hardware/libhardware` | 1 | `00e26f44c9` | `hardware-libhardware.bundle` | 3943 B |
| `packages/apps/Bluetooth` | 1 | `4e12b49256` | `packages-apps-Bluetooth.bundle` | 1058 B |
| `packages/apps/LegacyCamera` | 2 | `b295b8873c` | `packages-apps-LegacyCamera.bundle` | 2159 B |
| `packages/apps/Settings` | 1 | `23a4a10bd7` | `packages-apps-Settings.bundle` | 1211 B |
| `system/bt` | 1 | `2fade91b6b` | `system-bt.bundle` | 731 B |
| `system/connectivity/wificond` | 1 | `3ab90c74d2` | `system-connectivity-wificond.bundle` | 2056 B |
| `system/core` | 3 | `e14efb7ab0` | `system-core.bundle` | 10452 B |
| `system/hwservicemanager` | 1 | `4c01beee7c` | `system-hwservicemanager.bundle` | 648 B |
| `system/netd` | 1 | `89bfd9f33e` | `system-netd.bundle` | 1291 B |
| `system/vold` | 1 | `7ce43fc441` | `system-vold.bundle` | 1131 B |
| `device/lenovo/b8000`（树内独立仓库，非 repo 工程） | 全部历史 41 个提交 | `fe7ffa817f` | `device-lenovo-b8000.bundle` | 4178245 B |

`device/lenovo/b8000` 另有：

- `device-lenovo-b8000.worktree.patch`：**未提交**的改动：3 个文档（`SENSOR.md`、`STORAGE.md`、`WIFI.md`）、
  `rootdir/b8000-postboot.sh`、`device.mk`，删除 5 个未使用的 blob，
  新增 `blob.md`（实际使用的 blob 与来源）。
  补丁（含二进制删除，`--binary`）基于该仓库的 `HEAD`（`fe7ffa8`）；在干净检出上
  `git apply device-lenovo-b8000.worktree.patch` 即可（已验证可干净应用）。
  注意别在**已经改过**的工作区里应用，会重复。
- `device-lenovo-b8000.worktree.status.txt`：改动文件清单。

## 各工程提交内容

### `art`

- ce5ff17 b8000: force the boot image address on the host dex2oat

### `external/swiftshader`

- 3e0cd4e b8000: whole-frame memcpy for same-format blits (Subzero JIT crashes on 3.4)

### `frameworks/av`

- 1e5f38e b8000: decouple the MTK H.264 decoder from Surface buffers
- 993de47 b8000: bring up the 4.4 MTK H.264 decoder
- 098070b media: run extractor/codec services without seccomp on the 3.4 kernel

### `frameworks/base`

- ec8ae42f b8000: keep the Camera2 legacy output transform identity
- f6b23e8d b8000: do not kill system_server when the kernel has no wakelock nodes
- 9888e851 b8000: upload hardware bitmaps row by row for the PVR EGLImage stride bug
- 892194eb b8000: keep full landscape bounds for portrait apps
- 5235fa74 b8000: stop aborting when a software bitmap asks for its gralloc buffer
- 8c918693 b8000: force software bitmaps to work around hardware bitmap corruption
- e61b9543 b8000: use China-reachable captive portal probe URLs

### `frameworks/native`

- 1764733 b8000: support lockYCbCr on the vendor gralloc0 module
- 527411f b8000: add the PVR EGL loader hooks and HWC1 display path
- e187b40 b8000: add the vendor gralloc0 buffer path
- 4decff8 b8000: let IMGegl handle the WSEGL parameter-change 9
- 657758b b8000: disable the WSEGL gralloc get-params trampoline by default

### `frameworks/opt/net/wifi`

- 6df5b42 b8000: use the b8000_wpa service name and select the b8000 wifi HAL

### `hardware/interfaces`

- 5c07d96 camera: use stune and an init seclabel for the 2.4 provider on 3.4
- ead8013 sensors: support the MTK 4.4.2 legacy HAL
- 67243c1 graphics: B8000 PowerVR sync and gralloc usage fixes
- 02e0cbf bluetooth: MTK /dev/stpbt H4 transport fixes

### `hardware/libhardware`

- 00e26f4 b8000: gralloc0/fb0 adaptations and a minimal lights HAL

### `packages/apps/Bluetooth`

- 4e12b49 AdapterState: send USER_TURN_ON after ENABLED_READY

### `packages/apps/LegacyCamera`

- b295b88 b8000: add 180° to the back-camera video orientation hint
- f8f7230 b8000: recreate MediaActionSound after release to fix a focus-callback NPE

### `packages/apps/Settings`

- 23a4a10 b8000: skip host dex preopt and tolerate a missing UsbManager

### `system/bt`

- 2fade91 hci: raise command pending timeout to 5 s for MT6628

### `system/connectivity/wificond`

- 3ab90c7 b8000: accept legacy NL80211_RATE_INFO_BITRATE in station info

### `system/core`

- e14efb7 healthd: handle the MTK battery sysfs nodes
- bbef2eb b8000: 3.4 kernel init compatibility, MTK log shims and zygote norelocate
- 2b7eefe lmkd: prefer the in-kernel LMK when there is no memory cgroup

### `system/hwservicemanager`

- 4c01bee b8000: drop critical from hwservicemanager (no hwbinder on 3.4)

### `system/netd`

- 89bfd9f b8000: skip uid routing rules when the kernel lacks FRA_UID_RANGE

### `system/vold`

- 7ce43fc b8000: fall back to whole-disk volume when sgdisk finds no usable partitions

## 没有包含的仓库

- `b8000-work`：按约定不打 bundle。
- 内核 `android_kernel_lenovo_b8000-new`、TWRP
  `lenovo_b6000-8000_kernel_source`：都不在 AOSP 的 repo 树里，
  不属于「AOSP 仓库」。需要的话单独打包或提交。
