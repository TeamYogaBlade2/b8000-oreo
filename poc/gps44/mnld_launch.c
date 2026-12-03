/* mnld_launch: 手动给 4.4 mnld 准备 init 的 "socket mnld" 环境。
 *
 * 4.4 init.rc:
 *   service mnld /system/xbin/mnld
 *       socket mnld stream 660 gps system
 *
 * init 会 bind /dev/socket/mnld，并把 fd 通过 ANDROID_SOCKET_mnld 传给服务。
 * mnld 自己只调用 listen()/accept()，不 bind()。这里模拟 init 做的事。
 */
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
	const char *path = "/dev/socket/mnld";
	int s;
	struct sockaddr_un addr;
	char fdbuf[16];

	if (argc < 2) {
		fprintf(stderr, "usage: %s /path/to/mnld\n", argv[0]);
		return 1;
	}

	s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (s < 0) {
		perror("socket");
		return 1;
	}
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
	unlink(path);
	if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("bind");
		return 1;
	}
	chmod(path, 0660);
	chown(path, 1021, 1021);	/* gps:gps */

	snprintf(fdbuf, sizeof(fdbuf), "%d", s);
	setenv("ANDROID_SOCKET_mnld", fdbuf, 1);

	execv(argv[1], &argv[1]);
	perror("execv");
	return 1;
}
