/* focus_test: 用固定对焦模式拍照，检验 VCM 到底动没动。
 *
 * 用法: focus_test <infinity|macro|auto|continuous-picture> [输出文件]
 * 默认输出 /data/local/tmp/f_<mode>.jpg
 *
 * 原理: MTK 4.4 HAL 的 focus-mode=infinity / macro 是"直接把镜头驱动到
 * 最小/最大位置"，不是搜索。VCM 真在动的话，两张照片（同场景、同 AE）
 * 清晰度差别会非常大；不动则两张几乎一样。
 *
 * 注意：
 *  - set_parameters 必须拿 get_parameters 的完整原串改字段，短串 MTK
 *    会返回 -22；
 *  - preview 必须给真的 preview_stream_ops（假指针会让 proxy 在渲染帧时
 *    解引用 0x1 崩溃），这里复制 wnd_test 的假窗口实现。
 */
#include "cam44_bridge.h"

extern void *dlopen(const char *filename, int flag);
extern void *dlsym(void *handle, const char *symbol);
extern char *dlerror(void);
extern void *malloc(size_t n);
extern void free(void *p);
extern void *memset(void *s, int c, size_t n);
extern void *memcpy(void *d, const void *s, size_t n);
extern int printf(const char *fmt, ...);
extern unsigned long strlen(const char *s);
extern int usleep(unsigned int usec);
extern void _exit(int status);
extern int unsetenv(const char *name);
extern int open(const char *path, int flags, int mode);
extern int close(int fd);
extern long write(int fd, const void *b, unsigned long n);
extern int sprintf(char *buf, const char *fmt, ...);
extern char *strstr(const char *h, const char *n);
extern int setvbuf(void *stream, char *buf, int mode, size_t size);
extern void *stdout;
#define RTLD_NOW 2

/* ---------------- 假 preview 窗口（同 wnd_test） ---------------- */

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
		g_handle[i] = g_mem[i];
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
	printf("focus: preview geometry %dx%d fmt=0x%x\n", width, height, fmt);
	g_w = width; g_h = height; g_fmt = fmt;
	alloc_bufs();
	return 0;
}
static int w_crop(void *w, int a, int b, int c, int d) { (void)w;(void)a;(void)b;(void)c;(void)d; return 0; }
static int w_usage(void *w, int u) { (void)w; (void)u; return 0; }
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

/* ---------------- 回调 ---------------- */

static volatile int g_got_jpeg;
static unsigned int g_jpeg_size;
static const char *g_out;

static void mem_release(camera_memory_t *mem)
{
	if (!mem)
		return;
	if (mem->data)
		free(mem->data);
	free(mem);
}

static camera_memory_t *test_get_memory(int fd, size_t size, unsigned int num,
					void *user)
{
	camera_memory_t *mem;
	(void)fd;
	(void)num;
	(void)user;
	mem = malloc(sizeof(*mem));
	if (!mem)
		return 0;
	mem->data = malloc(size ? size : 1);
	if (!mem->data) {
		free(mem);
		return 0;
	}
	mem->size = size;
	mem->handle = 0;
	mem->release = mem_release;
	return mem;
}

static void test_notify(int32_t msg_type, int32_t ext1, int32_t ext2, void *user)
{
	(void)user;
	printf("focus: notify 0x%x ext=%d,%d\n", msg_type, ext1, ext2);
}

static void test_data(int32_t msg_type, const camera_memory_t *mem,
		      unsigned int index, void *metadata, void *user)
{
	(void)metadata;
	(void)user;
	if (msg_type != CAMERA_MSG_COMPRESSED_IMAGE)
		return;
	g_jpeg_size = mem ? (unsigned int)mem->size : 0;
	g_got_jpeg = 1;
	if (mem && mem->data && mem->size && g_out) {
		int fd = open(g_out, 0x241 /*O_WRONLY|O_CREAT|O_TRUNC*/, 0666);

		if (fd >= 0) {
			write(fd, mem->data, mem->size);
			close(fd);
			printf("focus: wrote %s (%u bytes)\n", g_out, g_jpeg_size);
		}
	}
}

static void test_data_ts(int64_t ts, int32_t msg_type,
			 const camera_memory_t *mem, unsigned int index,
			 void *user)
{
	(void)ts; (void)msg_type; (void)mem; (void)index; (void)user;
}

/* ---------------- focus-mode 替换 ---------------- */

static char *replace_focus_mode(const char *orig, const char *mode)
{
	const char *key = "focus-mode=";
	const char *p = orig;
	const char *v, *semi;
	char *out;
	int i;

	while ((p = (const char *)strstr(p, key))) {
		if (p != orig && p[-1] != ';' && p[-1] != ' ') {
			p += 11;
			continue;
		}
		break;
	}
	if (!p)
		return 0;
	v = p + 11;
	semi = v;
	while (*semi && *semi != ';')
		semi++;
	out = malloc(strlen(orig) + 32);
	if (!out)
		return 0;
	for (i = 0; i < (int)(v - orig); i++)
		out[i] = orig[i];
	i += sprintf(out + i, "%s", mode);
	{
		const char *r = semi;

		while (*r)
			out[i++] = *r++;
	}
	out[i] = 0;
	return out;
}

static int atoi_(const char *s)
{
	int v = 0, neg = 0;

	if (*s == '-') { neg = 1; s++; }
	while (*s >= '0' && *s <= '9')
		v = v * 10 + (*s++ - '0');
	return neg ? -v : v;
}

int main(int argc, char **argv)
{
	const char *path = "/system/vendor/lib/hw/camera.default.so";
	const char *mode = argc > 1 ? argv[1] : "auto";
	int hold_sec = argc > 2 ? atoi_(argv[2]) : 3;
	int interval = argc > 3 ? atoi_(argv[3]) : -1;
	char outpath[96];
	void *h;
	hw_module_t *mod;
	struct {
		hw_module_t common;
		int (*get_number_of_cameras)(void);
		int (*get_camera_info)(int, camera_info_t *);
	} *m;
	int i, rc = 2;

	setvbuf(stdout, 0, 2 /*_IONBF*/, 0);
	unsetenv("LD_PRELOAD");
	unsetenv("LD_LIBRARY_PATH");
	sprintf(outpath, "/data/local/tmp/f_%s.jpg", mode);
	g_out = outpath;

	h = dlopen(path, RTLD_NOW);
	if (!h) {
		printf("focus: dlopen failed: %s\n", dlerror());
		return 1;
	}
	mod = (hw_module_t *)dlsym(h, "HMI");
	if (!mod) {
		printf("focus: dlsym HMI failed\n");
		return 1;
	}
	m = (void *)mod;
	printf("focus: cameras=%d\n", m->get_number_of_cameras());
	if (m->get_number_of_cameras() < 1)
		return 1;
	{
		hw_device_t *dev = 0;
		camera_device_t *cd;
		char *orig, *np;
		int r;

		r = mod->methods->open(mod, "0", &dev);
		printf("focus: open=%d dev=%p\n", r, (void *)dev);
		if (r || !dev)
			return 1;
		cd = (camera_device_t *)dev;
		cd->ops->set_callbacks(cd, test_notify, test_data, test_data_ts,
				       test_get_memory, 0);
		cd->ops->enable_msg_type(cd, CAMERA_MSG_COMPRESSED_IMAGE |
					 CAMERA_MSG_SHUTTER);
		orig = cd->ops->get_parameters(cd);
		if (!orig) {
			printf("focus: get_parameters NULL\n");
			return 1;
		}
		printf("focus: params len=%lu\n", (unsigned long)strlen(orig));
		np = replace_focus_mode(orig, mode);
		if (cd->ops->put_parameters)
			cd->ops->put_parameters(cd, orig);
		if (!np) {
			printf("focus: focus-mode not found in params\n");
			return 1;
		}
		if (interval >= 0) {
			char *n2 = malloc(strlen(np) + 64);

			if (n2) {
				sprintf(n2, "%s;eng-focus-fullscan-frame-interval=%d",
					np, interval);
				free(np);
				np = n2;
			}
		}
		printf("focus: set focus-mode=%s (interval=%d) -> %d\n", mode,
		       interval, cd->ops->set_parameters(cd, np));
		free(np);
		cd->ops->set_preview_window(cd, &g_ops);
		printf("focus: start_preview=%d\n", cd->ops->start_preview(cd));
		usleep((unsigned int)hold_sec * 1000000);
		printf("focus: preview frames=%d, take_picture=%d\n", g_frames,
		       cd->ops->take_picture(cd));
		for (i = 0; i < 200 && !g_got_jpeg; i++)
			usleep(100000);
		printf("focus: jpeg=%d size=%u\n", g_got_jpeg, g_jpeg_size);
		rc = g_got_jpeg ? 0 : 2;
		if (cd->ops->stop_preview)
			cd->ops->stop_preview(cd);
		if (cd->ops->release)
			cd->ops->release(cd);
		if (cd->common.close)
			cd->common.close(&cd->common);
	}
	printf("focus: done rc=%d\n", rc);
	_exit(rc);
}
