#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/time.h>

static int outfd(void) {
    static int fd = -1;
    if (fd < 0) {
        const char *p = getenv("LOGSHIM_OUT");
        if (!p) p = "/data/local/tmp/logshim.txt";
        fd = open(p, O_WRONLY|O_CREAT|O_APPEND, 0666);
        if (fd < 0) fd = 2;
    }
    return fd;
}

static void emit(int prio, const char *tag, const char *msg) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    char line[4096];
    int n = snprintf(line, sizeof(line), "%ld.%03ld %d %s: %s\n",
                     (long)tv.tv_sec, (long)(tv.tv_usec/1000), prio,
                     tag ? tag : "-", msg ? msg : "");
    if (n > 0) {
        if (n > (int)sizeof(line)-1) n = sizeof(line)-1;
        write(outfd(), line, n);
    }
}

int __android_log_print(int prio, const char *tag, const char *fmt, ...) {
    char buf[3072];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    emit(prio, tag, buf);
    return (int)strlen(buf);
}

int __android_log_vprint(int prio, const char *tag, const char *fmt, va_list ap) {
    char buf[3072];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    emit(prio, tag, buf);
    return (int)strlen(buf);
}

int __android_log_write(int prio, const char *tag, const char *text) {
    emit(prio, tag, text);
    return (int)strlen(text);
}

int __android_log_buf_print(int bufid, int prio, const char *tag, const char *fmt, ...) {
    char buf[3072];
    va_list ap;
    (void)bufid;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    emit(prio, tag, buf);
    return (int)strlen(buf);
}

int __android_log_buf_write(int bufid, int prio, const char *tag, const char *text) {
    (void)bufid;
    emit(prio, tag, text);
    return (int)strlen(text);
}

void __android_log_assert(const char *cond, const char *tag, const char *fmt, ...) {
    char buf[2048];
    va_list ap;
    (void)cond;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    emit(7, tag, buf);
    _exit(127);
}
