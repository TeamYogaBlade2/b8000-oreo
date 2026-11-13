/* B8000: identify the PVR function that libpvrANDROID_WSEGL.so calls through
 * the per-display services table at +0xf8 (the one that rejects gralloc
 * buffers in ANWBIncRef).
 *
 * How the address is derived (static, from libpvrANDROID_WSEGL.so):
 *   c6c: ldr r5, [pc, #56]     ; literal at 0xca8 = 0x33b6
 *   c72: add r5, pc            ; r5 = (0xc76) + 0x33b6 = 0x402c  (runtime: base+0x402c)
 *   c74: ldr r6, [r5, #0]      ; r6 = g   (PVR services struct)
 *   c7e: ldr.w r3, [r3, #248]  ; r3 = *(g + 0xf8)
 *
 * WSEGL is only loaded after eglInitialize(), so the library base has to be
 * read from /proc/self/maps at runtime - that is the whole point of this tool.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>

typedef void* EGLDisplay;
typedef unsigned int EGLint;
typedef unsigned int EGLBoolean;

#define WSEGL_SLOT_OFF 0x402c
#define PVR_FN_OFF     0xf8

static uintptr_t find_base(const char* soname)
{
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    char line[512];
    uintptr_t base = 0;
    while (fgets(line, sizeof line, f)) {
        if (!strstr(line, soname)) continue;
        if (!strstr(line, "r-xp")) continue;   /* first exec mapping == base */
        base = (uintptr_t)strtoul(line, NULL, 16);
        break;
    }
    fclose(f);
    return base;
}

int main(void)
{
    void* h = dlopen("libEGL.so", RTLD_NOW);
    if (!h) { printf("dlopen(libEGL.so) failed: %s\n", dlerror()); return 1; }

    EGLDisplay (*eglGetDisplay)(void*) = (void*)dlsym(h, "eglGetDisplay");
    EGLBoolean (*eglInitialize)(EGLDisplay, EGLint*, EGLint*) =
            (void*)dlsym(h, "eglInitialize");
    if (!eglGetDisplay || !eglInitialize) { printf("dlsym failed\n"); return 1; }

    EGLDisplay dpy = eglGetDisplay((void*)0);
    EGLint maj = 0, min = 0;
    if (!eglInitialize(dpy, &maj, &min)) {
        printf("eglInitialize FAILED - is PVR EGL installed?\n");
        return 2;
    }
    printf("EGL %d.%d ok\n", maj, min);

    uintptr_t base = find_base("libpvrANDROID_WSEGL.so");
    printf("WSEGL base = %p\n", (void*)base);
    if (!base) { printf("WSEGL not mapped\n"); return 3; }

    void** slot = (void**)(base + WSEGL_SLOT_OFF);
    void* g = *slot;
    printf("slot(base+0x%x) = %p -> g = %p\n", WSEGL_SLOT_OFF, (void*)slot, g);
    if (!g) { printf("services pointer is NULL\n"); return 4; }

    void* fn = *(void**)((char*)g + PVR_FN_OFF);
    printf("*(g+0x%x) = %p\n", PVR_FN_OFF, fn);
    if (!fn) { printf("function pointer is NULL\n"); return 5; }

    Dl_info di;
    if (dladdr(fn, &di) && di.dli_fname) {
        const char* b = strrchr(di.dli_fname, '/');
        printf("FUNCTION = %s + 0x%lx\n", b ? b + 1 : di.dli_fname,
               (unsigned long)((char*)fn - (char*)di.dli_fbase));
        if (di.dli_sname) printf("SYMBOL   = %s\n", di.dli_sname);
    } else {
        printf("FUNCTION = %p (not in any mapped library)\n", fn);
    }
    return 0;
}
