# Lenovo 3.4.5 源码包工作笔记（归档）

> **来源**：原 `$SRC/lenovo_b6000-8000_kernel_source/AGENTS.md`——Lenovo
> b6000/b8000 开源包（3.4.5 内核 + lk/uboot + MTK 构建工具）加上当时 TWRP
> 移植的工作笔记，2026-12-08 归档。
>
> **为什么归档**：仓库里的 3.4.5 内核是死路（设备实际跑 3.4.67）；TWRP 移植
> 已拆到 `$SRC/lenovo_b8000-twrp`，`mkimage` 也已复制过去。整个仓库
> （3.8 GB，含 1.7 GB 内核、1.4 GB mediatek、185 MB modem 固件、2034 张
> logo）已删除。
>
> **设备实际使用的内核**：`$KERNEL`（`android_kernel_lenovo_b8000-new`，
> 3.4.67）。它用 MTK 自带的 `makeMtk` 编，命令见
> `docs/FLASH-RULES.md` §7.1；`build-twrp.sh` / `build.sh` 只适用于 3.4.5
> 树（原脚本留在 `poc/kernel345/` 作参考）。
>
> **读本文注意**：文中 `twrp/...` 是拆分前的目录布局，现在对应
> `$SRC/lenovo_b8000-twrp/` 下摊平后的文件。
>
> **源码包重新下载**（Lenovo 官方，三部分共约 424 MB）：
>
> - http://download.lenovo.com/consumer/open_source_code/b6000-8000_source_part1.zip
> - http://download.lenovo.com/consumer/open_source_code/b6000-8000_source_part2.zip
> - http://download.lenovo.com/consumer/open_source_code/b6000-8000_source_part3.zip
>
> GitHub 镜像：`TeamYogaBlade2/lenovo_b6000-b8000_open_source_code_raw`
> （4.4 的 2015 版整包，和上面的 2013 版 3.4.5 包不是同一份快照）。

---

# AGENTS.md — working notes for this repository

> TWRP 移植已移到独立目录 `../lenovo_b8000-twrp/`（原 `twrp/`），
> 本文里的 `twrp/...` 路径均按新位置改写。

> 本文中的 `$KERNEL`/`$TWRP44`/`$SRC` 等变量含义见 [../../PATHS.md](../../PATHS.md)。

Everything below was learned the hard way on a real device. It is written for
whoever (or whatever) picks this up next, so that the dead ends stay dead.

---

## 1. What this repository is

Kernel source + TWRP port for the **Lenovo Yoga Tablet 10 B8000-F**
(MT8125 / MT6589, eMMC, Android 4.4.2).

Two deliverables live here:

| Deliverable | Status |
|---|---|
| Working TWRP in the 6 MB `recovery` partition, stock system untouched | **done, verified on device** |
| A kernel compiled from source that boots on the device | **done** — but *not* from this tree; see §2 |

`../lenovo_b8000-twrp/README.md` is the TWRP reference. `../lenovo_b8000-twrp/kernel/mt6589-3.4.67-missing/`
documents what the 3.4.67 tree needs.

---

## 2. Which kernel tree to use

**Not the one in this repository.**

| Tree | Kernel | Verdict |
|---|---|---|
| `kernel/` (this repo) | 3.4.5 | builds, boots, but its `ProjectConfig.mk` describes a *different variant* — dead end |
| Lenovo 4.4 开源包（`TeamYogaBlade2/lenovo_b6000-b8000_open_source_code_raw`；本地已删除，用时重新下载） | 3.4.5 | will not compile (missing `mach/dfo_boot.h`, `mach/mt_devinfo.h`) |
| `android_kernel_lenovo_b8000-new` (TeamYogaBlade2) | **3.4.67** | **correct** — matches the device's kernel version and its `blade10` config matches the unit |

The device runs `Linux version 3.4.67 #1 SMP PREEMPT Thu Sep 11 18:07:40 CST
2014` — *not* the 3.4.5 (Apr 2014) in this repo, and not the 3.4.5 in the
Lenovo "4.4" drop. `boot.img` and the OTA `recovery.img` carry the same 3.4.67
kernel (md5 `dbaabbd1…`); the factory package's 3.4.5 is `8c8cdbbd…`.

Getting the 3.4.67 tree to build needs exactly two added files plus one thing
*not* to add — see `../lenovo_b8000-twrp/kernel/mt6589-3.4.67-missing/README.md`.

---

## 3. Authoritative hardware facts

Do not trust the `ProjectConfig.mk` in `kernel/`'s tree. The build-time truth
is inside the stock `system.img` at `data/misc/ProjectConfig.mk` (byte offset
~346,094,744 in `target_bin/system.img`):

```
LENOVO_BLADE10              = yes
MTK_PLATFORM                = MT6589
MTK_TABLET_HARDWARE         = mt8389
LCM_WIDTH                   = 1280
LCM_HEIGHT                  = 800
MTK_LCM_PHYSICAL_ROTATION   = 0
CUSTOM_KERNEL_LCM           = cm_hx8896a01_dsi_vdo cm_hx8896a01_dsi_vdo_boe
CUSTOM_KERNEL_TOUCHPANEL    = S7300
CUSTOM_KERNEL_ACCELEROMETER = bma056
CUSTOM_KERNEL_ALSPS         = al3320x
```

* Panel: **Himax HX8896-A01** (BOE), 1280x800, **no rotation**.
* Touch: **S7300** (Synaptics RMI4). This repo's tree says `GT928`; it is wrong
  for this unit and is why touch only ever worked on the stock kernel.
* Bootloader passes `lcm=1-cm_hx8896a01_dsi_vdo`; MTK resolves that **by name**
  (`disp_drv_get_lcm_driver()`, `strcmp` on `LCM_DRIVER.name`), so a driver
  whose `.name` matches is sufficient — `compare_id` is only a fallback.
* The panel's real initialisation happens in **LK** (`[LK/LCM] lcm_init() enter`
  is in `target_bin/lk.bin`). The kernel's `lcm_init()` is only a power-on; that
  is correct, not a missing init sequence.

---

## 4. Environment traps (these cost real time)

### 4.1 `ripgrep` is not installed

`rg …` fails silently in pipelines, and a failed search reads exactly like
"no matches". A wrong conclusion was drawn from this once. **Use `grep -r`,
and verify the command actually ran** (`echo "[rc=$?]"`).

### 4.2 `pkill -f` / `pgrep -f` match your own shell

`pkill -f "build-twrp.sh b8000f"` matches the `bash -c` that contains that
string and **kills the command you are running in** (observed: `Killed by
SIGTERM`, work lost). Use `kill <pid>`, `killall make`, or wait on a marker
file:

```sh
OUT=${OUT:-$(mktemp -u)}                 # 日志/退出码都放这里
nohup bash -c "./build.sh > $OUT.log 2>&1; echo \$? > $OUT.rc" &
while [ ! -f "$OUT.rc" ]; do sleep 20; done
```

### 4.3 `/tmp` is wiped on reboot

Extracted kernels, overlays and logs vanish. Keep anything you will need in the
repository, not in `/tmp`.

### 4.4 Root on the device is an exploit, not `su`

This firmware has **no `su`**. On Android, wrap every privileged command:

```sh
adb shell /data/local/tmp/iovyroot "dd if=/dev/block/mmcblk0 of=/sdcard/x.img ..."
```

Inside TWRP `adbd` is already root, so plain `adb shell "…"` works — flashing
from TWRP is the easy path.

### 4.5 No serial, no logs

There is no usable UART. `/proc/last_kmsg` and `/proc/config.gz` do **not**
exist on this Android build, despite the source `.config` claiming
`CONFIG_MTK_RAM_CONSOLE` and `CONFIG_IKCONFIG_PROC` — proof that the repository
`.config` is not what the shipped kernel was built with.

---

## 5. Binary-analysis traps

### 5.1 ARM kernels link at `0xC0008000`, not at the load address

`zreladdr` is `0x80008000` (physical). The **virtual** link base is
`0xC0008000` (`PAGE_OFFSET = 0xC0000000`, `CONFIG_VMSPLIT_3G`). Searching an
`Image` for pointers formed against `0x80008000` finds almost nothing
(1,083 hits); against `0xC0008000` it finds ~135,000.

Correct recipe to recover a driver from a stock kernel:

1. zImage payload: skip the 512-byte MTK header, find the compression magic
   (factory 3.4.5 = gzip at offset 18472).
2. Decompress to `Image`.
3. `vaddr = 0xC0008000 + file_offset`.
4. Find the driver-name string, then search for a 32-bit word equal to its
   `vaddr`; that word is `LCM_DRIVER.name` and the struct follows.
5. Walk the struct (`name, set_util_funcs, get_params, init, suspend, resume,
   update, compare_id, …`) and `objdump -D -b binary -m arm
   --adjust-vma=0xC0008000`.

### 5.2 Decompiler output can be right

Values that look like decompiler garbage may be genuine. `PLL_CLOCK = 6` was
dismissed as a mis-read offset; disassembly of the factory kernel shows it
really is `mov r3, #6`, and it means index 5 of `pll_config[]` =
`LCM_DSI_6589_PLL_CLOCK_234`. **Verify against the binary before calling
something wrong.**

### 5.3 The shipped kernel's source is not in this repo

Consequence: do not reason about the device from `kernel/.config`. Its
`CONFIG_MTK_RAM_CONSOLE_ADDR=0xF900DC00` looks like a 2 GB layout on a 1 GB
device, and `CONFIG_IKCONFIG_PROC` is set while the device has no
`/proc/config.gz`.

---

## 6. Kernel build traps

### 6.1 kconfig needs a pty

`scripts/kconfig/conf` requires stdin/stdout/stderr to be ttys; any `.config`
change triggers an interactive `silentoldconfig` that aborts otherwise. This
repo's `build-twrp.sh` runs make under `script -qec`.

### 6.2 `-D` macros come from `ProjectConfig.mk` and cannot be overridden

`mediatek/build/libs/custom.mk` turns each value of `CUSTOM_KERNEL_*` into
`-D<UPPERCASED VALUE>`. Exporting `CUSTOM_KERNEL_LCM` in the shell does
**nothing** — the build reads `ProjectConfig.mk`.

### 6.3 New files in `custom/out/<project>/kernel/lcm/` are not compiled

That directory has **no Makefile**; its object list comes from a *cached*
wildcard in `mediatek/build/kernel/common.mk`
(`all-modules-src-or-makefile`). Adding a `.c` yields

```
No rule to make target '…/lcm/<new>.o'
```

Workaround used here: overwrite the driver slot the build already compiles
(`NT35521_N070ICN_GB1_V1.c` in the `out/` tree) and keep its exported symbol
name, changing only `.name` and the parameters. `out/` is gitignored, so the
tracked sources stay clean.

### 6.4 Missing DFO subsystem (3.4.67 tree)

`dfo_boot.h` is absent everywhere; `dfo_boot_default.h` is **generated** into
`out/.../KERNEL_OBJ/include/mach/` and holds a *definition*. Adding your own
copy shadows it and breaks the build with `unknown type name tag_dfo_boot`.

### 6.5 Framebuffer console (diagnostics)

To get the kernel log on the panel:

* `CONFIG_VT`, `CONFIG_VT_CONSOLE`, `CONFIG_FRAMEBUFFER_CONSOLE`,
  `CONFIG_CMDLINE_EXTEND`, `CONFIG_CMDLINE="console=tty0"`.
* MTK widened `fb_ops.fb_open/fb_release` with a leading `struct file *`;
  stock `fbcon.c` has 5 call sites that must be patched to pass `NULL`
  (`mtkfb_open()` ignores the argument, so `NULL` is safe).
* MTK's own `mediatek/kernel/drivers/video/font_8x16.c` defines
  `font_vga_8x16`, colliding with fbcon's copy. Rename it
  (`mtk_font_vga_8x16`) in that file and in `mtkfb_console.c` (add an `extern`
  declaration there).
* Do **not** leave the stock `CONFIG_CMDLINE` in play: it carries
  `vmalloc=530M`, which fights the `496M` the bootloader passes. Append only
  `console=tty0`.
* Overlay verification must skip non-boolean symbols
  (`CONFIG_CMDLINE="…"` never equals `SYM=y`).

All of this is reproducible: `DIAG_FBCON=1` in `build-twrp.sh` applies the two
patches and restores the files afterwards.

---

## 7. Image packaging traps

* MTK boot image = `ANDROID!` header **plus a 512-byte MTK header on each
  payload** (`KERNEL`, `RECOVERY`). Both are required; the factory image is the
  reference.
* Addresses: kernel `0x10008000`, ramdisk `0x11000000`, tags `0x10000100`,
  pagesize 2048 — identical to the stock image.
* `recovery` partition = `mmcblk0p4`, **6,291,456 bytes**. In `/dev/block/mmcblk0`
  it starts at `0x2780000` (`scatter 0x2d80000 − MBR_START_ADDR 0x600000`),
  i.e. `dd … bs=512 seek=80896`.
* `../lenovo_b8000-twrp/build-stockkernel-twrp.sh` re-checks size, magic, addresses and MTK
  headers on every build, and audits the ramdisk for dangling symlinks.

### Size budget

| Kernel used | zImage | Ramdisk room | Untrimmed TWRP (2,534,650) |
|---|---|---|---|
| factory 3.4.5 | 4,226,504 | ~2.06 MB | does not fit |
| OTA 3.4.67 | 3,323,848 | ~2.96 MB | fits, 430 KB spare |
| built 3.4.67 | 3,404,768 | ~2.88 MB | fits, 348 KB spare |

`../lenovo_b8000-twrp/slim-ramdisk.py` exists for the 2.06 MB case only.

---

## 8. TWRP traps

* TWRP 4.4 has **no runtime rotation**. `DEVICE_RESOLUTION` must equal the
  framebuffer geometry exactly.
* The framebuffer is **1280x800 landscape**. `/sys/class/graphics/fb0/virtual_size`
  reports `1280,1600` — `yres_virtual` is 2x `yres` because minuitwrp double
  buffers. Read `stride` (2560) and `bits_per_pixel` (16) before believing any
  size.
* Wrong-theme signature: UI undamaged, not stretched, confined to the left
  800 px and clipped below 800 lines = portrait assets on a landscape
  framebuffer.
* Touch coordinates need no adjustment when only the theme changes — TWRP
  derives them from the same geometry it draws with.

### Ramdisk slimming (only if the budget demands it)

Edit the newc cpio **in place**. Unpacking to a directory and repacking loses
inode numbers, uid/gid and mtimes unless done as root, and this host has none.

Three removals that look safe and are not:

| Item | Why it must stay |
|---|---|
| `libdl.so`, `liblog.so` | `libc.so` itself has them in `DT_NEEDED`; no top-level binary mentions them |
| `pigz` | `twrpTar.cpp` forks it for compressed backups; silent corruption without it |
| `toolbox` | `ls`, `getprop`, `setprop`, `start`, `stop`, +7 more are symlinks to it, not busybox |

`build-stockkernel-twrp.sh` fails the build on any dangling symlink.

---

## 9. Debugging playbook

**"Logo frozen, reset after ~30 s"** means the kernel died before
`device_initcall` and the MTK watchdog fired. `arch/arm/boot/compressed/misc.c`
`error()` is `while(1);` — a halt, not a panic — so any boot-stage failure looks
identical.

**"Backlight on, black"** proves nothing: backlight can be left on by LK.

**"4 Tux penguins, then reset"** means the kernel decompressed, `fbmem`
initialised and fbcon took over (`__initcall_fb_console_init6`), then something
in the device-initcall run hung. That is a *late* failure and a much better
place to be.

Order of experiments that actually paid off:

1. Boot the same compiled kernel with the **stock recovery ramdisk** — isolates
   kernel from TWRP userspace.
2. Switch compression (gzip ↔ lzma ↔ xz) — rules the decompressor in or out.
3. Build with the **untouched** `.config` — rules out overlay/config drift.
4. Enable the framebuffer console — turns a silent hang into a log.
5. Move to the tree with the **matching kernel version and project config** —
   this was the fix.

Ruled out along the way, with evidence: LZMA as a whole (dictionary is not
allocated when `output` is provided; unknown `dst_size` is terminated by the
`rep0 == 0` marker); kconfig drift (`.config` vs `auto.conf` identical);
`fbcon`'s `fb_open(NULL, …)` (MTK's implementation ignores the file pointer);
boot-protocol/ATAG mismatch (the 3.4.5 factory kernel boots fine under the
2014-09 bootloader).

---

## 10. Before flashing anything

```sh
# 1. structure and size
./../lenovo_b8000-twrp/build-stockkernel-twrp.sh            # prints size/address/header checks

# 2. write, then read back the exact image length
adb push <img> /data/local/tmp/x.img     # 设备侧临时目录（TWRP 里可写）
adb shell "dd if=/data/local/tmp/x.img of=/dev/block/mmcblk0 bs=512 seek=80896 conv=notrunc"
adb shell "dd if=/dev/block/mmcblk0 bs=512 skip=80896 count=<bytes/512> | md5sum"
```

Keep a known-good image handy and know the fallback command before you start.

**One more thing that is easy to forget:** the stock system's `init.rc:1155`
runs `flash_recovery` → `/system/etc/install-recovery.sh`, which writes
`/system/recovery-from-boot.p` back over the recovery partition. TWRP renames
it to `.bak`, but only if it can mount `/system` read-write. Verify with

```sh
adb shell "mount -t ext4 -o ro /dev/block/mmcblk0p5 /system && ls -l /system/recovery-from-boot.*"
```

and if only `.p` is present, rename it by hand — otherwise one boot into
Android undoes everything.

---

## 11. Touch: what it took to make it work

The kernel compiled from `android_kernel_lenovo_b8000-new` now boots, drives
the panel, provides adb **and has working, accurately positioned touch**. Three
separate defects had to be fixed; each one alone was enough to keep touch dead
or useless. This section records them, plus the reverse-engineering method that
made the third one trivial.

### 11.1 The working configuration

| Piece | Value | Why |
|---|---|---|
| Panel power | `hwPowerOn(VGP4, 2800)` + `hwPowerOn(VGP6, 1800)` | vendor configuration |
| Interrupt | not used — poll the chip at 10 ms | the EINT never fires (11.3) |
| Calibration | `{2382,0,0, 0,2618,0, 0,0}` | vendor matrix, read out of the binary (11.4) |

All three live in `mediatek/custom/common/kernel/touchpanel/S7300/s7300_driver.c`
and `mediatek/custom/blade10/kernel/touchpanel/S7300/tpd_custom_s7300.h` in the
3.4.67 tree.

### 11.2 The driver side was never broken

With the chip powered correctly the ordinary interfaces all report sanely:

```
/sys/bus/i2c/devices/0-0038        bound to mtk-tpd
/proc/bus/input/devices            N: Name="mtk-tpd", Handlers=mouse0 event3
                                   ABS_MT_POSITION_X 0..1280, ABS_MT_POSITION_Y 0..800
```

and the RMI4 page descriptor table decodes to three functions:

```
descending from 0xE9:
  @0xe9: 96 00 4f 00 01 34      F34 (flash)
  @0xe3: 9f 94 53 13 01 01      F01 (device control)
  @0xdd: bc 95 59 15 21 11      F11 (2D), 10-point
  @0xd7: 00 00 00 00 00 00      terminator
```

so this is F11, not the F12 generation, and no descriptor work was needed. The
driver already scanned this table: `fd_reg` starts at `FD_ADDR_MAX` (0xE9) and
walks down to `FD_ADDR_MIN` (0x05) in steps of 6, exactly like the vendor
driver's `tpd_rmi4_read_pdt()`.

### 11.3 The attention interrupt never reaches the CPU

This was the hard one, and it is *not* a configuration error. Disassembling the
vendor driver shows it doing precisely what this tree did:

```
GPIO124: mode 1 (EINT), direction in, pull enable + pull up
GPIO140: mode 0 (GPIO), direction out, out 0, msleep(10), out 1
mt_eint_set_sens(5, 1)
mt_eint_set_hw_debounce(5, 0)
mt65xx_eint_registration(5, 0, 0, handler, 0)
mt_eint_unmask(5)
```

Same channel, same pins, same polarity. And yet the MTK aggregate `EINT` line in
`/proc/interrupts` does not move on touch, while a volume-key press does move
it — so the measurement is sound and the touch line genuinely is not reaching
the interrupt controller on this unit.

Consequence: `wait_event_interruptible(waiter, tpd_flag != 0)` blocks forever
and the handler thread never runs. Replacing it with

```c
wait_event_interruptible_timeout(waiter, tpd_flag != 0, msecs_to_jiffies(10));
```

makes the thread read the RMI4 data over I2C a hundred times a second, which is
plenty for a recovery UI, and touch works. Cost: a small amount of I2C traffic
and slightly higher idle power. If someone later finds the real reason the EINT
is silent, this can go back to an interrupt.

### 11.4 Calibration: read it out of the vendor binary

The tree shipped `{1279,0,0, 0,1278,0, 0,0}`, which halves both axes. Four
corner taps confirmed it: (0,0) (1280,0) (1280,800) (0,800) reported as
(13,14) (684,10) (681,380) (16,379).

Rather than fit coefficients, the values were taken from the shipping kernel.
Its `tpd_local_init` (0xc046a4d4 in the decompressed Image) copies one of two
static arrays, selecting on `boot_mode == 4` (FACTORY_BOOT):

```
factory @0xc0716700: {0, -2618, 3272704, 2349, 0, 0, 0, 0}
normal  @0xc0716720: {2382, 0, 0, 0, 2618, 0, 0, 0}
```

Recovery takes the second: a pure scale with no offset, X at 2382/4096 = 0.582
over a raw range of about 2200 and Y at 2618/4096 = 0.639 over about 1252. The
raw extents measured on the device (2190 and 1218) match, which independently
confirms the values.

### 11.5 Reverse-engineering the vendor kernel (the useful trick)

This is worth keeping; it turned an intractable driver port into reading two
constants.

**The stock kernel is XZ, and the stream is at zImage offset 15156.** Naive
scans start too late — and the stub is full of decompressor *strings*, including
an XZ magic constant followed by "XZ decompressor ran out of memory", which is a
red herring. Entropy analysis finds the boundary: code sits near 5.9 bits/byte,
compressed data at 7.95, and the transition is between 12 KB and 15 KB.

```
15152: ... 72 00 00 | fd 37 7a 58 5a 00 | 00 01 | 69 22 de 36 | 02 01 07 00 ...
                     XZ magic            flags   CRC32         block header
```

`../lenovo_b8000-twrp/extract-stock-kernel.sh` does this and prints the result. It yields the
full 10,089,156-byte Image:

```
Linux version 3.4.67 (buildslave@bjws79) (gcc version 4.7 (GCC) )
#1 SMP PREEMPT Thu Sep 11 18:07:40 CST 2014
```

**Address mapping is `file_offset = vaddr - 0xC0008000`.** Not `_stext`
(0xC0008180) — the Image starts 0x180 bytes earlier. Verified against
`tpd_probe`'s prologue, which loads `__LINE__` (267) into r2 before calling
`printk`.

**Symbol addresses come from the running vendor kernel**, whose kallsyms is
readable as root:

```sh
adb shell "grep -E ' (tpd_|s7300)' /proc/kallsyms"
c0469a64 t tpd_probe            # mtk_tpd.c platform probe
c06abb08 t tpd_probe            # S7300 i2c probe - the RMI4 init
c046a5e8 t tpd_power
c046a4d4 t tpd_local_init
c06b4398 t tpd_rmi4_read_pdt
```

The file arrives with CRLF through adb, which breaks `grep '$'` anchors — strip
it with `tr -d '\r'`.

### 11.6 A wrong turn worth recording: VGP5

The mainline port for the blade family uses `vdd-supply = <&mt6320_ldo_vgp5>`
and its patch says "the vendor S7300 driver powers the panel from VGP5 at 2.8 V,
not VGP4". Acting on that changed the rail here and *appeared* to help (the
attention line went from permanently asserted to idle), but it was wrong for
this unit and was reverted after the disassembly showed the vendor using
VGP4 + VGP6.

The trap: the mainline work targets the B8000-H, and the wiki entry for it shows
a different panel driver on their B8000-F sample (`cm_hx8896a01_dsi_vdo_boe`,
where this unit reports `cm_hx8896a01_dsi_vdo`). Regulator assignments do not
carry across revisions; GPIO assignments do (124/140 matched exactly).

**With the wrong rail, polling still produced nothing** — which is why the first
polling build looked like a failed experiment. Power and polling are both
required.

### 11.7 State of the deliverable

| Image | Display | adb | Touch |
|---|---|---|---|
| `twrp-otakernel-b8000f-full.img` — vendor 3.4.67 kernel | yes | yes | yes |
| `twrp-3.4.67-*.img` — kernel compiled from source | yes | yes | **yes** |

Both are usable. The compiled one is the more interesting artefact; the vendor
one is the conservative choice if anything upstream of the touch driver ever
needs to be trusted blindly.

---

## 12. Toolchains and host tools

All paths verified on this machine. Nothing here needs to be installed by
hand; every tool was already present.

### 12.1 Compilers

| Purpose | Path | Version |
|---|---|---|
| Kernel builds from this repo (`build.sh`, `build-twrp.sh`) | `$NDK/toolchains/arm-linux-androideabi-4.6/prebuilt/linux-x86_64/bin` | `arm-linux-androideabi-gcc (GCC) 4.6 20120106 (prerelease)` |
| NDK sysroot for static userspace tools | `$NDK/platforms/android-19/arch-arm` | — |
| 3.4.67 tree (`makeMtk`) — bundled | `$KERNEL/prebuilts/gcc/linux-x86/arm/arm-linux-androideabi-4.6/bin` | `GCC 4.6.x-google 20120106 (prerelease)` |
| 3.4.67 tree — alternate | `.../arm-linux-androideabi-4.7/bin` | `GCC 4.7` |

The 3.4.67 build must have the bundled 4.6 on `PATH`; without it `make` stops
with `arm-linux-androideabi-gcc: No such file or directory`.

Static ARM tools for the device (e.g. the GPIO reader) need the sysroot:

```sh
CC=$NDK/toolchains/arm-linux-androideabi-4.6/prebuilt/linux-x86_64/bin/arm-linux-androideabi-gcc
$CC --sysroot=$NDK/platforms/android-19/arch-arm     -std=gnu99 -static -O2 -o tool tool.c
```

The `--sysroot` is mandatory: without it the build fails on `sys/cdefs.h`.

### 12.2 Image tools

| Tool | Path | Notes |
|---|---|---|
| `mkbootimg` / `mkbootfs` / `minigzip` | `$TWRP44/out/host/linux-x86/bin/` | built by the TWRP tree |
| MTK `mkimage` | `mediatek/build/tools/mkimage` (this repo) | 32-bit x86 ELF; adds the 512-byte `KERNEL`/`RECOVERY` headers |
| `arm-linux-androideabi-objdump` | same directory as the NDK gcc | for disassembling recovered kernels |

### 12.3 Host utilities

`python3` (`/usr/bin/python3`, with PIL 10.x, `lzma`, `zlib`), `cpio`,
`gzip`, `xz`, `lzma`, `curl`, `adb`, `file`, `xxd`, `md5sum`, `git`.

Network note: only `api.github.com` is reachable from here. `git clone` over
HTTPS and `raw.githubusercontent.com` both fail, so upstream files are fetched
through the REST API and base64-decoded.

### 12.4 What is NOT available

* no `sudo` — the host has no root, which is why the ramdisk is edited by
  rewriting the cpio stream instead of unpacking it;
* no `ripgrep` — see §4.1;
* no Java and no 32-bit libc for the host tools beyond what TWRP already
  builds (`../lenovo_b8000-twrp/host-stubs/` covers the JDK calls);
* no UART, no `/dev/mem`, no i2c-dev on the device.

---

## 13. Display colour order: red and blue were swapped on 8.1

Stock 4.4 and TWRP draw correct colours; the AOSP 8.1 port painted every
red pixel blue. The bug is in the kernel's framebuffer layer-format selection,
not in the GPU blob, gralloc or SurfaceFlinger — SwiftShader (no vendor GPU
code at all) shows the same inversion, which is what finally ruled the blob
out.

### 13.1 How to measure it, instead of guessing

`../lenovo_b8000-twrp/fbcolour.c` (static ARM build; usage in the file header) writes a known
colour straight into `/dev/graphics/fb0` and prints the framebuffer
parameters. Read the glass, not `screencap`: on this unit `screencap` returns
SurfaceFlinger's buffer, so it shows the *intended* colours and hides the bug.

Two measurements settled it:

| Step | Result |
|---|---|
| TWRP (fb is 16bpp there) `fbcolour fill 255 0 0` | **red** — 16bpp path is correct |
| 8.1 (fb is 32bpp) same command | **blue** — only 32bpp is wrong |
| 8.1, `fbcolour mode 0 16 255 0 0` (declare RGBA) | still blue |
| 8.1, `fbcolour mode 16 0 255 0 0` (declare BGRA) | still blue |

The last two are the important ones: changing `fb_var` channel offsets and
forcing the overlay to be reprogrammed **changes nothing**, so the swap is
neither in the var nor in `set_par`.

### 13.2 The actual data path

MTK's 32bpp contract is **BGRA in memory**, and the code says so twice:

```
ddp_ovl.h:22-40     OVL_INPUT_FORMAT_PARGB8888 = 3, OVL_INPUT_FORMAT_PABGR8888 = 3 + OVL_COLOR_BASE(30)
disp_drv.c:1828-36  ARGB8888/PARGB8888/xRGB8888 -> MMProfileBitmapBGRA8888
                    ABGR8888/PABGR8888/xBGR8888 -> MMProfileBitmapRGBA8888
ddp_ovl.c:224-237   only the +30 ("B") variants set rgb_swap = 1
```

Every frame goes:

```
mtkfb_pan_display_impl()      mtkfb.c:1017   (our HWC flips every frame)
  -> LCD_LayerSetFormat()     lcd_drv.c:998   stores the value into
                                              cached_layer_config[FB_LAYER].fmt,
                                              whose type is enum OVL_INPUT_FORMAT
  -> LCD_ConfigOVL()          lcd_drv.c:1470  when isDirty
  -> disp_path_config_layer() ddp_path.c:422
  -> OVLLayerConfig(fmt)      ddp_path.c:450
  -> ddp_ovl.c:224            decides rgb_swap from fmt
```

`mtkfb_pan_display_impl()` used to hardcode `LCD_LAYER_FORMAT_PARGB8888`
(=3, "memory is BGRA") for every 32bpp flip, ignoring the var. Meanwhile
`mtkfb_set_par()` -> `mtkfb_set_overlay_layer()` (`mtkfb.c:1644-1668`) picks
the right one from `var->blue.offset` and even has the PABGR8888 case — but the
pan path overwrites that decision on the very next flip.

So: AOSP 8.1's SurfaceFlinger hands us **RGBA_8888** (hardcoded at
`frameworks/native/services/surfaceflinger/SurfaceFlinger.cpp:593` for the
render engine and `:4203` for the client target), the kernel read it as BGRA,
and red/blue swapped on the glass. Vendor 4.4 userland declared
`red.offset=16, blue.offset=0` (BGRA) exactly like MTK's own
`mtkfb_fbinfo_modify()`, so it never hit this.

### 13.3 The fix

`mtkfb_pan_display_impl()`, `case 32`, after `LCD_LayerSetFormat()`:

```c
if (32 == var->bits_per_pixel && 0 != var->blue.offset)
    cached_layer_config[FB_LAYER].fmt = OVL_INPUT_FORMAT_PABGR8888;
```

`PABGR8888` (33) is outside the `LCD_LAYER_FORMAT_*` enum, which is why it has
to be written to the field directly rather than through the LCD wrapper. The
hardware then swaps R/B itself, so it costs nothing: measured frame time stayed
at 12.5 ms (12.4-12.6 ms before), and both 16bpp and a BGRA-declaring var behave
exactly as before.

### 13.4 Dead ends, with reasons

| Attempt | Why it could not work |
|---|---|
| `mtkfb_set_par` 32bpp: `ABGR8888` <-> `ARGB8888` | overwritten by the pan path on the next flip |
| LCM `data_format.color_order = BGR` | only read by `LCD_ConfigDSIIfFormat()` (CMD_MODE only) and `DPI_SetRGBOrder()` (inside `#ifndef MT65XX_NEW_DISP`, and NEW_DISP *is* defined). Verified with `nm disp_drv_dsi.o`: no reference to either |
| DCS `0x36` (MADCTL) in `dsi_init()` | no effect; also the panel is initialised by LK, so `lcm_drv->init()` never runs (`disp_drv_dsi.c:332` guards on `!isLcmInited`) |
| `ddp_ovl.c` rgb_swap = 0 for the "+30" variants | nothing uses those variants; the live fmt was 3 |
| HWC-side NEON R/B swap | would work, but this is free and keeps userspace untouched |

Do not use `setprop ctl.restart surfaceflinger` to try a new HWC library: it
leaves launcher/systemui ANR-ing with a black screen and does not recover.
Reboot instead.

`dmesg` is useless for this: with SELinux permissive, audit spam (~50 lines/s)
wraps the 128 KB kernel ring buffer before you can read a diagnostic printk.

---

## 14. Two leftovers that cost a boot each

Both were found while clearing the 8.1 port of every experiment that had piled
up on `/system`. One of them is a warning about *clearing*, the other is a
missing per-user directory that silently wipes app data on every boot.

### 14.1 `b8000-gpu-init` is functional, not a probe

`/system/vendor/bin/b8000-gpu-init` is a 30-line program: `dlopen
libsrv_init.so` -> `dlsym("SrvInit")` -> call it. It looks exactly like the
other throwaway graphics tools, so it was deleted in the same sweep. The next
boot stopped at the **LK logo** with adb still alive:

```
E IMGSRV: PVRSRVEnumerateDevices: BridgeCall failed
E IMGSRV: PVRSRVBridgeCall: Failed to access device. Function ID:3223086849
I ServiceManager: Waiting for service SurfaceFlinger...
```

`b8000-gpu.rc` starts it as a oneshot in `on post-fs`: `SrvInit()` has to run
once before any PVR client, otherwise SurfaceFlinger never gets a GPU and the
screen stays on the logo. Restoring the binary (extracted from the built
`system.img` with `debugfs -R "dump /vendor/bin/b8000-gpu-init"`) brought the
boot straight back.

Second-order trap: calling it a second time in the same boot returns
`SrvInit() -> 129`, not 0 — that is "already initialised", not a failure. Judge
a rebuild only by rebooting, not by running it by hand on a live system.

The program is rebuilt from `android-go/device/lenovo/b8000/tools/gpu_init.c`;
the rebuilt binary (16172 bytes, md5 `e740dd01…`) was installed, rebooted and
verified (boot completes, launcher focused, zero `IMGSRV` lines). The original
is kept on the device twice: `/data/media/0/b8000-gpu-init.orig-ec9f7f8f` and
`/cache/b8000-gpu-init.orig-ec9f7f8f`.

What actually went: `b8000-acm-shell.sh` + `b8000-acm.rc` (a root shell on the
USB serial, from the 4.4 era when there was no adb), `b8000-usb-init.sh`,
`b8000-usb-adbfix.sh` (superseded by the `sys.usb.config` property pipeline),
`b8000-gfxmode` (only needed while fbcon was on), and the graphics test
binaries `b8000-egltest`, `b8000-egltest3`, `b8000-grallocprobe`,
`b8000-sfsurf`, `b8000-winsurf`, `b8000-wintest`, plus their 24 sources in
`tools/` and the LD_PRELOAD tracing helpers (`crashprint`, `stackscan`,
`eglrecur`, `cwstrace`, `guardtrace`, `guardtrace2`, `nwtrace`).

Kept on purpose: `b8000-wmtloader` (it
triggers `DO_MODULE_INIT` for MT6628; `b8000-wifi-up.sh` calls it, without it
there is no `wlan0`), `b8000-hwctest`, `b8000-writeboot`, `b8000-postboot.sh`,
`b8000-wifi-up.sh`, `b8000-wpa.sh`, and `b8000-gpu.rc`'s `/dev/ion`,
`/dev/pvrsrvkm`, `/dev/pvr_sync` permissions (ueventd.rc has no rule for
`/dev/ion`, so those lines are load-bearing).

### 14.2 Missing `/data/misc/profiles/*/0` wipes app data on every boot

Symptom: the launcher shows its first-run onboarding after every boot, the
Files app forgets "show internal storage", in-app settings and logins are gone
— yet `/data` itself is fine (settings persist, files under `/data/local/tmp`
survive, the launcher database keeps its inode).

logcat, 62 times during one boot:

```
E PackageManager: Failed to create app data for <pkg>, but trying to recover:
    InstallerException: Failed to prepare /data/misc/profiles/cur/0/<pkg> (code 2)
```

`/data/misc/profiles/cur` and `.../ref` existed but were empty — no `cur/0`,
no `ref/0`. Chain:

```
installd createAppData()
  -> prepare /data/misc/profiles/cur/0/<pkg>   fails (parent dir missing, ENOENT)
  -> PackageManagerService.prepareAppDataLeafLIF() catches it
  -> for system apps: destroyAppData() then createAppData() again   <-- data wipe
```

Same class of bug as `/data/user_de/0` (§12 of the port notes): 8.1 expects the
per-user creation path (`installd createUserData`, or FBE) to make these, and on
this FDE + 3.4 `vold` combination nothing does.

Fix, in `android-go/device/lenovo/b8000/rootdir/init.mt6589.rc`, `on
post-fs-data`:

```
mkdir /data/misc/profiles 0771 system system
mkdir /data/misc/profiles/cur 0771 system system
mkdir /data/misc/profiles/ref 0771 system system
mkdir /data/misc/profiles/cur/0 0771 system system
mkdir /data/misc/profiles/ref/0 0771 system system
```

Measured on the device: `Failed to create app data` went 62 -> 0,
`/data/misc/profiles/cur/0` filled with 75 per-package dirs, and an app-owned
probe file survived the next reboot (before the fix, app data — including
directories created by hand — disappeared).

Note when testing this yourself: files you create inside `/data/data/<pkg>/`
**as root** are deleted at boot; only app-owned files are meaningful probes.
Two reboots are enough to tell the two cases apart.

---

## 15. Ramdisk cleanup: what the boot-stage probes actually did

The 8.1 ramdisk carried a full early-boot forensics kit from the port's hard
days. All of it is gone now; this section records what it was, because parts of
it were load-bearing in non-obvious ways and because it explains why `dmesg`
used to be useless.

### 15.1 What was there

| Item | What it did |
|---|---|
| `/sbin/t.sh <tag>` | Ran the snapshot scripts: mount /cache, dump ps/dmesg/logcat/mounts into `/cache/sh/<tag>/` |
| `/sbin/b8000_probe` (405 KB) | Same idea, self-contained static binary; wrote `/cache/probe-lbl/*` |
| `/sbin/b8000_tiny`, `/sbin/b8000_raw` | Minimal static shells/tools for when `/system` was not up yet |
| 9 libs copied to `/sbin` (`libdpframework*`, `libm4u`, `libbwc`, `libstlport`, `libmtk_shim`, `libion`, MTK `liblog`) | dependencies of the three binaries above (they are 4.4 vendor libs) |
| init services `b8000_postfs`, `b8000_boot`, `b8000_diag`, `b8000_shell` | oneshot wrappers that ran the above from `class late_start` |
| `write /cache/probe-1..6-*.txt` in `init.mt6589.rc` | one marker per boot trigger, so a hang could be localised by reading /cache from TWRP |
| `b8000_dbg()` in `system/core/init/{init,service,action,builtins,import_parser}.cpp` | appended every trigger and every service EXEC/REAP to `/cache/dbg.log` **and** mirrored it to `/dev/kmsg` |

### 15.2 Why the init hook had to go first

`b8000_dbg()` was not harmless: `/cache/dbg.log` reached 9 MB in a single boot,
and every line also went into `/dev/kmsg`, so the 128 KB printk ring buffer was
full of `B8000: EXEC ok` before any real driver message was printed. That is
the concrete reason `dmesg` "never showed anything" during the USB and display
debugging — see §13.4. With the hook stubbed out, `/cache/kmsg.log` contains
**zero** `B8000` lines and the ring buffer keeps actual kernel output.

The call sites (30+ across six files) were left in place as calls to an empty
`b8000_dbg()`; deleting them is a mechanical follow-up, and doing it with a
script is exactly how `hwc.cpp` lost 400 lines once, so it was left for a
careful pass.

### 15.3 Result

| Metric | Before | After |
|---|---|---|
| ramdisk.img (gzip) | 1,682,802 | 1,123,329 (**-559 KB**) |
| boot.img | 5,628,? | **5,068,800** (slack 1,222,656) |
| `/sbin` contents | 14 entries | `charger`, `ueventd`, `watchdogd` |
| `/cache/probe-*.txt` | 6 per boot | none |
| `/cache/dbg.log` | ~9 MB per boot | not created |
| `B8000` lines in kmsg.log | flood | 0 |

Verified over two reboots: boot completes, launcher focused, `/data` app data
survives, `/dev/ion` still `system:system 0666` (that rule is in
`b8000-gpu.rc`, not in the deleted services).

**Trap:** after removing `PRODUCT_COPY_FILES` entries, `m ramdisk` alone does
not shrink the image — the staging directory `out/target/product/b8000/root/sbin`
still holds the files and the ramdisk keeps packing them (the first rebuild came
out 349 bytes *smaller* instead of 1.2 MB). Delete the stale files from
`root/sbin` and then remove `ramdisk.img` so the rule actually reruns.

Backups: the pre-cleanup boot partition is at
`/data/media/0/boot-20261113-before-ramdisk-cleanup.img` (md5 `1834df23…`, same
build as `../lenovo_b8000-twrp/out/boot-b8000-rbfix3.img`), and the deleted sources/binaries are
in `../lenovo_b8000-twrp/backup/ramdisk-probes-20261113.tar.gz`.

---

## 附：原仓库根目录 `README.md` 的来源说明

（原文节选，下载地址与上面重复的部分已省略）

- `b6000-8000_source_part1.zip`（约 200 MB）：`mediatek/`（build、config、
  custom、kernel、platform）
- `b6000-8000_source_part2.zip`（约 121 MB）：`kernel/`
- `b6000-8000_source_part3.zip`（约 103 MB）：`bionic/`、`bootable/`、
  `external/`

这三个 zip 解压到同一目录就是原仓库的内容（不含后来加的 TWRP 文件与脚本）。
