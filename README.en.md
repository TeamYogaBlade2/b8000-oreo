# Lenovo YOGA Tablet 10 (B8000-F) — AOSP 8.1 port

> [中文](README.md) | English
>
> Variables such as `$AOSP`/`$KERNEL`/`$WORK` are defined in [docs/PATHS.md](docs/PATHS.md).
> Every file name mentioned here is either an official vendor file name or a file
> inside this git repository.

Porting **Lenovo YOGA Tablet 10 B8000-F** (MT6589 platform — MT8125T/MT8389
family, 1280×800, 1 GB RAM) from the stock Android 4.2.2/4.4.2 to
**AOSP 8.1.0_r81 (Android Go)**.

This is not a GSI drop-in: the kernel is 3.4.67 and every vendor binary is a
4.4-era MTK blob, so display, video, camera, audio, WiFi/BT and GPS all had to be
re-wired against the 4.4 ABI.

![B8000-F home screen (AOSP 8.1)](docs/screenshot-home.png)

<sub>On-device capture: 1280×800 launcher, PowerVR rendering, Android 8.1.</sub>

- Device codename: `b8000`; product: `aosp_b8000-userdebug`
- Kernel: 3.4.67 (`$KERNEL`, Lenovo open-source kernel tree)
- Display: 1280×800 @160dpi, PowerVR SGX544MP
- Current image: `system.img` md5 `fea408185e54bc92289539cc22493ba2` (2026-12-08)

The detailed porting notes are in Chinese; this file is the English overview.
Each subsystem below links to the corresponding Chinese document.

## AI involvement

A significant part of this project was produced with an **AI coding agent
(OpenCode)**: AOSP/kernel/device-tree changes, documentation,
reverse-engineering notes, build/flash scripts and bundle management. Direction,
trade-offs and final review were human; every image and feature was flashed and
verified on the device (build numbers, md5s, logs and repro commands are
recorded in the docs).

AI-generated content can be wrong: the source in the repositories, the md5s in
`blob.md` and the on-device results are authoritative. Issues/PRs pointing out
mismatches are welcome.

## Hardware support

| Subsystem | Status | Notes |
|---|---|---|
| Boot / display / touch | ✅ | SurfaceFlinger runs on PowerVR; HWC is our own `hwc/hwc.cpp` |
| GPU (PowerVR SGX544MP) | ✅ | 4.4 `libEGL`/`libGLESv2`/`libsrv` plus a gralloc/HWC bridge; per-row `glTexSubImage2D` works around the stride bug |
| Video decode (H.264) | ✅ | MTK 4.4 OMX (`OMX.MTK.VIDEO.DECODER.AVC`), 1080p render ≈43 fps; VLC/Gallery/Moonlight work |
| Video encode (H.264) | ✅ | MTK 4.4 `OMX.MTK.VIDEO.ENCODER.AVC`, 720p camera recording ≈22 fps |
| Camera (rear A5142) | ✅ | 8.1 provider 2.4 + HAL1 bridge + a separate 4.4 HAL process: preview, 2560×1920 stills, touch AF, 720p recording; Camera2 legacy (CameraX preview/scan) works |
| Audio | ✅ | In-kernel ALSA + tiny HAL; playback/record/headset/BT A2DP |
| WiFi (MT6628) | ✅ | 4.4 firmware + 8.1 wificond/HAL; per-device MAC derived from the eMMC CID |
| Bluetooth | ✅ | AOSP 8.1 stack + `libbt-vendor`; coexists with WiFi |
| GPS (MT6628) | ✅ | 4.4 `gps.default.so` + `mnld`/`libmnlp` behind 8.1 GNSS passthrough; **AGPS not done** |
| Sensors | ✅ | BMA056 accelerometer/magnetometer + AL3320B light sensor; auto-rotate and auto-brightness |
| Vibrator | ✅ | HIDL `android.hardware.vibrator@1.0` → 4.4 HAL → PMIC |
| Storage | ✅ | Internal storage, microSD (including superfloppy cards), USB OTG HID and FAT32/GPT drives |
| Power | ✅ | Charger mode (KPOC), zram swap, in-kernel LMK |
| Cellular / telephony | ✅ removed | No modem: telephony packages are filtered out at build time, `ro.radio.noril=1` |
| FM | — | Dropped (kernel driver exists but there is no 8.1 FM HAL/app) |
| exFAT | ❌ | No kernel driver; use FAT32 for USB drives |

Implementation details, pitfalls and rollback points live in the documents
listed at the end.

## Repository layout

| Location | Contents |
|---|---|
| `$AOSP/device/lenovo/b8000` | Device tree: `device.mk`, overlay, `rootdir/`, `prebuilt/` (vendor blobs), camera bridge, `blob.md` |
| `$AOSP/b8000-work` | This repository: porting docs, scripts, probes, bundles |
| `$KERNEL` | 3.4.67 kernel sources (camera/lens/alsps/combo/sound/usb changes) |
| `$TWRP44` | TWRP 4.4 build tree (not kept locally; re-`repo sync` per `lenovo_b8000-twrp/README.md` §6.4) |

## Building

### 1. Prepare the source tree

The baseline is `android-8.1.0_r81`:

```sh
mkdir -p $AOSP && cd $AOSP
repo init -u https://android.googlesource.com/platform/manifest -b android-8.1.0_r81
repo sync -j8
```

Our AOSP changes (17 projects + the device tree) are shipped as git bundles in
`bundles/<date>/`; restore them as described in
[Restoring sources from bundles](#restoring-sources-from-bundles).

The other two repositories:

```sh
# kernel (public repository; baseline e9ef3bc8b41, 2026-12-06)
git clone https://github.com/mark304188/android_kernel_lenovo_b8000-new $KERNEL

# TWRP port (the bundle is the complete history)
git clone <bundle-dir>/lenovo_b8000-twrp.bundle $SRC/lenovo_b8000-twrp
```

Rebuilding TWRP also needs the 4.4 build tree; its manifest is in
`bundles/<date>/` (`twrp-4.4-manifest.bundle`, with the three local fixes).
Re-`repo sync` it per `lenovo_b8000-twrp/README.md` §6.4.

### 2. Build the system image

```sh
cd $AOSP
export JAVA_HOME=${JAVA_HOME:-/usr/lib/jvm/java-8-openjdk-amd64}
export PATH=$JAVA_HOME/bin:$PATH
# AOSP 8.1 build scripts also need python (py2) on PATH; on python3-only
# distros add a directory with a `python -> python2.7` shim to PATH:
mkdir -p $AOSP/shim && ln -sf "$(command -v python2.7)" $AOSP/shim/python
export PATH=$AOSP/shim:$PATH
source build/envsetup.sh
lunch aosp_b8000-userdebug
export ANDROID_DATA=$WORK/android-data     # must be writable (host dexpreopt)
m systemimage -j8
# output: out/target/product/b8000/system.img (1 GiB)
```

Notes:

- Host-side dexpreopt needs the `art/runtime/mem_map.cc` host branch patch
  (`MAP_FIXED`), which is part of the `art` project; without it the build fails
  with `Failed to mmap at expected address` and you have to fall back to
  `WITH_DEXPREOPT=false`.
- After changing the package list in `device.mk`, run `m installclean` before
  rebuilding, otherwise stale APKs left in `out/.../system` are repacked into
  the image (`installed-files.txt` is generated from the actual directory).
- Documentation-only changes need no rebuild; incremental `m systemimage -j8` is
  enough for device-tree edits.

### 3. Build the boot image (kernel + ramdisk)

`BoardConfig.mk` sets `TARGET_NO_KERNEL := true`, so AOSP does not produce
`boot.img`; pack it from the kernel tree and the ramdisk:

```sh
# 3.1 kernel (MTK build system, ~15 min cold build)
cd $KERNEL
export PATH=$PWD/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.6/bin:$PATH
./makeMtk -t -o=TARGET_BUILD_VARIANT=user blade10 n k
# output: out/target/product/blade10/kernel_blade10.bin

# 3.2 ramdisk (AOSP tree)
cd $AOSP
m ramdisk -j8
# output: out/target/product/b8000/ramdisk.img

# 3.3 pack into the boot.img layout this device expects
python3 $AOSP/b8000-work/scripts/pack-boot.py \
    $KERNEL/out/target/product/blade10/kernel_blade10.bin \
    out/target/product/b8000/ramdisk.img \
    boot.img
```

`pack-boot.py` writes the `ANDROID!` header plus the MTK headers
(`0x58881688`, `KERNEL`/`ROOTFS`) and pads kernel/ramdisk to 2048 bytes.
**A wrong MTK header name causes an infinite boot loop** (boot must be
`ROOTFS`); see `docs/FLASH-RULES.md` §4.

The boot partition is only 6 MiB; the script prints `image size` / `spare` and
fails when over the limit. A 2026-12-08 build (`kernel_blade10.bin` + the current
`ramdisk.img`) produced 4,728,832 bytes with ≈1.5 MiB spare.

If only the kernel changed, rebuild just the boot image — the system image can
stay as is.

### 4. Build TWRP (recovery.img)

TWRP is not built inside the AOSP tree; it uses the standalone
`$SRC/lenovo_b8000-twrp`:

1. 4.4 build tree: `repo sync` it from the manifest in
   `bundles/<date>/twrp-4.4-manifest.bundle` per
   `lenovo_b8000-twrp/README.md` §6.4, then run
   `./apply-twrp44-patches.sh` for the four local fixes.
2. `./build-recovery.sh` produces the TWRP ramdisk;
   `./build-stockkernel-twrp.sh` combines the §3 zImage
   (from `makeMtk ... r k`) with that ramdisk into
   `out/twrp-stockkernel-b8000f.img`.

The full command line and the two boot-loop pitfalls are in
`docs/FLASH-RULES.md` §7.1.

## Flashing

> ⚠ The hard rules (never write partitions from a running Android, TWRP only,
> always read back and compare md5, clean up temporary scripts afterwards) are
> in `AGENTS.md` («刷机铁律») and `docs/FLASH-RULES.md` (§7 covers which local file each image is
> and whether it matches the device).
> This section only lists the partition layout and the steps.

Partition layout (B8000-F):

| Partition | Node | Notes |
|---|---|---|
| system | `/dev/block/mmcblk0p5` | 1 GiB ext4, whole-image write |
| boot | `/dev/block/mmcblk0` offset `0x2180000` | raw offset, 512-byte sectors → `seek=68608`, 6 MiB |
| recovery | `/dev/block/mmcblk0` offset `0x2780000` | `seek=80896`, 6 MiB; TWRP lives here |
| cache | `/dev/block/mmcblk0p6` | 126 MiB |
| data | `/dev/block/mmcblk0p7` | ≈12.8 GiB, `/data` |

### 0.2 First flash (stock 4.4 → 8.1)

1. **Install TWRP**: write the recovery image produced by
   `$SRC/lenovo_b8000-twrp`
   (`twrp/build-stockkernel-twrp.sh`):

   ```sh
   # inside TWRP (root)
   dd if=/sdcard/recovery.img of=/dev/block/mmcblk0 bs=512 seek=80896 conv=notrunc
   sync
   dd if=/dev/block/mmcblk0 bs=512 skip=80896 count=12288 2>/dev/null | md5sum
   ```

2. **Wipe `/data`**: the stock 4.4 `/data` is FDE-encrypted; 8.1 `fs_mgr` sees no
   valid ext4 superblock and will reformat it. **Back up anything you want to
   keep**, then use `Wipe → Data` in TWRP (or
   `mkfs.ext4 /dev/block/mmcblk0p7`). Without this the device may hang on the
   encryption screen.

3. Then flash `system.img` as below, and finally the 8.1 `boot.img`.

### 1. Transfer the images to the device

**Always verify the md5** after the transfer. MTP is the recommended path
(does not compete with adb):

```sh
mkdir -p "$WORK/mtp" && jmtpfs "$WORK/mtp"
cp system.img "$WORK/mtp/Internal shared storage/"
adb shell md5sum /sdcard/system.img        # must equal the host md5
fusermount -u "$WORK/mtp"
```

Other transports (USB `adb push`, Wi-Fi adb, chunked `cat` append) and their
pitfalls are described in `docs/FLASH-RULES.md` §3. An external SD card also works;
in TWRP it is mounted at `/external_sd`.

### 2. Flash system in TWRP

```sh
adb reboot recovery
# confirm root: should print uid=0(root)
adb shell id

# write (1 GiB = 1024 × 1 MiB)
adb shell 'dd if=/sdcard/system.img of=/dev/block/mmcblk0p5 bs=1048576 count=1024'
adb shell sync

# read back and compare with the host system.img md5
adb shell 'dd if=/dev/block/mmcblk0p5 bs=1048576 count=1024 2>/dev/null | md5sum'
```

> In TWRP `adb shell` may run as uid 2000; using TWRP's
> **Advanced → Terminal** (always root) for the `dd` is more reliable.

### 3. Flash boot (only when the kernel/ramdisk changed)

```sh
# after copying boot.img to the device, inside TWRP
adb shell 'dd if=/sdcard/boot.img of=/dev/block/mmcblk0 bs=512 seek=68608 conv=notrunc'
adb shell sync

# read back: boot is 6 MiB = 12288 sectors of 512 bytes
adb shell 'dd if=/dev/block/mmcblk0 bs=512 skip=68608 count=12288 2>/dev/null | md5sum'
```

### 4. Reboot and verify

```sh
adb reboot
adb shell getprop sys.boot_completed        # expect 1
adb shell getprop ro.build.display.id       # expect the build you just made
```

The image already ships prebuilt odex, so there is no `dex2oat` wait on first
boot. If it hangs on the boot animation, check `adb logcat -b crash` and `dmesg`.

### Updating a single file

For one or two `.so`/APKs you can `mount /system` in TWRP and overwrite in
place, but you **must restore the SELinux label**: TWRP's `cp` recreates the
inode and the label degrades to `u:object_r:system_file:s0`, after which init
refuses to start the service (this cost us the `healthd`/whole-device crash
loop once). Use TWRP's `/sbin/chcon` (TWRP's 4.4 linker cannot run
`/system/bin/toybox`); find the correct label with `restorecon -n -v <path>` on
a running system. Batch check:

```sh
restorecon -n -v -R /system/bin /system/lib
# expect 0 "Relabeling" lines
```

> `/system/vendor` reports ~265 `vendor_file -> system_file` relabels, which is
> normal: vendor is a real directory inside the system partition, so the
> path-based policy wants `system_file`, and `androidboot.selinux=permissive`
> is fixed in the cmdline, so either label works.

## Known limitations

- **Camera2 is legacy only**: the Camera1 API is complete; CameraX
  preview/scanning works, advanced Camera2 features do not.
- **AGPS is on hold**: the stock `mtk_agpsd` private channel does not exist in
  8.1, so cold-start fix outdoors is slow.
- **No exFAT**: use FAT32 for USB drives.
- **FM dropped**: no 8.1 FM HAL/app.
- 1080p decode uses the `ByteBuffer + SoftwareRenderer` YV12 path; the CPU does
  the de-tile, which is not enough headroom for 60 fps sources.

## Reference projects

| Project | Use |
|---|---|
| [AOSP `android-8.1.0_r81`](https://android.googlesource.com/platform/manifest) + Android Go (`go_defaults_common.mk`) | Target baseline |
| Lenovo B6000/B8000 open-source kernel (3.4.67) | Kernel baseline (camera/lens/alsps/combo/sound/usb changes) |
| TWRP 4.4 tree (`$TWRP44`) | Recovery; B8000 config/packaging in `$SRC/lenovo_b8000-twrp` |
| ASUS ME173X (MT6589) LineageOS 14.1 device tree | Public reference for PowerVR/EGL/window path, notes in `docs/archive/display-gpu/REFERENCE-ME173X.md` |
| Stock 4.2.2 factory package / 4.4.2 full-disk dump | Source of MTK 4.4 blobs and firmware, index in `docs/FIRMWARE.md`; what ships and where it comes from in `../device/lenovo/b8000/blob.md` |

## Documentation index

### Maintenance manuals

| Document | Contents |
|---|---|
| `AGENTS.md` | Working rules, current image and hardware-decode baseline md5s |
| `docs/FLASH-RULES.md` | **Flashing handbook**: hard rules, partition offsets, transfer/verify, MTK headers, fastboot limits, stock-boot restore, image inventory and TWRP rebuild |
| `docs/FIRMWARE.md` | Stock firmware index (4.2.2 factory package / 4.4.2 dump offsets, extraction, md5) |
| `docs/PATHS.md` | Path and device-identity conventions (`$AOSP`/`$WORK` etc.) |
| `docs/CAMERA-PORT.md` | Camera chain (provider/HAL1 bridge/4.4 HAL host/hardware encoder) |
| `../device/lenovo/b8000/blob.md` | The 65 binaries shipped in the image and their provenance |
| `../device/lenovo/b8000/WIFI.md` | WiFi maintenance + porting history (incl. fixed MAC) |
| `../device/lenovo/b8000/SENSOR.md` | Sensors and auto-brightness |
| `../device/lenovo/b8000/VIBRATOR.md` | Vibrator chain |
| `../device/lenovo/b8000/STORAGE.md` | microSD / USB OTG |
| `../device/lenovo/b8000/GPS.md` | GPS integration and AGPS conclusion |
| `../device/lenovo/b8000/PERMISSIONS.md` | Gallery runtime permissions (`default-permissions.xml`) and the camera focus-sound crash (fixed) |
| `docs/DEVICE-NOTES.md` | No-cellular configuration and other device-level notes |
| `docs/B6000_B8000_Blade_MB_H302_20130815-3.pdf`, `docs/B6000_B8000_Blade_MB_h302-Si-20130816.pdf` | B6000/B8000 mainboard (H302) schematics / component placement |

### Completed projects (`docs/archive/`, for reference only)

| Document | Contents |
|---|---|
| `docs/archive/display-gpu/` | GPU/display/rotation: `ARCH-CURRENT`, `STATUS-PVR-8.1`, `SUCCESS-WINDOW-PATH`, `GPU-ROTATION-RE`, `REV-WSEGL`, `CRASH-ANALYSIS`, `SF-CRASH-PROBE`, `runbook-window-probe`, `PORTING-MATRIX` (PVR/window analysis), `GPU-REVERSING` (1.12 blob RE), `REFERENCE-ME173X` (sibling tablet notes) |
| `docs/archive/video/VIDEO.md` | H.264 hardware decode (maintenance + reverse-engineering) |
| `docs/archive/audio/AUDIO-PORT.md` | Audio (ALSA + tiny HAL + legacy policy) |
| `docs/archive/bluetooth/` | Bluetooth 8.1 stack + 4.4 RE |
| `docs/archive/power/` | Power-key hang, charger mode, kernel fixes |
| `docs/archive/misc/PORTING-PLAN.md` | 2026-11 porting plan and bring-up log (historical; see README for current state) |
| `docs/archive/misc/LENOVO-SOURCE-NOTES.md` | Working notes on the Lenovo 3.4.5 source package (kernel build traps, touch/display, ramdisk; package deleted) |

## Restoring sources from bundles

Every modified AOSP project is shipped as a git bundle under `bundles/<date>/`
(currently `bundles/2026-12-08/`); `INDEX.md` records the baseline, HEAD, commit
list and size for each one.

The baseline is `refs/tags/android-8.1.0_r81`; each bundle contains only the
delta against it and a single `HEAD` ref (repo checkouts are detached HEAD).

```sh
# one project
cd $AOSP/frameworks/base
git bundle verify <bundle-dir>/frameworks-base.bundle     # should print "is okay"
git fetch <bundle-dir>/frameworks-base.bundle HEAD
git checkout -b b8000 FETCH_HEAD

# all projects (device/lenovo/b8000 is handled separately)
B=$AOSP/b8000-work/bundles/2026-12-08
for b in "$B"/*.bundle; do
    case "$b" in *device-lenovo*|*lenovo-b8000-twrp*) continue ;; esac
    p=$(basename "$b" .bundle | tr '-' '/')
    [ -d "$AOSP/$p" ] || { echo "skip: $p"; continue; }
    ( cd "$AOSP/$p" && git bundle verify "$b" >/dev/null &&
      git fetch "$b" HEAD && git checkout -B b8000 FETCH_HEAD ) || echo "FAIL: $p"
done
```

`device/lenovo/b8000` is not a repo-manifest project; its bundle contains the
**complete history** (all commits, no baseline dependency):

```sh
git clone <bundle-dir>/device-lenovo-b8000.bundle $AOSP/device/lenovo/b8000
git -C $AOSP/device/lenovo/b8000 checkout -b b8000   # clone lands on detached HEAD
```

If `verify` reports «lacks these prerequisite commits», the receiving tree is not
on the `android-8.1.0_r81` baseline; re-run `repo sync` to that tag first.

### `lenovo_b8000-twrp` (TWRP port, standalone repository)

The TWRP port (formerly `twrp/` inside the Lenovo package) is a standalone
repository; its bundle is the complete history too:

```sh
git clone <bundle-dir>/lenovo_b8000-twrp.bundle $SRC/lenovo_b8000-twrp
git -C $SRC/lenovo_b8000-twrp checkout -b main
```

Building it needs `$TWRP44` (the TWRP 4.4 tree) and a self-compiled kernel
(`SRC_ZIMAGE`); see `docs/FLASH-RULES.md` §7.1.

### `twrp-4.4-manifest` (manifest for the TWRP 4.4 tree)

The manifest used to rebuild the TWRP 4.4 tree, with three local fixes (AOSP
remote -> TUNA mirror, `bootable/recovery` pinned to `android-4.4`, 15
projects dropped):

```sh
git clone <bundle-dir>/twrp-4.4-manifest.bundle $TWRP_MANIFEST
git -C $TWRP_MANIFEST checkout -b twrp-4.4-deprecated
```

Then follow the `repo init/sync` steps in `lenovo_b8000-twrp/README.md` §6.4
and run `apply-twrp44-patches.sh`.

## Repository notes

`b8000-work` tracks documentation, scripts, patches and probe sources;
`backups/`, `blobs/`, `logs/`, `rescue/`, `sysroot/` and similar large or
situational data stay local (they are `.gitignore`d). `bundles/` contains the
exported git bundles (with binaries) and **is** committed, for offline source
restore.

Screenshots (`*.png`/`*.jpg` …) are never committed; describe screens with text
and commands instead.

> Commit, backup and remote rules are in `AGENTS.md` («Git 规则»).
