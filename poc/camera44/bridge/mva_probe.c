/* 探测 MTK GraphicBufferExtra 的 getMVA/getIonFd 对我们 preview buffer 的支持。
 * 在 host 环境里跑（dlopen 4.4 库 + compat），不依赖 provider。 */
#include "cam44_bridge.h"

extern void *dlopen(const char *f, int fl);
extern void *dlsym(void *h, const char *s);
extern char *dlerror(void);
extern int printf(const char *f, ...);
extern void _exit(int st);
extern long write(int fd, const void *b, unsigned long n);
#define P(s) write(2, s, sizeof(s)-1)

#define HMI_MAGIC 0x48574D44

typedef struct hw_mod {
	u32 tag;
	unsigned short v1, v2;
	const char *id, *name, *author;
	struct { int (*open)(const struct hw_mod *, const char *, void **); } *methods;
} hw_mod_t;

typedef struct {
	hw_mod_t *module;
	int version;
	int (*reserve)(void *, int, int *, const void **);
	int (*alloc)(void *, int, int, int, int, const void **, int *);
	int (*free)(void *, const void *);
	int (*lock)(const void *, int, int, int, int, int, void **);
	int (*unlock)(const void *);
	int (*perform)(const void *, int, ...);
} gralloc_dev_t;

int main(void)
{
	void *h;
	P("P1\n");
	h = dlopen("/data/cam44/libcam.client.so", 2);
	void *(*get_inst)(void);
	int (*get_mva)(void *, const void *, void **);
	int (*get_ionfd)(void *, const void *, int *, int *);
	void *inst;
	void *gm = 0;
	hw_mod_t *mod;
	gralloc_dev_t *dev = 0;
	const void *handle = 0;
	int stride = 0, r, idx = -1, num = -1, fd = -1;
	void *mva = 0;

	P("P2\n");
	if (!h) { P("dlopen FAIL\n"); _exit(1); }
	P("dlopen OK\n");
	get_inst = (void *(*)(void))dlsym(h, "_ZN7android9SingletonINS_18GraphicBufferExtraEE11getInstanceEv");
	get_mva = (int (*)(void *, const void *, void **))dlsym(h, "_ZN7android18GraphicBufferExtra6getMVAEPK13native_handlePPv");
	get_ionfd = (int (*)(void *, const void *, int *, int *))dlsym(h, "_ZN7android18GraphicBufferExtra8getIonFdEPK13native_handlePiS4_");
	P("syms resolved\n");
	if (!get_inst || !get_mva) _exit(2);
	P("skip getInst for now\n");
	inst = 0;

	/* hw_get_module("gralloc") 拿模块 */
	{
		void *g = dlopen("/data/cam44/libhardware.so", 2);
		int (*hgm)(const char *, const hw_mod_t **) = g ?
			(int (*)(const char *, const hw_mod_t **))dlsym(g, "hw_get_module") : 0;

		printf("hw_get_module=%p\n", (void *)hgm);
		if (hgm) {
			r = hgm("gralloc", (const hw_mod_t **)&mod);
			printf("hgm r=%d mod=%p\n", r, (void *)mod);
			if (r == 0 && mod && mod->methods && mod->methods->open) {
				r = mod->methods->open(mod, "gpu0", (void **)&dev);
				printf("open dev=%p r=%d\n", (void *)dev, r);
			}
		}
	}
	if (!dev) {
		P("no dev\n");
		_exit(3);
	}
	{
		unsigned int *vt = *(unsigned int **)dev;
		int k;
		P("dev vtable:\n");
		for (k = 0; k < 24; k++) {
			char b[24];
			int n = 0;
			b[n++] = '0' + ((k >> 4) & 0xf);
			b[n++] = '0' + (k & 0xf);
			b[n++] = ':';
			unsigned int v = vt[k];
			int j;
			for (j = 7; j >= 0; j--) { b[n++] = "0123456789abcdef"[(v >> (j*4)) & 0xf]; }
			b[n++] = '\n';
			write(2, b, n);
		}
	}

	/* 分配一个 YV12 buffer */
	r = dev->alloc(dev, 640, 480, 0x32315659, 0x102 | 0x20, &handle, &stride);
	printf("alloc r=%d handle=%p stride=%d\n", r, handle, stride);
	if (r || !handle) _exit(4);

	if (get_ionfd) {
		r = get_ionfd(inst, handle, &idx, &num);
		printf("getIonFd r=%d idx=%d num=%d\n", r, idx, num);
		if (r == 0 && idx >= 0 && num > 0) {
			int *data = (int *)handle;
			fd = data[3 + idx];
			printf("fd=%d\n", fd);
		}
	}
	r = get_mva(inst, handle, &mva);
	printf("getMVA r=%d mva=%p\n", r, mva);

	if (dev->perform) {
		void *pmva = 0;
		r = dev->perform(dev, 0x500 /*GRALLOC_EXTRA_MVA_GET*/, handle, &pmva);
		printf("perform r=%d pmva=%p\n", r, pmva);
	}

	printf("DONE\n");
	_exit(0);
}
