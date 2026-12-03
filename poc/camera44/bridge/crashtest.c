/* 故意崩溃：用来验证 crash_dump32 在"污染环境"下仍能链接。
 * 不用 printf（避免任何 libc 初始化差异），直接 write + 空指针写。 */
extern long write(int fd, const void *buf, unsigned long n);
int main(void)
{
	write(2, "CRASHME\n", 8);
	*(volatile int *)0 = 1;
	return 0;
}
