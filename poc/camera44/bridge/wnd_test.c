/* 假窗口测试：验证 host(4.4 HAL) -> proxy -> preview_stream_ops 的整条链路。
 * 完全在 /data 里跑，不需要 provider、不改 /system。 */
#include "cam44_bridge.h"

extern void *dlopen(const char *f, int fl);
extern void *dlsym(void *h, const char *s);
extern char *dlerror(void);
extern void *malloc(size_t n);
extern void free(void *p);
extern void *memset(void *s, int c, size_t n);
extern void *memcpy(void *d, const void *s, size_t n);
extern int printf(const char *f, ...);
extern unsigned long strlen(const char *s);
extern char *strstr(const char *h, const char *n);
extern int usleep(unsigned int us);
extern void _exit(int st);
extern int open(const char *p, int fl, int mode);
extern int close(int fd);
extern long write(int fd, const void *b, size_t n);
extern int unsetenv(const char *n);

#define MAXB 4
static unsigned char *g_mem[MAXB];
static void *g_handle[MAXB];
static int g_count;
static int g_stride, g_w = 640, g_h = 480, g_fmt = 0x32315659;
static volatile int g_frames;
static int g_next;

typedef struct wops {
	int (*dequeue_buffer)(void *, void **, int *);
	int (*enqueue_buffer)(void *, void *);
	int (*cancel_buffer)(void *, void *);
	int (*set_buffer_count)(void *, int);
	int (*set_buffers_geometry)(void *, int, int, int);
	int (*set_crop)(void *, int, int, int, int);
	int (*set_usage)(void *, int);
	int (*set_swap_interval)(void *, int);
	int (*get_min_undequeued)(const void *, int *);
	int (*lock_buffer)(void *, void *);
	int (*set_timestamp)(void *, long long);
} wops_t;

static void alloc_bufs(void)
{
	int i;
	size_t stride = (g_w + 15) & ~15;
	size_t sz = stride * g_h * 3 / 2;

	for (i = 0; i < g_count; i++) {
		if (g_mem[i])
			free(g_mem[i]);
		g_mem[i] = malloc(sz);
		memset(g_mem[i], 0, sz);
		g_handle[i] = g_mem[i];	/* 只在本进程内当 token 用 */
	}
	g_stride = (int)stride;
}

static int w_dequeue(void *w, void **buf, int *stride)
{
	int i;

	(void)w;
	for (i = 0; i < g_count; i++) {
		int idx = (g_next + i) % g_count;

		if (g_mem[idx]) {
			g_next = (idx + 1) % g_count;
			*buf = &g_handle[idx];
			*stride = g_stride;
			return 0;
		}
	}
	return -1;
}

static int w_enqueue(void *w, void *buf)
{
	int i;
	void *h = *(void **)buf;

	(void)w;
	for (i = 0; i < g_count; i++) {
		if (g_handle[i] == h) {
			g_frames++;
			return 0;
		}
	}
	return -1;
}

static int w_cancel(void *w, void *b) { (void)w; (void)b; return 0; }
static int w_count(void *w, int c) { (void)w; if (c > 0 && c <= MAXB) g_count = c; return 0; }
static int w_geom(void *w, int width, int height, int fmt)
{
	(void)w;
	printf("test: set_buffers_geometry %dx%d fmt=0x%x\n", width, height, fmt);
	g_w = width; g_h = height; g_fmt = fmt;
	alloc_bufs();
	return 0;
}
static int w_crop(void *w, int a, int b, int c, int d) { (void)w;(void)a;(void)b;(void)c;(void)d; return 0; }
static int w_usage(void *w, int u) { (void)w; printf("test: set_usage 0x%x\n", u); return 0; }
static int w_swap(void *w, int i) { (void)w;(void)i; return 0; }
static int w_min(const void *w, int *c) { (void)w; *c = 2; return 0; }
static int w_lock(void *w, void *b) { (void)w;(void)b; return 0; }
static int w_ts(void *w, long long t) { (void)w;(void)t; return 0; }

static wops_t g_ops = {
	.dequeue_buffer = w_dequeue, .enqueue_buffer = w_enqueue,
	.cancel_buffer = w_cancel, .set_buffer_count = w_count,
	.set_buffers_geometry = w_geom, .set_crop = w_crop,
	.set_usage = w_usage, .set_swap_interval = w_swap,
	.get_min_undequeued = w_min, .lock_buffer = w_lock,
	.set_timestamp = w_ts,
};

static void mem_release(camera_memory_t *m)
{
	if (!m) return;
	if (m->data) free(m->data);
	free(m);
}

static camera_memory_t *get_mem(int fd, size_t sz, unsigned int num, void *u)
{
	camera_memory_t *m;
	(void)fd;(void)num;(void)u;
	m = malloc(sizeof(*m));
	if (!m) return 0;
	m->data = malloc(sz ? sz : 1);
	if (!m->data) { free(m); return 0; }
	m->size = sz; m->handle = 0; m->release = mem_release;
	return m;
}

static void notify_cb(int32_t t, int32_t a, int32_t b, void *u) { (void)t;(void)a;(void)b;(void)u; }
static void data_cb(int32_t t, const camera_memory_t *m, unsigned int i, void *md, void *u)
{
	(void)md;(void)u;
	printf("test: data 0x%x size=%lu\n", t, (unsigned long)(m ? m->size : 0));
}
static void data_ts_cb(int64_t ts, int32_t t, const camera_memory_t *m, unsigned int i, void *u)
{
	(void)ts;(void)t;(void)m;(void)i;(void)u;
}

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "/data/cam44/camera_proxy.so";
	void *h;
	hw_module_t *mod;
	struct {
		hw_module_t common;
		int (*get_number_of_cameras)(void);
		int (*get_camera_info)(int, camera_info_t *);
	} *m;
	hw_device_t *dev = 0;
	camera_device_t *cd;
	int r, i;

	unsetenv("LD_PRELOAD");
	unsetenv("LD_LIBRARY_PATH");
	g_count = 3;
	alloc_bufs();	/* proxy 的 px_preview_frame 不经 set_buffers_geometry，先分好 */

	h = dlopen(path, 2 /*RTLD_NOW*/);
	if (!h) { printf("test: dlopen failed: %s\n", dlerror()); _exit(1); }
	mod = (hw_module_t *)dlsym(h, "HMI");
	if (!mod) { printf("test: no HMI\n"); _exit(1); }
	m = (void *)mod;
	printf("test: cameras=%d\n", m->get_number_of_cameras());

	r = mod->methods->open(mod, "0", &dev);
	printf("test: open=%d\n", r);
	if (r || !dev) _exit(1);
	cd = (camera_device_t *)dev;

	cd->ops->set_callbacks(cd, notify_cb, data_cb, data_ts_cb, get_mem, 0);
	cd->ops->set_preview_window(cd, &g_ops);
	cd->ops->enable_msg_type(cd, CAMERA_MSG_COMPRESSED_IMAGE);

	{
		char *p = cd->ops->get_parameters(cd);

		if (p) {
			printf("test: params=%lu bytes\n", (unsigned long)strlen(p));
			if (cd->ops->put_parameters)
				cd->ops->put_parameters(cd, p);
		}
	}
	/* 基于 HAL 返回的完整参数串修改，不要自造短串（MTK 会 EINVAL）。
	 * 这里只把 preview-size 改成 640x480（用 strstr 找字段）。 */
	{
		char *orig = cd->ops->get_parameters(cd);

		printf("test: orig params=%lu bytes\n",
		       (unsigned long)(orig ? strlen(orig) : 0));
		if (orig) {
			char *pf = strstr(orig, "preview-format");
			char *ps = strstr(orig, "preview-size");
			char *pfv = strstr(orig, "preview-format-values");
			if (pf) printf("test: PF: %.60s\n", pf);
			if (ps) printf("test: PS: %.60s\n", ps);
			if (pfv) printf("test: PFV: %.80s\n", pfv);
		}
		if (orig) {
			char *p = strstr(orig, "preview-size-values");

			(void)p;	/* 先原样设回去，验证 set 通路 */
			r = cd->ops->set_parameters(cd, orig);
			printf("test: set_parameters(orig)=%d\n", r);
			if (cd->ops->put_parameters)
				cd->ops->put_parameters(cd, orig);
		}
	}
	r = cd->ops->start_preview(cd);
	printf("test: start_preview=%d\n", r);
	for (i = 0; i < 150; i++)
		usleep(100000);

	printf("test: frames=%d stride=%d %dx%d fmt=0x%x\n", g_frames, g_stride,
	       g_w, g_h, g_fmt);

	/* 把第 0 块 buffer 的 Y 平面存下来，检查有没有画面 */
	if (g_frames > 0 && g_mem[0]) {
		int fd = open("/data/local/tmp/preview.yuv", 0x241, 0666);

		if (fd >= 0) {
			write(fd, g_mem[0], (size_t)g_stride * g_h * 3 / 2);
			close(fd);
			printf("test: wrote /data/local/tmp/preview.yuv\n");
		}
	}

	/* still capture 对照：验证 still 通路能否出 JPEG */
	{
		int r2 = cd->ops->take_picture ? cd->ops->take_picture(cd) : -1;

		printf("test: take_picture=%d\n", r2);
		for (i = 0; i < 100; i++)
			usleep(100000);
	}

	if (cd->ops->stop_preview)
		cd->ops->stop_preview(cd);
	if (cd->ops->release)
		cd->ops->release(cd);
	if (cd->common.close)
		cd->common.close(&cd->common);
	printf("test: done\n");
	_exit(g_frames > 0 ? 0 : 2);
}
