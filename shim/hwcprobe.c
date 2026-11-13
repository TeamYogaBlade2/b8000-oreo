#include <dlfcn.h>
#include <stdio.h>
#include <stdint.h>
#define printf(...) fprintf(stderr, __VA_ARGS__)
struct hw_module_t;
struct hw_device_t { uint32_t tag; uint32_t version; struct hw_module_t* module;
                     uint32_t r[12]; int (*close)(struct hw_device_t*); };
struct hw_module_methods_t { int (*open)(const struct hw_module_t*, const char*, struct hw_device_t**); };
struct hw_module_t { uint32_t tag; uint16_t mav, hav; const char *id,*name,*author;
                     struct hw_module_methods_t* methods; void* dso; uint32_t r[25]; };
int main(void) {
    void* hw = dlopen("libhardware.so", RTLD_NOW);
    int (*hgm)(const char*, const struct hw_module_t**) =
        (int(*)(const char*, const struct hw_module_t**))dlsym(hw,"hw_get_module");
    struct hw_module_t* m = 0;
    int e = hgm("hwcomposer", (const struct hw_module_t**)&m);
    printf("hw_get_module(hwcomposer) = %d module=%p\n", e, (void*)m);
    if (e || !m) return 1;
    printf("  id=%s name=%s api=%d.%d methods=%p\n", m->id, m->name,
           m->mav>>8, m->mav&0xff, (void*)m->methods);
    struct hw_device_t* d = 0;
    e = m->methods->open(m, "composer", &d);
    printf("open(\"hwcomposer\") = %d device=%p\n", e, (void*)d);
    if (e || !d) { e = m->methods->open(m, "gpu0", &d); printf("open(\"gpu0\") = %d device=%p\n", e, (void*)d); }
    if (d) printf("  device tag=0x%x version=%d.%d\n", d->tag, d->version>>8, d->version&0xff);
    return 0;
}
