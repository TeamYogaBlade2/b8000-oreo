/* b8000_lens: 直接 I2C 驱动 VCM（绕过 /dev/FM50AF），用来独立验证
 * 镜头到底动没动。通过 /proc/b8000_lens 控制，模块方式加载，不刷机。
 *
 * 命令（echo 到 /proc/b8000_lens）:
 *   r                              读回镜头寄存器
 *   w <pos> [sr]                   写一个 DAC 位置（默认 sr=3，同 MTK 驱动）
 *   hold <pos> <ms>                写一个位置并保持
 *   sweep <from> <to> <step> <ms>  从 from 扫到 to，每步停 ms
 *   seq <p1> <p2> <n> <ms>         p1/p2 之间来回 n 次
 *   gpio <num> <val>               直接设置 GPIO 输出
 *   status                         打印总线/适配器信息
 *
 * cat /proc/b8000_lens 可以看到最近的操作记录。
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/i2c.h>
#include <linux/delay.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <stdarg.h>
#include <mach/mt_gpio.h>
#include <mach/mt_pm_ldo.h>

extern bool hwPowerOn(MT65XX_POWER powerId, MT65XX_POWER_VOLTAGE powerVolt, char *mode_name);
extern bool hwPowerDown(MT65XX_POWER powerId, char *mode_name);

#define LENS_BUS   1
#define LENS_ADDR  0x18
#define TAIL_LEN   4096

static struct i2c_adapter *g_adap;
static char g_tail[TAIL_LEN];
static int g_tail_len;

static void say(const char *fmt, ...)
{
	va_list ap;
	int n, room, start;

	if (g_tail_len > TAIL_LEN - 256)
		g_tail_len = 0;
	start = g_tail_len;
	room = TAIL_LEN - start - 1;
	va_start(ap, fmt);
	n = vsnprintf(g_tail + start, room, fmt, ap);
	va_end(ap);
	if (n <= 0)
		return;
	if (n > room)
		n = room;
	g_tail_len = start + n;
	g_tail[g_tail_len] = 0;
	printk(KERN_INFO "[b8000_lens] %s", g_tail + start);
}

static int lens_write_pos(int pos, int sr)
{
	u8 b[2];
	struct i2c_msg m;

	b[0] = (u8)((pos >> 4) & 0x3f);
	b[1] = (u8)(((pos & 0xf) << 4) | (sr & 0xf));
	memset(&m, 0, sizeof(m));
	m.addr = LENS_ADDR;
	m.flags = 0;
	m.len = 2;
	m.buf = b;
	return i2c_transfer(g_adap, &m, 1);	/* 1 = ok */
}

static int lens_read_pos(void)
{
	u8 b[2] = { 0xff, 0xff };
	struct i2c_msg m;

	memset(&m, 0, sizeof(m));
	m.addr = LENS_ADDR;
	m.flags = I2C_M_RD;
	m.len = 2;
	m.buf = b;
	if (i2c_transfer(g_adap, &m, 1) != 1)
		return -1;
	return (((int)b[0]) << 4) | (b[1] >> 4);
}

static int lens_move(int pos, int sr)
{
	int r = lens_write_pos(pos, sr);

	if (r != 1)
		return r;
	return lens_read_pos();
}

static ssize_t lens_proc_write(struct file *f, const char __user *ubuf,
			       size_t n, loff_t *off)
{
	char k[160];
	int len, a, b, c, d, i, rb;

	(void)f; (void)off;
	if (n == 0 || n >= sizeof(k))
		return -EINVAL;
	if (copy_from_user(k, ubuf, n))
		return -EFAULT;
	len = (int)n;
	if (k[len - 1] == '\n')
		len--;
	k[len] = 0;

	if (!strncmp(k, "status", 6)) {
		say("bus=%d adapter=%s addr=0x%02x\n", LENS_BUS,
		    g_adap ? g_adap->name : "(null)", LENS_ADDR);
	} else if (!strcmp(k, "r")) {
		say("read=%d\n", lens_read_pos());
	} else if (!strncmp(k, "w ", 2)) {
		if (sscanf(k + 2, "%d %d", &a, &b) < 1)
			return -EINVAL;
		if (b <= 0 || b > 15)
			b = 3;
		rb = lens_move(a, b);
		say("write pos=%d sr=%d -> %d %s\n", a, b, rb,
		    rb < 0 ? "(FAIL)" : "(ack)");
	} else if (!strncmp(k, "hold ", 5)) {
		if (sscanf(k + 5, "%d %d", &a, &b) < 2)
			return -EINVAL;
		rb = lens_move(a, 3);
		say("hold pos=%d -> %d, sleep %dms\n", a, rb, b);
		msleep(b > 0 ? b : 500);
	} else if (!strncmp(k, "sweep ", 6)) {
		if (sscanf(k + 6, "%d %d %d %d", &a, &b, &c, &d) < 4)
			return -EINVAL;
		if (c == 0)
			c = 8;
		say("sweep %d..%d step %d dwell %dms\n", a, b, c, d);
		for (i = a; (c > 0) ? (i <= b) : (i >= b); i += c) {
			rb = lens_move(i, 3);
			say("  pos=%d rb=%d\n", i, rb);
			msleep(d > 0 ? d : 200);
		}
	} else if (!strncmp(k, "seq ", 4)) {
		if (sscanf(k + 4, "%d %d %d %d", &a, &b, &c, &d) < 4)
			return -EINVAL;
		say("seq %d/%d x%d dwell %dms\n", a, b, c, d);
		for (i = 0; i < c; i++) {
			int p = (i & 1) ? b : a;

			rb = lens_move(p, 3);
			say("  [%d] pos=%d rb=%d\n", i, p, rb);
			msleep(d > 0 ? d : 800);
		}
	} else if (!strncmp(k, "w3 ", 3)) {
		int ad, dat, sr2 = 0, fl = 0;
		u8 bb[2];
		struct i2c_msg m4;

		if (sscanf(k + 3, "%d %d %d %d", &ad, &dat, &sr2, &fl) < 2)
			return -EINVAL;
		bb[0] = (u8)((dat >> 4) & 0x3f);
		bb[1] = (u8)(((dat & 0xf) << 4) | (sr2 & 0xf));
		memset(&m4, 0, sizeof(m4));
		m4.addr = (u16)ad;
		m4.flags = 0;
		m4.len = 2;
		m4.buf = bb;
		if (fl)
			m4.ext_flag = 0x8000;	/* I2C_A_FILTER_MSG */
		rb = i2c_transfer(g_adap, &m4, 1);
		say("w3 addr=0x%02x data=%d sr=%d filt=%d -> %d %s\n", ad, dat,
		    sr2, fl, rb, rb == 1 ? "(ack)" : "(NACK)");
	} else if (!strncmp(k, "poll18 ", 7)) {
		int cnt, ms2, j, ok = 0;

		if (sscanf(k + 7, "%d %d", &cnt, &ms2) < 2) {
			cnt = 10; ms2 = 200;
		}
		for (j = 0; j < cnt; j++) {
			u8 z[2] = { 0xff, 0xff };
			struct i2c_msg m5;

			memset(&m5, 0, sizeof(m5));
			m5.addr = LENS_ADDR;
			m5.flags = I2C_M_RD;
			m5.len = 2;
			m5.buf = z;
			rb = i2c_transfer(g_adap, &m5, 1);
			if (rb == 1)
				ok++;
			printk(KERN_INFO "[b8000_lens] poll18[%d] rd=%d %02x %02x\n",
			       j, rb, z[0], z[1]);
			msleep(ms2);
		}
		say("poll18: %d/%d ok\n", ok, cnt);
	} else if (!strncmp(k, "wb ", 3)) {
		int ad, b0, b1;
		u8 bb[2];
		struct i2c_msg m8;

		if (sscanf(k + 3, "%d %d %d", &ad, &b0, &b1) < 3)
			return -EINVAL;
		bb[0] = (u8)b0;
		bb[1] = (u8)b1;
		memset(&m8, 0, sizeof(m8));
		m8.addr = (u16)ad;
		m8.flags = 0;
		m8.len = 2;
		m8.buf = bb;
		rb = i2c_transfer(g_adap, &m8, 1);
		say("wb addr=0x%02x %02x %02x ret=%d %s\n", ad, bb[0], bb[1], rb,
		    rb == 1 ? "(ack)" : "(NACK)");
	} else if (!strncmp(k, "w4 ", 3)) {
		int ad, dat;
		u8 bb[2];
		struct i2c_msg m7;

		if (sscanf(k + 3, "%d %d", &ad, &dat) < 2)
			return -EINVAL;
		/* 原厂 4.4 内核 FM50AF 的真实格式（反汇编 c045bc64）:
		 *   byte0 = 0xC4 | ((data >> 8) & 3)
		 *   byte1 = data & 0xFF                                     */
		bb[0] = (u8)(0xC4 | ((dat >> 8) & 0x03));
		bb[1] = (u8)(dat & 0xFF);
		memset(&m7, 0, sizeof(m7));
		m7.addr = (u16)ad;
		m7.flags = 0;
		m7.len = 2;
		m7.buf = bb;
		rb = i2c_transfer(g_adap, &m7, 1);
		say("w4 addr=0x%02x data=%d -> %02x %02x ret=%d %s\n", ad, dat,
		    bb[0], bb[1], rb, rb == 1 ? "(ack)" : "(NACK)");
	} else if (!strncmp(k, "rd2 ", 4)) {
		int ad;
		u8 z[2] = { 0xff, 0xff };
		struct i2c_msg m6;

		if (sscanf(k + 4, "%d", &ad) < 1)
			return -EINVAL;
		memset(&m6, 0, sizeof(m6));
		m6.addr = (u16)ad;
		m6.flags = I2C_M_RD;
		m6.len = 2;
		m6.buf = z;
		rb = i2c_transfer(g_adap, &m6, 1);
		say("r2 addr=0x%02x -> %d %02x %02x (val=%d)\n", ad, rb, z[0], z[1],
		    (((int)z[0]) << 4) | (z[1] >> 4));
	} else if (!strncmp(k, "w2 ", 3)) {
		int ad, dat, sr2 = 0;
		u8 bb[2];
		struct i2c_msg m3;

		if (sscanf(k + 3, "%d %d %d", &ad, &dat, &sr2) < 2)
			return -EINVAL;
		bb[0] = (u8)((dat >> 4) & 0x3f);
		bb[1] = (u8)(((dat & 0xf) << 4) | (sr2 & 0xf));
		memset(&m3, 0, sizeof(m3));
		m3.addr = (u16)ad;
		m3.flags = 0;
		m3.len = 2;
		m3.buf = bb;
		rb = i2c_transfer(g_adap, &m3, 1);
		say("w2 addr=0x%02x data=%d sr=%d -> %d %s\n", ad, dat, sr2,
		    rb, rb == 1 ? "(ack)" : "(NACK)");
	} else if (!strncmp(k, "scan", 4)) {
		int a2;

		say("scan bus %d (%s nr=%d)\n", LENS_BUS,
		    g_adap ? g_adap->name : "?", g_adap ? g_adap->nr : -1);
		for (a2 = 0x08; a2 < 0x78; a2++) {
			u8 z[2] = { 0, 0 };
			struct i2c_msg m2;

			memset(&m2, 0, sizeof(m2));
			m2.addr = (u16)a2;
			m2.flags = I2C_M_RD;
			m2.len = 2;
			m2.buf = z;
			if (i2c_transfer(g_adap, &m2, 1) == 1)
				say("  found 0x%02x (%02x %02x)\n", a2, z[0], z[1]);
		}
		say("scan done\n");
	} else if (!strncmp(k, "pmic ", 5)) {
		int id, mv;
		bool ok;

		if (sscanf(k + 5, "%d %d", &id, &mv) < 2)
			return -EINVAL;
		ok = hwPowerOn((MT65XX_POWER)id, (MT65XX_POWER_VOLTAGE)mv,
			       "b8000_lens");
		say("pmic on id=%d mv=%d -> %d\n", id, mv, ok);
	} else if (!strncmp(k, "pmicoff ", 8)) {
		int id;
		bool ok;

		if (sscanf(k + 8, "%d", &id) < 1)
			return -EINVAL;
		ok = hwPowerDown((MT65XX_POWER)id, "b8000_lens");
		say("pmic off id=%d -> %d\n", id, ok);
	} else if (!strncmp(k, "gpio ", 5)) {
		if (sscanf(k + 5, "%d %d", &a, &b) < 2)
			return -EINVAL;
		mt_set_gpio_mode(a, 0 /*GPIO_MODE_00*/);
		mt_set_gpio_dir(a, 1 /*GPIO_DIR_OUT*/);
		mt_set_gpio_out(a, b ? 1 : 0);
		say("gpio %d out=%d in=%d\n", a, b ? 1 : 0, mt_get_gpio_in(a));
	} else {
		say("unknown cmd: %s\n", k);
	}
	return n;
}

static ssize_t lens_proc_read(struct file *f, char __user *ubuf, size_t n,
			      loff_t *off)
{
	(void)f;
	return simple_read_from_buffer(ubuf, n, off, g_tail, g_tail_len);
}

static const struct file_operations lens_fops = {
	.owner = THIS_MODULE,
	.read = lens_proc_read,
	.write = lens_proc_write,
};

static int __init b8000_lens_init(void)
{
	g_adap = i2c_get_adapter(LENS_BUS);
	if (!g_adap) {
		printk(KERN_ERR "[b8000_lens] no i2c adapter %d\n", LENS_BUS);
		return -ENODEV;
	}
	if (!proc_create("b8000_lens", 0666, NULL, &lens_fops)) {
		i2c_put_adapter(g_adap);
		g_adap = NULL;
		return -ENOMEM;
	}
	g_tail_len = 0;
	g_tail[0] = 0;
	say("ready: adapter %s, addr 0x%02x\n", g_adap->name, LENS_ADDR);
	return 0;
}

static void __exit b8000_lens_exit(void)
{
	remove_proc_entry("b8000_lens", NULL);
	if (g_adap)
		i2c_put_adapter(g_adap);
}

module_init(b8000_lens_init);
module_exit(b8000_lens_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("B8000 VCM direct-I2C test knob");
