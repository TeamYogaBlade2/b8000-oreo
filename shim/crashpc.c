/* B8000 crash reporter v5.
 *
 * What the earlier versions established:
 *   v1  fault PC is inside AOSP libEGL (egl_context_t::~egl_context_t), stack
 *       exhausted, fault addr = sp-8.
 *   v2  the stack above the guard page repeats a fixed 40-byte unit, and the
 *       unwinder prints nothing usable.
 *   v4  the repeated unit decodes (via /proc/self/maps) to two libEGL code
 *       addresses and a stack canary.
 *   v5  scan a large window, find where the 40-byte periodicity STOPS.  Above
 *       that point is the recursion's outermost frame, and above it the real
 *       call chain of whoever started it.
 */
#include <signal.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <ucontext.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>

#define MAXMAPS 2048
#define MAXWORDS 65536          /* 256 KB */

static char g_altstack[SIGSTKSZ * 16];

struct mapent { uint32_t start, end; char name[64]; };
static struct mapent g_maps[MAXMAPS];
static int g_nmaps;

static void emit(const char *s) { ssize_t r = write(2, s, strlen(s)); (void)r; }

static void parse_maps(void)
{
    int fd = open("/proc/self/maps", O_RDONLY);
    if (fd < 0) return;
    static char buf[65536];
    ssize_t got = 0;
    for (;;) {
        ssize_t n = read(fd, buf + got, sizeof(buf) - 1 - (size_t)got);
        if (n <= 0) break;
        got += n;
        if ((size_t)got >= sizeof(buf) - 1) break;
    }
    close(fd);
    if (got <= 0) return;
    buf[got] = 0;
    char *line = buf;
    while (line && *line && g_nmaps < MAXMAPS) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        unsigned long s0 = 0, e0 = 0;
        char perms[8] = {0}, path[64] = {0};
        int f = sscanf(line, "%lx-%lx %7s %*s %*s %*s %63s", &s0, &e0, perms, path);
        if (f >= 3) {
            g_maps[g_nmaps].start = (uint32_t)s0;
            g_maps[g_nmaps].end = (uint32_t)e0;
            snprintf(g_maps[g_nmaps].name, sizeof(g_maps[g_nmaps].name), "%s", path);
            g_nmaps++;
        }
        line = nl ? nl + 1 : 0;
    }
}

static const struct mapent *find_map(uint32_t v)
{
    if (!v) return 0;
    for (int i = 0; i < g_nmaps; i++)
        if (g_maps[i].start <= v && v < g_maps[i].end) return &g_maps[i];
    return 0;
}

static void show_word(uint32_t v, char *out, size_t n)
{
    const struct mapent *m = find_map(v);
    const char *base = m ? strrchr(m->name, '/') : 0;
    if (m)
        snprintf(out, n, "%08x %s+0x%x", v, base ? base + 1 : (m->name[0] ? m->name : "<anon>"),
                 (unsigned)(v - m->start));
    else
        snprintf(out, n, "%08x ?", v);
}

static void handler(int sig, siginfo_t *si, void *uctx)
{
    ucontext_t *uc = (ucontext_t *)uctx;
    void *pc = (void *)(uintptr_t)uc->uc_mcontext.arm_pc;
    void *lr = (void *)(uintptr_t)uc->uc_mcontext.arm_lr;
    void *sp = (void *)(uintptr_t)uc->uc_mcontext.arm_sp;
    Dl_info pi;
    char b[512];
    int n;

    parse_maps();
    int okp = dladdr(pc, &pi);
    n = snprintf(b, sizeof(b), "B8000CRASH sig=%d addr=%p pc=%p(%s+0x%lx) lr=%p sp=%p r7=%08x fp=%08x nmaps=%d\n",
                 sig, si->si_addr, pc, okp ? pi.dli_fname : "?",
                 okp ? (unsigned long)((char *)pc - (char *)pi.dli_fbase) : 0UL, lr, sp,
                 (unsigned)uc->uc_mcontext.arm_r7, (unsigned)uc->uc_mcontext.arm_fp, g_nmaps);
    if (n > 0) { ssize_t r = write(2, b, n); (void)r; }

    /* ---- frame-pointer walk (only meaningful against a libEGL built with
     *      -fno-omit-frame-pointer).  Thumb code uses r7, ARM code r11. ---- */
    {
        uint32_t fps[2];
        fps[0] = (uint32_t)uc->uc_mcontext.arm_r7;
        fps[1] = (uint32_t)uc->uc_mcontext.arm_fp;
        for (int fi = 0; fi < 2; fi++) {
            uint32_t fp = fps[fi];
            if (!find_map(fp) && !(fp > (uint32_t)(uintptr_t)sp && fp < (uint32_t)(uintptr_t)sp + 0x20000))
                continue;
            size_t maxf = 600000;
            uint32_t first = 0;
            size_t i = 0;
            char line[256];
            for (; i < maxf; i++) {
                const struct mapent *fm = find_map(fp);
                if (!fm) {
                    if (!(fp > (uint32_t)(uintptr_t)sp && fp < (uint32_t)(uintptr_t)sp + 0x20000)) break;
                } else if ((fm->end - fp) < 8) break;
                uint32_t ret = *(const uint32_t *)(uintptr_t)(fp + 4);
                uint32_t next = *(const uint32_t *)(uintptr_t)fp;
                if (i == 0) first = ret;
                if (ret != first) break;
                if (!next || next <= fp) { fp = next; i++; break; }
                fp = next;
            }
            n = snprintf(line, sizeof(line),
                         "  FPWALK[%d] fpboot=0x%08x frames_repeating=%u first_ret=0x%08x\n",
                         fi, fps[fi], (unsigned)i, first);
            if (n > 0) { ssize_t r = write(2, line, n); (void)r; }
            if (i > 0 && i < 600000) {
                /* print the transition region: a few frames either side */
                uint32_t f2 = fps[fi];
                for (size_t k = 0; k < i && f2; k++) {
                    const struct mapent *fm = find_map(f2);
                    if (!fm || (fm->end - f2) < 8) break;
                    f2 = *(const uint32_t *)(uintptr_t)f2;
                }
                uint32_t show = f2;
                for (int k = 0; k < 16 && show; k++) {
                    const struct mapent *fm = find_map(show);
                    if (!fm || (fm->end - show) < 8) break;
                    char a0[96];
                    show_word(*(const uint32_t *)(uintptr_t)(show + 4), a0, sizeof(a0));
                    n = snprintf(line, sizeof(line), "    TR%02d fp=0x%08x ret=%s\n", k, show, a0);
                    if (n > 0) { ssize_t r = write(2, line, n); (void)r; }
                    show = *(const uint32_t *)(uintptr_t)show;
                }
            }
            break;   /* only the first plausible fp register */
        }
    }

    /* first mapped page at or above sp */
    uintptr_t addr = ((uintptr_t)sp + 0xfff) & ~(uintptr_t)0xfff;
    if (!find_map((uint32_t)addr)) addr += 0x1000;
    const struct mapent *m = find_map((uint32_t)addr);
    if (!m) { emit("B8000CRASH no mapped stack above sp\n"); _exit(97); }

    size_t maxw = (m->end - addr) / 4;
    if (maxw > MAXWORDS) maxw = MAXWORDS;

    const uint32_t *w = (const uint32_t *)addr;

    /* reference unit: the first 10 words (40 bytes) of the repeating region */
    uint32_t unit[10];
    memcpy(unit, w, sizeof(unit));

    /* scan the WHOLE stack downwards: the highest index that still matches the
     * unit is the outermost recursive frame; above it the real call chain sits */
    size_t total = (m->end - m->start) / 4;
    if (total > (1u << 21)) total = 1u << 21;          /* cap 8 MB */
    const uint32_t *base = (const uint32_t *)(uintptr_t)m->start;
    size_t lowest = ((addr - m->start) / 4);
    size_t top = 0;
    int found = 0;
    for (size_t i = total - 10; i > lowest; i--) {
        if (base[i] == unit[0] && memcmp(&base[i], unit, sizeof(unit)) == 0) {
            top = i; found = 1; break;
        }
    }
    n = snprintf(b, sizeof(b),
                 "  stack 0x%lx..0x%lx  unit@0x%lx  repeats=%u  top_match=%s0x%lx\n",
                 (unsigned long)m->start, (unsigned long)m->end, (unsigned long)addr,
                 (unsigned)((total - lowest) / 10),
                 found ? "" : "(none) ", found ? (unsigned long)(m->start + top * 4) : 0UL);
    if (n > 0) { ssize_t r = write(2, b, n); (void)r; }

    if (found) {
        size_t from = (top > 96) ? top - 96 : 0;
        size_t to = top + 160; if (to > total) to = total;
        char line[300];
        for (size_t k = from; k < to; k += 4) {
            char a0[80], a1[80], a2[80], a3[80];
            show_word(base[k], a0, sizeof(a0));
            show_word(base[k + 1], a1, sizeof(a1));
            show_word(base[k + 2], a2, sizeof(a2));
            show_word(base[k + 3], a3, sizeof(a3));
            n = snprintf(line, sizeof(line), "  %s0x%08lx | %s | %s | %s | %s\n",
                         (k == top) ? ">>> " : "    ", (unsigned long)(m->start + k * 4),
                         a0, a1, a2, a3);
            if (n > 0) { ssize_t r = write(2, line, n); (void)r; }
        }
    }
    _exit(97);
}


/* ---- interpose eglCreateWindowSurface: proves whether the entry point is
 *      re-entered, and logs the caller of the first call ---- */
static int g_cws_depth;

void *eglCreateWindowSurface(void *dpy, void *cfg, void *win, const int *attribs)
{
    static void *(*real)(void *, void *, void *, const int *);
    if (!real) real = (void *(*)(void *, void *, void *, const int *))dlsym(RTLD_NEXT, "eglCreateWindowSurface");

    int depth = __sync_add_and_fetch(&g_cws_depth, 1);
    if (depth <= 3 || depth == 100 || depth == 1000) {
        Dl_info di;
        void *caller = __builtin_return_address(0);
        char b[256];
        int n;
        if (dladdr(caller, &di) && di.dli_fname)
            n = snprintf(b, sizeof(b), "B8000CWS depth=%d caller=%s+0x%lx\n", depth,
                         di.dli_fname, (unsigned long)((char *)caller - (char *)di.dli_fbase));
        else
            n = snprintf(b, sizeof(b), "B8000CWS depth=%d caller=%p\n", depth, caller);
        if (n > 0) { ssize_t r = write(2, b, n); (void)r; }
    }
    if (depth > 1000) { emit("B8000CWS runaway\n"); _exit(96); }
    void *r = real ? real(dpy, cfg, win, attribs) : 0;
    __sync_sub_and_fetch(&g_cws_depth, 1);
    return r;
}

__attribute__((constructor)) static void install_crash_handler(void)
{
    stack_t ss;
    memset(&ss, 0, sizeof(ss));
    ss.ss_sp = g_altstack;
    ss.ss_size = sizeof(g_altstack);
    sigaltstack(&ss, NULL);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    sigaction(SIGFPE, &sa, NULL);
}

/* ---- interpose operator delete: catch delete(p) -> dtor -> delete(p) loops ----
 * A repeating 40-byte frame whose return address sits right after a
 * `blx _ZdlPv@plt` means some object's deleting destructor re-enters the
 * delete path.  Track recently-deleted pointers; if one comes back, dump the
 * callers while the stack is still shallow. */
struct delent { const void *p; int count; void *ra; };
static struct delent g_del[32];

__attribute__((no_instrument_function))
static void del_track(const void *p, void *ra)
{
    if (!p) return;
    /* open addressing, 32 slots */
    unsigned h = ((unsigned)(uintptr_t)p >> 4) & 31;
    for (unsigned i = 0; i < 32; i++) {
        struct delent *e = &g_del[(h + i) & 31];
        if (e->p == p) {
            e->count++;
            if (e->count == 2 || e->count == 3 || e->count == 5) {
                Dl_info di;
                char b[256];
                int n;
                if (dladdr(ra, &di) && di.dli_fname)
                    n = snprintf(b, sizeof(b), "B8000DEL p=%p count=%d ra=%s+0x%lx\n",
                                 p, e->count, di.dli_fname,
                                 (unsigned long)((char *)ra - (char *)di.dli_fbase));
                else
                    n = snprintf(b, sizeof(b), "B8000DEL p=%p count=%d ra=%p\n", p, e->count, ra);
                if (n > 0) { ssize_t r = write(2, b, n); (void)r; }
            }
            if (e->count >= 64) {
                emit("B8000DEL delete-loop confirmed, aborting early\n");
                _exit(95);
            }
            return;
        }
        if (e->p == 0 || e->count == 0) { e->p = p; e->count = 1; e->ra = ra; return; }
    }
    /* table full: reset */
    memset(g_del, 0, sizeof(g_del));
}

void my_del(void *p) __asm__("_ZdlPv");
void my_del(void *p)
{
    del_track(p, __builtin_return_address(0));
    static void (*real)(void *);
    if (!real) real = (void (*)(void *))dlsym(RTLD_NEXT, "_ZdlPv");
    if (real) real(p);
}

void my_del_sized(void *p, unsigned sz) __asm__("_ZdlPvj");
void my_del_sized(void *p, unsigned sz)
{
    (void)sz;
    del_track(p, __builtin_return_address(0));
    static void (*real)(void *, unsigned);
    if (!real) real = (void (*)(void *, unsigned))dlsym(RTLD_NEXT, "_ZdlPvj");
    if (real) real(p, sz);
}
