/* 把 liblog 的输出转发到 stderr（用于 logd 不工作时抓 wpa_supplicant 的错误）
 * 编译： -shared -fPIC -nostdinc -nostdlib
 */
typedef unsigned long size_t;
typedef __builtin_va_list va_list;

extern int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
extern long write(int fd, const void *buf, size_t n);
extern int strlen(const char *s);

static void emit(const char *tag, const char *fmt, va_list ap)
{
	char buf[1024];
	int n = 0;

	if (tag) {
		long l = (long)strlen(tag);
		if (l > 60) l = 60;
		write(2, tag, (size_t)l);
		write(2, ": ", 2);
	}
	n = vsnprintf(buf, sizeof(buf), fmt, ap);
	if (n > 0)
		write(2, buf, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1));
	write(2, "\n", 1);
}

int __android_log_print(int prio, const char *tag, const char *fmt, ...)
{
	va_list ap;
	(void)prio;
	__builtin_va_start(ap, fmt);
	emit(tag, fmt, ap);
	__builtin_va_end(ap);
	return 0;
}

int __android_log_vprint(int prio, const char *tag, const char *fmt, va_list ap)
{
	(void)prio;
	emit(tag, fmt, ap);
	return 0;
}

int __android_log_write(int prio, const char *tag, const char *text)
{
	(void)prio;
	if (tag) { write(2, tag, strlen(tag)); write(2, ": ", 2); }
	write(2, text, strlen(text));
	write(2, "\n", 1);
	return 0;
}

int __android_log_buf_print(int bufID, int prio, const char *tag, const char *fmt, ...)
{
	va_list ap;
	(void)bufID; (void)prio;
	__builtin_va_start(ap, fmt);
	emit(tag, fmt, ap);
	__builtin_va_end(ap);
	return 0;
}

int __android_log_buf_write(int bufID, int prio, const char *tag, const char *text)
{
	(void)bufID; (void)prio;
	if (tag) { write(2, tag, strlen(tag)); write(2, ": ", 2); }
	write(2, text, strlen(text));
	write(2, "\n", 1);
	return 0;
}
