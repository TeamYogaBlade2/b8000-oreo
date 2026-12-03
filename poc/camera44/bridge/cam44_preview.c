/* Preview window shim for the 4.4.2 camera HAL.
 *
 * The MTK HAL refuses to take a picture unless preview is running, and its
 * preview path expects real MTK gralloc buffer handles (it reads private
 * handle fields and the ion fd).  So we allocate real buffers with the
 * device's gralloc module (loaded from /system/vendor/lib/hw) and hand those
 * handles out.  Frames are counted, not displayed.
 */
typedef unsigned long size_t;
typedef unsigned int u32;
typedef unsigned short u16;
typedef int s32;
typedef long long int64_t;

extern void *malloc(size_t n);
extern void free(void *p);
extern void *memset(void *s, int c, size_t n);
extern void *memcpy(void *d, const void *s, size_t n);
extern long write(int fd, const void *b, size_t n);
extern unsigned long strlen(const char *s);
extern int open(const char *path, int flags, int mode);
extern void *dlopen(const char *path, int flag);
extern void *dlsym(void *handle, const char *sym);
extern char *dlerror(void);
extern char *getenv(const char *name);

#define PREVIEW_MAX_BUFS 8

/* ---- minimal hardware module ABI ---- */

typedef struct hw_module_t hw_module_t;
typedef struct hw_device_t hw_device_t;

typedef struct hw_module_methods_t {
	int (*open)(const hw_module_t *module, const char *id,
		    hw_device_t **device);
} hw_module_methods_t;

struct hw_device_t {
	u32 tag;
	u32 version;
	hw_module_t *module;
	u32 reserved[12];
	int (*close)(hw_device_t *device);
};

struct hw_module_t {
	u32 tag;
	u16 module_api_version;
	u16 hal_api_version;
	const char *id;
	const char *name;
	const char *author;
	hw_module_methods_t *methods;
	void *dso;
	u32 reserved[32 - 7];
};

typedef struct alloc_device_t {
	hw_device_t common;
	int (*alloc)(struct alloc_device_t *dev, int w, int h, int format,
		     int usage, const void **handle, int *stride);
	int (*free)(struct alloc_device_t *dev, const void *handle);
	void *reserved_proc[7];
} alloc_device_t;

/* ---- buffers ---- */

typedef struct {
	int allocated;
	const void *handle;
	int stride;
	int width;
	int height;
	int format;
	int used;
	/* MTK 的 StreamImgBuf 构造把 dequeue 返回的 handle 指针 -60 当作
	 * ANativeWindowBuffer*（4.4 里 anwb->handle 在偏移 60）。我们自己的
	 * handle 必须放在同样偏移上，否则 -60 得到垃圾指针并崩在
	 * libcam.client.so+0x44001。 */
	unsigned char anwb[72];
} pbuf_t;

void anwb_fill(pbuf_t *pb);

typedef struct preview_stream_ops preview_stream_ops_t;

static pbuf_t g_pb[PREVIEW_MAX_BUFS];
static int g_pb_count = 3;
static int g_pb_next;
static int g_pb_w = 640;
static int g_pb_h = 480;
static int g_pb_stride = 640;
static int g_pb_fmt = 0x32315659;	/* HAL_PIXEL_FORMAT_YV12 */
static int g_pb_usage = 0x102;
static int g_pb_frames;

/* 由 camera44_host 通过 dlsym 注册：把渲染好的帧送到 8.1 侧的窗口 */
typedef void (*cam44_preview_sink)(const void *data, unsigned long len,
				   int width, int height, int stride, int format);
static cam44_preview_sink g_sink;

void cam44_set_preview_sink(cam44_preview_sink fn)
{
	g_sink = fn;
}

/* set_buffers_geometry 时通知 host，让 proxy 把 app Surface 配成同样几何 */
typedef void (*cam44_geometry_sink)(int width, int height, int format);
static cam44_geometry_sink g_geom_sink;

void cam44_set_geometry_sink(cam44_geometry_sink fn)
{
	g_geom_sink = fn;
}
static int g_pb_logfd = -1;
static alloc_device_t *g_alloc;
static void *g_gralloc_mod;

typedef struct gralloc_module_pfx {
	unsigned char common[128];	/* hw_module_t (4.4: 28 + reserved[25]*4) */
	int (*registerBuffer)(const struct gralloc_module_pfx *, const void *);
	int (*unregisterBuffer)(const struct gralloc_module_pfx *, const void *);
	int (*lock)(const struct gralloc_module_pfx *, const void *, int usage,
		    int l, int t, int w, int h, void **vaddr);
	int (*unlock)(const struct gralloc_module_pfx *, const void *);
} gralloc_module_pfx_t;

static void plog2(const char *s)
{
	if (g_pb_logfd >= 0)
		write(g_pb_logfd, s, strlen(s));
}

static void plog_num(const char *tag, long v)
{
	char b[16];
	int i = 15;
	unsigned long u = (unsigned long)v;

	b[15] = '\n';
	if (v < 0) {
		plog2(tag);
		plog2("-");
		u = (unsigned long)(-v);
	}
	do {
		b[--i] = '0' + (u % 10);
		u /= 10;
	} while (u && i > 1);
	plog2(tag);
	if (g_pb_logfd >= 0)
		write(g_pb_logfd, b + i, 16 - i);
}

static int gralloc_open(void)
{
	void *h;
	hw_module_t *mod;
	hw_device_t *dev = 0;

	if (g_alloc)
		return 0;
	/* 优先用原厂 4.4 的 gralloc：MTK 的 StreamImgBuf 按 4.4 的
	 * private_handle_t 布局解析 handle，用 8.1 gralloc 会读到错位字段
	 * （实测崩在 libcam.client.so+0x44001，[r0+24] 为 NULL）。 */
	{
		const char *want = getenv("CAM44_GRALLOC");

		h = want && *want ? dlopen(want, 2 /*RTLD_NOW*/) : 0;
		if (!h)
			h = dlopen("/data/cam44/gralloc.default.so", 2);
		if (!h)
			h = dlopen("/system/vendor/lib/hw/gralloc.mt6589.so", 2);
	}
	if (!h) {
		char *e = dlerror();

		plog2("gralloc dlopen failed: ");
		plog2(e ? e : "(null)");
		plog2("\n");
		return -1;
	}
	mod = (hw_module_t *)dlsym(h, "HMI");
	if (!mod) {
		plog2("gralloc HMI missing\n");
		return -1;
	}
	if (!mod->methods || !mod->methods->open) {
		plog2("gralloc no open\n");
		return -1;
	}
	if (mod->methods->open(mod, "gpu0", &dev) || !dev) {
		plog2("gralloc open failed\n");
		return -1;
	}
	g_alloc = (alloc_device_t *)dev;
	g_gralloc_mod = mod;
	plog_num("  gm->lock=", (long)((gralloc_module_pfx_t *)mod)->lock);
	return 0;
}

static void pb_free_all(void)
{
	int i;

	for (i = 0; i < PREVIEW_MAX_BUFS; i++) {
		if (g_pb[i].allocated && g_alloc && g_alloc->free)
			g_alloc->free(g_alloc, g_pb[i].handle);
		g_pb[i].allocated = 0;
		g_pb[i].handle = 0;
		g_pb[i].used = 0;
	}
}

static void pb_alloc_all(void)
{
	int i;

	pb_free_all();
	if (gralloc_open())
		return;
	if (g_pb_count < 1 || g_pb_count > PREVIEW_MAX_BUFS)
		g_pb_count = 3;
	for (i = 0; i < g_pb_count; i++) {
		const void *h = 0;
		int stride = 0;
		int usage = g_pb_usage | 0x20 /*SW_WRITE_OFTEN*/;

		if (g_alloc->alloc(g_alloc, g_pb_w, g_pb_h, g_pb_fmt, usage,
				   &h, &stride) || !h) {
			plog2("gralloc alloc failed\n");
			break;
		}
		g_pb[i].allocated = 1;
		g_pb[i].handle = h;
		g_pb[i].stride = stride;
		g_pb[i].width = g_pb_w;
		g_pb[i].height = g_pb_h;
		g_pb[i].format = g_pb_fmt;
		g_pb[i].used = 0;
		anwb_fill(&g_pb[i]);
	}
	g_pb_stride = g_pb[0].stride;
	plog_num("pb alloc count=", g_pb_count);
	plog_num("pb stride=", g_pb_stride);
	plog_num("pb fmt=", g_pb_fmt);
}


/* ---- 伪装的 ANativeWindowBuffer（4.4 布局，32 位）----
 *   +0  magic(0x..'cnt')  +4 version(sizeof=96)  +8 reserved[4]
 *   +24 incRef            +28 decRef
 *   +32 width  +36 height  +40 stride  +44 format  +48 usage
 *   +52 reserved[2]  +60 handle  +64 reserved_proc[8] → 共 96
 */
#define ANWB_MAGIC 0x5f626c66	/* '_blf' ... 实际值不重要，MTK 不校验 */
static void anwb_incRef(void *base) { (void)base; }
static void anwb_decRef(void *base) { (void)base; }

void anwb_fill(pbuf_t *pb)
{
	unsigned int *w = (unsigned int *)pb->anwb;

	memset(pb->anwb, 0, sizeof(pb->anwb));
	w[0] = ANWB_MAGIC;
	w[1] = 96;
	w[6] = (unsigned int)(unsigned long)anwb_incRef;
	w[7] = (unsigned int)(unsigned long)anwb_decRef;
	w[8] = (unsigned int)pb->width;
	w[9] = (unsigned int)pb->height;
	w[10] = (unsigned int)pb->stride;
	w[11] = (unsigned int)pb->format;
	w[12] = 0x102;	/* usage */
	/* handle 在 +60 (w[15])，dequeue 时写 */
}

static int pw_dequeue(preview_stream_ops_t *w, void **buffer, int *stride)
{
	int i;

	(void)w;
	if (!buffer || !stride)
		return -22;
	for (i = 0; i < PREVIEW_MAX_BUFS; i++) {
		int idx = (g_pb_next + i) % PREVIEW_MAX_BUFS;

		if (g_pb[idx].allocated && !g_pb[idx].used) {
			g_pb[idx].used = 1;
			g_pb_next = (idx + 1) % PREVIEW_MAX_BUFS;
			memcpy(g_pb[idx].anwb + 60, &g_pb[idx].handle, sizeof(void *));
			*buffer = (void *)(g_pb[idx].anwb + 60);
			*stride = g_pb[idx].stride;
			{
				static int dq;
				if (dq < 6) {
					const int *h = (const int *)g_pb[idx].handle;
					dq++;
					plog_num("dq n=", dq);
					plog_num("  version=", h[0]);
					plog_num("  numFds=", h[1]);
					plog_num("  numInts=", h[2]);
					plog_num("  data0(fd)=", h[3]);
				}
			}
			return 0;
		}
	}
	plog2("pw dequeue: none free\n");
	return -11;	/* -EAGAIN */
}

static int pw_enqueue(preview_stream_ops_t *w, void *buffer)
{
	const void *h = *(const void **)buffer;
	int i;

	(void)w;
	for (i = 0; i < PREVIEW_MAX_BUFS; i++) {
		if (g_pb[i].allocated && g_pb[i].handle == h) {
			g_pb[i].used = 0;
			g_pb_frames++;
			if (g_sink && g_gralloc_mod) {
				gralloc_module_pfx_t *gm =
					(gralloc_module_pfx_t *)g_gralloc_mod;
				void *vaddr = 0;
				unsigned long len =
					(unsigned long)g_pb[i].stride *
					(unsigned long)g_pb[i].height * 3 / 2;

				if (gm->lock &&
				    gm->lock(gm, g_pb[i].handle,
					     0x02 /*SW_READ_RARELY*/, 0, 0,
					     g_pb[i].width, g_pb[i].height,
					     &vaddr) == 0 && vaddr) {
					g_sink(vaddr, len, g_pb[i].width,
					       g_pb[i].height, g_pb[i].stride,
					       g_pb[i].format);
					if (gm->unlock)
						gm->unlock(gm, g_pb[i].handle);
				}
			}
			return 0;
		}
	}
	plog2("pw enqueue: unknown buffer\n");
	return -22;
}

static int pw_cancel(preview_stream_ops_t *w, void *buffer)
{
	const void *h = *(const void **)buffer;
	int i;

	(void)w;
	for (i = 0; i < PREVIEW_MAX_BUFS; i++) {
		if (g_pb[i].allocated && g_pb[i].handle == h) {
			g_pb[i].used = 0;
			return 0;
		}
	}
	plog2("pw cancel: unknown\n");
	return 0;
}

static int pw_set_buffer_count(preview_stream_ops_t *w, int count)
{
	(void)w;
	plog_num("pw set_buffer_count=", count);
	if (count > 0 && count <= PREVIEW_MAX_BUFS)
		g_pb_count = count;
	return 0;
}

static int pw_set_geometry(preview_stream_ops_t *w, int width, int height, int format)
{
	(void)w;
	plog_num("pw set_geometry w=", width);
	plog_num("pw set_geometry h=", height);
	plog_num("pw set_geometry fmt=", format);
	g_pb_w = width;
	g_pb_h = height;
	g_pb_fmt = format;
	pb_alloc_all();
	if (g_geom_sink)
		g_geom_sink(width, height, format);
	return 0;
}

static int pw_set_crop(preview_stream_ops_t *w, int l, int t, int r, int b)
{
	(void)w; (void)l; (void)t; (void)r; (void)b;
	return 0;
}

static int pw_set_usage(preview_stream_ops_t *w, int usage)
{
	(void)w;
	plog_num("pw set_usage=", usage);
	g_pb_usage = usage;
	return 0;
}

static int pw_set_swap_interval(preview_stream_ops_t *w, int interval)
{
	(void)w; (void)interval;
	return 0;
}

static int pw_get_min_undequeued(const preview_stream_ops_t *w, int *count)
{
	(void)w;
	if (!count)
		return -22;
	*count = 2;
	return 0;
}

static int pw_lock_buffer(preview_stream_ops_t *w, void *buffer)
{
	(void)w;
	return 0;
}

static int pw_set_timestamp(preview_stream_ops_t *w, int64_t ts)
{
	(void)w; (void)ts;
	return 0;
}

static struct preview_stream_ops_impl {
	int (*dequeue_buffer)(preview_stream_ops_t *, void **, int *);
	int (*enqueue_buffer)(preview_stream_ops_t *, void *);
	int (*cancel_buffer)(preview_stream_ops_t *, void *);
	int (*set_buffer_count)(preview_stream_ops_t *, int);
	int (*set_buffers_geometry)(preview_stream_ops_t *, int, int, int);
	int (*set_crop)(preview_stream_ops_t *, int, int, int, int);
	int (*set_usage)(preview_stream_ops_t *, int);
	int (*set_swap_interval)(preview_stream_ops_t *, int);
	int (*get_min_undequeued_buffer_count)(const preview_stream_ops_t *, int *);
	int (*lock_buffer)(preview_stream_ops_t *, void *);
	int (*set_timestamp)(preview_stream_ops_t *, int64_t);
} g_pw = {
	.dequeue_buffer = pw_dequeue,
	.enqueue_buffer = pw_enqueue,
	.cancel_buffer = pw_cancel,
	.set_buffer_count = pw_set_buffer_count,
	.set_buffers_geometry = pw_set_geometry,
	.set_crop = pw_set_crop,
	.set_usage = pw_set_usage,
	.set_swap_interval = pw_set_swap_interval,
	.get_min_undequeued_buffer_count = pw_get_min_undequeued,
	.lock_buffer = pw_lock_buffer,
	.set_timestamp = pw_set_timestamp,
};

void *cam44_preview_window(void)
{
	if (g_pb_logfd < 0)
		g_pb_logfd = open("/data/local/tmp/preview.log",
				  0x241 /*O_WRONLY|O_CREAT|O_TRUNC*/, 0666);
	plog2("cam44_preview_window\n");
	if (!g_pb[0].allocated)
		pb_alloc_all();
	return (void *)&g_pw;
}

/* ---- GraphicBufferMapper / GraphicBuffer: forward to the real 4.4 libui ---- */

static int (*g_real_mapper_lock)(void *, const void *, int, const void *,
				 void **);
static int (*g_real_mapper_unlock)(void *, const void *);
static int (*g_real_gb_lock)(void *, unsigned int, void **);
static int (*g_real_gb_unlock)(void *);

/* 预览 buffer 必须用“分配它的那个 gralloc”来 lock：
 * 4.4 libui 的 GraphicBufferMapper 内部 hw_get_module 会找到 8.1 的
 * gralloc.mt6589.so，和 4.4 的 private_handle_t 布局不匹配。 */
static int is_preview_handle(const void *handle)
{
	int i;

	for (i = 0; i < PREVIEW_MAX_BUFS; i++) {
		if (g_pb[i].allocated && g_pb[i].handle == handle)
			return 1;
	}
	return 0;
}

static int preview_pb_lock(const void *handle, int usage, void **vaddr)
{
	gralloc_module_pfx_t *gm = (gralloc_module_pfx_t *)g_gralloc_mod;
	static int lk;
	int i, r;

	if (!gm || !gm->lock) {
		plog2("pbl: no gm/lock\n");
		return -22;
	}
	for (i = 0; i < PREVIEW_MAX_BUFS; i++) {
		if (g_pb[i].allocated && g_pb[i].handle == handle) {
			r = gm->lock(gm, handle, usage, 0, 0,
				     g_pb[i].width, g_pb[i].height, vaddr);
			if (lk < 10) { lk++; plog_num("lk r=", r); }
			return r;
		}
	}
	plog2("pbl: handle not in pool\n");
	return -22;
}

static int preview_pb_unlock(const void *handle)
{
	gralloc_module_pfx_t *gm = (gralloc_module_pfx_t *)g_gralloc_mod;
	int i;

	if (!gm || !gm->unlock)
		return 0;
	for (i = 0; i < PREVIEW_MAX_BUFS; i++) {
		if (g_pb[i].allocated && g_pb[i].handle == handle)
			return gm->unlock(gm, handle);
	}
	return 0;
}

static void resolve_real(void)
{
	void *h;

	if (g_real_mapper_lock)
		return;
	h = dlopen("/data/cam44/libui.so", 2 /*RTLD_NOW*/);
	if (!h) {
		plog2("real libui dlopen failed\n");
		return;
	}
	g_real_mapper_lock = (int (*)(void *, const void *, int, const void *,
				      void **))
		dlsym(h, "_ZN7android19GraphicBufferMapper4lockEPK13native_handleiRKNS_4RectEPPv");
	g_real_mapper_unlock = (int (*)(void *, const void *))
		dlsym(h, "_ZN7android19GraphicBufferMapper6unlockEPK13native_handle");
	g_real_gb_lock = (int (*)(void *, unsigned int, void **))
		dlsym(h, "_ZN7android13GraphicBuffer4lockEjPPv");
	g_real_gb_unlock = (int (*)(void *))
		dlsym(h, "_ZN7android13GraphicBuffer6unlockEv");
	if (!g_real_mapper_lock)
		plog2("real mapper lock missing\n");
}

int _ZN7android19GraphicBufferMapper4lockEPK13native_handleiRKNS_4RectEPPv(
	void *self, const void *handle, int usage, const void *rect, void **vaddr)
{
	if (is_preview_handle(handle))
		return preview_pb_lock(handle, usage, vaddr);
	plog2("mapper lock: NOT preview handle\n");
	resolve_real();
	if (g_real_mapper_lock)
		return g_real_mapper_lock(self, handle, usage, rect, vaddr);
	plog2("mapper lock: no real impl\n");
	return -22;
}

int _ZN7android19GraphicBufferMapper6unlockEPK13native_handle(void *self,
							     const void *handle)
{
	if (is_preview_handle(handle))
		return preview_pb_unlock(handle);
	resolve_real();
	if (g_real_mapper_unlock)
		return g_real_mapper_unlock(self, handle);
	return 0;
}

int _ZN7android13GraphicBuffer4lockEjPPv(void *obj, unsigned int usage,
					 void **vaddr)
{
	const void *handle = *(const void *const *)obj;

	if (is_preview_handle(handle))
		return preview_pb_lock(handle, (int)usage, vaddr);
	resolve_real();
	if (g_real_gb_lock)
		return g_real_gb_lock(obj, usage, vaddr);
	plog2("GraphicBuffer::lock: no real impl\n");
	return -22;
}

int _ZN7android13GraphicBuffer6unlockEv(void *obj)
{
	resolve_real();
	if (g_real_gb_unlock)
		return g_real_gb_unlock(obj);
	return 0;
}
