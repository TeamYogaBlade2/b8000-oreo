/* agpsd_launch: 模拟 init 给 mtk_agpsd 准备 socket 环境。
 *
 * 4.4 init.rc:
 *   service agpsd /system/bin/mtk_agpsd
 *       socket agpsd  stream 660 gps system
 *       socket agpsd2 stream 660 gps system
 *       socket agpsd3 stream 660 gps system
 *
 * init 会 bind 这三个 socket，并把 fd 通过 ANDROID_SOCKET_<name> 传给服务。
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <stdlib.h>

static int bind_socket(const char *name, const char *path)
{
	int fd;
	struct sockaddr_un addr;
	char fdbuf[16];
	char envname[64];

	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) {
		perror("socket");
		return -1;
	}
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
	unlink(path);
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		fprintf(stderr, "bind %s: %s\n", path, strerror(errno));
		return -1;
	}
	if (listen(fd, 4) < 0) {
		fprintf(stderr, "listen %s: %s\n", path, strerror(errno));
		return -1;
	}
	chmod(path, 0660);
	chown(path, 1021, 1000);	/* gps:system */
	snprintf(fdbuf, sizeof(fdbuf), "%d", fd);
	snprintf(envname, sizeof(envname), "ANDROID_SOCKET_%s", name);
	setenv(envname, fdbuf, 1);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: %s /path/to/mtk_agpsd\n", argv[0]);
		return 1;
	}
	if (bind_socket("agpsd", "/dev/socket/agpsd") < 0 ||
	    bind_socket("agpsd2", "/dev/socket/agpsd2") < 0 ||
	    bind_socket("agpsd3", "/dev/socket/agpsd3") < 0)
		return 1;
	execv(argv[1], &argv[1]);
	perror("execv");
	return 1;
}
