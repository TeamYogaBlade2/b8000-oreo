/* gps_hal_test: 直接加载 4.4 的 gps.default.so，调 init/start，看 NMEA。
 *
 * 4.4 HAL 导出 gps__get_gps_interface()，返回标准 GpsInterface。
 * 这里用 8.1 的 gps.h 结构（前 10 个字段与 4.4 一致），
 * GpsCallbacks.size 故意填 4.4 的 40 字节。
 */
#include <hardware/gps.h>
#include <dlfcn.h>
#include <stdio.h>
#include <unistd.h>
#include <pthread.h>
#include <string.h>
#include <signal.h>
#include <ucontext.h>
#include <stdlib.h>

static void segv(int sig, siginfo_t *si, void *uc)
{
	ucontext_t *u = (ucontext_t *)uc;

	printf("SIGSEGV sig=%d addr=%p pc=%p lr=%p sp=%p\n", sig, si->si_addr,
	       (void *)u->uc_mcontext.arm_pc, (void *)u->uc_mcontext.arm_lr,
	       (void *)u->uc_mcontext.arm_sp);
	fflush(stdout);
	_exit(2);
}

static void nmea_cb(GpsUtcTime ts, const char *nmea, int len)
{
	(void)ts;
	if (nmea && len > 0)
		fwrite(nmea, 1, len, stdout);
}

static void loc_cb(GpsLocation *loc)
{
	if (loc)
		printf("LOC lat=%.7f lon=%.7f acc=%.1f\n",
		       loc->latitude, loc->longitude, loc->accuracy);
}

static void status_cb(GpsStatus *s)
{
	if (s)
		printf("STATUS %d\n", s->status);
}

static void sv_cb(GpsSvStatus *sv) { (void)sv; }
static void cap_cb(uint32_t caps) { printf("CAPS 0x%x\n", caps); }
static void wl_acq(void) { }
static void wl_rel(void) { }
static void utc_cb(GpsUtcTime t) { (void)t; }

static void epo_stub(void)
{
	printf("EPO_CB\n");
}

static pthread_t thread_cb(const char *name, void (*start)(void *), void *arg)
{
	pthread_t t;

	(void)name;
	if (pthread_create(&t, NULL, start, arg) != 0)
		return 0;
	return t;
}

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "gps.default.so";
	void *h;
	const GpsInterface *(*get_if)(void *);
	const GpsInterface *iface;
	GpsCallbacks cb;
	int i, r;

	setvbuf(stdout, NULL, _IONBF, 0);
	{
		struct sigaction sa;
		memset(&sa, 0, sizeof(sa));
		sa.sa_sigaction = segv;
		sa.sa_flags = SA_SIGINFO;
		sigaction(SIGSEGV, &sa, NULL);
		sigaction(SIGBUS, &sa, NULL);
		sigaction(SIGABRT, &sa, NULL);
	}
	printf("loading %s\n", path);
	h = dlopen(path, RTLD_NOW);
	if (!h) {
		printf("dlopen failed: %s\n", dlerror());
		return 1;
	}
	get_if = (const GpsInterface *(*)(void *))dlsym(h, "gps__get_gps_interface");
	if (!get_if) {
		printf("dlsym failed: %s\n", dlerror());
		return 1;
	}
	iface = get_if(NULL);
	printf("interface=%p size=%u\n", (void *)iface,
	       iface ? (unsigned)iface->size : 0);
	if (iface) {
		unsigned *t = (unsigned *)iface;
		int k;
		for (k = 0; k < 14; k++)
			printf("  iface[%d]=%08x\n", k, t[k]);
	}
	if (!iface)
		return 1;

	memset(&cb, 0, sizeof(cb));
	cb.size = 40;			/* 4.4 GpsCallbacks 的大小 */
	cb.location_cb = loc_cb;
	cb.status_cb = status_cb;
	cb.sv_status_cb = sv_cb;
	cb.nmea_cb = nmea_cb;
	cb.set_capabilities_cb = cap_cb;
	cb.acquire_wakelock_cb = wl_acq;
	cb.release_wakelock_cb = wl_rel;
	cb.create_thread_cb = thread_cb;
	cb.request_utc_time_cb = utc_cb;
	/* 4.4 MTK HAL 里 create_thread 回调在 index 9（不是 8.1 的 8），
	 * 再塞一份，保证它拿到的是真正的 pthread_create 包装。 */
	((void **)&cb)[9] = (void *)thread_cb;
	((void **)&cb)[10] = (void *)utc_cb;
	((void **)&cb)[11] = (void *)sv_cb;

	if (dlopen(NULL, RTLD_NOW)) { /* no-op */ }
	printf("calling init\n");
	r = iface->init(&cb);
	printf("init=%d\n", r);
	{
		unsigned long base = (unsigned long)iface - 0xbda4;
		printf("base=%08lx epo_slot=%p\n", base, (void *)(base + 0xc130));
		*(void **)(base + 0xc130) = (void *)epo_stub;
	}
	printf("calling start\n");
	r = iface->start();
	printf("start=%d\n", r);

	for (i = 0; i < 30; i++) {
		sleep(1);
		fflush(stdout);
	}
	iface->stop();
	iface->cleanup();
	printf("done\n");
	return 0;
}
