/*
 * b8000-wmtloader —— MTK wmt_loader 的最小替代品
 *
 * 原厂 wmt_loader 是专有二进制，作用只有一个：通过 /dev/wmtdetect 的 ioctl
 * 触发内核里 combo 驱动的初始化（MTK 把 combo 驱动编成"库"模式，
 * 靠 MTK_WCN_REMOVE_KERNEL_MODULE 去掉 module_init，等用户态来叫醒）。
 *
 * 内核侧证据：
 *   drivers/common_detect/wmt_detect.c
 *     COMBO_IOCTL_EXT_CHIP_PWR_ON   -> wmt_detect_ext_chip_pwr_on()
 *     COMBO_IOCTL_EXT_CHIP_DETECT   -> wmt_detect_ext_chip_detect()
 *     COMBO_IOCTL_GET_CHIP_ID       -> mtk_wcn_wmt_chipid_query()
 *     COMBO_IOCTL_DO_MODULE_INIT    -> do_connectivity_driver_init(arg)
 *
 * 用法：b8000-wmtloader [-v]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>

#define WMT_IOC_MAGIC               'w'
#define COMBO_IOCTL_GET_CHIP_ID     _IOR(WMT_IOC_MAGIC, 0, int)
#define COMBO_IOCTL_SET_CHIP_ID     _IOW(WMT_IOC_MAGIC, 1, int)
#define COMBO_IOCTL_EXT_CHIP_DETECT _IOR(WMT_IOC_MAGIC, 2, int)
#define COMBO_IOCTL_GET_SOC_CHIP_ID _IOR(WMT_IOC_MAGIC, 3, int)
#define COMBO_IOCTL_DO_MODULE_INIT  _IOR(WMT_IOC_MAGIC, 4, int)
#define COMBO_IOCTL_MODULE_CLEANUP  _IOR(WMT_IOC_MAGIC, 5, int)
#define COMBO_IOCTL_EXT_CHIP_PWR_ON _IOR(WMT_IOC_MAGIC, 6, int)
#define COMBO_IOCTL_EXT_CHIP_PWR_OFF _IOR(WMT_IOC_MAGIC, 7, int)

static int verbose = 0;

static int do_ioctl(int fd, unsigned long cmd, const char *name, unsigned long arg)
{
    int ret;
    errno = 0;
    ret = ioctl(fd, cmd, arg);
    if (verbose || ret < 0)
        printf("  %-28s cmd=0x%08lx -> %d%s%s\n", name, cmd, ret,
               ret < 0 ? "  errno=" : "", ret < 0 ? strerror(errno) : "");
    return ret;
}

int main(int argc, char **argv)
{
    int fd, ret, chipid;
    int i;

    for (i = 1; i < argc; i++)
        if (!strcmp(argv[i], "-v")) verbose = 1;

    fd = open("/dev/wmtdetect", O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "open /dev/wmtdetect failed: %s\n", strerror(errno));
        return 1;
    }
    printf("wmtloader: /dev/wmtdetect opened\n");

    /* 1. 给 combo 芯片上电（GPIO14 = PMU_EN, GPIO225 = RST） */
    ret = do_ioctl(fd, COMBO_IOCTL_EXT_CHIP_PWR_ON, "EXT_CHIP_PWR_ON", 0);
    if (ret < 0)
        printf("  warning: power on returned %d, continue anyway\n", ret);

    usleep(50 * 1000);

    /* 2. 检测外部 combo 芯片（读 BGF_EINT，再查 SDIO id） */
    ret = do_ioctl(fd, COMBO_IOCTL_EXT_CHIP_DETECT, "EXT_CHIP_DETECT", 0);
    if (ret < 0) {
        fprintf(stderr, "chip detect failed (%d), aborting\n", ret);
        close(fd);
        return 2;
    }

    /* 3. 取 chip id */
    chipid = do_ioctl(fd, COMBO_IOCTL_GET_CHIP_ID, "GET_CHIP_ID", 0);
    if (chipid <= 0) {
        chipid = do_ioctl(fd, COMBO_IOCTL_GET_SOC_CHIP_ID, "GET_SOC_CHIP_ID", 0);
    }
    printf("  chip id = 0x%x\n", chipid);

    if (chipid <= 0) {
        fprintf(stderr, "no valid chip id, aborting\n");
        close(fd);
        return 3;
    }

    /* 3.5 卸载 sdio_detect 注册的 "mtk_sdio_client" 驱动。
     * 关键：hif_sdio 之后也要注册同名驱动，不先卸载就 -EBUSY，
     * 结果 WMT 拿不到 hif info，wmt_core_stp_init 报 "no hif info"，
     * WiFi 上电直接失败。这就是原厂 wmt_loader 在这一步做 CLEANUP 的原因。 */
    do_ioctl(fd, COMBO_IOCTL_MODULE_CLEANUP, "MODULE_CLEANUP", 0);

    /* 4. 让内核把 combo/stp/hif/wlan 各驱动注册起来 */
    ret = do_ioctl(fd, COMBO_IOCTL_DO_MODULE_INIT, "DO_MODULE_INIT", (unsigned long)chipid);
    if (ret < 0) {
        fprintf(stderr, "module init failed (%d)\n", ret);
        close(fd);
        return 4;
    }

    close(fd);
    printf("wmtloader: done (chip 0x%x)\n", chipid);
    return 0;
}
