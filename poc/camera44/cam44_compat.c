/* Compatibility shim for the 4.4.2 camera HAL on 8.1 bionic.
 *
 * - ioprio_* and the old ARM C++ EH helpers are missing from 8.1.
 * - The 4.4 String8/SharedBuffer sometimes releases a static "empty"
 *   SharedBuffer; 8.1's free aborts on that.  Skip any free() whose
 *   pointer belongs to a loaded shared object (static data), and call
 *   the real libc free for genuine heap pointers.
 */
typedef unsigned long size_t;
extern void abort(void);
extern void *dlopen(const char *filename, int flag);
extern void *dlsym(void *handle, const char *symbol);
extern int dladdr(const void *addr, void *info);

typedef struct {
	const char *dli_fname;
	void *dli_fbase;
	const char *dli_sname;
	void *dli_saddr;
} Dl_info;

static void (*real_free)(void *);
static int in_free;

__attribute__((constructor)) static void shim_init(void)
{
	void *h = dlopen("/system/lib/libc.so", 2 /*RTLD_NOW*/);

	real_free = h ? (void (*)(void *))dlsym(h, "free") : 0;
}

void free(void *p)
{
	Dl_info info;

	if (!p)
		return;
	if (!in_free && dladdr(p, &info) && info.dli_fname)
		return;		/* static data inside a .so */
	in_free++;
	if (real_free)
		real_free(p);
	in_free--;
}

static long sys3(long n, long a, long b, long c)
{
	register long r0 asm("r0") = a;
	register long r1 asm("r1") = b;
	register long r2 asm("r2") = c;
	register long r7 asm("r7") = n;
	asm volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
	return r0;
}

int ioprio_set(int which, int who, int ioprio)
{
	return (int)sys3(315, which, who, ioprio);
}

int ioprio_get(int which, int who)
{
	return (int)sys3(314, which, who, 0);
}

void __cxa_begin_cleanup(void *exc) { (void)exc; }

void __cxa_call_unexpected(void *exc)
{
	(void)exc;
	abort();
}

void *__cxa_type_match(void *exc, void *type, int is_ref, void **matched)
{
	(void)exc;
	(void)type;
	(void)is_ref;
	if (matched)
		*matched = 0;
	return 0;
}

/* The 4.4 libutils/libcamera_client log path passes a corrupted String8
 * pointer into 8.1 liblog.  Silencing the log calls keeps the HAL alive. */
int __android_log_print(int prio, const char *tag, const char *fmt, ...)
{
	(void)prio; (void)tag; (void)fmt;
	return 0;
}

int __android_log_vprint(int prio, const char *tag, const char *fmt, void *ap)
{
	(void)prio; (void)tag; (void)fmt; (void)ap;
	return 0;
}

int __android_log_write(int prio, const char *tag, const char *text)
{
	(void)prio; (void)tag; (void)text;
	return 0;
}

void __android_log_assert(const char *cond, const char *tag, const char *fmt, ...)
{
	(void)cond; (void)tag; (void)fmt;
}
