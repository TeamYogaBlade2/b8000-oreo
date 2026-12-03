/* lens_ctl: 直接操作 /dev/FM50AF（需要 root：节点是 system:camera 0660）。
 *
 * 用法:
 *   lens_ctl               读 MOTORINFO（当前/宏/无穷位置）
 *   lens_ctl 120 788 500   依次 MOVETO 到每个位置（每次停 400ms 再回读）
 *   lens_ctl seq           在 120 和 788 之间来回 10 次（每次 1s）
 *
 * 用途: 验证 VCM 到底动不动 —— 相机预览开着的时候跑 seq，截图看清晰度
 * 是否跟着变；不动则说明是驱动/供电层面的问题。
 */
typedef unsigned long size_t;
typedef unsigned int u32;
typedef int s32;

extern int printf(const char *fmt, ...);
extern int open(const char *path, int flags, int mode);
extern int close(int fd);
extern int ioctl(int fd, unsigned long req, ...);
extern int usleep(unsigned int usec);
extern void _exit(int status);
extern int strcmp(const char *a, const char *b);
extern int atoi(const char *s);
extern int setvbuf(void *stream, char *buf, int mode, size_t size);
extern int access(const char *path, int mode);
extern void *stdout;

/* _IOC(dir,type,nr,size) = dir<<30 | size<<16 | type<<8 | nr ; 'A'=0x41
 * G_MOTORINFO: 3x unsigned long + 3x bool(1B) = 15 -> 16
 * MOVETO/SETINFPOS/SETMACROPOS: unsigned long = 4 */
#define FM50AFIOC_G_MOTORINFO 0x80104100UL
#define FM50AFIOC_T_MOVETO    0x40044101UL
#define FM50AFIOC_T_SETINFPOS 0x40044102UL
#define FM50AFIOC_T_SETMACROPOS 0x40044103UL

struct motorinfo {
	unsigned long cur;
	unsigned long macro;
	unsigned long inf;
	int moving;
	int opened;
	int sr;
};

static int g_fd;

static void show(void)
{
	struct motorinfo mi;
	int r;

	for (r = 0; r < (int)sizeof(mi); r++)
		((char *)&mi)[r] = 0;
	r = ioctl(g_fd, FM50AFIOC_G_MOTORINFO, &mi);
	printf("lens: G_MOTORINFO r=%d cur=%lu macro=%lu inf=%lu moving=%d open=%d sr=%d\n",
	       r, mi.cur, mi.macro, mi.inf, mi.moving, mi.opened, mi.sr);
}

int main(int argc, char **argv)
{
	int i, r;

	setvbuf(stdout, 0, 2, 0);
	g_fd = open("/dev/FM50AF", 2 /*O_RDWR*/, 0);
	printf("lens: open=%d\n", g_fd);
	if (g_fd < 0)
		return 1;
	show();
	if (argc > 1 && !strcmp(argv[1], "loop")) {
		unsigned long pos[2] = {120, 788};
		int n = 0;

		r = ioctl(g_fd, FM50AFIOC_T_SETINFPOS, 0UL);
		printf("lens: SETINFPOS(0) r=%d\n", r);
		r = ioctl(g_fd, FM50AFIOC_T_SETMACROPOS, 1023UL);
		printf("lens: SETMACROPOS(1023) r=%d\n", r);
		while (access("/data/local/tmp/stop_lens", 0) < 0) {
			r = ioctl(g_fd, FM50AFIOC_T_MOVETO, pos[n & 1]);
			printf("lens: MOVETO %lu r=%d\n", pos[n & 1], r);
			show();
			usleep(1500000);
			n++;
			if (n > 400) break;
		}
		printf("lens: loop end n=%d\n", n);
	} else if (argc > 1 && !strcmp(argv[1], "seq")) {
		unsigned long pos[2] = {120, 788};

		r = ioctl(g_fd, FM50AFIOC_T_SETINFPOS, 0UL);
		printf("lens: SETINFPOS(0) r=%d\n", r);
		r = ioctl(g_fd, FM50AFIOC_T_SETMACROPOS, 1023UL);
		printf("lens: SETMACROPOS(1023) r=%d\n", r);
		for (i = 0; i < 10; i++) {
			r = ioctl(g_fd, FM50AFIOC_T_MOVETO, pos[i & 1]);
			printf("lens: MOVETO %lu r=%d\n", pos[i & 1], r);
			usleep(1000000);
			show();
		}
	} else if (argc > 1) {
		for (i = 1; i < argc; i++) {
			unsigned long p = (unsigned long)atoi(argv[i]);

			r = ioctl(g_fd, FM50AFIOC_T_MOVETO, p);
			printf("lens: MOVETO %lu r=%d\n", p, r);
			usleep(400000);
			show();
		}
	}
	close(g_fd);
	printf("lens: done\n");
	_exit(0);
}
