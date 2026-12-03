/* 影子 liblog 的符号实现。
 *
 * 这个文件会被编进 cam44_compat.so，而 cam44_compat.so 会被复制成
 * /data/cam44/liblog.so 供 4.4 MTK HAL 使用（MTK 的 __xlog_buf_printf 会
 * 绕过 __android_log_print 直接进真 liblog，所以必须整体隔离）。
 *
 * 另一面：crash_dump32 以及其它 8.1 进程可能继承 LD_LIBRARY_PATH 而加载
 * 到这个影子 liblog。**它 import 的 liblog 符号必须全部存在**，否则会
 * `CANNOT LINK EXECUTABLE "crash_dump32"` → SIGABRT → 又触发新的
 * crash_dump → 无限递归 → 整机卡死（2026-11-25 实测 4860 个进程）。
 *
 * 需要的符号集合 = `nm -D --undefined-only /system/bin/crash_dump32`
 *                 ∩ `nm -D --defined-only /system/lib/liblog.so`
 * 用 `gen_logshim.py` 可以重新核对，别手工猜。
 *
 * 所有函数都是静默/失败返回：4.4 HAL 的日志本来就要静默（它会把坏指针
 * 传给真 liblog），crash_dump32 在正常 dump 路径也不会真的调用它们。
 */

typedef unsigned long size_t;

/* ---- 4.4 HAL 实际 import 的 4 个入口 ---- */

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

/* ---- crash_dump32 / 其它 8.1 进程需要的 ---- */

int __android_log_is_debuggable(void)
{
	return 0;
}

int __android_log_buf_write(int bufID, int prio, const char *tag, const char *msg)
{
	(void)bufID; (void)prio; (void)tag; (void)msg;
	return -1;
}

int __android_log_buf_print(int bufID, int prio, const char *tag,
			    const char *fmt, ...)
{
	(void)bufID; (void)prio; (void)tag; (void)fmt;
	return -1;
}

int __android_log_buf_vprint(int bufID, int prio, const char *tag,
			     const char *fmt, void *ap)
{
	(void)bufID; (void)prio; (void)tag; (void)fmt; (void)ap;
	return -1;
}

int android_name_to_log_id(const char *log_name)
{
	(void)log_name;
	return 0;	/* LOG_ID_MAIN */
}

void *android_openEventTagMap(const char *filename)
{
	(void)filename;
	return 0;
}

void *android_logger_list_open(int id, int mode, unsigned int tail,
			       unsigned int pid)
{
	(void)id; (void)mode; (void)tail; (void)pid;
	return 0;
}

void android_logger_list_free(void *list)
{
	(void)list;
}

int android_logger_list_read(void *list, void *log_msg)
{
	(void)list; (void)log_msg;
	return -1;
}

void android_log_processBinaryLogBuffer(void *entry, void *out,
					void *tags, void *pid)
{
	(void)entry; (void)out; (void)tags; (void)pid;
}

/* MTK 扩展（设备上的 8.1 liblog 也有）：8.1 的 gralloc.mt6589 需要它。
 * 影子 liblog 缺了它，宿主里 dlopen gralloc 会失败。 */
int MTKLogPrintf(const char *fmt, ...)
{
	(void)fmt;
	return 0;
}



/* ------------------------------------------------------------------
 * MTK HAL 的日志入口（真实约定，从 libcutils.so 的实现反汇编确认）：
 *
 *   void __xlog_buf_printf(int bufid, const xlog_rec *rec, ...)
 *      r0 = bufid
 *      r1 = rec  →  rec[0]=tag   rec[4]=fmt   rec[8]=prio/id
 *      r2,r3,sp+ = 可变参数
 *
 * 调用点看起来像 "ldr r1,[pc,#N]" 是因为 literal pool 里存的是指向
 * rodata 中 {tag,fmt,prio} 结构体的偏移，不是字符串。
 *
 * 这里 vsnprintf 后写文件（不走真 liblog，避免影子 liblog 递归）。
 * ------------------------------------------------------------------ */

extern int open(const char *path, int flags, int mode);
extern int close(int fd);
extern long write(int fd, const void *buf, unsigned long n);
extern int vsnprintf(char *buf, unsigned long n, const char *fmt,
		     __builtin_va_list ap);
extern char *getenv(const char *name);
extern int strcmp(const char *a, const char *b);

static int xlog_level(void)
{
	static int lv = -1;
	char *e;

	if (lv >= 0)
		return lv;
	lv = 0;			/* 默认全部（调试期） */
	e = getenv("CAM44_XLOG");
	if (e && strcmp(e, "warn") == 0)
		lv = 5;
	return lv;
}

static unsigned long xstrlen(const char *s)
{
	unsigned long n = 0;

	if (!s)
		return 0;
	while (s[n])
		n++;
	return n;
}

int __xlog_buf_printf(int bufid, const void *rec, ...)
{
	char buf[1024];
	char line[1200];
	const char *const *r = (const char *const *)rec;
	const char *tag = rec ? r[0] : 0;
	const char *fmt = rec ? r[1] : 0;
	__builtin_va_list ap;
	int fd;
	unsigned long n, m, k;

	(void)bufid;
	if (!fmt)
		return 0;
	__builtin_va_start(ap, rec);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	__builtin_va_end(ap);

	m = 0;
	if (tag && tag[0]) {
		n = xstrlen(tag);
		if (n > 32) n = 32;
		for (k = 0; k < n && m < sizeof(line) - 2; k++)
			line[m++] = tag[k];
		line[m++] = ':';
		line[m++] = ' ';
	}
	n = xstrlen(buf);
	for (k = 0; k < n && m < sizeof(line) - 2; k++)
		line[m++] = buf[k];
	if (m && line[m - 1] != '\n')
		line[m++] = '\n';
	line[m] = 0;

	fd = open("/data/local/tmp/mtk.log", 0x441, 0666);
	if (fd < 0)
		return 0;
	write(fd, line, m);
	close(fd);
	return 0;
}
