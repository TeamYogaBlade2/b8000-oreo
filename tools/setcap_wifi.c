/* 给文件写 security.capability = cap_net_admin,cap_net_raw+ep
 * 值与编译出的 system.img 里一致：
 *   01 00 00 02 | 00 30 00 00 | 00 00 00 00 | 00*8
 * 用法: setcap_wifi <file>
 */
extern long setxattr(const char *path, const char *name, const void *value,
                     unsigned long size, int flags);
extern long getxattr(const char *path, const char *name, void *value, unsigned long size);
extern long write(int fd, const void *buf, unsigned long n);

static void out(const char *s){unsigned long n=0;while(s[n])n++;write(1,s,n);}
static void hex(const unsigned char *p, unsigned long n){
	const char *d="0123456789abcdef"; char b[3]; unsigned long i;
	for(i=0;i<n;i++){b[0]=d[p[i]>>4];b[1]=d[p[i]&15];b[2]=' ';write(1,b,3);}
}

int main(int argc, char **argv)
{
	static const unsigned char cap[20] = {
		0x01,0x00,0x00,0x02,	/* VFS_CAP_REVISION_2 | EFFECTIVE */
		0x00,0x30,0x00,0x00,	/* permitted: CAP_NET_ADMIN(12)|CAP_NET_RAW(13) */
		0x00,0x00,0x00,0x00,	/* inheritable */
		0,0,0,0,0,0,0,0		/* data[1] */
	};
	unsigned char rb[32];
	long r;

	if (argc < 2) { out("usage: setcap_wifi <file>\n"); return 2; }

	r = setxattr(argv[1], "security.capability", cap, sizeof(cap), 0);
	out(r == 0 ? "setxattr ok\n" : "setxattr FAILED\n");
	if (r != 0) return 1;

	r = getxattr(argv[1], "security.capability", rb, sizeof(rb));
	if (r > 0) { out("readback: "); hex(rb, (unsigned long)r); out("\n"); }
	return 0;
}
