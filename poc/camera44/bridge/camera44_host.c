/* camera44_host: load the private 4.4.2 MTK camera HAL and expose it over a
 * Unix socket to the 8.1 HAL1 proxy.
 *
 * Control socket: one request per connection (serialized HAL access).
 * Event socket:   the proxy subscribes once; notify/data callbacks are pushed
 *                 here from the HAL's own threads.
 */
#include "cam44_bridge.h"

extern void *dlopen(const char *filename, int flag);
extern void *dlsym(void *handle, const char *symbol);
extern char *dlerror(void);
extern int socket(int domain, int type, int protocol);
extern int bind(int fd, const void *addr, unsigned int len);
extern int listen(int fd, int backlog);
extern int accept(int fd, void *addr, unsigned int *len);
extern long read(int fd, void *buf, size_t n);
extern long write(int fd, const void *buf, size_t n);
extern int close(int fd);
extern int unlink(const char *path);
extern int chmod(const char *path, int mode);
extern void *malloc(size_t n);
extern void free(void *p);
extern void *memcpy(void *d, const void *s, size_t n);
extern void *memset(void *s, int c, size_t n);
extern unsigned long strlen(const char *s);
extern int printf(const char *fmt, ...);
extern int setvbuf(void *stream, char *buf, int mode, size_t size);
#define SOCK_NAME "camera44"
/* 抽象 socket：sun_path[0]=0，避免 /data 目录的权限/标签问题 */
#define SOCK_ADDRLEN (2 + 1 + 9)

extern void *stdout;
extern int open(const char *path, int flags, int mode);
extern int ioctl(int fd, unsigned long req, ...);
extern int usleep(unsigned int usec);
extern void _exit(int status);
extern int unsetenv(const char *name);
extern int __system_property_set(const char *key, const char *value);
extern void *mmap(void *addr, size_t len, int prot, int flags, int fd, long off);
extern int munmap(void *addr, size_t len);
#define PROT_READ 1
#define PROT_WRITE 2
#define MAP_SHARED 1
#define MAP_FAILED ((void *)-1)
static void *(*g_preview_window)(void);
/* preview 状态跟踪：8.1 的 HAL1 调用序列有两个问题：
 *  1) start_preview 在 set_preview_window 之前（标准 HAL1 是反的），
 *     4.4 HAL 在没有窗口时 start，DisplayClient/3A 初始化不完整，
 *     AfMgr::init 里 m_pMcuDrv 一直为 NULL，AF 马达不驱动；
 *  2) disconnect 时会连续 stop_preview 2-3 次，每次都触发
 *     MTK AfMgr::uninit 清空 m_pMcuDrv。
 * 这里对这三个 op 做“预置 + 幂等”，把 8.1 的抖动挡在 4.4 HAL 之外。 */
static int g_preview_running;
static int g_pw_set;
/* MTK lens 校准初始化：libfeatureio 正常情况下应在 sensor 初始化后调用
 * LensCustomInit()，把静态 LensList 拷到 LensInitFunc 表，之后
 * GetLensDefaultPara() 才能拿到有效的 lens 行程（infPos/macroPos），
 * 驱动才会下发 SETINFPOS/SETMACROPOS 给 /dev/FM50AF。8.1 桥下这一步
 * 被漏掉，导致 MOVETO 的 DAC 值对 VCM 无意义、马达不动。这里显式补调。 */
static int (*g_lens_custom_init)(void);
static int (*g_fm50_get_default)(void *buf, unsigned int size);
static void *(*g_afmgr_get_instance)(void);

typedef struct camera_module {
	hw_module_t common;
	int (*get_number_of_cameras)(void);
	int (*get_camera_info)(int camera_id, struct camera_info *info);
	int (*set_callbacks)(const void *callbacks);
	void (*get_vendor_tag_ops)(void *ops);
	int (*open_legacy)(const struct hw_module_t *module, const char *id,
			   u32 halVersion, struct hw_device_t **device);
	int (*set_torch_mode)(const char *camera_id, int enabled);
	int (*init)(void);
} camera_module_t;

static camera_module_t *g_module;
static void *g_hal;
static camera_device_t *g_dev;
static unsigned long (*g_meta_size)(const void *);
static unsigned char g_meta[65536];
static int g_evt_fd = -1;
static unsigned int g_evt_mu;
extern int pthread_mutex_lock(unsigned int *m);
extern int pthread_mutex_unlock(unsigned int *m);


/* ---- crash guard: log and exit instead of letting crash_dump fork (the
 * device panics when crash_dump hits OOM). ---- */

#define SIGSEGV_N 11
#define SIGABRT_N 6
#define SIGBUS_N 7

struct bsa {
	void (*sa_handler)(int);
	unsigned long sa_mask;
	unsigned long sa_flags;
	void (*sa_restorer)(void);
};

static void puth(unsigned long v)
{
	char b[9];
	int i;

	for (i = 7; i >= 0; i--) {
		unsigned long d = v & 0xf;

		b[i] = d < 10 ? ('0' + d) : ('a' + d - 10);
		v >>= 4;
	}
	write(2, b, 8);
}

static void crash_handler(int sig, void *info, void *uc)
{
	unsigned long *u = (unsigned long *)uc;
	static char mbuf[65536];
	int fd;
	long n, total = 0;

	(void)sig;
	(void)info;
	write(2, "HOST_CRASH pc=", 14); puth(u[23]);
	write(2, " lr=", 4); puth(u[22]);
	write(2, " sp=", 4); puth(u[21]);
	write(2, " fault=", 7); puth(u[25]);
	write(2, "\n--maps--\n", 10);
	fd = open("/proc/self/maps", 0, 0);
	if (fd >= 0) {
		while (total < (long)sizeof(mbuf) - 1) {
			n = read(fd, mbuf + total, sizeof(mbuf) - 1 - total);
			if (n <= 0)
				break;
			total += n;
		}
		if (total > 0)
			write(2, mbuf, total);
		close(fd);
	}
	_exit(9);
}

static void install_crash_guard(void)
{
	struct bsa sa;
	extern int sigaction(int, const void *, void *);

	memset(&sa, 0, sizeof(sa));
	sa.sa_flags = 4;	/* SA_SIGINFO */
	sa.sa_handler = (void (*)(int))crash_handler;
	sigaction(SIGSEGV_N, &sa, 0);
	sigaction(SIGABRT_N, &sa, 0);
	sigaction(SIGBUS_N, &sa, 0);
}

static int full_read(int fd, void *buf, size_t n)
{
	unsigned char *p = buf;

	while (n) {
		long r = read(fd, p, n);

		if (r <= 0)
			return -1;
		p += r;
		n -= r;
	}
	return 0;
}

static int full_write(int fd, const void *buf, size_t n)
{
	const unsigned char *p = buf;

	while (n) {
		long r = write(fd, p, n);

		if (r <= 0)
			return -1;
		p += r;
		n -= r;
	}
	return 0;
}

static int send_reply(int fd, s32 ret, const void *data, u32 len)
{
	struct msg_rep rep;

	rep.ret = ret;
	rep.len = len;
	if (full_write(fd, &rep, sizeof(rep)))
		return -1;
	if (len && data)
		return full_write(fd, data, len);
	return 0;
}

static void evt_push(u32 type, u32 a, u32 b, const void *data, u32 len)
{
	struct evt_hdr h;
	int fd = g_evt_fd;

	if (fd < 0)
		return;
	pthread_mutex_lock(&g_evt_mu);
	h.type = type;
	h.a = a;
	h.b = b;
	h.len = len;
	if (full_write(fd, &h, sizeof(h)) || (len && data && full_write(fd, data, len))) {
		printf("host: evt_push FAILED type=0x%x len=%u\n", type, len);
		g_evt_fd = -1;
	}
	pthread_mutex_unlock(&g_evt_mu);
}

/* ---- 预览帧 -> 8.1 窗口（由 proxy 复制进 CameraPreviewWindow） ---- */

static void host_geometry(int width, int height, int format)
{
	struct geometry g;

	g.width = (u32)width;
	g.height = (u32)height;
	g.format = (u32)format;
	printf("host: geometry %dx%d fmt=0x%x\n", width, height, format);
	evt_push(EVT_GEOMETRY, 0, 0, &g, sizeof(g));
}

static void host_preview_frame(const void *data, unsigned long len,
			       int width, int height, int stride, int format)
{
	struct preview_hdr ph;
	u8 *buf;
	u32 total = (u32)len + sizeof(ph);

	static int npv;
	if (!data || !len)
		return;
	if (npv < 5) { npv++; printf("host: preview_frame #%d len=%lu fd=%d\n", npv, len, g_evt_fd); }
	buf = malloc(total);
	if (!buf)
		return;
	ph.width = (u32)width;
	ph.height = (u32)height;
	ph.stride = (u32)stride;
	ph.format = (u32)format;
	memcpy(buf, &ph, sizeof(ph));
	memcpy(buf + sizeof(ph), data, (size_t)len);
	evt_push(EVT_PREVIEW, 0, 0, buf, total);
	free(buf);
}

/* ---- callbacks given to the 4.4 HAL ---- */

/* mmap 的 ION/ashmem buffer 跟踪。MTK 4.4 HAL 会重复 release / release
 * 后继续使用同一块 camera_memory（32B metadata 每帧都这样），所以不能
 * 在 release 回调里直接 munmap。这里只记录，等 stop_recording / close
 * 时统一回收录像用的大块 buffer；小 metadata/JPEG 仍按原策略不 free。 */
#define MAX_MMAP_RECS 64
struct mmap_rec {
	void *ptr;
	size_t total;
	int video;
};
static struct mmap_rec g_mmap_recs[MAX_MMAP_RECS];
static int g_mmap_n;

static struct mmap_rec *mmap_find(const void *ptr)
{
	int i;

	for (i = 0; i < g_mmap_n; i++)
		if (g_mmap_recs[i].ptr == ptr)
			return &g_mmap_recs[i];
	return 0;
}

static void mmap_add(void *ptr, size_t total)
{
	if (g_mmap_n >= MAX_MMAP_RECS)
		return;
	g_mmap_recs[g_mmap_n].ptr = ptr;
	g_mmap_recs[g_mmap_n].total = total;
	g_mmap_recs[g_mmap_n].video = 0;
	g_mmap_n++;
}

static void mmap_del(struct mmap_rec *r)
{
	munmap(r->ptr, r->total);
	*r = g_mmap_recs[--g_mmap_n];
}

static void mmap_free_video(void)
{
	int i;

	for (i = 0; i < g_mmap_n; ) {
		if (g_mmap_recs[i].video) {
			printf("host: munmap video buffer %p size=%lu\n",
			       g_mmap_recs[i].ptr,
			       (unsigned long)g_mmap_recs[i].total);
			mmap_del(&g_mmap_recs[i]);
		} else {
			i++;
		}
	}
}

static void mmap_free_all(void)
{
	while (g_mmap_n > 0)
		mmap_del(&g_mmap_recs[g_mmap_n - 1]);
}

/* 不要真的 free：MTK 4.4 HAL 会重复 release / release 后继续使用同一块
 * camera_memory（每帧 32 字节的 metadata 就是这样），真的 free 会造成堆损坏，
 * 之后 libcamalgo 的 drvb 校验路径会跳飞（PC 落到 0xddeeaadc 这类哨兵地址）。
 * 这些缓冲很小（metadata 32B，JPEG 几百 KB），泄漏可接受。
 * 录像的大块 ION buffer 不在这里释放（release 可能每帧调用），由
 * stop_recording / close 统一 munmap，见 mmap_free_video()。 */
static int g_release_count;

static void host_mem_release(camera_memory_t *mem)
{
	if (!mem)
		return;
	if ((g_release_count++ % 100) == 0)
		printf("host: release #%d size=%lu (kept)\n", g_release_count,
		       (unsigned long)mem->size);
}

static camera_memory_t *host_get_memory(int fd, size_t size, unsigned int num,
					void *user)
{
	camera_memory_t *mem;
	void *p = 0;
	size_t total;

	(void)user;
	if (!size)
		size = 1;
	if (num < 1)
		num = 1;
	total = size * num;
	printf("host: get_memory fd=%d size=%lu num=%u\n", fd,
	       (unsigned long)size, num);
	if (fd >= 0) {
		p = mmap(0, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (p == MAP_FAILED) {
			printf("host: get_memory mmap fd=%d total=%lu failed\n", fd,
			       (unsigned long)total);
			p = 0;
		} else {
			printf("host: get_memory mapped fd=%d total=%lu at %p\n", fd,
			       (unsigned long)total, p);
			mmap_add(p, total);
		}
	}
	if (!p)
		p = malloc(total);
	mem = malloc(sizeof(*mem));
	if (!mem) {
		free(p);
		return 0;
	}
	mem->data = p;
	if (!mem->data) {
		free(mem);
		return 0;
	}
	mem->size = size;
	mem->handle = 0;
	mem->release = host_mem_release;
	return mem;
}


static void dump_frame(u32 type, const void *data, u32 len)
{
	static const char hex[] = "0123456789abcdef";
	char path[64] = "/data/local/tmp/frame_";
	int i = 22;
	int fd;
	u32 v = type;

	path[i++] = hex[(v >> 28) & 0xf];
	path[i++] = hex[(v >> 24) & 0xf];
	path[i++] = hex[(v >> 20) & 0xf];
	path[i++] = hex[(v >> 16) & 0xf];
	path[i++] = hex[(v >> 12) & 0xf];
	path[i++] = hex[(v >> 8) & 0xf];
	path[i++] = hex[(v >> 4) & 0xf];
	path[i++] = hex[v & 0xf];
	path[i++] = '.';
	path[i++] = 'b';
	path[i++] = 'i';
	path[i++] = 'n';
	path[i] = 0;
	fd = open(path, 0x241 /*O_WRONLY|O_CREAT|O_TRUNC*/, 0666);
	if (fd < 0)
		return;
	full_write(fd, data, len);
	close(fd);
	printf("host: dumped %s (%u bytes)\n", path, len);
}

static void host_notify(int32_t msg_type, int32_t ext1, int32_t ext2, void *user)
{
	s32 p[2];
	(void)user;
	p[0] = ext1;
	p[1] = ext2;
	printf("host: notify type=0x%x ext1=%d ext2=%d\n", msg_type, ext1, ext2);
	evt_push(EVT_NOTIFY, (u32)msg_type, 0, p, sizeof(p));
}

static void host_data(int32_t msg_type, const camera_memory_t *data,
		      unsigned int index, void *metadata, void *user)
{
	(void)metadata;
	(void)user;
	if (!data || !data->data)
		return;
	printf("host: data type=0x%x index=%u size=%lu\n", msg_type, index,
	       (unsigned long)data->size);
	if (data->size > 1024)
		dump_frame((u32)msg_type, data->data, (u32)data->size);
	/* JPEG 消息(0x80000000)：先在 host 侧裁出真正的 SOI..EOI，
	 * 避免 proxy 侧因 socket 读不完整而找不到 EOI。 */
	if (msg_type == (int32_t)0x80000000 && data->size > 16) {
		u32 start = 0, end = 0, i;
		const u8 *p = data->data;
		u32 sz = (u32)data->size;

		for (i = 0; i + 1 < sz && i < 64; i++) {
			if (p[i] == 0xff && p[i + 1] == 0xd8) { start = i; break; }
		}
		for (i = sz; i > start + 1; i--) {
			if (p[i - 1] == 0xd9 && p[i - 2] == 0xff) { end = i; break; }
		}
		if (end > start) {
			printf("host: jpeg crop %u..%u (n=%u)\n", start, end, end - start);
			evt_push(EVT_DATA, (u32)msg_type, index,
				 p + start, end - start);
			return;
		}
	}
	evt_push(EVT_DATA, (u32)msg_type, index, data->data, (u32)data->size);
}

static long g_vf_released;
static int g_vf_dumped;

static void host_data_ts(long long timestamp, int32_t msg_type,
			 const camera_memory_t *data, unsigned int index,
			 void *user)
{
	u8 *buf;
	u32 len;
	(void)user;
	if (!data || !data->data)
		return;
	{
		struct mmap_rec *r = mmap_find(data->data);

		if (r)
			r->video = 1;
	}
	len = (u32)data->size;
	if (!g_vf_dumped) {
		u32 i;
		int fd;

		g_vf_dumped = 1;
		printf("host: vframe first32:");
		for (i = 0; i < 32 && i < len; i++)
			printf(" %02x", ((const u8 *)data->data)[i]);
		printf("\n");
		fd = open("/data/local/tmp/vframe_host.bin",
			  0x241 /*O_WRONLY|O_CREAT|O_TRUNC*/, 0666);
		if (fd >= 0) {
			full_write(fd, data->data, len);
			close(fd);
			printf("host: vframe dumped %u bytes\n", len);
		}
	}
	buf = malloc(len + 8);
	if (!buf)
		return;
	memcpy(buf, &timestamp, 8);
	memcpy(buf + 8, data->data, len);
	printf("host: data_ts type=0x%x index=%u size=%u\n", msg_type, index, len);
	evt_push(EVT_DATA_TS, (u32)msg_type, index, buf, len + 8);
	free(buf);
	/* 必须把 4.4 HAL 的录像 buffer 还回去。数据已经拷进 socket，立刻释放
	 * 是安全的；不释放的话 MTK HAL 的录像 ring 用满（实测 10 帧）就不再
	 * 回调，CameraSource 永远等不到帧，MediaRecorder.stop() 也会死锁。
	 * 4.4 framework 的传参就是 IMemory::pointer()（即 data->data）。 */
	if (g_dev && g_dev->ops && g_dev->ops->release_recording_frame) {
		g_dev->ops->release_recording_frame(g_dev, data->data);
		if (!(++g_vf_released % 60))
			printf("host: released %ld video frames\n", g_vf_released);
	}
}

/* ---- HAL loading ---- */

static int hal_load(void)
{
	if (g_module)
		return 0;
	g_hal = dlopen("/data/cam44/camera.default.so", 2 /*RTLD_NOW*/);
	if (!g_hal) {
		printf("host: dlopen hal failed: %s\n", dlerror());
		return -1;
	}
	g_module = (camera_module_t *)dlsym(g_hal, "HMI");
	if (!g_module) {
		printf("host: dlsym HMI failed: %s\n", dlerror());
		return -1;
	}
	{
		/* libcameracustom 是 HAL 的依赖，加载时已把静态 LensList 初始化
		 * （.init_array constructor）。这里再拿它的 LensCustomInit，
		 * 在 open 后显式调用一次，补上 8.1 桥下漏掉的 lens 校准初始化。 */
		void *lc = dlopen("/data/cam44/libcameracustom.so", 2 /*RTLD_NOW*/);

		if (lc)
			g_lens_custom_init = (int (*)(void))
				dlsym(lc, "_Z14LensCustomInitv");
		if (lc)
			g_fm50_get_default = (int (*)(void *, unsigned int))
				dlsym(lc, "_Z21FM50AF_getDefaultDataPvj");
		printf("host: LensCustomInit=%p\n", (void *)g_lens_custom_init);
		printf("host: FM50AF_getDefaultData=%p\n",
		       (void *)g_fm50_get_default);
	}
	{
		/* 诊断：AfMgr 用 SensorHal::getInfo 拿到的 sensorDev/sensorId
		 * 决定 lensSearch 能否匹配到 FM50AF。读 AfMgr 单例 +0x20/+0x24。 */
		void *fi = dlopen("/data/cam44/libfeatureio.so", 2 /*RTLD_NOW*/);

		if (fi)
			g_afmgr_get_instance = (void *(*)(void))
				dlsym(fi, "_ZN4NS3A5AfMgr11getInstanceEv");
		printf("host: AfMgr::getInstance=%p\n", (void *)g_afmgr_get_instance);
	}
	{
		void *ch = dlopen("/data/cam44/cam44_compat.so", 2);
		void (*set_sink)(void (*)(const void *, unsigned long, int, int,
					  int, int));

		g_preview_window = ch ? (void *(*)(void))
			dlsym(ch, "cam44_preview_window") : 0;
		set_sink = ch ? (void (*)(void (*)(const void *, unsigned long,
						   int, int, int, int)))
			dlsym(ch, "cam44_set_preview_sink") : 0;
		if (set_sink)
			set_sink(host_preview_frame);
		else
			printf("host: warning: preview sink missing\n");
		{
			void (*set_geom)(void (*)(int, int, int)) = ch ?
				(void (*)(void (*)(int, int, int)))
				dlsym(ch, "cam44_set_geometry_sink") : 0;

			if (set_geom)
				set_geom(host_geometry);
		}
	}
	if (!g_preview_window)
		printf("host: warning: cam44_preview_window missing\n");

	{
		void *mh = dlopen("/data/cam44/libcamera_metadata.so", 2);

		if (!mh) {
			printf("host: dlopen metadata failed: %s\n", dlerror());
			return -1;
		}
		g_meta_size = (unsigned long (*)(const void *))
			dlsym(mh, "get_camera_metadata_size");
		if (!g_meta_size) {
			printf("host: dlsym metadata size failed: %s\n", dlerror());
			return -1;
		}
	}
	printf("host: HAL loaded, camera count=%d\n",
	       g_module->get_number_of_cameras());
	return 0;
}

static int do_open(u32 id)
{
	char idstr[8];
	hw_device_t *dev = 0;
	int r;

	if (!g_dev) {
		idstr[0] = '0' + (char)(id % 10);
		idstr[1] = 0;
		if (!g_module->common.methods || !g_module->common.methods->open)
			return -1;
		r = g_module->common.methods->open(&g_module->common, idstr, &dev);
		printf("host: open(%s)=%d dev=%p\n", idstr, r, (void *)dev);
		if (r || !dev)
			return -1;
		g_dev = (camera_device_t *)dev;
		if (g_dev->ops && g_dev->ops->set_callbacks)
			g_dev->ops->set_callbacks(g_dev, host_notify, host_data,
						  host_data_ts, host_get_memory, 0);
		/* HAL open 内部已完成 sensor open（I2C/ISP/MCLK），此时补调
		 * LensCustomInit，让 GetLensDefaultPara 能返回有效 lens 行程。 */
		if (g_lens_custom_init) {
			int lr = g_lens_custom_init();

			printf("host: LensCustomInit()=%d\n", lr);
		}
		/* 2026-12-01：去掉这里的 /dev/FM50AF 标定 open/close。
		 *
		 * 原意是补 SETINFPOS/SETMACROPOS 并回读验证，但这段在相机已经
		 * 上电、HAL 还没打开镜头驱动的时候 open/close 了 FM50AF，close
		 * 会触发 FM50AF_Release()：g_sr=5 + 写 200/100（MTK 的“停放”
		 * 序列）。4.4 只在相机真正关闭、电源要断的时候才会走这段；8.1
		 * 桥在同一个会话中间走完它，芯片就停在停放状态，之后 HAL 的
		 * moveMCU 写 DAC 全部无效（I2C 仍 ACK，所以看不到任何错误）。
		 *
		 * 4.4 原厂 HAL 并没有调用 SETINFPOS/SETMACROPOS，驱动默认值
		 * INF=0 / MACRO=1023 就够 AF 用 [120,1023]，所以整段删掉。
		 * 保留上面的 LensCustomInit()（它只初始化 blob 内参数，不碰
		 * /dev/FM50AF）。 */
		if (g_fm50_get_default) {
			void *b = malloc(0x1000);

			if (b && g_fm50_get_default(b, 0x1000) == 0)
				printf("host: FM50AF default inf=%d macro=%d (not opened)\n",
				       *(int *)((char *)b + 0x0c),
				       *(int *)((char *)b + 0x08));
			if (b)
				free(b);
		}
		g_pw_set = 0;
		g_preview_running = 0;
	}
	/* 预置 preview window：8.1 会先 start_preview 再 set_preview_window，
	 * 而 4.4 HAL 的 start_preview 需要窗口才能正确初始化。bridge 用的是
	 * 自己的假窗口（cam44_preview），不依赖 app 的 Surface，可提前设置。 */
	if (!g_pw_set && g_preview_window && g_dev->ops &&
	    g_dev->ops->set_preview_window) {
		r = g_dev->ops->set_preview_window(g_dev, g_preview_window());
		printf("host: preset preview_window=%d\n", r);
		if (!r)
			g_pw_set = 1;
	}
	return 0;
}

static void do_close(void)
{
	/* HAL1 clients only call hw_device_t::close(); calling ops->release()
	 * as well double-frees in the MTK HAL. */
	printf("host: closing device %p\n", (void *)g_dev);
	if (g_dev && g_dev->common.close)
		g_dev->common.close((hw_device_t *)g_dev);
	g_dev = 0;
	g_pw_set = 0;
	g_preview_running = 0;
	printf("host: closed\n");
}

static char *g_params;

static int handle_client(int fd)
{
	struct msg_hdr h;
	static u8 payload[131072];
	struct msg_rep rep;

	memset(&rep, 0, sizeof(rep));
	if (full_read(fd, &h, sizeof(h)))
		return 0;
	if (h.len > sizeof(payload) - 1)
		return 0;
	if (h.len && full_read(fd, payload, h.len))
		return 0;
	printf("host: cmd=%u arg=%u len=%u\n", h.cmd, h.arg, h.len);
	if (hal_load()) {
		send_reply(fd, -1, 0, 0);
		return 0;
	}

	switch (h.cmd) {
	case CMD_GET_NUM:
		send_reply(fd, g_module->get_number_of_cameras(), 0, 0);
		break;

	case CMD_GET_INFO: {
		struct info_blob ib;
		camera_info_t info;
		u32 mlen = 0;

		memset(&ib, 0, sizeof(ib));
		memset(&info, 0, sizeof(info));
		ib.ret = g_module->get_camera_info ?
			g_module->get_camera_info((int)h.arg, &info) : -1;
		ib.facing = info.facing;
		ib.orientation = info.orientation;
		ib.device_version = info.device_version;
		if (info.static_camera_characteristics && g_meta_size) {
			unsigned long sz =
				g_meta_size(info.static_camera_characteristics);

			if (sz > sizeof(g_meta))
				sz = sizeof(g_meta);
			if (sz) {
				memcpy(g_meta, info.static_camera_characteristics, sz);
				mlen = (u32)sz;
			}
		}
		ib.meta_len = mlen;
		printf("host: info ret=%d facing=%d orient=%d devver=0x%x\n",
		       ib.ret, ib.facing, ib.orientation, ib.device_version);
		send_reply(fd, ib.ret, &ib, sizeof(ib));
		if (!ib.ret && mlen)
			full_write(fd, g_meta, mlen);
		break;
	}

	case CMD_OPEN:
		send_reply(fd, do_open(h.arg), 0, 0);
		break;

	case CMD_CLOSE:
		do_close();
		mmap_free_all();
		send_reply(fd, 0, 0, 0);
		break;

	case CMD_GET_PARAMS: {
		char *p = 0;

		if (g_dev && g_dev->ops && g_dev->ops->get_parameters)
			p = g_dev->ops->get_parameters(g_dev);
		if (p) {
			send_reply(fd, 0, p, (u32)strlen(p) + 1);
			if (g_dev->ops->put_parameters)
				g_dev->ops->put_parameters(g_dev, p);
		} else {
			send_reply(fd, -1, 0, 0);
		}
		break;
	}

	case CMD_SET_PARAMS: {
		int r = -1;
		payload[sizeof(payload) - 1] = 0;
		{
			char *rot = (char *)strstr((char *)payload, "rotation=");

			if (rot)
				printf("host: set_params rotation field: %.24s\n", rot);
			/* 对焦诊断：打印 focus-mode / focus-distance 能力，确认
			 * app 是否把 HAL 设成 fixed（假对焦，马达不动）。 */
			{
				char *fm = (char *)strstr((char *)payload, "focus-mode=");
				char *fd = (char *)strstr((char *)payload, "focus-distance=");

				if (fm)
					printf("host: set_params focus-mode: %.40s\n", fm);
				if (fd)
					printf("host: set_params focus-distance: %.32s\n", fd);
			}
		}

		payload[sizeof(payload) - 1] = 0;
		if (g_dev && g_dev->ops && g_dev->ops->set_parameters)
			r = g_dev->ops->set_parameters(g_dev, (const char *)payload);
		send_reply(fd, r, 0, 0);
		break;
	}

	case CMD_ENABLE_MSG:
		if (g_dev && g_dev->ops && g_dev->ops->enable_msg_type)
			g_dev->ops->enable_msg_type(g_dev, (int32_t)h.arg);
		send_reply(fd, 0, 0, 0);
		break;

	case CMD_DISABLE_MSG:
		if (g_dev && g_dev->ops && g_dev->ops->disable_msg_type)
			g_dev->ops->disable_msg_type(g_dev, (int32_t)h.arg);
		send_reply(fd, 0, 0, 0);
		break;

	case CMD_MSG_TYPE_ENABLED: {
		int r = 0;

		if (g_dev && g_dev->ops && g_dev->ops->msg_type_enabled)
			r = g_dev->ops->msg_type_enabled(g_dev, (int32_t)h.arg);
		send_reply(fd, r, 0, 0);
		break;
	}

	case CMD_START_PREVIEW: {
		int r = -1;

		/* 幂等：8.1 会重复 start，重复调用会让 MTK 3A 状态机反复 init。 */
		if (g_preview_running) {
			send_reply(fd, 0, 0, 0);
			break;
		}
		/* 确保窗口已设：8.1 的顺序是 start 在 set_window 之前。 */
		if (!g_pw_set && g_preview_window && g_dev && g_dev->ops &&
		    g_dev->ops->set_preview_window) {
			int sr = g_dev->ops->set_preview_window(g_dev,
								g_preview_window());

			printf("host: start->ensure preview_window=%d\n", sr);
			if (!sr)
				g_pw_set = 1;
		}
		if (g_dev && g_dev->ops && g_dev->ops->start_preview) {
			r = g_dev->ops->start_preview(g_dev);
			if (!r) {
				g_preview_running = 1;
				if (g_afmgr_get_instance) {
					char *am = (char *)g_afmgr_get_instance();

					if (am)
						printf("host: AfMgr sensorDev=%u sensorId=0x%x\n",
						       *(unsigned *)(am + 0x20),
						       *(unsigned *)(am + 0x24));
				}
			}
		}
		send_reply(fd, r, 0, 0);
		break;
	}

	case CMD_STOP_PREVIEW:
		/* 幂等：8.1 disconnect 会连续 stop 2-3 次，每次都触发
		 * MTK AfMgr::uninit 清空 m_pMcuDrv，导致 AF 马达失效。 */
		if (!g_preview_running) {
			send_reply(fd, 0, 0, 0);
			break;
		}
		if (g_dev && g_dev->ops && g_dev->ops->stop_preview)
			g_dev->ops->stop_preview(g_dev);
		g_preview_running = 0;
		send_reply(fd, 0, 0, 0);
		break;

	case CMD_PREVIEW_ENABLED: {
		int r = 0;

		if (g_dev && g_dev->ops && g_dev->ops->preview_enabled)
			r = g_dev->ops->preview_enabled(g_dev);
		send_reply(fd, r, 0, 0);
		break;
	}

	case CMD_TAKE_PICTURE: {
		int r = -1;

		if (g_dev && g_dev->ops && g_dev->ops->take_picture)
			r = g_dev->ops->take_picture(g_dev);
		printf("host: take_picture=%d\n", r);
		send_reply(fd, r, 0, 0);
		break;
	}

	case CMD_CANCEL_PICTURE: {
		int r = -1;

		if (g_dev && g_dev->ops && g_dev->ops->cancel_picture)
			r = g_dev->ops->cancel_picture(g_dev);
		send_reply(fd, r, 0, 0);
		break;
	}

	case CMD_AUTO_FOCUS: {
		int r = -1;

		if (g_dev && g_dev->ops && g_dev->ops->auto_focus)
			r = g_dev->ops->auto_focus(g_dev);
		send_reply(fd, r, 0, 0);
		break;
	}

	case CMD_CANCEL_AUTO_FOCUS: {
		int r = -1;

		if (g_dev && g_dev->ops && g_dev->ops->cancel_auto_focus)
			r = g_dev->ops->cancel_auto_focus(g_dev);
		send_reply(fd, r, 0, 0);
		break;
	}

	case CMD_SEND_COMMAND: {
		int r = -1;
		s32 a2 = 0;

		if (h.len >= sizeof(a2))
			memcpy(&a2, payload, sizeof(a2));
		/* 人脸检测(6/7)：MTK 的 libfeatureio 用 drvb 堆，没有 tuning
		 * 文件时初始化布局错，preview 跑几帧后就崩在 drvb_error
		 * (fault=0xddeeaadd)。我们不需要 FD，直接吞掉返回成功。 */
		if (h.arg == 6 || h.arg == 7) {
			printf("host: send_command(%u) face-detection ignored\n", h.arg);
			send_reply(fd, 0, 0, 0);
			break;
		}
		if (g_dev && g_dev->ops && g_dev->ops->send_command)
			r = g_dev->ops->send_command(g_dev, (int32_t)h.arg,
						     (int32_t)h.arg, a2);
		send_reply(fd, r, 0, 0);
		break;
	}

	case CMD_SUBSCRIBE_EVENTS:
		g_evt_fd = fd;
		send_reply(fd, 0, 0, 0);
		printf("host: event subscriber attached\n");
		return 1;	/* keep the connection open */

	case CMD_SET_PREVIEW_WINDOW: {
		int r = -1;

		/* 幂等：bridge preview window 恒定，重复 set 会让 MTK HAL
		 * 重启 preview（stop+start），进而 AfMgr uninit 破坏 AF。 */
		if (g_pw_set) {
			send_reply(fd, 0, 0, 0);
			break;
		}
		if (g_dev && g_dev->ops && g_dev->ops->set_preview_window &&
		    g_preview_window) {
			r = g_dev->ops->set_preview_window(g_dev,
							   g_preview_window());
			printf("host: set_preview_window=%d\n", r);
			if (!r)
				g_pw_set = 1;
		}
		send_reply(fd, r, 0, 0);
		break;
	}

	case CMD_START_RECORDING: {
		int r = -1;

		if (g_dev && g_dev->ops && g_dev->ops->start_recording)
			r = g_dev->ops->start_recording(g_dev);
		printf("host: start_recording=%d\n", r);
		send_reply(fd, r, 0, 0);
		break;
	}

	case CMD_STOP_RECORDING:
		if (g_dev && g_dev->ops && g_dev->ops->stop_recording)
			g_dev->ops->stop_recording(g_dev);
		printf("host: stop_recording\n");
		mmap_free_video();
		send_reply(fd, 0, 0, 0);
		break;

	case CMD_RECORDING_ENABLED: {
		int r = 0;

		if (g_dev && g_dev->ops && g_dev->ops->recording_enabled)
			r = g_dev->ops->recording_enabled(g_dev);
		send_reply(fd, r, 0, 0);
		break;
	}

	case CMD_RELEASE_RECORDING_FRAME:
		/* proxy 侧用 buffer 池管理帧内存；4.4 HAL 的内存由
		 * host_get_memory 管，这里不需要再回调 HAL。 */
		send_reply(fd, 0, 0, 0);
		break;

	case CMD_PING:
		send_reply(fd, 0x1234, 0, 0);
		break;

	default:
		send_reply(fd, -1, 0, 0);
		break;
	}
	return 0;
}

int main(void)
{
	struct sockaddr_un sa;
	int sfd;

	setvbuf(stdout, 0, 2 /*_IONBF*/, 0);
	install_crash_guard();
	/* 关键：不要把这些环境变量传给子进程。
	 * crash_dump32 是由崩溃进程 fork+exec 的，会继承 LD_PRELOAD/LD_LIBRARY_PATH；
	 * 那样它会去加载 /data/cam44 的 4.4 liblog（缺 __android_log_is_debuggable），
	 * 链接失败 → SIGABRT → 递归崩溃转储 → fork 风暴 → 整机 kswapd 卡死。
	 * 私有库此时已映射完成，linker 的搜索路径在进程启动时就固化了。 */
	unsetenv("LD_PRELOAD");
	unsetenv("LD_LIBRARY_PATH");
	/* B8000: MTK 4.4 HAL 的对焦受 property debug.af_mgr.enable 控制。
	 * 未设置时 AfMgr 进入 disable 状态：ISP 统计照常读，但 moveMCU
	 * 固定在初始位置、不驱动 /dev/FM50AF，表现为“对焦完全没反应”。
	 * 原厂 4.4 由 init 设置该 property，8.1 移植没有，这里补上。 */
	if (__system_property_set("debug.af_mgr.enable", "1"))
		printf("host: warn: setprop debug.af_mgr.enable failed\n");
	else
		printf("host: set debug.af_mgr.enable=1\n");
	/* HAL 延迟到第一条需要它的命令再加载（按需启动时省内存）。 */

	sfd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (sfd < 0) {
		printf("host: socket failed\n");
		return 1;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	sa.sun_path[0] = 0;
	{
		const char *p = SOCK_NAME;
		int i = 0;

		while (p[i] && i < 100) {
			sa.sun_path[1 + i] = p[i];
			i++;
		}
	}
	if (bind(sfd, &sa, SOCK_ADDRLEN) || listen(sfd, 16)) {
		printf("host: bind/listen failed\n");
		return 1;
	}
	printf("host: listening (abstract \"@%s\")\n", SOCK_NAME);

	for (;;) {
		int cfd = accept(sfd, 0, 0);

		if (cfd < 0)
			continue;
		if (handle_client(cfd) == 0)
			close(cfd);
	}
	return 0;
}
