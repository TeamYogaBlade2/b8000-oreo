/* 列出文件的 xattr（重点看 security.capability 是否还在） */
extern long listxattr(const char *path, char *list, unsigned long size);
extern long getxattr(const char *path, const char *name, void *value, unsigned long size);
extern long write(int fd, const void *buf, unsigned long n);
extern int strlen2(const char *s);

static unsigned long slen(const char *s){unsigned long n=0;while(s[n])n++;return n;}
static void out(const char *s){write(1,s,slen(s));}
static void hex(const unsigned char *p, unsigned long n){
	const char *d="0123456789abcdef";
	char b[3];
	unsigned long i;
	for(i=0;i<n;i++){ b[0]=d[p[i]>>4]; b[1]=d[p[i]&15]; b[2]=' '; write(1,b,3); }
}

int main(int argc, char **argv)
{
	char list[4096];
	long n, i;
	unsigned char val[64];

	if (argc < 2) { out("usage: lsxattr <file>\n"); return 2; }
	n = listxattr(argv[1], list, sizeof(list));
	if (n < 0) { out("listxattr failed\n"); return 3; }
	if (n == 0) { out("(no xattrs)\n"); return 0; }
	for (i = 0; i < n; i += slen(list + i) + 1) {
		const char *name = list + i;
		out(name);
		if (slen(name) > 18 && name[9] == 'c') { /* security.capability */
			long m = getxattr(argv[1], name, val, sizeof(val));
			if (m > 0) { out(" = "); hex(val, (unsigned long)m); }
		}
		out("\n");
	}
	return 0;
}
