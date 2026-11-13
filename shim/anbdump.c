#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <ui/GraphicBuffer.h>
using namespace android;
int main() {
    sp<GraphicBuffer> gb = new GraphicBuffer(64, 64, PIXEL_FORMAT_RGBA_8888,
        GraphicBuffer::USAGE_HW_RENDER | GraphicBuffer::USAGE_HW_TEXTURE |
        GraphicBuffer::USAGE_SW_READ_OFTEN, "anbdump");
    if (gb->initCheck() != 0) { printf("initCheck=%d\n", gb->initCheck()); return 1; }
    ANativeWindowBuffer* a = gb->getNativeBuffer();
    uint32_t* p = (uint32_t*)a;
    for (int i = 0; i < 20; i++) printf("[0x%02x] = 0x%08x\n", i*4, p[i]);
    printf("handle=%p (expect at 0x3c)\n", (void*)a->handle);
    return 0;
}
