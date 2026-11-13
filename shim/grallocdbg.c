/* B8000: why does gralloc reject the buffer in ANWBIncRef?
 *
 * The NDK does not ship <hardware/hardware.h>, so the few structures needed
 * are declared here.  Offsets match AOSP 4.4/8.1 (both use the same layout).
 *
 *   1. hw_get_module("gralloc")          - which module actually loads
 *   2. open + alloc 64x64 RGBA           - same usage bits as the EGL test
 *   3. dump private_handle_t words       - magic @+0x18, flags @+0x1c
 *   4. call module slot +0xf8            - the entry ANWBIncRef uses
 *   5. walk the table at module+0xe8     - existing (magic, flags) keys
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* stderr is unbuffered: the HAL may _exit() before stdio flushes */
#undef printf
#define printf(...) fprintf(stderr, __VA_ARGS__)

#define SLOT_INCREF  0xf8
#define TABLE_OFF    0xe8
#define ENTRY_NEXT   0x5c
#define ENTRY_REFCNT 0x14

struct hw_module_t;
struct hw_device_t;

struct hw_module_methods_t {
    int (*open)(const struct hw_module_t* module, const char* id,
                struct hw_device_t** device);
};

struct hw_module_t {
    uint32_t tag;
    uint16_t module_api_version;
    uint16_t hal_api_version;
    const char* id;
    const char* name;
    const char* author;
    struct hw_module_methods_t* methods;
    void* dso;
    uint32_t reserved[32 - 7];
};

struct hw_device_t {
    uint32_t tag;
    uint32_t version;
    struct hw_module_t* module;
    uint32_t reserved[12];
    int (*close)(struct hw_device_t* device);
};

typedef const void* buffer_handle_t;

struct alloc_device_t {
    struct hw_device_t common;
    int (*alloc)(struct alloc_device_t* dev, int w, int h, int format, int usage,
                 buffer_handle_t* handle, int* stride);
    int (*free)(struct alloc_device_t* dev, buffer_handle_t handle);
    void* reserved_proc[7];
};

#define GRALLOC_HARDWARE_MODULE_ID "gralloc"
#define HAL_PIXEL_FORMAT_RGBA_8888 1

#define GRALLOC_USAGE_SW_READ_OFTEN  0x00000003U
#define GRALLOC_USAGE_SW_WRITE_OFTEN 0x00000030U
#define GRALLOC_USAGE_HW_TEXTURE     0x00000100U
#define GRALLOC_USAGE_HW_RENDER      0x00000200U

static void walk_table(struct hw_module_t* mod)
{
    char* e = *(char**)((char*)mod + TABLE_OFF);
    printf("table head = %p\n", (void*)e);
    int n = 0;
    while (e && n < 32) {
        int k0 = *(int*)(e + 0);
        int k1 = *(int*)(e + 4);
        int rc = *(int*)(e + ENTRY_REFCNT);
        printf("  entry[%d] %p key=(0x%08x, 0x%08x) refcnt=%d\n", n, (void*)e, k0, k1, rc);
        e = *(char**)(e + ENTRY_NEXT);
        n++;
    }
    if (n == 0) printf("  (table is empty)\n");
}

int main(void)
{
    void* hw = dlopen("libhardware.so", RTLD_NOW);
    if (!hw) { printf("dlopen(libhardware) failed: %s\n", dlerror()); return 1; }
    int (*hw_get_module)(const char*, const struct hw_module_t**) =
            (int (*)(const char*, const struct hw_module_t**))dlsym(hw, "hw_get_module");
    if (!hw_get_module) { printf("dlsym(hw_get_module) failed\n"); return 1; }

    struct hw_module_t* mod = NULL;
    int err = hw_get_module(GRALLOC_HARDWARE_MODULE_ID,
                            (const struct hw_module_t**)&mod);
    if (err != 0 || !mod) { printf("hw_get_module(gralloc) failed: %d\n", err); return 2; }
    printf("module: id=%s name=%s author=%s\n", mod->id, mod->name, mod->author);
    printf("module at %p, methods=%p\n", (void*)mod, (void*)mod->methods);

    struct hw_device_t* base = NULL;
    err = mod->methods->open(mod, "gpu0", &base);
    if (err != 0 || !base) { printf("open failed: %d\n", err); return 3; }
    struct alloc_device_t* dev = (struct alloc_device_t*)base;
    printf("alloc device at %p (alloc=%p free=%p)\n", (void*)dev,
           (void*)dev->alloc, (void*)dev->free);

    int usage = 0x133;   /* what egltest3 uses: HW_RENDER|HW_TEXTURE|SW_READ */
    buffer_handle_t h = NULL;
    int stride = 0;
    err = dev->alloc(dev, 64, 64, HAL_PIXEL_FORMAT_RGBA_8888, usage, &h, &stride);
    printf("alloc err=%d handle=%p stride=%d usage=0x%x\n", err, h, stride, usage);
    if (err != 0 || !h) return 4;

    int* w = (int*)h;
    for (int i = 0; i < 10; i++) printf("  handle[%2d] = 0x%08x\n", i, w[i]);
    printf("  -> magic(0x18)=0x%08x flags(0x1c)=0x%08x\n", w[6], w[7]);

    { /* lock() usage matrix on a freshly allocated buffer */
      const void* h3=NULL; int st3=0;
      int aus[] = {0x133, 0x933, 0x900, 0x800, 0x100};
      int lusA[] = {0x3, 0x33, 0x133};
      for (unsigned a=0;a<sizeof(aus)/sizeof(int);a++) {
        const void* hh=NULL; int ss=0;
        int ea=dev->alloc(dev,1280,800,1,aus[a],&hh,&ss);
        printf("alloc usage=0x%03x -> err=%d magic=0x%x\n", aus[a], ea,
               ea==0 ? ((const int*)hh)[6] : -1);
        if (ea==0) {
          for (unsigned l=0;l<sizeof(lusA)/sizeof(int);l++) {
            void* v=NULL;
            typedef int (*lf)(const void*, const void*, int,int,int,int,int,void**);
            typedef int (*uf)(const void*, const void*);
            int r=((lf)(*(void**)((char*)mod+0x88)))(mod,hh,lusA[l],0,0,0,0,&v);
            printf("   lock 0x%03x -> %d\n", lusA[l], r);
            if (r==0) ((uf)(*(void**)((char*)mod+0x8c)))(mod,hh);
          }
          dev->free(dev,hh);
        }
      }
      int e3=0;
      printf("lock test: alloc(1280x800,0x133) err=%d stride=%d\n", e3, st3);
      typedef int (*lockf)(const void*, const void*, int, int,int,int,int, void**);
      typedef int (*unlockf)(const void*, const void*);
      lockf lk = (lockf)(*(void**)((char*)mod + 0x88));
      unlockf ul = (unlockf)(*(void**)((char*)mod + 0x8c));
      int lus[] = {0x3, 0x33, 0x133, 0x333, 0x1, 0x10, 0x800, 0x0};
      for (unsigned i=0;i<sizeof(lus)/sizeof(int);i++) {
        void* vv=NULL;
        int r=lk(mod,h3,lus[i],0,0,0,0,&vv);
        printf("  lock usage=0x%03x -> err=%d vaddr=%p\n", lus[i], r, vv);
        if (r==0) ul(mod,h3);
      }
      dev->free(dev,h3);
    }

    { int usages[] = {0x133,0x333,0x933,0x8933,0x800,0x8133,0x100,0x200,0x3,0x30};
      int dims[][2] = {{64,64},{33,33},{1280,800},{100,37}};
      for (unsigned u=0;u<sizeof(usages)/sizeof(int);u++)
        for (unsigned d=0;d<4;d++) {
          const void* h2=NULL; int st2=0;
          int e=dev->alloc(dev,dims[d][0],dims[d][1],1,usages[u],&h2,&st2);
          printf("alloc %4dx%-4d usage=0x%04x -> err=%d stride=%d\n",
                 dims[d][0],dims[d][1],usages[u],e,st2);
          if (e==0&&h2) dev->free(dev,h2);
        }
    }

    typedef int (*inc_fn)(void*, void*);
    inc_fn f = (inc_fn)(*(void**)((char*)mod + SLOT_INCREF));
    printf("slot+0x%x = %p\n", SLOT_INCREF, (void*)f);
    if (f) {
        int rc = f(mod, (void*)h);
        printf("ANWBIncRef-equivalent rc = %d (0 == ok)\n", rc);
    }

    walk_table(mod);

    dev->free(dev, h);
    base->close(base);
    return 0;
}
