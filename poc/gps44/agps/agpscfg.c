/* Minimal client for MTK 4.4 mtk_agpsd /dev/socket/agpsd protocol.
 * Replays MtkAgpsManagerService.enable() + writeAgpsConfig2Agpsd()
 * + updateAllCurrnetConfig2Agpsd() (WiFi flag + resolved SUPL IP).
 * Integers are little-endian.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/select.h>
#include <sys/time.h>

static int g_fd = -1;

static void wr_int(int v) {
    unsigned char b[4];
    b[0]=v & 0xff; b[1]=(v>>8)&0xff; b[2]=(v>>16)&0xff; b[3]=(v>>24)&0xff;
    if (write(g_fd, b, 4) != 4) fprintf(stderr, "wr_int fail fd=%d errno=%d\n", g_fd, errno);
}
static void wr_bytes(const char *s, int n) {
    if (n > 0 && write(g_fd, s, n) != n) fprintf(stderr, "wr_bytes fail fd=%d errno=%d\n", g_fd, errno);
}

static int resolve4(const char *host, char *out, size_t outlen) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) return -1;
    struct sockaddr_in *sin = (struct sockaddr_in *)res->ai_addr;
    if (!inet_ntop(AF_INET, &sin->sin_addr, out, outlen)) { freeaddrinfo(res); return -1; }
    freeaddrinfo(res);
    return 0;
}

static void send_ip(const char *ip) {
    wr_int(17); wr_int(1); wr_int(-1); wr_int(-1); wr_int(-1);   /* WIFI_DATA_CONN on */
    wr_int(16);                                                   /* NW_IPADDR */
    wr_int((int)strlen(ip));
    wr_int(-1); wr_int(-1); wr_int(-1);
    wr_bytes(ip, (int)strlen(ip));
}

int main(int argc, char **argv) {
    int si_mode = (argc > 1) ? atoi(argv[1]) : 1;
    int do_enable = (argc > 2) ? atoi(argv[2]) : 1;
    const char *name = (argc > 3) ? argv[3] : "Google";
    const char *addr = (argc > 4) ? argv[4] : "supl.google.com";
    int port = (argc > 5) ? atoi(argv[5]) : 7275;
    int tls  = (argc > 6) ? atoi(argv[6]) : 1;
    int loop_s = (argc > 7) ? atoi(argv[7]) : 0;
    int cfgfirst = (argc > 8 && !strcmp(argv[8], "cfgfirst"));
    const char *extaddr = "0123456789*#+";
    const char *mlcnum  = "0123456789*#+";
    struct sockaddr_un sa;

    signal(SIGPIPE, SIG_IGN);
    fprintf(stderr, "pid=%d start\n", getpid());
    g_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (g_fd < 0) { perror("socket"); return 1; }
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    strcpy(sa.sun_path, "/dev/socket/agpsd");
    if (connect(g_fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        perror("connect /dev/socket/agpsd");
        return 1;
    }

    if (do_enable && !cfgfirst) {
        wr_int(1); wr_int(tls); wr_int(port);
        wr_int((int)strlen(name)); wr_int((int)strlen(addr));
        wr_bytes(name, (int)strlen(name));
        wr_bytes(addr, (int)strlen(addr));
        fprintf(stderr, "sent ENABLE tls=%d port=%d name=%s addr=%s\n", tls, port, name, addr);
    }

    wr_int(4); wr_int(-1); wr_int(-1); wr_int(-1); wr_int(-1);
    wr_int(si_mode); wr_int(0); wr_int(22); wr_int(0); wr_int(0); wr_int(0);
    wr_int(8); wr_int(8); wr_int(1); wr_int(0); wr_int(0); wr_int(0);
    wr_int(0); wr_int(0); wr_int(0); wr_int(10); wr_int(1); wr_int(0);
    wr_int(0); wr_int(1); wr_int(0); wr_int(0); wr_int(0);
    wr_int((int)strlen(extaddr)); wr_int((int)strlen(mlcnum));
    wr_int(2); wr_int(0); wr_int(1); wr_int(50); wr_int(60); wr_int(30);
    wr_int(30); wr_int(240); wr_int(0); wr_int(60); wr_int(6); wr_int(0);
    wr_int(0);
    wr_bytes(extaddr, (int)strlen(extaddr));
    wr_bytes(mlcnum, (int)strlen(mlcnum));
    fprintf(stderr, "sent CONFIG siMode=%d\n", si_mode);
    if (do_enable && cfgfirst) {
        wr_int(1); wr_int(tls); wr_int(port);
        wr_int((int)strlen(name)); wr_int((int)strlen(addr));
        wr_bytes(name, (int)strlen(name));
        wr_bytes(addr, (int)strlen(addr));
        fprintf(stderr, "sent ENABLE (after config)\n");
    }

    if (loop_s > 0) {
        char ip[64];
        int first = 1;
        for (int i = 0; i < loop_s; i += 2) {
            /* drain anything agpsd sends us (hello / requests) */
            for (int k = 0; k < 10; k++) {
                fd_set rf; FD_ZERO(&rf); FD_SET(g_fd, &rf);
                struct timeval tv = { 0, 100000 };
                if (select(g_fd + 1, &rf, NULL, NULL, &tv) <= 0) break;
                unsigned char rb[512];
                int rn = read(g_fd, rb, sizeof(rb));
                if (rn <= 0) { fprintf(stderr, "RX closed rn=%d errno=%d\n", rn, errno); break; }
                fprintf(stderr, "RX %d:", rn);
                for (int q = 0; q < rn && q < 64; q++) fprintf(stderr, "%02x", rb[q]);
                fprintf(stderr, " | ");
                for (int q = 0; q < rn && q < 64; q++) { unsigned char c = rb[q]; fputc((c>=32&&c<127)?c:'.', stderr); }
                fprintf(stderr, "\n");
            }
            if (resolve4(addr, ip, sizeof(ip)) == 0) {
                if (first) {
                    fprintf(stderr, "resolved %s -> %s\n", addr, ip);
                    int t = socket(AF_INET, SOCK_STREAM, 0);
                    struct sockaddr_in sin; memset(&sin,0,sizeof(sin));
                    sin.sin_family = AF_INET; sin.sin_port = htons(port);
                    inet_pton(AF_INET, ip, &sin.sin_addr);
                    int fl = fcntl(t, F_GETFL, 0); fcntl(t, F_SETFL, fl | O_NONBLOCK);
                    int r = connect(t, (struct sockaddr*)&sin, sizeof(sin));
                    const char *st;
                    if (r == 0) st = "ok";
                    else if (errno == EINPROGRESS) {
                        fd_set wf; FD_ZERO(&wf); FD_SET(t, &wf);
                        struct timeval tv = { 2, 0 };
                        int sr = select(t + 1, NULL, &wf, NULL, &tv);
                        if (sr > 0) { int soerr = 0; socklen_t sl = sizeof(soerr);
                            getsockopt(t, SOL_SOCKET, SO_ERROR, &soerr, &sl);
                            st = soerr ? strerror(soerr) : "ok"; }
                        else st = sr == 0 ? "timeout" : strerror(errno);
                    } else st = strerror(errno);
                    fprintf(stderr, "tcp probe %s:%d -> %s\n", ip, port, st);
                    close(t);
                    first = 0;
                }
                send_ip(ip);
            } else {
                fprintf(stderr, "resolve %s failed\n", addr);
            }
            usleep(2000 * 1000);
        }
    }
    close(g_fd);
    return 0;
}
