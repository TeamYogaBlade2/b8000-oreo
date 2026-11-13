/* B8000: call WSEGL table[5] CreatePBufferDrawable and table[12]
 * GetDrawableParameters directly on a real MTK gralloc buffer, to find out
 * which of the 7 "return 3" paths rejects it.
 *
 * WSEGL table is at libpvrANDROID_WSEGL.so + 0x3E50 (verified earlier):
 *   [5]  +0x14  CreatePBufferDrawable(display, 0, &drawable, buffer, &out)
 *   [12] +0x30  GetDrawableParameters(drawable, &params, &render, attr)
 *
 * CreatePBufferDrawable requires *buffer == 0x5f626672 ('_bfr'), and
 * ANWBIncRef reads buffer+0x18 (incRef fn) and buffer+0x3c (gralloc handle).
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define printf(...) fprintf(stderr, __VA_ARGS__)

struct hw_module_t; struct hw_device_t;
struct hw_module_methods_t { int (*open)(const struct hw_module_t*, const char*, struct hw_device_t**); };
struct hw_module_t { uint32_t tag; uint16_t mav, hav; const char *id, *name, *author;
                     struct hw_module_methods_t* methods; void* dso; uint32_t r[25]; };
struct hw_device_t { uint32_t tag, version; struct hw_module_t* module; uint32_t r[12];
                     int (*close)(struct hw_device_t*); };
struct alloc_device_t { struct hw_device_t common;
    int (*alloc)(struct alloc_device_t*, int, int, int, int, const void**, int*);
    int (*free)(struct alloc_device_t*, const void*); void* r[7]; };

static int stub_incRef(void) { return 0; }

static uintptr_t base_of(const char* soname) {
    FILE* f = fopen("/proc/self/maps", "r"); if (!f) return 0;
    char line[512]; uintptr_t b = 0;
    while (fgets(line, sizeof line, f)) {
        if (strstr(line, soname) && strstr(line, "r-xp")) { b = strtoul(line, NULL, 16); break; }
    }
    fclose(f); return b;
}

int main(void) {
    void* hw = dlopen("libhardware.so", RTLD_NOW);
    int (*hgm)(const char*, const struct hw_module_t**) =
        (int (*)(const char*, const struct hw_module_t**))dlsym(hw, "hw_get_module");
    struct hw_module_t* mod = NULL;
    if (hgm("gralloc", (const struct hw_module_t**)&mod) != 0 || !mod) { printf("no gralloc\n"); return 1; }
    struct hw_device_t* dev0 = NULL;
    if (mod->methods->open(mod, "gpu0", &dev0) != 0 || !dev0) { printf("open failed\n"); return 2; }
    struct alloc_device_t* dev = (struct alloc_device_t*)dev0;

    const void* handle = NULL; int stride = 0;
    int usage = 0x133;
    int err = dev->alloc(dev, 64, 64, 1 /*RGBA8888*/, usage, &handle, &stride);
    printf("alloc err=%d handle=%p stride=%d\n", err, handle, stride);
    if (err || !handle) return 3;

    /* fake ANativeWindowBuffer with the fields WSEGL looks at */
    static uint8_t anwb[0x80];
    *(uint32_t*)(anwb + 0x00) = 0x5f626672;             /* '_bfr' magic */
    *(void**)(anwb + 0x18) = (void*)stub_incRef;        /* incRef */
    *(const void**)(anwb + 0x3c) = handle;              /* gralloc handle */

    void* eg = dlopen("libEGL.so", RTLD_NOW);
    void* (*getDisplay)(void*) = (void*(*)(void*))dlsym(eg, "eglGetDisplay");
    int (*initialize)(void*, int*, int*) = (int(*)(void*,int*,int*))dlsym(eg, "eglInitialize");
    void* dpy = getDisplay((void*)0); int mj=0, mn=0;
    if (!initialize(dpy, &mj, &mn)) { printf("eglInitialize failed\n"); return 4; }

    uintptr_t base = base_of("libpvrANDROID_WSEGL.so");
    printf("WSEGL base=%p\n", (void*)base);
    if (!base) return 5;
    void** table = (void**)(base + 0x3E50);
    printf("table=%p\n", (void*)table);
    for (int i = 0; i < 8; i++) printf("  table[%d] %p\n", i, table[i]);

    typedef uint32_t (*create_pbuf_t)(void*, int, void**, void*, void**);
    create_pbuf_t createPbuf = (create_pbuf_t)table[5];
    void* drawable = NULL; void* out = NULL;
    uint32_t rc1 = createPbuf((void*)dpy, 0, &drawable, anwb, &out);
    printf("CreatePBufferDrawable rc=%u drawable=%p out=%p\n", rc1, drawable, out);

    if (rc1 == 0) {
        typedef uint32_t (*get_params_t)(void*, void*, void*, void*);
        get_params_t getParams = (get_params_t)table[12];
        uint8_t params[0x200]; memset(params, 0, sizeof params);
        uint32_t render = 0;
        uint32_t rc2 = getParams(drawable, params, &render, NULL);
        printf("GetDrawableParameters rc=%u render=%u\n", rc2, render);
        uint32_t* p = (uint32_t*)params;
        for (int i = 0; i < 16; i++) printf("  params[%2d]=0x%08x\n", i, p[i]);
    }
    /* Now the same buffer through IMGeglCreateImageKHR itself. */
    {
        void* im = dlopen("libIMGegl.so", RTLD_NOW);
        typedef void* (*cik_t)(void*, void*, uint32_t, void*, const int*);
        cik_t cik = (cik_t)dlsym(im, "IMGeglCreateImageKHR");
        printf("IMGeglCreateImageKHR=%p\n", (void*)cik);
        if (cik) {
            void* img = cik((void*)dpy, NULL, 0x3140, anwb, NULL);
            printf("IMGeglCreateImageKHR(anwb) -> %p\n", img);
        }
    }

    dev->free(dev, handle);
    return 0;
}
