# ME173X / MT6589 reference notes for the B8000 PowerVR port

Scope: public reference material only (no device interaction). All claims carry a
source. "Verified" = the quoted text was read in the named file/URL; anything
derived by reasoning is labelled **inferred**.

Local hosts used for the analysis:

| What | Location |
|---|---|
| ME173X device tree `asus_mm` (LineageOS 14.1) | `/tmp/opencode/me173x` (git clone, HEAD `09e51c2`, 2022-06-29) |
| ME173X device tree `asus` (older branch) | `/tmp/opencode/me173x_asus` (files fetched from GitHub) |
| CM 14.1 frameworks/native | `/tmp/opencode/dl/android_frameworks_native-cm-14.1` (codeload tarball) |
| CM 13.0 frameworks/native | `/tmp/opencode/dl/android_frameworks_native-cm-13.0` |
| CM 14.1 build/ | `/tmp/opencode/dl/android_build-cm-14.1` |
| Our 8.1 tree | `/home/aa/source/android-go` |

Network note: `raw.githubusercontent.com` and `github.com/…/git` are blocked here
(clone fails with "Connection reset"), the REST API was rate-limited during this
run, and `codeload.github.com` is very slow. Working substitutes:
`https://cdn.jsdelivr.net/gh/<owner>/<repo>@<ref>/<path>` (single files, fast),
`https://android.googlesource.com/.../+/{refs/tags/…}?format=TEXT` (AOSP, base64),
`https://codeload.github.com/.../tar.gz/refs/heads/<branch>` (whole repos, slow).

---

## 1. EGL_NEEDS_HANDLE_VALUE

### 1.1 Headline result (verified)

**The flag does not touch `frameworks/native/opengl/libs/EGL/*` at all — in any
version checked. It is not an AOSP flag; it is a CyanogenMod/LineageOS addition to
`libs/ui`, and its whole effect is one `#ifndef` in
`GraphicBuffer::free_handle()`.**

Exhaustive checks performed:

| Tree | `libs/ui/Android.mk` / `.bp` | `libs/ui/GraphicBuffer.cpp` | `opengl/libs/EGL/*` |
|---|---|---|---|
| AOSP 4.4_r1 / 4.4.4_r1 | no `EGL_NEEDS` | no `EGL_NEEDS` | no `HANDLE_VALUE` in `eglApi.cpp`, `egl.cpp` |
| AOSP 5.1.1_r38 | no | no | no |
| AOSP 6.0.1_r81 | no | no | no |
| AOSP 7.1.2_r36 | no | no | no |
| AOSP 8.1.0_r1 | `libs/ui/Android.bp` has no such cflag | no `EGL_NEEDS` | not present |
| CM 11.0 / 12.0 / 12.1 | no | no | — |
| **CM 13.0 (6.0)** | **`Android.mk:59-60`** | **`GraphicBuffer.cpp:116`** | no |
| **CM 14.1 (7.1)** | **`Android.mk:63-64`** | **`GraphicBuffer.cpp:118`** | no |
| LineageOS 15.1 / 16.0 (8.1/9) | no | no | no |

Sources: AOSP via
`https://android.googlesource.com/platform/frameworks/native/+/refs/tags/<tag>/…?format=TEXT`;
CM/Lineage via
`https://github.com/LineageOS/android_frameworks_native/blob/cm-14.1/libs/ui/Android.mk`
and `.../cm-13.0/...`; Lineage 15.1/16.0 via the same paths on those branches.
An earlier scan of the **whole** `LineageOS/android_frameworks_native@cm-14.1`
tree (1135 files) found exactly two `EGL_NEEDS` hits — both in `libs/ui` — and
**zero** occurrences of `HANDLE_VALUE` anywhere under `opengl/`.

### 1.2 Exact source

CM 14.1 = Android 7.1 (`frameworks/native/libs/ui/Android.mk`, lines 63-65):

```make
ifeq ($(BOARD_EGL_NEEDS_HANDLE_VALUE),true)
LOCAL_CFLAGS += -DEGL_NEEDS_HANDLE
endif
```

CM 14.1 (`frameworks/native/libs/ui/GraphicBuffer.cpp`, lines 107-123):

```cpp
void GraphicBuffer::free_handle()
{
    if (mOwner == ownHandle) {
        mBufferMapper.unregisterBuffer(handle);
        native_handle_close(handle);
        native_handle_delete(const_cast<native_handle*>(handle));
    } else if (mOwner == ownData) {
        GraphicBufferAllocator& allocator(GraphicBufferAllocator::get());
        allocator.free(handle);
    }

#ifndef EGL_NEEDS_HANDLE
    handle = NULL;
#endif

    mWrappedBuffer = 0;
}
```

CM 13.0 is byte-identical apart from line numbers (`Android.mk:59-60`,
`GraphicBuffer.cpp:116`), so the 6.0 and 7.1 behaviour is the same.

AOSP 8.1, our tree (`/home/aa/source/android-go/frameworks/native/libs/ui/GraphicBuffer.cpp:103`):

```cpp
void GraphicBuffer::free_handle()
{
    if (mOwner == ownHandle) {
        mBufferMapper.freeBuffer(handle);
    } else if (mOwner == ownData) {
        GraphicBufferAllocator& allocator(GraphicBufferAllocator::get());
        allocator.free(handle);
    }
    handle = NULL;
}
```

No `#ifdef`, and `libs/ui/Android.bp` has no equivalent flag: the knob is **gone in
8.1** (verified locally, and against `lineage-15.1/libs/ui/Android.bp`, which also
has zero `EGL_NEEDS` hits).

### 1.3 What actually changes

* Which function: **`android::GraphicBuffer::free_handle()` only**.
* What changes: after the buffer is unregistered/freed, the `handle` member keeps its
  last (now dangling) value instead of being set to `NULL`.
* Why (rationale — **inferred**, not documented in the tree): an old vendor EGL
  driver caches the `ANativeWindowBuffer*`/`GraphicBuffer*` it got from
  `dequeueBuffer` and dereferences `->handle` later (e.g. on release/swap, to
  unregister or to look up the GPU mapping). If libui NULLs the field on free, the
  driver dereferences NULL.

### 1.4 What is passed to the vendor EGL driver

**Nothing changes.** Verified: there is no `#ifdef EGL_NEEDS_HANDLE*` anywhere in
`opengl/libs/EGL/` in 4.4→8.1, so `eglCreateWindowSurface()` still hands the driver
the same `EGLNativeWindowType` (= `ANativeWindow*`) as without the flag. The value
"preserved" is the `buffer_handle_t` field **inside** `ANativeWindowBuffer`, after
the buffer's lifetime, not an argument to any EGL entry point.

Any claim that this flag makes `eglCreateWindowSurface` pass `window->handle`
instead of `window` is **unverified and contradicted** by every tree checked here.

### 1.5 Consequence for us

`BOARD_EGL_NEEDS_HANDLE_VALUE := true` is a **no-op on our AOSP 8.1 tree** (and
would also be a no-op on vanilla AOSP 7.1). If the PVR driver really reads
`ANativeWindowBuffer::handle` after release, the fix on 8.1 has to be a local patch
to `GraphicBuffer::free_handle()` (or an equivalent hook), not a BoardConfig flag.

---

## 2. Device tree comparison

ME173X files (branch `asus_mm`, which is the LineageOS 14.1 tree —
`cm.mk` sets `PRODUCT_NAME := lineage_me173x`, `PRODUCT_OTA` asserts include
`lineage_me173x`; `asus` is the older branch, see 2.3):
`https://github.com/dragonpt/android_device_asus_me173x/blob/asus_mm/<path>`
(local copy `/tmp/opencode/me173x`).

Our tree: `/home/aa/source/android-go/device/lenovo/b8000/{BoardConfig.mk,device.mk}`.

### 2.1 Table

| Flag / feature | me173x (`asus_mm`, 7.1) | b8000 (8.1) | Likely effect / comment |
|---|---|---|---|
| `TARGET_BOARD_PLATFORM` / bootloader name | `mt6589` / `mt6589` (BoardConfig.mk:23,32) | `mt6589` / `mt6589` (BoardConfig.mk:14-15) | same SoC family |
| `TARGET_CPU_VARIANT` | `cortex-a7` (:29) | `generic` (:12) | cosmetic/perf |
| EGL config file | `BOARD_EGL_CFG := device/asus/me173x/configs/egl.cfg` (:76); file is `0 0 android` + `0 1 mtk` | **none**, no `egl.cfg` shipped | 7.1 loader parses `egl.cfg`; **8.1 loader no longer reads it** (see 2.2) |
| EGL "needs handle" | `BOARD_EGL_NEEDS_HANDLE_VALUE := true` (:79) | absent | §1: CM-only libui tweak; no-op on 8.1 |
| EGL bug workaround | `BOARD_EGL_WORKAROUND_BUG_10194508 := true` (:78) | absent | consumed by `opengl/libs/Android.mk:51` in 7.1; **`WORKAROUND_BUG_10194508` does not exist in 8.1 `opengl/`** (grep: 0 hits) |
| EGL cache sizing | `MAX_EGL_CACHE_KEY_SIZE`/`MAX_EGL_CACHE_SIZE` on `asus` branch only; dropped on `asus_mm` | absent | dead in 8.1 (`MAX_EGL_CACHE_*` grep in 8.1 `opengl/`: 0 hits) |
| `USE_OPENGL_RENDERER` | `true` (:77) | not set | legacy variable, irrelevant on 8.1 |
| HWC | `BOARD_NEEDS_OLD_HWC_API := true` (:45), `BOARD_HAS_MTK_HARDWARE := true`, `MTK_HARDWARE := true`; `asus` branch also `MTK_HWC_SUPPORT := yes`, `MTK_HWC_VERSION := 1.0` | `TARGET_USES_HWC2 := false` (:59) → HWC1 SurfaceFlinger path; no vendor `hwcomposer.*.so` installed | both are pre-HWC2 MTK blobs; 8.1 keeps HWC1 SF only when `TARGET_USES_HWC2=false` |
| Sync framework | `TARGET_RUNNING_WITHOUT_SYNC_FRAMEWORK := true` (:39) | same (:79) | verified consumer: `services/surfaceflinger/Android.mk:85` adds `-DRUNNING_WITHOUT_SYNC_FRAMEWORK` |
| Non-PIE support | `TARGET_NEEDS_NON_PIE_SUPPORT := true` (:40) | not set; instead rebuilds the driver as PIE / dlopens `SrvInit` | **no reference to `TARGET_NEEDS_NON_PIE_SUPPORT` in cm-14.1 `build/core`** → dead even on 7.1; 8.1 linker refuses non-PIE anyway |
| gralloc | not declared in device tree (vendor blob from `vendor/asus/me173x`) | `prebuilt/vendor/lib/hw/gralloc.mt6589.so` exists but is **not** installed; uses `gralloc.default` + `android.hardware.graphics.allocator@2.0` | MTK blob is gralloc0; 8.1 needs `Gralloc1On0Adapter`/passthrough or a shim |
| PVR kernel module | prebuilt `prebuilt/modules/pvrsrvkm.ko` copied to `/system/lib/modules/`, `insmod` in init (see §3.2) | **built into the kernel**: `CONFIG_PVR_SGX_MT6589=y` (`mediatek/config/mt6589/autoconfig/kconfig/platform:2536`), no insmod | different injection model; both expose `/dev/pvrsrvkm` |
| PVR DDK build | kernel `asus_n`: **1.9@2564405** | kernel **1.12@2824438**, blob 1.12@2701748 (patched to 2824438 — see `device/lenovo/b8000/gpu/README.md`) | `PVRSRVInitSrvConnect` requires exact equality |
| `SrvInit` | `pvrsrvctl` **built from source**, links `-lsrv_init -lsrv_um`, installed `/system/vendor/bin`, service `pvrsrvctl --start` | prebuilt non-PIE `pvrsrvctl` (service exists but unusable) + `b8000-gpu-init` that `dlopen`s `libsrv_init.so` and calls `SrvInit()` | ME173X solution avoids the non-PIE problem |
| ABI shims | `libmtkshim`: `GraphicBufferMapper::lock`/`lockYCbCr` `int`→`uint32_t` mangling plus `xlog` stubs | `libb8000_gfxshim`: 5 removed `libui` symbols from `libsrv_um` + `ifc_set_throttle`; test-only gralloc/EGL-loader shims | both are "resolve old blob symbols" devices |
| `ro.opengles.version` | `131072` (GLES 2.0) | `131072` | same |
| Density / rotation | `ro.sf.lcd_density=220`, `ro.sf.hwrotation=180` | `ro.sf.lcd_density=160`, no rotation | panel difference only |
| Kernel packaging | `TARGET_PREBUILT_KERNEL` + `BOARD_CUSTOM_BOOTIMG`/`mkimage` | `TARGET_NO_KERNEL := true`, MTK header added outside AOSP | both bypass AOSP `mkbootimg` |
| `COMMON_GLOBAL_CFLAGS` blob hacks | `-DMR1_AUDIO_BLOB -DDISABLE_HW_ID_MATCH_CHECK -DMTK_G_MT6589 -DMTK_HARDWARE -DADD_LEGACY_ACQUIRE_BUFFER_SYMBOL` (:38,:46) | none | **these would hard-fail on 7.1/8.1**, see 2.3 |

### 2.2 `egl.cfg` / `BOARD_EGL_CFG` on 8.1 (verified)

ME173X `configs/egl.cfg` (19 bytes, no trailing newline):

```
0 0 android
0 1 mtk
```

Our 8.1 `frameworks/native/opengl/libs/EGL/Loader.cpp` contains **no parser** for
`egl.cfg`; the only mention is a comment
(`Loader.cpp:369-374`, "for compatibility with the old `egl.cfg` naming
convention"). `MatchFile::find()` does:

1. exact `libEGL.so` / `libGLESv1_CM.so` / `libGLESv2.so` in
   `/vendor/lib/egl` then `/system/lib/egl` (`Loader.cpp:349-368`);
2. otherwise `readdir()` for the first `lib<kind>_*.so` in those directories,
   skipping only the file literally named `libGLES_android.so`
   (`Loader.cpp:371,389-425`).

`BOARD_EGL_CFG` still exists in `build/core/product.mk:288`, but only as an
exported/stashed product variable — nothing in 8.1 `build/core` consumes it
(grep: only that one line). **Conclusion: on 8.1, `egl.cfg` content is irrelevant;
only the file names in `/vendor/lib/egl` matter.**

This also explains our current setup: `device.mk` installs
`libEGL_swiftshader`/`libGLESv2_swiftshader`, so the 8.1 loader picks SwiftShader
by directory scan, while `prebuilt/vendor/lib/egl/libEGL_mtk.so` +
`libGLESv1_CM_mtk.so` + `libGLESv2_mtk.so` exist in the device tree but are **not
copied by `device.mk`** (verified: no `PRODUCT_COPY_FILES` entry for them).

### 2.3 Branch note and dead flags

* `asus` vs `asus_mm` diff (verified by `diff` of the two `BoardConfig.mk`):
  `asus_mm` **adds** `BOARD_EGL_NEEDS_HANDLE_VALUE := true`, drops
  `BOARD_HAVE_PRE_KITKAT_AUDIO_BLOB`/`..._AUDIO_POLICY_BLOB`, adds
  `lineage_me173x` to OTA asserts, drops `MAX_EGL_CACHE_*`, and adds
  `WITH_CM_CHARGER := false`. So the handle-value flag came in with the 6.0/7.1
  generation, exactly when CM's `libs/ui` grew the knob.
* Dead on cm-14.1 (no reference in `build/core` or the whole
  `frameworks/native` tree): `TARGET_NEEDS_NON_PIE_SUPPORT`,
  `BOARD_NEEDS_OLD_HWC_API`, `ADD_LEGACY_ACQUIRE_BUFFER_SYMBOL`,
  `BOARD_USES_LEGACY_MTK_AV_BLOB` (the latter three may be consumed in
  `frameworks/av`/`vendor/…` — **unverified**).
* `COMMON_GLOBAL_CFLAGS` from a device `BoardConfig.mk` is a **hard error** on
  cm-14.1: `build/core/config.mk:675-680` does
  `ifneq ($(COMMON_GLOBAL_CFLAGS)$(COMMON_GLOBAL_CPPFLAGS),) … $(error bailing...)`,
  and `BoardConfig.mk` is included earlier via `build/core/envsetup.mk:147-149`
  (included from `config.mk:182`). The published ME173X `BoardConfig.mk` therefore
  cannot build unmodified against stock cm-14.1 — they must build with a patched
  build repo or an older branch (**inferred**). Do not copy those lines.
* The ME173X `sepolicy/` directory exists but `BOARD_SEPOLICY_DIRS` is commented
  out (`BoardConfig.mk:126-127`); whether CM auto-adds `device/*/sepolicy` is
  **unverified**, so their `.te` files may not all be compiled.

---

## 3. Kernel / PVR version

### 3.1 Sources present and DDK build number

ME173X kernel branch `asus_n`
(`https://github.com/dragonpt/android_kernel_asus_me173x_new/tree/asus_n`):

* **Contains the full PVR kernel driver sources**, not just headers. Verified by
  fetching these files (HTTP 200, non-trivial sizes):
  `mediatek/platform/mt6589/kernel/drivers/gpu/pvr/Makefile` (3921 B),
  `.../services4/srvkm/env/linux/osfunc.c` (127604 B),
  `.../services4/srvkm/env/linux/mm.c` (13672 B),
  `.../services4/srvkm/common/pvrsrv.c` (50217 B).
  The Makefile has `obj-$(CONFIG_PVR_SGX_MT6589) += pvrsrvkm.o` and
  `+= mtklfb.o`, and includes `services4/3rdparty/mtklfb` and `.../mtkbc`
  (`pvr/Makefile:116-117` and the `ccflags-y -I` list).
* **`PVRVERSION_BUILD` = `2564405`**, DDK **1.9** (`sgxddk`, branch name
  `"1.9"`, `PVRVERSION_BRANCH 19`), from
  `.../pvr/include4/pvrversion.h:51-67`:
  `PVRVERSION_MAJ 1`, `PVRVERSION_MIN 9`, `PVRVERSION_BUILD 2564405`,
  `PVRVERSION_STRING "SGX_DDK_Android sgxddk 19 1.9@2564405"`.

Ours (`/home/aa/source/android_kernel_lenovo_b8000-new/mediatek/platform/mt6589/kernel/drivers/gpu/pvr/include4/pvrversion.h:51-66`):

* `PVRVERSION_MAJ 1`, `PVRVERSION_MIN 12`, `PVRVERSION_BUILD 2824438`,
  `PVRVERSION_STRING "SGX_DDK_Android sgxddk 1.12@2824438"`.

**They are different DDK generations (1.9 vs 1.12)** on the same GPU
(SGX544MP) and same kernel base layout. The ME173X tree compensates by shipping a
prebuilt `pvrsrvkm.ko` built from *its* kernel, and its userspace blobs
(`/tmp/opencode/me173x_extract/vendor_lib/libsrv_um.so`, etc.) are from the same
1.9 generation. This means:

* Their kernel cannot be used to satisfy our userspace blobs (build numbers and
  driver internals differ).
* Their device tree is still a good structural reference, but **not** a source of
  a matching `pvrsrvkm.ko` or matching user-mode libraries.

`libsrv_um.so` in both trees contains the string
`SGXConnectionCheck: Incompatible client DDK revision (%d)/device DDK revision (%d).`
(both extracted blobs), confirming the exact-match check that our `gpu/README.md`
describes patching (2701748 → 2824438).

---

### 3.2 How ME173X injects `pvrsrvkm.ko` and runs `SrvInit`

All verified from `/tmp/opencode/me173x` (`asus_mm` branch).

1. **Module packaging** — `device_me173x.mk:46` copies a prebuilt module:
   ```make
   $(MOD_SRC)/pvrsrvkm.ko:$(MOD_TGT)/pvrsrvkm.ko    # MOD_TGT := /system/lib/modules
   ```
   `prebuilt/modules/pvrsrvkm.ko` is checked into the device tree.
2. **Load order** — `rootdir/init.mt6589.rc`, trigger `on fs` (after
   `mount_all /fstab.mt6589`):
   ```
   insmod /system/lib/modules/pvrsrvkm.ko
   insmod /system/lib/modules/mtklfb.ko
   ...
   start pvrsrvctl
   ```
   `mtklfb.ko` is loaded right after; `devinfo.ko` follows for `/proc` interfaces.
3. **Device nodes** — `rootdir/ueventd.mt6589.rc:108-109`:
   `/dev/pvrsrvkm 0666 system graphics`, `/dev/pvr_sync 0666 system graphics`.
   `init.mt6589.rc` (inside `on post-fs-data`, line ~382) also does
   `chmod 0666 /dev/pvrsrvkm` / `chown system graphics /dev/pvrsrvkm`; the
   `pvr_sync` lines are commented out there.
4. **Service** — `rootdir/init.mt6589.rc:427-431`:
   ```
   service pvrsrvctl /system/vendor/bin/pvrsrvctl --start
       class main
       user root
       group root
       oneshot
   ```
5. **The binary is rebuilt, not reused** — `pvrsrvctl/pvrsrvctl.c`:
   ```c
   int SrvInit(int x);
   int main(int argc, char **argv) { SrvInit(1); return EXIT_SUCCESS; }
   ```
   `pvrsrvctl/Android.mk` links `-lsrv_init -lsrv_um` from
   `vendor/asus/me173x/proprietary/vendor/lib` and installs to `$(TARGET_OUT)/vendor/bin/`.
   Because it is compiled by the platform toolchain it is **PIE by default on
   7.1** — this is their answer to the "original `pvrsrvctl` is non-PIE" problem
   that our `gpu/README.md` works around with `b8000-gpu-init`.
6. **SELinux** — `sepolicy/pvrsrvctl.te`:
   ```
   type pvrsrvctl, domain;
   type pvrsrvctl_exec, exec_type, file_type;
   init_daemon_domain(pvrsrvctl)
   allow pvrsrvctl self:capability sys_admin;
   allow pvrsrvctl gpu_device:chr_file rw_file_perms;
   allow pvrsrvctl self:capability sys_module;
   ```
   `sepolicy/file_contexts` labels `/dev/mtkfb_vsync` and `/dev/pvr_sync` as
   `gpu_device`, and `/system/bin/pvrsrvctl` as `pvrsrvctl_exec` — note the
   **path mismatch**: the service actually runs `/system/vendor/bin/pvrsrvctl`,
   so that label may not apply (`/dev/pvrsrvkm` is commented out in
   `file_contexts` as well). Flagged as a likely bug in their tree.

---

## 4. Actionable items for our port (ranked)

1. **Do not expect `BOARD_EGL_NEEDS_HANDLE_VALUE` to fix anything on 8.1.**
   Rationale: the flag only changes `GraphicBuffer::free_handle()` in CM's
   `libs/ui`, and that code path was deleted in 8.1 (the field is always NULLed).
   If the PVR driver dereferences `ANativeWindowBuffer::handle` after release,
   patch `frameworks/native/libs/ui/GraphicBuffer.cpp` locally (keep
   `handle`/`mWrappedBuffer` alive) behind a property or a device-specific
   `#ifdef`. Test: rebuild `libui`, rerun the window/`eglSwapBuffers` probe in
   `b8000-egltest`, watch for a NULL `handle` vs a fresh SIGSEGV.

2. **Make the MTK EGL driver actually reachable in `/vendor/lib/egl`.**
   Rationale: on 8.1 the loader ignores `egl.cfg` and picks the first
   `libEGL_*.so` it finds; our `device.mk` copies SwiftShader but never
   `prebuilt/vendor/lib/egl/libEGL_mtk.so` / `libGLESv2_mtk.so` /
   `libGLESv1_CM_mtk.so`. Test: after boot `ls -l /vendor/lib/egl` and look for
   `loaded /vendor/lib/egl/libEGL_mtk.so` in `logcat -s libEGL`; a matching
   `libGLESv2_mtk.so` is required or the loader mixes drivers.

3. **Adopt ME173X's `pvrsrvctl`-from-source approach instead of the non-PIE blob.**
   Rationale: their 12-line `pvrsrvctl.c` + `-lsrv_init -lsrv_um` is PIE and runs
   as an init `oneshot` service; our tree still declares a service for the
   non-PIE prebuilt (`/system/vendor/bin/pvrsrvctl --no-module --start`) that the
   8.1 linker rejects, plus the `b8000-gpu-init` workaround. Test: build the tiny
   PIE binary, remove/disable `b8000-gpu-init`, verify `SrvInit()` returns 0 from
   the init service log and `/dev/pvrsrvkm` stays open.

4. **Keep the kernel/userspace DDK build numbers in lockstep, and treat the
   ME173X kernel as reference-only.**
   Rationale: their kernel is 1.9@2564405, ours is 1.12@2824438; the blobs check
   equality in `PVRSRVInitSrvConnect`. Test: `b8000-gpu-init` exit code, plus
   dmesg for `SGXConnectionCheck` / `PVRSRV_ERROR_DDK_VERSION_MISMATCH`.

5. **Audit `/dev/pvr_sync` and node permissions.**
   Rationale: ME173X's `ueventd` grants `pvr_sync` to `system:graphics`, while
   its init rc has the `pvr_sync` chmod commented out; ours has 0666 root:root
   rules but the node may not exist if the kernel config lacks PVR sync. Test:
   `ls -lZ /dev/pvr*` and check the kernel config for the sync/`pvr_sync` option.

6. **Keep `TARGET_RUNNING_WITHOUT_SYNC_FRAMEWORK := true` (already matched).**
   Rationale: both trees disable present-fence handling; verified consumer
   `services/surfaceflinger/Android.mk:85`. Test: confirm
   `DEBUG_RUNNING_WITHOUT_SYNC_FRAMEWORK` behaviour / no fence waits in SF
   traces.

7. **If HWC is the next blocker, compare against ME173X's HWC1-era blobs, not
   HWC2.** Rationale: they run HWC1 with `BOARD_NEEDS_OLD_HWC_API` (a variable
   that is dead on 14.1) and `MTK_HWC_VERSION := 1.0`; we already set
   `TARGET_USES_HWC2 := false`. Test: `dumpsys SurfaceFlinger` on ME173X port is
   not available to us; instead check our `hwcomposer.mt6589.so` load and
   `TARGET_USES_HWC2` path in `SurfaceFlinger_hwc1.cpp`.

8. **Do not copy `COMMON_GLOBAL_CFLAGS` lines from their `BoardConfig.mk`.**
   Rationale: `build/core/config.mk:675-680` turns any device-set
   `COMMON_GLOBAL_CFLAGS` into `$(error bailing...)` on N+. Test: `m` fails
   immediately with "Device configurations are no longer allowed to change the
   global flags".

9. **Consider their `libmtkshim` trick for `int`→`uint32_t` mangled symbols.**
   Rationale: `GraphicBufferMapper::lock`/`lockYCbCr` changed parameter types
   between releases; their shim exports the old mangled name and forwards. Our
   `libb8000_gfxshim` solves a different set (`libui` constructors, `CallStack`,
   `ifc_set_throttle`), so keep both techniques in mind. Test: `readelf -d
   libsrv_um.so | grep NEEDED` plus `nm -D --undefined-only` after any libui
   change.

10. **Treat ME173X's `sepolicy/` as a template, not as a drop-in.**
    Rationale: their `BOARD_SEPOLICY_DIRS` is commented out and the
    `file_contexts` path does not match the installed `pvrsrvctl` path. Under
    8.1, add explicit `pvrsrvctl`-equivalent rules (sys_admin, sys_module,
    `gpu_device` chr_file rw) and label `/vendor/bin/...` correctly. Test:
    `dmesg | grep avc` after starting the GPU init service.
