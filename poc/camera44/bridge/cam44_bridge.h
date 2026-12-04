/* Shared definitions for the camera44 bridge: 4.4.2 HAL host <-> 8.1 HAL1 proxy.
 * No system headers; both sides are built with -nostdinc against 8.1 libc. */
#ifndef CAM44_BRIDGE_H
#define CAM44_BRIDGE_H

typedef unsigned char u8;
typedef unsigned int u32;
typedef int s32;
typedef unsigned long size_t;
typedef int int32_t;
typedef unsigned int uint32_t;
typedef long long int64_t;

#define AF_UNIX 1
#define SOCK_STREAM 1

struct sockaddr_un {
	unsigned short sun_family;
	char sun_path[108];
};

typedef struct hw_module_t hw_module_t;
typedef struct hw_device_t hw_device_t;

typedef struct hw_module_methods_t {
	int (*open)(const struct hw_module_t *module, const char *id,
		    struct hw_device_t **device);
} hw_module_methods_t;

struct hw_device_t {
	u32 tag;
	u32 version;
	struct hw_module_t *module;
	u32 reserved[12];
	int (*close)(struct hw_device_t *device);
};

struct hw_module_t {
	u32 tag;
	unsigned short module_api_version;
	unsigned short hal_api_version;
	const char *id;
	const char *name;
	const char *author;
	struct hw_module_methods_t *methods;
	void *dso;
	u32 reserved[32 - 7];
};

#define HARDWARE_MODULE_TAG 0x48574D44
#define HARDWARE_DEVICE_TAG 0x48574454
#define CAMERA_MODULE_API_VERSION_1_0 0x100
#define CAMERA_DEVICE_API_VERSION_1_0 0x100

typedef struct camera_memory {
	void *data;
	size_t size;
	void *handle;
	void (*release)(struct camera_memory *mem);
} camera_memory_t;

typedef camera_memory_t *(*camera_request_memory)(int fd, size_t buf_size,
						  unsigned int num_bufs,
						  void *user);
typedef void (*camera_notify_callback)(int32_t msg_type, int32_t ext1,
				       int32_t ext2, void *user);
typedef void (*camera_data_callback)(int32_t msg_type,
				     const camera_memory_t *data,
				     unsigned int index, void *metadata,
				     void *user);
typedef void (*camera_data_timestamp_callback)(int64_t timestamp,
					       int32_t msg_type,
					       const camera_memory_t *data,
					       unsigned int index, void *user);

typedef struct camera_device camera_device_t;

typedef struct camera_device_ops {
	int (*set_preview_window)(struct camera_device *,
				  void *window);
	void (*set_callbacks)(struct camera_device *,
			      camera_notify_callback notify_cb,
			      camera_data_callback data_cb,
			      camera_data_timestamp_callback data_cb_timestamp,
			      camera_request_memory get_memory,
			      void *user);
	void (*enable_msg_type)(struct camera_device *, int32_t msg_type);
	void (*disable_msg_type)(struct camera_device *, int32_t msg_type);
	int (*msg_type_enabled)(struct camera_device *, int32_t msg_type);
	int (*start_preview)(struct camera_device *);
	void (*stop_preview)(struct camera_device *);
	int (*preview_enabled)(struct camera_device *);
	int (*store_meta_data_in_buffers)(struct camera_device *, int enable);
	int (*start_recording)(struct camera_device *);
	void (*stop_recording)(struct camera_device *);
	int (*recording_enabled)(struct camera_device *);
	void (*release_recording_frame)(struct camera_device *,
					const void *opaque);
	int (*auto_focus)(struct camera_device *);
	int (*cancel_auto_focus)(struct camera_device *);
	int (*take_picture)(struct camera_device *);
	int (*cancel_picture)(struct camera_device *);
	int (*set_parameters)(struct camera_device *, const char *parms);
	char *(*get_parameters)(struct camera_device *);
	void (*put_parameters)(struct camera_device *, char *);
	int (*send_command)(struct camera_device *,
			    int32_t cmd, int32_t arg1, int32_t arg2);
	void (*release)(struct camera_device *);
	int (*dump)(struct camera_device *, int fd);
} camera_device_ops_t;

struct camera_device {
	hw_device_t common;
	camera_device_ops_t *ops;
	void *priv;
};

typedef struct camera_info {
	int facing;
	int orientation;
	u32 device_version;
	const void *static_camera_characteristics;
	int resource_cost;
	char **conflicting_devices;
	size_t conflicting_devices_length;
} camera_info_t;

/* ---- wire protocol ---- */

#define CMD_GET_NUM		1
#define CMD_GET_INFO		2
#define CMD_OPEN		3
#define CMD_CLOSE		4
#define CMD_GET_PARAMS		5
#define CMD_SET_PARAMS		6
#define CMD_ENABLE_MSG		7
#define CMD_DISABLE_MSG		8
#define CMD_MSG_TYPE_ENABLED	9
#define CMD_START_PREVIEW	10
#define CMD_STOP_PREVIEW	11
#define CMD_PREVIEW_ENABLED	12
#define CMD_TAKE_PICTURE	13
#define CMD_CANCEL_PICTURE	14
#define CMD_AUTO_FOCUS		15
#define CMD_CANCEL_AUTO_FOCUS	16
#define CMD_SEND_COMMAND	17
#define CMD_SUBSCRIBE_EVENTS	18
#define CMD_PING		19
#define CMD_SET_PREVIEW_WINDOW	20
#define CMD_START_RECORDING	21
#define CMD_STOP_RECORDING	22
#define CMD_RECORDING_ENABLED	23
#define CMD_RELEASE_RECORDING_FRAME	24

#define EVT_NOTIFY		0x100
#define EVT_DATA		0x101
#define EVT_DATA_TS		0x102
#define EVT_PREVIEW		0x103
#define EVT_GEOMETRY		0x104

/* EVT_GEOMETRY payload: struct geometry { w, h, fmt } */
struct geometry {
	u32 width;
	u32 height;
	u32 format;
};

/* EVT_PREVIEW payload: struct preview_hdr + 帧数据（YUV420, 1.5Bpp） */
struct preview_hdr {
	u32 width;
	u32 height;
	u32 stride;
	u32 format;
};

/* CAMERA_MSG_* bits (system/camera.h) */
#define CAMERA_MSG_ERROR		0x0001
#define CAMERA_MSG_SHUTTER		0x0002
#define CAMERA_MSG_FOCUS		0x0004
#define CAMERA_MSG_ZOOM			0x0008
#define CAMERA_MSG_PREVIEW_FRAME	0x0010
#define CAMERA_MSG_VIDEO_FRAME		0x0020
#define CAMERA_MSG_POSTVIEW_FRAME	0x0040
#define CAMERA_MSG_RAW_IMAGE		0x0080
#define CAMERA_MSG_COMPRESSED_IMAGE	0x0100
#define CAMERA_MSG_RAW_IMAGE_NOTIFY	0x0200
#define CAMERA_MSG_PREVIEW_METADATA	0x0400
#define CAMERA_MSG_FOCUS_MOVE		0x0800

struct msg_hdr {
	u32 cmd;
	u32 arg;
	u32 len;
};

struct msg_rep {
	s32 ret;
	u32 len;
};

struct evt_hdr {
	u32 type;
	u32 a;
	u32 b;
	u32 len;
};

struct info_blob {
	s32 ret;
	s32 facing;
	s32 orientation;
	u32 device_version;
	u32 meta_len;
};

#endif
