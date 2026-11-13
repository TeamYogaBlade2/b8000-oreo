#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#define printf(...) fprintf(stderr, __VA_ARGS__)
static void show(const char* who, void* p) {
    Dl_info di; const char* n="?";
    if (p && dladdr(p,&di) && di.dli_fname) {
        const char* b=strrchr(di.dli_fname,'/'); n=b?b+1:di.dli_fname;
        printf("%-22s %p  %s+0x%lx\n", who, p, n, (unsigned long)((char*)p-(char*)di.dli_fbase));
    } else printf("%-22s %p  (unmapped)\n", who, p);
}
int main(void) {
    const char* names[] = {"glEGLImageTargetTexture2DOES","glEGLImageTargetRenderbufferStorageOES","eglCreateImageKHR",0};
    void* egl = dlopen("libEGL.so", RTLD_NOW);
    void* mtk = dlopen("/system/vendor/lib/egl/libEGL_mtk.so", RTLD_NOW);
    void* img = dlopen("/system/vendor/lib/libIMGegl.so", RTLD_NOW);
    printf("handles egl=%p mtk=%p img=%p\n", egl, mtk, img);
    void* (*gpa_mtk)(const char*) = (void*(*)(const char*))dlsym(mtk,"eglGetProcAddress");
    void* (*gpa_img)(const char*) = (void*(*)(const char*))dlsym(img,"IMGeglGetProcAddress");
    void* (*gpa_aosp)(const char*) = (void*(*)(const char*))dlsym(egl,"eglGetProcAddress");
    for (int i=0; names[i]; i++) {
        printf("--- %s\n", names[i]);
        if (gpa_mtk)  show("libEGL_mtk",  gpa_mtk(names[i]));
        if (gpa_img)  show("libIMGegl",   gpa_img(names[i]));
        if (gpa_aosp) show("libEGL(AOSP)",gpa_aosp(names[i]));
    }
    return 0;
}
