/* camera_proxy: an 8.1 HAL1 camera module that forwards everything to the
 * camera44_host process (which runs the stock 4.4.2 MTK HAL).
 *
 * Loaded by android.hardware.camera.provider@2.4-service as
 * /vendor/lib/hw/camera.default.so.  Reports module_api_version 1.0 so the
 * provider uses its built-in HAL1 wrapper (device_version 1.0 => Camera1 API).
 */
#include "cam44_bridge.h"

extern int socket(int domain, int type, int protocol);
extern int connect(int fd, const void *addr, unsigned int len);
extern long read(int fd, void *buf, size_t n);
extern long write(int fd, const void *buf, size_t n);
extern int close(int fd);
extern void *malloc(size_t n);
extern void free(void *p);
extern void *memcpy(void *d, const void *s, size_t n);
extern void *memset(void *s, int c, size_t n);
extern unsigned long strlen(const char *s);
extern char *strstr(const char *h, const char *n);
extern int strncmp(const char *a, const char *b, unsigned long n);
extern int printf(const char *fmt, ...);
extern int setvbuf(void *stream, char *buf, int mode, size_t size);
extern void *stdout;
extern int pthread_create(unsigned long *thread, const void *attr,
			  void *(*start)(void *), void *arg);
extern int fork(void);
extern char *getenv(const char *name);
extern int waitpid(int pid, int *status, int options);
extern int execve(const char *path, char *const argv[], char *const envp[]);
extern int setsid(void);
extern int dup2(int oldfd, int newfd);
extern int open(const char *path, int flags, int mode);
extern void _exit(int status);
extern int usleep(unsigned int usec);

#define SOCK_NAME "camera44"
#define SOCK_ADDRLEN (2 + 1 + 9)
#define HOST_BIN "/vendor/bin/camera44_host"
#define HOST_LIBDIR "/data/cam44"
#define HOST_LOG "/data/misc/camera/camera44-host.log"

static int g_logfd = -1;
static const char hexd[] = "0123456789abcdef";

static void plog(const char *s)
{
	if (g_logfd >= 0)
		write(g_logfd, s, strlen(s));
}

static void plog_num2(const char *tag, long v)
{
	char b[24];
	int i = 23;
	unsigned long u = (unsigned long)v;

	b[23] = '\n';
	do {
		b[--i] = '0' + (u % 10);
		u /= 10;
	} while (u && i > 1);
	plog(tag);
	if (g_logfd >= 0)
		write(g_logfd, b + i, 24 - i);
}

static int full_read(int fd, void *buf, size_t n)
{
	unsigned char *p = buf;

	while (n) {
		long r = read(fd, p, n);

		if (r <= 0)
			return -1;
		p += r;
		n -= r;
	}
	return 0;
}

static int full_write(int fd, const void *buf, size_t n)
{
	const unsigned char *p = buf;

	while (n) {
		long r = write(fd, p, n);

		if (r <= 0)
			return -1;
		p += r;
		n -= r;
	}
	return 0;
}

static int host_connect(void)
{
	struct sockaddr_un sa;
	int fd;
	const char *p = SOCK_NAME;
	int i = 0;

	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) {
		plog("P:socket failed\n");
		return -1;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	sa.sun_path[0] = 0;
	while (p[i] && i < 100) {
		sa.sun_path[1 + i] = p[i];
		i++;
	}
	if (connect(fd, &sa, SOCK_ADDRLEN)) {
		close(fd);
		plog("P:connect failed\n");
		return -1;
	}
	return fd;
}

/* Returns 0 on success; the reply payload is written into *out when non-NULL. */
static int rpc(u32 cmd, u32 arg, const void *in, u32 inlen, void *out,
	       u32 *outlen)
{
	struct msg_hdr h;
	struct msg_rep rep;
	int fd = host_connect();
	int r;

	if (fd < 0)
		return -1000;
	memset(&h, 0, sizeof(h));
	h.cmd = cmd;
	h.arg = arg;
	h.len = inlen;
	r = full_write(fd, &h, sizeof(h));
	if (!r && inlen)
		r = full_write(fd, in, inlen);
	if (r) {
		close(fd);
		return -1001;
	}
	if (!out) {
		/* still consume the reply so the host can finish cleanly */
		if (full_read(fd, &rep, sizeof(rep))) {
			close(fd);
			return -1002;
		}
		close(fd);
		return rep.ret;
	}
	if (full_read(fd, &rep, sizeof(rep))) {
		close(fd);
		return -1002;
	}
	if (outlen && rep.len) {
		u32 n = rep.len < *outlen ? rep.len : *outlen;

		/* drain whatever we do not keep */
		if (n == rep.len) {
			if (full_read(fd, out, n)) {
				close(fd);
				return -1003;
			}
		} else {
			u8 tmp[256];
			u32 left = rep.len;

			if (full_read(fd, out, n)) {
				close(fd);
				return -1003;
			}
			left -= n;
			while (left) {
				u32 chunk = left < sizeof(tmp) ? left : sizeof(tmp);

				if (full_read(fd, tmp, chunk)) {
					close(fd);
					return -1003;
				}
				left -= chunk;
			}
		}
		*outlen = rep.len;
	}
	close(fd);
	return rep.ret;
}

/* ---- 8.1 侧 CameraPreviewWindow（preview_stream_ops）---- */
typedef struct preview_stream_ops preview_stream_ops_t;
struct preview_stream_ops {
	int (*dequeue_buffer)(preview_stream_ops_t *, void **buffer, int *stride);
	int (*enqueue_buffer)(preview_stream_ops_t *, void *buffer);
	int (*cancel_buffer)(preview_stream_ops_t *, void *buffer);
	int (*set_buffer_count)(preview_stream_ops_t *, int count);
	int (*set_buffers_geometry)(preview_stream_ops_t *, int w, int h, int format);
};

/* gralloc_module_t 前缀（够用 lock/unlock）。
 * 注意 hw_module_t 是 152 字节（tag/versions/id/name/author/methods/dso/
 * reserved[25]），不能当成 8 个指针。 */
typedef struct gralloc_module {
	unsigned char common[128];	/* hw_module_t (4.4: 28 + reserved[25]*4) */
	int (*registerBuffer)(const struct gralloc_module *, const void *);
	int (*unregisterBuffer)(const struct gralloc_module *, const void *);
	int (*lock)(const struct gralloc_module *, const void *, int usage,
		    int l, int t, int w, int h, void **vaddr);
	int (*unlock)(const struct gralloc_module *, const void *);
} gralloc_module_t;

static preview_stream_ops_t *g_window;
static gralloc_module_t *g_gralloc;
static int g_pv_frames;
static int g_pv_logged;
/* 当前 Surface 已配置的几何。帧路径据此自愈：长期运行时 EVT_GEOMETRY
 * 可能停留在开机浅探测的旧尺寸(640x480, stride 1024)，而 MTK 实际输出
 * 800x600，导致按 800 宽写进 stride-1024 buffer 出现 4 段平铺/伪彩色。 */
static int g_surf_w, g_surf_h, g_surf_fmt;

static void *g_params;
static camera_notify_callback g_notify_cb;
static camera_data_callback g_data_cb;
static camera_data_timestamp_callback g_data_ts_cb;
static camera_request_memory g_get_memory;
static void *g_cb_user;

static int gralloc_open_mod(void)
{
	void *h;
	void *mod;
	void *dev = 0;

	if (g_gralloc)
		return 0;
	h = dlopen("/system/vendor/lib/hw/gralloc.mt6589.so", 2 /*RTLD_NOW*/);
	if (!h) {
		plog("P:gralloc dlopen failed\n");
		return -1;
	}
	mod = dlsym(h, "HMI");
	if (!mod) {
		plog("P:gralloc HMI missing\n");
		return -1;
	}
	{
		/* hw_module_t::methods 在偏移 20 */
		void **methods = *(void ***)((char *)mod + 20);
		int (*open_fn)(const void *, const char *, void **);

		if (!methods) {
			plog("P:gralloc no methods\n");
			return -1;
		}
		open_fn = (int (*)(const void *, const char *, void **))methods[0];
		if (!open_fn || open_fn(mod, "gpu0", &dev) || !dev) {
			plog("P:gralloc open failed\n");
			return -1;
		}
	}
	g_gralloc = (gralloc_module_t *)mod;
	plog("P:gralloc ready\n");
	return 0;
}

/* 把一帧 YUV420 复制进 8.1 窗口 buffer（目前只处理同格式平面布局） */
static void copy_frame(void *dst, int dstride, const struct preview_hdr *ph,
		       const u8 *src)
{
	int y;
	const u8 *s = src;
	u8 *d = dst;
	int sstride = (int)ph->stride;
	int w = (int)ph->width;
	int h = (int)ph->height;
	int cw = w / 2;
	int ch = h / 2;

	if (sstride < w)
		return;
	for (y = 0; y < h; y++)
		memcpy(d + (size_t)y * dstride, s + (size_t)y * sstride,
		       (size_t)(w < dstride ? w : dstride));

	/* YV12 源：V 平面后接 U 平面；目标同布局时按平面搬 */
	if (ph->format == 0x32315659 /*YV12*/) {
		const u8 *sv = s + (size_t)sstride * h;
		const u8 *su = sv + (size_t)(sstride / 2) * ch;
		u8 *dv = d + (size_t)dstride * h;
		u8 *du = dv + (size_t)(dstride / 2) * ch;

		for (y = 0; y < ch; y++) {
			memcpy(dv + (size_t)y * (dstride / 2),
			       sv + (size_t)y * (sstride / 2),
			       (size_t)(cw < dstride / 2 ? cw : dstride / 2));
			memcpy(du + (size_t)y * (dstride / 2),
			       su + (size_t)y * (sstride / 2),
			       (size_t)(cw < dstride / 2 ? cw : dstride / 2));
		}
	}
}

static void px_preview_frame(const struct preview_hdr *ph, const u8 *data)
{
	void *buf = 0;
	int dstride = 0;
	void *vaddr = 0;
	int r;

	g_pv_frames++;
	if (!g_window) {
		if (!(g_pv_frames % 60))
			plog("P:preview no window\n");
		return;
	}
	/* 自愈：如果 Surface 几何与真实帧不符（EVT_GEOMETRY 停留在开机浅探测
	 * 的旧尺寸），必须在 dequeue 之前重配 Surface，否则 buffer 已按旧 stride
	 * 分配，帧按新宽度写入就会平铺/伪彩色。只在尺寸变化时做一次。 */
	if (g_window->set_buffers_geometry &&
	    ((int)ph->width != g_surf_w || (int)ph->height != g_surf_h ||
	     (int)ph->format != g_surf_fmt)) {
		r = g_window->set_buffers_geometry(g_window,
						   (int)ph->width,
						   (int)ph->height,
						   (int)ph->format);
		g_surf_w = (int)ph->width;
		g_surf_h = (int)ph->height;
		g_surf_fmt = (int)ph->format;
		plog_num2("P:frame_resize w=", (long)ph->width);
		plog_num2("P:frame_resize h=", (long)ph->height);
		plog_num2("P:frame_resize fmt=", (long)ph->format);
		plog_num2("P:frame_resize r=", (long)r);
	}
	r = g_window->dequeue_buffer(g_window, &buf, &dstride);
	if (r || !buf) {
		if (!(g_pv_frames % 60))
			plog_num2("P:dequeue fail ", r);
		return;
	}
	if (!(g_pv_frames % 60)) {
		plog_num2("P:first frame src_stride=", (long)ph->stride);
		plog_num2("P:first frame dst_stride=", (long)dstride);
		plog_num2("P:first frame fmt=", (long)ph->format);
		plog_num2("P:first frame w=", (long)ph->width);
		plog_num2("P:first frame h=", (long)ph->height);
		plog_num2("P:first frame bufptr=", (long)buf);
	}
	/* 8.1 的 CameraPreviewWindow::sDequeueBuffer 返回的 *buffer 是
	 * buffer_handle_t（已 import 的 gralloc handle），必须用 8.1 gralloc
	 * lock 才能拿到 CPU 地址。lock 失败就 cancel，绝不能把 handle 指针
	 * 当裸地址写（那会写坏进程内存）。 */
	vaddr = 0;
	if (gralloc_open_mod() == 0 && g_gralloc && g_gralloc->lock) {
		const void *h = *(const void *const *)buf;

		if (!h) {
			plog("P:dequeue returned NULL handle\n");
			g_window->cancel_buffer(g_window, buf);
			return;
		}
		r = g_gralloc->lock(g_gralloc, h, 0x30 /*SW_WRITE_OFTEN*/,
				    0, 0, (int)ph->width, (int)ph->height, &vaddr);
		if (r != 0 || !vaddr) {
			if (!(g_pv_frames % 30))
				plog_num2("P:gralloc lock fail ", r);
			g_window->cancel_buffer(g_window, buf);
			return;
		}
	} else {
		plog("P:no gralloc\n");
		g_window->cancel_buffer(g_window, buf);
		return;
	}
	copy_frame(vaddr, dstride, ph, data);
	g_gralloc->unlock(g_gralloc, *(void **)buf);
	g_window->enqueue_buffer(g_window, buf);
}


/* 修正 JPEG 的 EXIF Orientation：MTK JPEG 编码输出的是 180° 旋转像素，
 * 但 EXIF orientation=1（未旋转）。改成 3（rotate 180）让查看器/app 正确显示。
 * 只改一个 2 字节字段，不重新编码。 */
static void jpeg_fix_exif_orientation(u8 *jpg, u32 len)
{
	u32 off, tiff, n, k;
	int le;

	if (len < 32 || !jpg)
		return;
	u32 ex = 0;
	for (k = 0; k + 6 < len; k++) {
		if (jpg[k] == 'E' && jpg[k+1] == 'x' && jpg[k+2] == 'i' &&
		    jpg[k+3] == 'f' && jpg[k+4] == 0 && jpg[k+5] == 0) {
			ex = k;
			break;
		}
	}
	if (!ex)
		return;
	tiff = ex + 6;
	if (tiff + 8 > len)
		return;
	le = (jpg[tiff] == 'I' && jpg[tiff+1] == 'I');
	if (!le && !(jpg[tiff]=='M' && jpg[tiff+1]=='M'))
		return;
	off = le ? (u32)(jpg[tiff+4] | (jpg[tiff+5]<<8) | (jpg[tiff+6]<<16) |
			((u32)jpg[tiff+7]<<24))
		 : (u32)((jpg[tiff+4]<<24) | (jpg[tiff+5]<<16) |
			 (jpg[tiff+6]<<8) | jpg[tiff+7]);
	tiff += off;
	if (tiff + 2 > len)
		return;
	n = le ? (u32)(jpg[tiff] | (jpg[tiff+1]<<8))
	       : (u32)((jpg[tiff]<<8) | jpg[tiff+1]);
	for (k = 0; k < n; k++) {
		u32 e = tiff + 2 + k * 12;
		u32 tag = le ? (u32)(jpg[e] | (jpg[e+1]<<8))
			     : (u32)((jpg[e]<<8) | jpg[e+1]);
		if (tag == 0x0112) {
			if (le)
				jpg[e+8] = 3;
			else
				jpg[e+9] = 3;
			return;
		}
	}
}

static void event_dispatch(u32 type, u32 a, u32 b, u32 len, int fd)
{
	if (type == EVT_NOTIFY) {
		s32 p[2];

		p[0] = 0;
		p[1] = 0;
		if (len >= 8) {
			if (full_read(fd, p, 8))
				return;
		}
		if (g_notify_cb)
			g_notify_cb((int32_t)a, p[0], p[1], g_cb_user);
		return;
	}
	if (type == EVT_DATA) {
		camera_memory_t *mem;
		u8 *tmp;
		int32_t mtk_type = (int32_t)a;

		if (!g_data_cb || !g_get_memory)
			return;
		/* MTK uses private msg types: 0x80000000 carries a JPEG
		 * (8-byte MTK header + complete JPEG in a padded buffer). */
		if (mtk_type == (int32_t)0x80000000) {
			u32 n, start = 0, end = 0, i;

			tmp = malloc(len);
			if (!tmp)
				return;
			if (full_read(fd, tmp, len)) {
				free(tmp);
				return;
			}
			for (i = 0; i + 1 < len && i < 64; i++) {
				if (tmp[i] == 0xff && tmp[i + 1] == 0xd8) {
					start = i;
					break;
				}
			}
			for (i = len; i > start + 1; i--) {
				if (tmp[i - 1] == 0xd9 && tmp[i - 2] == 0xff) {
					end = i;
					break;
				}
			}
			if (!end) {
				plog("P:jpeg eoi not found\n");
				free(tmp);
				return;
			}
			n = end - start;
			plog_num2("P:jpeg ", (long)n);
			jpeg_fix_exif_orientation((u8 *)tmp + start, n);
			mem = g_get_memory(-1, n, 1, g_cb_user);
			if (mem && mem->data) {
				memcpy(mem->data, tmp + start, n);
				g_data_cb(CAMERA_MSG_COMPRESSED_IMAGE, mem, b, 0,
					  g_cb_user);
			}
			free(tmp);
			return;
		}
		mem = g_get_memory(-1, len, 1, g_cb_user);
		if (!mem || !mem->data)
			return;
		if (full_read(fd, mem->data, len)) {
			mem->release(mem);
			return;
		}
		g_data_cb((int32_t)a, mem, b, 0, g_cb_user);
		return;
	}
	if (type == EVT_GEOMETRY) {
		struct geometry g;
		int r;

		if (len < sizeof(g))
			return;
		if (full_read(fd, &g, sizeof(g)))
			return;
		/* 把 MTK 请求的几何同步给 app Surface：8.1 的
		 * CameraPreviewWindow 会把 Surface 配成同一格式（YV12），
		 * 否则 Surface 是 RGB，YUV 数据直接拷进去就是伪彩色。 */
		if (g_window && g_window->set_buffers_geometry) {
			r = g_window->set_buffers_geometry(g_window,
							   (int)g.width,
							   (int)g.height,
							   (int)g.format);
			g_surf_w = (int)g.width;
			g_surf_h = (int)g.height;
			g_surf_fmt = (int)g.format;
			plog_num2("P:set_geometry w=", (long)g.width);
			plog_num2("P:set_geometry h=", (long)g.height);
			plog_num2("P:set_geometry fmt=", (long)g.format);
			plog_num2("P:set_geometry r=", (long)r);
		}
		return;
	}

	if (type == EVT_PREVIEW) {
		struct preview_hdr ph;
		u8 *tmp;

		if (len < sizeof(ph))
			return;
		tmp = malloc(len);
		if (!tmp)
			return;
		if (full_read(fd, tmp, len)) {
			free(tmp);
			return;
		}
		memcpy(&ph, tmp, sizeof(ph));
		px_preview_frame(&ph, tmp + sizeof(ph));
		free(tmp);
		return;
	}

	if (type == EVT_DATA_TS) {
		camera_memory_t *mem;
		long long ts = 0;
		u32 n;

		if (!g_data_ts_cb || !g_get_memory)
			return;
		if (len < 8)
			return;
		if (full_read(fd, &ts, 8))
			return;
		n = len - 8;
		mem = g_get_memory(-1, n, 1, g_cb_user);
		if (!mem || !mem->data)
			return;
		if (full_read(fd, mem->data, n)) {
			mem->release(mem);
			return;
		}
		g_data_ts_cb(ts, (int32_t)a, mem, b, g_cb_user);
		return;
	}
	/* unknown: drain */
	{
		u8 tmp[256];
		u32 left = len;

		while (left) {
			u32 chunk = left < sizeof(tmp) ? left : sizeof(tmp);

			if (full_read(fd, tmp, chunk))
				return;
			left -= chunk;
		}
	}
}

static void event_thread(void)
{
	for (;;) {
		int fd = host_connect();
		struct msg_hdr h;
		struct msg_rep rep;

		if (fd < 0) {
			usleep(300000);
			continue;
		}
		memset(&h, 0, sizeof(h));
		h.cmd = CMD_SUBSCRIBE_EVENTS;
		if (full_write(fd, &h, sizeof(h)) ||
		    full_read(fd, &rep, sizeof(rep)) || rep.ret) {
			close(fd);
			usleep(300000);
			continue;
		}
		printf("camera44-proxy: event channel up\n");
		for (;;) {
			struct evt_hdr e;

			if (full_read(fd, &e, sizeof(e)))
				break;
			event_dispatch(e.type, e.a, e.b, e.len, fd);
		}
		close(fd);
		plog("P:event channel lost\n");
		usleep(300000);
	}
}

static unsigned long g_evt_thread;
static int g_evt_started;

static void start_event_thread(void)
{
	if (g_evt_started)
		return;
	g_evt_started = 1;
	if (pthread_create(&g_evt_thread, 0, (void *(*)(void *))event_thread, 0))
		printf("camera44-proxy: pthread_create failed\n");
}

/* ---- HAL1 device ops ---- */

static int px_set_preview_window(camera_device_t *dev, void *window)
{
	int r;

	(void)dev;
	printf("camera44-proxy: set_preview_window(%p)\n", window);
	g_window = (preview_stream_ops_t *)window;
	g_surf_w = g_surf_h = g_surf_fmt = 0; /* 新窗口，几何需重新配置 */
	if (!window) {
		g_window = 0;
		return 0;
	}	/* 8.1 窗口用于把帧送到 app；host 仍需要自己的窗口驱动 MTK preview */
	r = rpc(CMD_SET_PREVIEW_WINDOW, 1, 0, 0, 0, 0);
	printf("camera44-proxy: host set_preview_window=%d\n", r);
	return r;
}

static void px_set_callbacks(camera_device_t *dev, camera_notify_callback n,
			     camera_data_callback d,
			     camera_data_timestamp_callback ts,
			     camera_request_memory gm, void *user)
{
	(void)dev;
	g_notify_cb = n;
	g_data_cb = d;
	g_data_ts_cb = ts;
	g_get_memory = gm;
	g_cb_user = user;
	printf("camera44-proxy: set_callbacks\n");
	start_event_thread();
}

static void px_enable_msg(camera_device_t *dev, int32_t msg)
{
	(void)dev;
	printf("camera44-proxy: enable_msg_type 0x%x\n", msg);
	rpc(CMD_ENABLE_MSG, (u32)msg, 0, 0, 0, 0);
}

static void px_disable_msg(camera_device_t *dev, int32_t msg)
{
	(void)dev;
	printf("camera44-proxy: disable_msg_type 0x%x\n", msg);
	rpc(CMD_DISABLE_MSG, (u32)msg, 0, 0, 0, 0);
}

static int px_msg_enabled(camera_device_t *dev, int32_t msg)
{
	(void)dev;
	return rpc(CMD_MSG_TYPE_ENABLED, (u32)msg, 0, 0, 0, 0);
}

static int px_start_preview(camera_device_t *dev)
{
	(void)dev;
	printf("camera44-proxy: start_preview\n");
	return rpc(CMD_START_PREVIEW, 0, 0, 0, 0, 0);
}

static void px_stop_preview(camera_device_t *dev)
{
	(void)dev;
	printf("camera44-proxy: stop_preview\n");
	rpc(CMD_STOP_PREVIEW, 0, 0, 0, 0, 0);
}

static int px_preview_enabled(camera_device_t *dev)
{
	(void)dev;
	return rpc(CMD_PREVIEW_ENABLED, 0, 0, 0, 0, 0);
}

static int px_store_meta(camera_device_t *dev, int enable)
{
	(void)dev;
	(void)enable;
	return 0;
}

static int px_start_recording(camera_device_t *dev)
{
	(void)dev;
	return 0;
}

static void px_stop_recording(camera_device_t *dev)
{
	(void)dev;
}

static int px_recording_enabled(camera_device_t *dev)
{
	(void)dev;
	return 0;
}

static void px_release_recording_frame(camera_device_t *dev, const void *opaque)
{
	(void)dev;
	(void)opaque;
}

static int px_auto_focus(camera_device_t *dev)
{
	(void)dev;
	return rpc(CMD_AUTO_FOCUS, 0, 0, 0, 0, 0);
}

static int px_cancel_auto_focus(camera_device_t *dev)
{
	(void)dev;
	return rpc(CMD_CANCEL_AUTO_FOCUS, 0, 0, 0, 0, 0);
}

static int px_take_picture(camera_device_t *dev)
{
	(void)dev;
	printf("camera44-proxy: take_picture\n");
	return rpc(CMD_TAKE_PICTURE, 0, 0, 0, 0, 0);
}

static int px_cancel_picture(camera_device_t *dev)
{
	(void)dev;
	return rpc(CMD_CANCEL_PICTURE, 0, 0, 0, 0, 0);
}

/* 原厂 4.4 相机 App 用 focus-mode=auto：MTK 会做“远→近全行程扫描，再跳到最佳点”。
 * 8.1 自带 Camera 用 continuous-picture，MTK 只做小步长连续搜索，镜头离焦较远时
 * 会停错位置（实测一直停在 120=无限远，画面糊）。这里把 continuous-* 改写成 auto，
 * 恢复原厂的扫描行为。详见 b8000-work/CAMERA-PORT.md §10.9。 */
static const char *fix_focus_mode(const char *params, char *buf, unsigned long n)
{
	static const char key[] = "focus-mode=";
	const char *p = params;
	const char *v, *e;
	unsigned long hl, vl, l;

	while ((p = strstr(p, key))) {
		if (p != params && p[-1] == '-') {	/* focus-mode-values=... */
			p += sizeof(key) - 1;
			continue;
		}
		v = p + sizeof(key) - 1;
		if (strncmp(v, "continuous-", 11) != 0) {
			p += sizeof(key) - 1;
			continue;
		}
		e = v;
		while (*e && *e != ';')
			e++;
		hl = (unsigned long)(p - params);
		vl = (unsigned long)(e - v);
		l = strlen(params);
		if (l - vl + 4 + 1 > n)
			return params;
		memcpy(buf, params, hl + sizeof(key) - 1);
		memcpy(buf + hl + sizeof(key) - 1, "auto", 4);
		memcpy(buf + hl + sizeof(key) - 1 + 4, e,
		       l - (hl + sizeof(key) - 1 + vl) + 1);
		return buf;
	}
	return params;
}

static int px_set_parameters(camera_device_t *dev, const char *params)
{
	char *buf = malloc(8192);
	const char *p = params;
	int r;

	(void)dev;
	if (buf) {
		p = fix_focus_mode(params, buf, 8192);
		if (p != params)
			printf("camera44-proxy: focus-mode continuous-* -> auto\n");
	}
	printf("camera44-proxy: set_parameters(%lu bytes)\n",
	       (unsigned long)strlen(p));
	r = rpc(CMD_SET_PARAMS, 0, p, (u32)strlen(p) + 1, 0, 0);
	if (buf)
		free(buf);
	return r;
}

static char *px_get_parameters(camera_device_t *dev)
{
	struct msg_rep rep;
	struct msg_hdr h;
	int fd;
	char *buf;

	(void)dev;
	fd = host_connect();
	if (fd < 0)
		return 0;
	memset(&h, 0, sizeof(h));
	h.cmd = CMD_GET_PARAMS;
	if (full_write(fd, &h, sizeof(h)) || full_read(fd, &rep, sizeof(rep)) ||
	    rep.ret) {
		close(fd);
		return 0;
	}
	buf = malloc(rep.len + 1);
	if (!buf) {
		close(fd);
		return 0;
	}
	if (full_read(fd, buf, rep.len)) {
		free(buf);
		close(fd);
		return 0;
	}
	buf[rep.len] = 0;
	close(fd);
	printf("camera44-proxy: get_parameters -> %lu bytes\n",
	       (unsigned long)strlen(buf));
	return buf;
}

static void px_put_parameters(camera_device_t *dev, char *params)
{
	(void)dev;
	free(params);
}

static int px_send_command(camera_device_t *dev, int32_t cmd, int32_t a1,
			   int32_t a2)
{
	s32 p[2];

	(void)dev;
	p[0] = a1;
	p[1] = a2;
	return rpc(CMD_SEND_COMMAND, (u32)cmd, p, sizeof(p), 0, 0);
}

static void px_release(camera_device_t *dev)
{
	(void)dev;
	printf("camera44-proxy: release (no-op: keep 4.4 HAL open)\n");
	/* 不做真正的 teardown：8.1 的 initializeShimMetadata 在开机时会
	 * open→读参数→close，如果这里真的关 4.4 HAL，ISP/sensor/M4U 的
	 * teardown 很慢，cameraserver binder 超时 → SystemUI 主线程 ANR。
	 * 4.4 HAL 保留到下次 open 复用；host 进程退出时自然释放。 */
}

static int px_dump(camera_device_t *dev, int fd)
{
	(void)dev;
	(void)fd;
	return 0;
}

static camera_device_ops_t g_ops = {
	.set_preview_window = px_set_preview_window,
	.set_callbacks = px_set_callbacks,
	.enable_msg_type = px_enable_msg,
	.disable_msg_type = px_disable_msg,
	.msg_type_enabled = px_msg_enabled,
	.start_preview = px_start_preview,
	.stop_preview = px_stop_preview,
	.preview_enabled = px_preview_enabled,
	.store_meta_data_in_buffers = px_store_meta,
	.start_recording = px_start_recording,
	.stop_recording = px_stop_recording,
	.recording_enabled = px_recording_enabled,
	.release_recording_frame = px_release_recording_frame,
	.auto_focus = px_auto_focus,
	.cancel_auto_focus = px_cancel_auto_focus,
	.take_picture = px_take_picture,
	.cancel_picture = px_cancel_picture,
	.set_parameters = px_set_parameters,
	.get_parameters = px_get_parameters,
	.put_parameters = px_put_parameters,
	.send_command = px_send_command,
	.release = px_release,
	.dump = px_dump,
};

static camera_device_t g_device = {
	.common = {
		.tag = HARDWARE_DEVICE_TAG,
		.version = CAMERA_DEVICE_API_VERSION_1_0,
	},
	.ops = &g_ops,
	.priv = 0,
};

static int proxy_close(hw_device_t *dev)
{
	(void)dev;
	printf("camera44-proxy: close (no-op: keep 4.4 HAL open)\n");
	g_window = 0;
	/* 同 px_release()：不做真正的 4.4 HAL teardown，避免开机时
	 * initializeShimMetadata 的 open→close 卡住 cameraserver 导致 ANR。 */
	return 0;
}

/* ---- on-demand host process ---- */

static int ping_host(void)
{
	return rpc(CMD_PING, 0, 0, 0, 0, 0);
}

static void spawn_host(void)
{
	int pid;
	const char *bin = getenv("CAM44_HOST_BIN");
	const char *log = getenv("CAM44_HOST_LOG");

	if (!bin || !*bin)
		bin = HOST_BIN;
	if (!log || !*log)
		log = HOST_LOG;

	plog("P:spawn host\n");
	printf("camera44-proxy: spawning %s\n", bin);
	pid = fork();
	if (pid != 0) {
		if (pid > 0)
			waitpid(pid, 0, 1 /*WNOHANG*/);
		return;
	}
	setsid();
	{
		int fd = open(log, 0x441 /*O_WRONLY|O_CREAT|O_APPEND*/, 0644);

		if (fd >= 0) {
			dup2(fd, 1);
			dup2(fd, 2);
			if (fd > 2)
				close(fd);
		}
	}
	{
		static char *argv[2];
		static char *envp[] = {
			(char *)"LD_LIBRARY_PATH=" HOST_LIBDIR,
			(char *)"LD_PRELOAD=" HOST_LIBDIR "/cam44_compat.so",
			(char *)"PATH=/system/bin:/system/sbin:/sbin",
			0
		};

		argv[0] = (char *)bin;
		argv[1] = 0;
		execve(bin, argv, envp);
	}
	write(2, "proxy: exec host failed\n", 24);
	_exit(127);
}

static int ensure_host(void)
{
	int i;

	if (ping_host() == 0x1234)
		return 0;
	spawn_host();
	for (i = 0; i < 100; i++) {
		usleep(100000);
		if (ping_host() == 0x1234) {
			plog("P:host up\n");
			return 0;
		}
	}
	plog("P:host spawn timeout\n");
	return -1;
}

static int proxy_open(const hw_module_t *module, const char *id,
		      hw_device_t **device)
{
	int idnum = 0;
	int r;

	plog("P:open\n");
	printf("camera44-proxy: open(id=%s)\n", id ? id : "(null)");
	if (id)
		idnum = id[0] - '0';
	if (ensure_host())
		return -1;
	r = rpc(CMD_OPEN, (u32)idnum, 0, 0, 0, 0);
	printf("camera44-proxy: host open=%d\n", r);
	if (r) {
		*device = 0;
		return r;
	}
	g_device.common.module = (hw_module_t *)module;
	g_device.common.close = proxy_close;
	g_params = 0;
	*device = (hw_device_t *)&g_device;
	return 0;
}

/* 枚举阶段不启动 4.4 HAL：B8000 只有一颗后置 A5142，直接返回静态信息，
 * 真正的 HAL 进程等到 open() 才拉起（开机/常驻内存都为 0）。 */
static int proxy_get_num(void)
{
	plog("P:get_num static=1\n");
	printf("camera44-proxy: get_number_of_cameras=1 (static)\n");
	return 1;
}

static int proxy_get_info(int id, camera_info_t *info)
{
		plog("P:get_info static\n");
	memset(info, 0, sizeof(*info));
	if (id != 0)
		return -1;
	info->facing = 0;	/* CAMERA_FACING_BACK */
	/* A5142 在 B8000 上的安装方向使 MTK 输出相对屏幕旋转 180°，
	 * 我们通过 camera_info 告诉 app 旋转，避免 CPU 逐帧翻转。 */
	info->orientation = 180;
	info->device_version = CAMERA_DEVICE_API_VERSION_1_0;
	info->static_camera_characteristics = 0;
	printf("camera44-proxy: get_camera_info(%d) facing=0 orient=0 (static)\n", id);
	return 0;
}

static hw_module_methods_t g_methods = {
	.open = proxy_open,
};

struct camera_module_proxy {
	hw_module_t common;
	int (*get_number_of_cameras)(void);
	int (*get_camera_info)(int camera_id, struct camera_info *info);
	int (*set_callbacks)(const void *callbacks);
	void (*get_vendor_tag_ops)(void *ops);
	int (*open_legacy)(const struct hw_module_t *module, const char *id,
			   u32 halVersion, struct hw_device_t **device);
	int (*set_torch_mode)(const char *camera_id, int enabled);
	int (*init)(void);
};

struct camera_module_proxy HMI = {
	.common = {
		.tag = HARDWARE_MODULE_TAG,
		.module_api_version = CAMERA_MODULE_API_VERSION_1_0,
		.hal_api_version = 0x100,
		.id = "camera",
		.name = "B8000 camera44 HAL1 proxy",
		.author = "b8000",
		.methods = &g_methods,
	},
	.get_number_of_cameras = proxy_get_num,
	.get_camera_info = proxy_get_info,
};

extern int open(const char *path, int flags, int mode);

__attribute__((constructor)) static void proxy_init(void)
{
	setvbuf(stdout, 0, 2, 0);
	g_logfd = open("/data/misc/camera/camera44-proxy.log",
		       0x241 /*O_WRONLY|O_CREAT|O_TRUNC*/, 0666);
	plog("P:ctor\n");
	printf("camera44-proxy: loaded\n");
}

