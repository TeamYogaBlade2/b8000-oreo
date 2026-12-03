/* proxy_test: dlopen the 8.1 HAL1 proxy, open camera 0 and take a picture.
 * Exercises the full path: proxy -> host RPC -> 4.4 HAL -> JPEG data callback
 * -> 8.1 camera_memory_t in this process. */
#include "cam44_bridge.h"

extern void *dlopen(const char *filename, int flag);
extern void *dlsym(void *handle, const char *symbol);
extern char *dlerror(void);
extern void *malloc(size_t n);
extern void free(void *p);
extern int printf(const char *fmt, ...);
extern unsigned long strlen(const char *s);
extern int usleep(unsigned int usec);
extern void _exit(int status);
extern int unsetenv(const char *name);
extern int open(const char *path, int flags, int mode);
extern int close(int fd);
extern long write(int fd, const void *b, unsigned long n);
#define MARK(c) write(2, c "\n", sizeof(c))

#define RTLD_NOW 2

static volatile int g_got_jpeg;
static unsigned int g_jpeg_size;

static void mem_release(camera_memory_t *mem)
{
	if (!mem)
		return;
	if (mem->data)
		free(mem->data);
	free(mem);
}

static camera_memory_t *test_get_memory(int fd, size_t size, unsigned int num,
					void *user)
{
	camera_memory_t *mem;
	(void)fd;
	(void)num;
	(void)user;
	mem = malloc(sizeof(*mem));
	if (!mem)
		return 0;
	mem->data = malloc(size ? size : 1);
	if (!mem->data) {
		free(mem);
		return 0;
	}
	mem->size = size;
	mem->handle = 0;
	mem->release = mem_release;
	return mem;
}

static void test_notify(int32_t msg_type, int32_t ext1, int32_t ext2, void *user)
{
	(void)user;
	printf("test: notify 0x%x ext=%d,%d\n", msg_type, ext1, ext2);
}

static void test_data(int32_t msg_type, const camera_memory_t *mem,
		      unsigned int index, void *metadata, void *user)
{
	(void)metadata;
	(void)user;
	printf("test: data 0x%x index=%u size=%lu\n", msg_type, index,
	       (unsigned long)(mem ? mem->size : 0));
	if (mem && mem->data && mem->size > 4) {
		const unsigned char *p = mem->data;

		printf("test: first bytes %02x %02x %02x %02x\n",
		       p[0], p[1], p[2], p[3]);
	}
	if (msg_type == CAMERA_MSG_COMPRESSED_IMAGE) {
		g_jpeg_size = mem ? (unsigned int)mem->size : 0;
		g_got_jpeg = 1;
		if (mem && mem->data && mem->size) {
			int fd = open("/data/local/tmp/test.jpg",
				      0x241 /*O_WRONLY|O_CREAT|O_TRUNC*/, 0666);

			if (fd >= 0) {
				write(fd, mem->data, mem->size);
				close(fd);
				printf("test: wrote /data/local/tmp/test.jpg\n");
			}
		}
	}
}

static void test_data_ts(int64_t ts, int32_t msg_type,
			 const camera_memory_t *mem, unsigned int index,
			 void *user)
{
	(void)ts;
	(void)user;
	printf("test: data_ts 0x%x index=%u size=%lu\n", msg_type, index,
	       (unsigned long)(mem ? mem->size : 0));
}

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "/data/cam44/camera.default.so";
	/* 避免 crash_dump32 继承私有库路径（见 ROLLBACK.md §5） */
	unsetenv("LD_PRELOAD");
	unsetenv("LD_LIBRARY_PATH");
	void *h;
	hw_module_t *mod;
	struct {
		hw_module_t common;
		int (*get_number_of_cameras)(void);
		int (*get_camera_info)(int, camera_info_t *);
	} *m;
	int n, i;
	const char *mode = argc > 2 ? argv[2] : "capture";

	MARK("M1 before dlopen");
	h = dlopen(path, RTLD_NOW);
	MARK("M2 after dlopen");
	if (!h) {
		printf("test: dlopen failed: %s\n", dlerror());
		return 1;
	}
	mod = (hw_module_t *)dlsym(h, "HMI");
	MARK("M3 after dlsym");
	if (!mod) {
		printf("test: dlsym HMI failed: %s\n", dlerror());
		return 1;
	}
	m = (void *)mod;
	printf("test: module id=%s name=%s api=0x%x\n", mod->id, mod->name,
	       (unsigned)mod->module_api_version);

	MARK("M4 before get_num");
	n = m->get_number_of_cameras();
	MARK("M5 after get_num");
	printf("test: cameras=%d\n", n);
	for (i = 0; i < n; i++) {
		camera_info_t info;

		if (m->get_camera_info(i, &info) == 0)
			printf("test: camera %d facing=%d orient=%d devver=0x%x\n",
			       i, info.facing, info.orientation,
			       info.device_version);
	}
	if (n < 1)
		return 1;
	if (mode[0] == 'e') {
		printf("test: enum-only, done\n");
		_exit(0);
	}

	{
		hw_device_t *dev = 0;
		camera_device_t *cd;
		camera_device_ops_t *ops;
		char *params;
		int r;

		r = mod->methods->open(mod, "0", &dev);
		printf("test: open=%d dev=%p\n", r, (void *)dev);
		if (r || !dev)
			return 1;
		cd = (camera_device_t *)dev;
		ops = cd->ops;
		ops->set_callbacks(cd, test_notify, test_data, test_data_ts,
				   test_get_memory, 0);
		ops->enable_msg_type(cd, CAMERA_MSG_COMPRESSED_IMAGE |
					 CAMERA_MSG_SHUTTER);
		params = ops->get_parameters(cd);
		if (params) {
			printf("test: params len=%lu\n",
			       (unsigned long)strlen(params));
			/* Tiny resolution keeps the first test cheap. */
			ops->set_parameters(cd,
					    "picture-size=640x480;"
					    "jpeg-quality=80");
			printf("test: set picture-size=640x480\n");
			if (ops->put_parameters)
				ops->put_parameters(cd, params);
		} else {
			printf("test: get_parameters returned NULL\n");
		}
		if (mode[0] == 'o') {
			printf("test: open-only, closing\n");
			if (ops->release)
				ops->release(cd);
			if (cd->common.close)
				cd->common.close(&cd->common);
			_exit(0);
		}
		printf("test: set_preview_window\n");
		ops->set_preview_window(cd, (void *)1);
		r = ops->start_preview(cd);
		printf("test: start_preview=%d\n", r);
		usleep(800000);
		r = ops->take_picture(cd);
		printf("test: take_picture=%d\n", r);
		for (i = 0; i < 200 && !g_got_jpeg; i++)
			usleep(100000);
		printf("test: jpeg=%d size=%u\n", g_got_jpeg, g_jpeg_size);
		if (ops->stop_preview)
			ops->stop_preview(cd);
		ops->disable_msg_type(cd, CAMERA_MSG_COMPRESSED_IMAGE);
		if (ops->release)
			ops->release(cd);
		if (cd->common.close)
			cd->common.close(&cd->common);
	}

	printf("test: done\n");
	_exit(g_got_jpeg ? 0 : 2);
}
