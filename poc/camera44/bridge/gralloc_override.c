/* 让 4.4 camera HAL 的 hw_get_module("gralloc") 拿到原厂 4.4 的
 * gralloc.default.so，而不是 8.1 的 gralloc.mt6589.so。
 *
 * 原因（见 CAMERA-PORT.md §8.5）：
 *   4.4 的 GraphicBufferExtra 用 hw_get_module("gralloc") 拿 gralloc，
 *   再通过 module->perform 取 ion fd / MVA。4.4 libhardware 只搜
 *   /vendor/lib/hw 和 /system/lib/hw，必然拿到 8.1 的 gralloc.mt6589.so；
 *   它的 perform 语义/private_handle 布局与 4.4 的不一致 →
 *   getIonFd/getMVA 拿不到正确值 → ISP 无法把帧写进 preview buffer →
 *   卡在 waitAndHandleReturnBuffers，预览无帧。
 *
 * 本拦截只在 id=="gralloc" 时返回私有 4.4 gralloc 的 HMI；其它 id
 * (如 hwcomposer/lights) 一律转发给真正的 4.4 libhardware 实现。
 */

typedef unsigned int u32;
typedef unsigned short u16;

extern void *dlopen(const char *path, int flags);
extern void *dlsym(void *handle, const char *sym);
extern int strcmp(const char *a, const char *b);
extern long write(int fd, const void *b, unsigned long n);

#define P(s) write(2, s, sizeof(s) - 1)

static void *g_gralloc_handle;
static void *g_gralloc_hmi;
static int (*g_real_hw_get_module)(const char *id, const void **module);

static void init_gralloc(void)
{
	if (g_gralloc_hmi)
		return;
	g_gralloc_handle = dlopen("/data/cam44/gralloc.default.so", 2 /*RTLD_NOW*/);
	if (g_gralloc_handle)
		g_gralloc_hmi = dlsym(g_gralloc_handle, "HMI");
	if (!g_gralloc_hmi)
		P("gralloc override: load 4.4 gralloc FAILED\n");
	else
		P("gralloc override: 4.4 gralloc HMI ready\n");
}

int hw_get_module(const char *id, const void **module)
{
	if (id && strcmp(id, "gralloc") == 0) {
		init_gralloc();
		if (g_gralloc_hmi) {
			*module = g_gralloc_hmi;
			return 0;
		}
		P("gralloc override: falling back to real\n");
	}

	if (!g_real_hw_get_module) {
		void *h = dlopen("/data/cam44/libhardware.so", 2);

		if (h)
			g_real_hw_get_module = (int (*)(const char *, const void **))
				dlsym(h, "hw_get_module");
	}
	if (!g_real_hw_get_module)
		return -1;
	return g_real_hw_get_module(id, module);
}
