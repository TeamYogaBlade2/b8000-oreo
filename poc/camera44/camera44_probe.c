/* Header-free camera HAL probe for the 4.4.2 MTK HAL on 8.1. */
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned long size_t;

extern int printf(const char *fmt, ...);
extern void *memset(void *s, int c, size_t n);
extern void *dlopen(const char *filename, int flag);
extern void *dlsym(void *handle, const char *symbol);
extern char *dlerror(void);
extern int fflush(void *stream);
extern void _exit(int status);
extern long write(int fd, const void *buf, unsigned long n);
extern int open(const char *path, int flags, int mode);
extern long read(int fd, void *buf, unsigned long n);
extern int close(int fd);
extern int sigaction(int sig, const void *act, void *oact);

#define RTLD_NOW 2
#define RTLD_GLOBAL 0x100

typedef struct hw_module_t hw_module_t;
typedef struct hw_device_t hw_device_t;

typedef struct hw_module_methods_t {
	int (*open)(const struct hw_module_t *module, const char *id,
		    struct hw_device_t **device);
} hw_module_methods_t;

struct hw_device_t {
	u32 tag;
	u32 version;
	struct hw_module_t *module;
	u32 reserved[12];
	int (*close)(struct hw_device_t *device);
};

struct hw_module_t {
	u32 tag;
	u16 module_api_version;
	u16 hal_api_version;
	const char *id;
	const char *name;
	const char *author;
	struct hw_module_methods_t *methods;
	void *dso;
	u32 reserved[32 - 7];
};

typedef struct camera_info {
	int facing;
	int orientation;
	u32 device_version;
	const void *static_camera_characteristics;
	int resource_cost;
	char **conflicting_devices;
	size_t conflicting_devices_length;
} camera_info_t;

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


#define SIGSEGV 11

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

static void segv_handler(int sig, void *info, void *uc)
{
	unsigned long *u = (unsigned long *)uc;
	static char mbuf[65536];
	int fd;
	long n;

	(void)sig; (void)info;
	write(2, "SEGV pc=", 8); puth(u[23]);
	write(2, " lr=", 4); puth(u[22]);
	write(2, " sp=", 4); puth(u[21]);
	write(2, " fault=", 7); puth(u[25]);
	{
		unsigned long *sp = (unsigned long *)u[21];
		int i;
		write(2, "\nSTACK:", 7);
		for (i = 0; i < 160; i++) {
			unsigned long v = sp[i];
			if (v >= 0xb4000000UL && v <= 0xb7000000UL) {
				write(2, " ", 1);
				puth(v);
			}
		}
		write(2, "\n", 1);
	}
	write(2, "\n--maps--\n", 10);
	fd = open("/proc/self/maps", 0, 0);
	if (fd >= 0) {
		long total = 0;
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
	_exit(139);
}

struct bsa {
	void (*sa_handler)(int);
	unsigned long sa_mask;
	unsigned long sa_flags;
	void (*sa_restorer)(void);
};

int main(int argc, char **argv)
{
	fflush(0);
	const char *path = argc > 1 ? argv[1] : "camera.default.so";
	void *h;
	camera_module_t *m;
	int n, i;

	struct bsa sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_flags = 4; /* SA_SIGINFO */
	sa.sa_handler = (void (*)(int))segv_handler;
	{ int sr = sigaction(SIGSEGV, &sa, 0); printf("sigaction=%d\n", sr); fflush(0); }

	if (argc > 2 && argv[2][0] == 'c')
		*(volatile int *)0 = 1;

	h = dlopen(path, RTLD_NOW);
	if (!h) {
		printf("dlopen failed: %s\n", dlerror());
		fflush(0);
		_exit(1);
	}
	printf("dlopen ok\n");
	fflush(0);

	m = (camera_module_t *)dlsym(h, "HMI");
	if (!m) {
		printf("dlsym HMI failed: %s\n", dlerror());
		fflush(0);
		_exit(1);
	}
	printf("module: id=%s name=%s api=%u.%u\n",
	       m->common.id ? m->common.id : "(null)",
	       m->common.name ? m->common.name : "(null)",
	       (u32)m->common.module_api_version, (u32)m->common.hal_api_version);

	if (!m->get_number_of_cameras) {
		printf("no get_number_of_cameras\n");
		fflush(0);
		_exit(1);
	}
	printf("calling get_number_of_cameras\n");
	fflush(0);
	n = m->get_number_of_cameras();
	printf("cameras=%d\n", n);
	fflush(0);

	for (i = 0; i < n; i++) {
		unsigned char buf[4096];
		int r;

		memset(buf, 0, sizeof(buf));
		printf("calling get_camera_info(%d)\n", i);
		fflush(0);
		r = m->get_camera_info ? m->get_camera_info(i, (camera_info_t *)buf) : -1;
		fflush(0);
		printf("camera %d: ret=%d facing=%d orientation=%d devver=0x%x\n",
		       i, r, *(int *)(buf + 0), *(int *)(buf + 4),
		       *(u32 *)(buf + 8));
	}

	{
		struct bsa sa2;
		memset(&sa2, 0, sizeof(sa2));
		sa2.sa_flags = 4;
		sa2.sa_handler = (void (*)(int))segv_handler;
		sigaction(SIGSEGV, &sa2, 0);
	}
	printf("methods=%p open=%p\n", (void *)m->common.methods, m->common.methods ? (void *)m->common.methods->open : (void *)0);
	fflush(0);
	if (m->common.methods && m->common.methods->open) {
		hw_device_t *dev = (hw_device_t *)0;
		int r = m->common.methods->open(&m->common, "0", &dev);
		printf("open(0): ret=%d dev=%p", r, (void *)dev);
		if (!r && dev)
			printf(" tag=0x%x version=0x%x",
			       (u32)dev->tag, (u32)dev->version);
		printf("\n");
	}

	fflush(0);
	_exit(0);
}
