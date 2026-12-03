/* myinsmod: 直接 init_module() 的自带 insmod。
 * 8.1 的 toybox insmod 在这个 3.4 内核上会失败（copy_from_user EFAULT），
 * 这里自己读文件、自己调系统调用。需要 root。
 *
 * 用法: myinsmod <file.ko> [args]
 */
typedef unsigned long size_t;

extern long syscall(long num, ...);
extern int open(const char *path, int flags, int mode);
extern int close(int fd);
extern long read(int fd, void *buf, size_t n);
extern long lseek(int fd, long off, int whence);
extern void *malloc(size_t n);
extern int printf(const char *fmt, ...);

#define __NR_init_module 128
#define O_RDONLY 0

int main(int argc, char **argv)
{
	long len, n, r;
	char *buf;
	int fd;

	if (argc < 2) {
		printf("usage: myinsmod file.ko [args]\n");
		return 1;
	}
	fd = open(argv[1], O_RDONLY, 0);
	if (fd < 0) {
		printf("myinsmod: open %s failed (%d)\n", argv[1], fd);
		return 1;
	}
	len = lseek(fd, 0, 2 /*SEEK_END*/);
	lseek(fd, 0, 0);
	if (len <= 0) {
		printf("myinsmod: bad size %ld\n", len);
		return 1;
	}
	buf = malloc((size_t)len);
	if (!buf)
		return 1;
	n = read(fd, buf, (size_t)len);
	close(fd);
	printf("myinsmod: %s size=%ld read=%ld\n", argv[1], len, n);
	if (n != len)
		return 1;
	r = syscall(__NR_init_module, buf, (unsigned long)len,
		    argc > 2 ? argv[2] : "");
	printf("myinsmod: init_module -> %ld\n", r);
	return r ? 1 : 0;
}
