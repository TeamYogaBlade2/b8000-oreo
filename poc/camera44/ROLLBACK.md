# 相机桥：改动清单、回滚与故障处置（2026-11-25）

> 当时状态（2026-11-25 收尾）：**设备已完全回滚到相机移植之前**，
> 源码树也是干净的。本文记录这次动过什么、怎么回滚、以及遇到的两个问题。
>
> **注意：这是历史文档。** 设备后来重新部署了相机桥，2026-12-06 的实机
> 状态是「预览/拍照/对焦/录像 + CameraX 扫码可用」（见
> `../CAMERA-PORT.md` §0/§0.1/§0.2/§0.3）。
> 本文现在只作为回滚清单和两个问题（HAL 堆损坏、`liblog.so` 覆盖）的
> 处置手册保留。

## 0. 回滚后的状态（历史，2026-11-25）

| 项目 | 状态 |
|---|---|
| `/system` 相机相关文件 | 无（provider / impl / proxy / host / rc / 测试 rc 全部删除，2026-11-26 最终回滚并验证） |
| `/system/vendor/manifest.xml` | 原始版本，md5 `e686a22d540e8c417e8f592bce32d7fd` |
| `/data/cam44`、`/data/misc/camera` | 已删除（2026-11-26 最终回滚） |
| OpenCamera SharedPreferences | 已还原成改动前的原文（不含 `using_camera2`） |
| `dumpsys media.camera` | `Number of camera devices: 0` |
| `init.svc.camera-provider-2-4` / `camera44-host` | 空（服务不存在） |
| `pgrep -c crash_dump32` | 0 |
| 空转稳定性 | 长时间 uptime 持续增长、无卡死、`crash_dump32`=0 |
| `git -C device/lenovo/b8000 status` | 空（= HEAD `96fe42d`） |

## 1. 源码改动（全部可还原）

| 位置 | 改动 | 还原方式 |
|---|---|---|
| `device/lenovo/b8000/device.mk` | 曾加 camera provider 的 rc/包 | `git -C device/lenovo/b8000 checkout -- device.mk` |
| `device/lenovo/b8000/rootdir/manifest.xml` | 曾加 `ICameraProvider/legacy/0` | 同上 `checkout -- rootdir/manifest.xml` |
| `system/core/init/init.cpp` | 曾把 `b8000_dbg()` 临时改成写 `/dev/kmsg` | 已手工还原为空函数 `(void)msg;`（该文件不在 git 里） |
| `b8000-work/docs/CAMERA-PORT.md` | 新增 §6/§7（设计与两个问题） | `git -C b8000-work checkout -- CAMERA-PORT.md` |
| `b8000-work/poc/camera44/bridge/` | 桥的全部源码（未跟踪，不参与构建） | 删目录即可 |

`device/lenovo/b8000` 里曾经新增的 `camera44/`、`rootdir/camera-provider-2-4.rc`
已经移出到 `b8000-work/poc/camera44/bridge/`，设备树保持干净。

## 2. 设备 `/system` 改动清单（TWRP）

新增文件（全部删除即恢复）：

```
/system/vendor/bin/camera44_host
/system/vendor/bin/hw/android.hardware.camera.provider@2.4-service
/system/vendor/lib/hw/camera.default.so
/system/vendor/lib/hw/android.hardware.camera.provider@2.4-impl.so
/system/vendor/lib/camera.device@1.0-impl.so
/system/vendor/lib/camera.device@3.2-impl.so
/system/vendor/lib/camera.device@3.3-impl.so
/system/etc/init/camera-provider-2-4.rc
（早期还放过 /system/vendor/etc/init/camera44-host.rc 等，已一并删除）
```

被改写的文件（需要还原内容）：

```
/system/vendor/manifest.xml
  ← git show HEAD:rootdir/manifest.xml（2075 字节，
     md5 e686a22d540e8c417e8f592bce32d7fd）
```

回滚脚本（TWRP 里 `sh <脚本>`）：

```sh
mount /system
rm -f /system/vendor/bin/camera44_host
rm -f /system/vendor/bin/hw/android.hardware.camera.provider@2.4-service
rm -f /system/vendor/lib/hw/camera.default.so
rm -f /system/vendor/lib/hw/android.hardware.camera.provider@2.4-impl.so
rm -f /system/vendor/lib/camera.device@1.0-impl.so
rm -f /system/vendor/lib/camera.device@3.2-impl.so
rm -f /system/vendor/lib/camera.device@3.3-impl.so
rm -f /system/etc/init/camera-provider-2-4.rc
cp /data/local/tmp/manifest.xml /system/vendor/manifest.xml   # 原始 manifest
chmod 644 /system/vendor/manifest.xml
chcon u:object_r:vendor_configs_file:s0 /system/vendor/manifest.xml
sync
md5sum /system/vendor/manifest.xml      # 必须是 e686a22d540e8c417e8f592bce32d7fd
umount /system
```

## 3. 设备 `/data` 改动（Android 运行时即可清）

```
/data/cam44/                4.4 依赖闭包 + 打过补丁的 camera.default.so + compat
/data/misc/camera/          桥的日志目录
/data/local/tmp/            相机相关的测试程序/日志/临时 rc（camera44_*、cam44*、
                            proxy_test、frame_*.bin、*.log、camtest*.rc、zz*.rc…）
```

应用数据：**OpenCamera 的 SharedPreferences 被改过**（`using_camera2=false`），
原文（改动前）是：

```xml
<?xml version='1.0' encoding='utf-8' standalone='yes' ?>
<map>
    <boolean name="done_first_time" value="true" />
    <boolean name="preference_face_detection" value="false" />
    <string name="save_location_history_0">OpenCamera</string>
    <int name="latest_version" value="96" />
    <string name="preference_timer">0</string>
    <string name="preference_burst_mode">1</string>
    <int name="save_location_history_size">1</int>
    <string name="preference_burst_interval">0</string>
</map>
```

路径：`/data/data/net.sourceforge.opencamera/shared_prefs/
net.sourceforge.opencamera_preferences.xml`，属主 `u0_a58:u0_a58`。

## 4. 问题一：crash_dump32 无限递归 ⇒ 整机卡死

症状：`adb shell` 不响应，`last_kmsg` 里 kswapd / crash_dump32 在
`i_mmap_mutex` 互等；`pgrep -c crash_dump32` 能到几百。

机制：bionic 崩溃处理器用 `execl()` 起 `/system/bin/crash_dump32`，
**继承环境变量**；我们的 host 带着 `LD_LIBRARY_PATH=/data/cam44`，
而早期又把 compat 复制成了 `/data/cam44/liblog.so`（缺
`__android_log_is_debuggable` 等）→ crash_dump32 链接失败 SIGABRT →
再触发 crash_dump → 无限自我复制 → 内存耗尽 → 内核卡死。

处置：

```sh
su 0 sh -c "stop tombstoned; killall -9 crash_dump32"   # 先停 tombstoned，否则边杀边生
```

⚠️ 2026-11-25 实测补充：

- 这个链条**不是靠 tombstoned 维持的**：每个 crash_dump32 自己崩溃后又
  exec 一个新的 crash_dump32（PPID 链），停 tombstoned 只能阻止"外部"触发。
- 大量进程会卡在**不可中断睡眠**（`kill -9` 排队但进程不消失），
  进程表被占满 → 整机卡死，只能断电重启。
- **真正的修复是让 crash_dump32 能链接成功**：删掉/补齐
  `/data/cam44/liblog.so`。实测删掉后，递归链立刻停止（0 个 crash_dump32）。

### 4.1 开机就出现风暴的原因（已找到并修掉）

早期做对照实验时在 `/system/etc/init` 留下了测试用 rc：
`camtest2.rc`、`t1.rc` 等带 `setenv LD_LIBRARY_PATH /data/cam44`
（`t1.rc` 还有 `setenv LD_PRELOAD .../cam44_compat.so`）。
这些服务每次开机都会以污染环境启动进程，一旦有进程崩溃，
就触发 crash_dump32 的铁链。**已全部删除**，并加了检查：

```sh
grep -rl "LD_LIBRARY_PATH\|LD_PRELOAD" /system/etc/init/ /system/vendor/etc/init/
# 只应看到 AOSP 自带的 b8000-perf.rc(注释)/surfaceflinger.rc
```

根治：**不要覆盖系统 liblog**（4.4 库只需要 4 个日志符号，compat 已 stub）
+ 宿主 `main()` 里 `unsetenv("LD_PRELOAD"/"LD_LIBRARY_PATH")`。

## 4.2 问题二：长时间 preview / close 触发 MTK HAL 堆损坏

现象：provider 路径下 OpenCamera 取景十几秒后 host 崩溃，
`libcamalgo.so` 的 `drvb_error` 里 PC 落到 `0xddeeaadc`
（MTK 的 `0xddeeaadd` 哨兵）→ 说明 host 堆已损坏。

怀疑点：我们给 HAL 的 `camera_memory_t::release` 真的 `free()`，
而 MTK 会重复 release / release 后继续用（每帧 32 字节 metadata）。
已改成"只记录不释放"，**尚未验证**。

## 5. 上机测试结果（2026-11-25 晚，/data-only 原型）

在**不改 /system** 的前题下验证（host/client/闭包都在 /data/cam44）：

| 项目 | 结果 |
|---|---|
| blob 补丁（`camera.default.so` + `libcam_utils.so` 的 platform 路径） | ✅ |
| 4.4 HAL 加载 / 枚举 | ✅ `cameras=1`（`facing=0`、`devver=0x100`） |
| `open(0)` / `close` | ✅ `open(0)=0`（close 后 host 会在 MTK 内部崩，见下） |
| 影子 liblog（符号齐全） | ✅ `check_logshim.sh` 通过（10/10） |
| 污染环境下崩溃 → crash_dump32 | ✅ 正常链接、无 `CANNOT LINK`、**无递归风暴**（实测 0 个残留） |
| `DT_RUNPATH` 方案 | ❌ bionic namespace accessibility 拒绝 /data；`patchelf` 还会破坏这些库 |
| MTK HAL `close()` | ❌ 崩溃在 `drvb` 哨兵 `0xddeeaadd`（堆已被破坏） |

`crashtest` 用 `write`+空指针写，带
`LD_LIBRARY_PATH=/data/cam44 LD_PRELOAD=.../cam44_compat.so` 运行，
logcat 只有一条 `Fatal signal 11 ... (crashtest)`，之后系统正常 ——
说明"崩溃 → 整机卡死"这条链路已经被掐断。

## 5.1 B 方案（复制式窗口桥）上机结果

在 `/data` 里用 `wnd_test`（自带一个 `preview_stream_ops` 假窗口，模拟 8.1
的 `CameraPreviewWindow`）验证 host→proxy→窗口 的链路：

| 观察 | 结论 |
|---|---|
| `set_preview_window` → host `set_preview_window=0` | ✅ 转发正常 |
| `start_preview` 返回 0 | ✅ |
| MTK 只 `dequeue_buffer` 1 次，从不 `enqueue_buffer` | ❌ 没有帧 |
| 内核 dmesg 里没有 ISP/sensor 启动记录 | ❌ ISP 没起来 |
| 用 **8.1 gralloc** 分配 preview buffer | MTK 崩在 `libcam.client.so+0x44001`（`[r0+24]==NULL`，`NSDisplayClient::StreamImgBuf`）——它按 **4.4 private_handle_t** 布局解析 handle |
| 用 **4.4 gralloc**（从 4.4 镜像抽 `gralloc.default.so`）分配 | 不崩了，但同样只 dequeue 不 enqueue |
| mapper lock 改走"分配它的那个 gralloc" | 必须这样做；否则 4.4 libui 内部 `hw_get_module` 会拿到 8.1 gralloc |

结论：**B 方案的前半段（窗口转发、帧复制）已经通了，卡在 MTK 的
`NSDisplayClient` 没有把 preview 跑起来**（ISP 未启动）。需要 MTK 自己的
日志才能定位，但 4.4 HAL 的日志入口 `__xlog_buf_printf` 在影子 liblog 里
被静默，转发到真 liblog 会让 host 崩（`open=-1002`），目前只能用
"vsnprintf 后写文件"的土办法，而且 tag 参数签名对不上（输出是乱码）。

**重要**：之前的"内部窗口 + 不转发帧"版本（见 §5）虽然看不到预览，
但 `take_picture` 能出合法 JPEG。也就是说"拍照可用"不依赖 B。

## 6. 工具链注意事项

- `/data` 的写入：**在 Android 里 `adb push` 到 `/data/local/tmp` 再
  `su cp`** 最可靠。TWRP 里读 `/data/local/tmp` 偶尔会"看不到"
  刚推上去的文件（重新 `mount /data` 或重进一次 TWRP 即可）。
- 大文件（>5 MB）走**网络 adb**（`adb tcpip 5555` + `adb connect <设备IP>:5555`），
  不要用 USB（这台机器 USB push >5 s 会截断）。
- TWRP 里每次写完 `/system` 都要 `sync` + `md5sum` 核对。
- 只用 `adb reboot recovery` 进 TWRP（按键可能进原厂 recovery）。
- `ParseConfigDir` **不按扩展名过滤**：`/system/etc/init` 下任何普通文件
  都会被解析，`.rc.off` 也一样会生效，禁用服务必须真正删除/移出该目录。

## 7. 最终回滚记录（2026-11-26）

应用户要求把设备完全复原到相机移植之前，已执行并验证：

- `/system`：删除 provider 2.4 service + impl + 4 个 camera.device impl +
  proxy (`camera.default.so`) + host + 所有相关 rc（含早期测试 rc
  camtest/t1/t2/t3/zz1/zz2/zz3），`manifest.xml` 还原为 git HEAD 版本
  （md5 `e686a22d540e8c417e8f592bce32d7fd`）。
- `/data`：删除 `/data/cam44`、`/data/misc/camera` 及 `/data/local/tmp`
  下所有相机测试文件；OpenCamera SharedPreferences 还原为原文。
- 重启验证：`dumpsys media.camera` = **0 台相机**；
  `init.svc.camera-provider-2-4`/`camera44-host` 均为空；
  `crash_dump32` = 0；系统正常、内存 218 MB 空闲。
- 源码：`device/lenovo/b8000` 已 checkout 回 HEAD `96fe42d`（status 空）。
  所有桥源码/脚本/逆向记录仅保留在 `b8000-work/poc/camera44/`（未跟踪）。
- **没有任何 git 提交**（遵守"实机验证前不提交"的要求）。
