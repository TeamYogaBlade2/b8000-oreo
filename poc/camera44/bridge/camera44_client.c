/* camera44_client: talk to camera44_host over the Unix socket (test only). */
typedef unsigned int u32;
typedef int s32;
typedef unsigned long size_t;

extern int socket(int domain, int type, int protocol);
extern int connect(int fd, const void *addr, unsigned int len);
extern long read(int fd, void *buf, size_t n);
extern long write(int fd, const void *buf, size_t n);
extern int close(int fd);
extern int printf(const char *fmt, ...);
extern int strcmp(const char *a, const char *b);
extern void *memset(void *s, int c, size_t n);

#define AF_UNIX 1
#define SOCK_STREAM 1
#define SOCK_NAME "camera44"
#define SOCK_ADDRLEN (2 + 1 + 9)

struct sockaddr_un {
	unsigned short sun_family;
	char sun_path[108];
};

#define CMD_GET_NUM 1
#define CMD_GET_INFO 2
#define CMD_OPEN 3
#define CMD_CLOSE 4

struct msg_hdr {
	u32 cmd;
	u32 arg;
	u32 len;
};

struct msg_rep {
	s32 ret;
	u32 len;
};

struct info_blob {
	s32 ret;
	s32 facing;
	s32 orientation;
	u32 device_version;
	u32 meta_len;
};

static int full_read(int fd, void *buf, size_t n)
{
	unsigned char *p = buf;

	while (n) {
		long r = read(fd, p, n);

		if (r <= 0)
			return -1;
		p += r;
		n -= r;
	}
	return 0;
}

static int full_write(int fd, const void *buf, size_t n)
{
	const unsigned char *p = buf;

	while (n) {
		long r = write(fd, p, n);

		if (r <= 0)
			return -1;
		p += r;
		n -= r;
	}
	return 0;
}

static int connect_host(void)
{
	struct sockaddr_un sa;
	int fd;
	const char *p = SOCK_NAME;
	int i = 0;

	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	sa.sun_path[0] = 0;
	while (p[i] && i < 100) {
		sa.sun_path[1 + i] = p[i];
		i++;
	}
	if (connect(fd, &sa, SOCK_ADDRLEN)) {
		close(fd);
		return -1;
	}
	return fd;
}

int main(int argc, char **argv)
{
	struct msg_hdr h;
	unsetenv("LD_PRELOAD");
	unsetenv("LD_LIBRARY_PATH");
	int fd;
	s32 n;
	struct msg_rep rep;
	struct info_blob ib;
	unsigned char meta[4096];
	int do_open = 1;

	if (argc > 1 && argv[1][0] == 'n')
		do_open = 0;

	fd = connect_host();
	if (fd < 0) {
		printf("client: connect failed\n");
		return 1;
	}

	memset(&h, 0, sizeof(h));
	h.cmd = CMD_GET_NUM;
	if (full_write(fd, &h, sizeof(h)) || full_read(fd, &n, sizeof(n))) {
		printf("client: GET_NUM failed\n");
		return 1;
	}
	printf("cameras=%d\n", n);
	close(fd);

	if (n < 1)
		return 0;

	fd = connect_host();
	memset(&h, 0, sizeof(h));
	h.cmd = CMD_GET_INFO;
	h.arg = 0;
	if (full_write(fd, &h, sizeof(h)) || full_read(fd, &rep, sizeof(rep))) {
		printf("client: GET_INFO failed\n");
		return 1;
	}
	if (rep.len < sizeof(ib) || full_read(fd, &ib, sizeof(ib))) {
		printf("client: GET_INFO short reply\n");
		return 1;
	}
	printf("info: ret=%d facing=%d orientation=%d devver=0x%x meta_len=%u\n",
	       ib.ret, ib.facing, ib.orientation, ib.device_version,
	       ib.meta_len);
	if (ib.meta_len) {
		u32 got = ib.meta_len > sizeof(meta) ? sizeof(meta) : ib.meta_len;

		if (full_read(fd, meta, got) == 0)
			printf("meta: version=%u size=%u first16=%02x%02x%02x%02x\n",
			       *(u32 *)(meta + 0), *(u32 *)(meta + 4),
			       meta[8], meta[9], meta[10], meta[11]);
	}
	close(fd);

	if (do_open) {
		fd = connect_host();
		memset(&h, 0, sizeof(h));
		h.cmd = CMD_OPEN;
		h.arg = 0;
		if (full_write(fd, &h, sizeof(h)) || full_read(fd, &n, sizeof(n))) {
			printf("client: OPEN failed\n");
			return 1;
		}
		printf("open(0)=%d\n", n);
		close(fd);

		fd = connect_host();
		memset(&h, 0, sizeof(h));
		h.cmd = CMD_CLOSE;
		if (full_write(fd, &h, sizeof(h))) {
			printf("client: CLOSE failed\n");
			return 1;
		}
		close(fd);
	}

	return 0;
}
