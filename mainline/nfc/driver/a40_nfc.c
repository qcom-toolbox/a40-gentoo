// SPDX-License-Identifier: GPL-2.0
/*
 * a40_nfc: Samsung S3NRN82 NFC controller driver for the Galaxy A40
 * (Exynos 7904) on mainline Linux.
 *
 * Exposes /dev/sec-nfc (compatible with Samsung's sec-nfc ioctl/read/write
 * interface) without requiring a DTB change or boot.img reflash:
 *  - I2C slave 0x27 on gpc2-2 (SDA) / gpc2-3 (SCL) (stock hsi2c_5, dtbo1)
 *  - pvdd_en: gpp6-4 (1.8 V pull-up / IO supply)
 *  - firm/wake: gpp3-2 (0 at boot = NCI firmware, 1 at boot = bootloader;
 *    driven high after boot to wake S3NRN82 for I2C)
 *  - nfc_pd: gpp2-2 (func 2, driven by PMU clkctrl 0x11c8600c bit 0)
 *  - nfc_clk_req: gpp2-3 (func 2, pull-down)
 *  - nfc_clk: gpq0-0 (func 2, 26 MHz from PMU clkctrl 0x11c8600c bit 31)
 *  - irq: gpa1-0 (rising-edge EINT via pinctrl_alive)
 *
 * The chip stays completely powered off (pvdd_en=0, PD=OFF) whenever
 * /dev/sec-nfc is closed.
 */
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio/driver.h>
#include <linux/gpio/machine.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

/* Samsung sec-nfc ioctls */
#define SEC_NFC_MAGIC		'S'
#define SEC_NFC_GET_MODE	_IOW(SEC_NFC_MAGIC, 0, unsigned int)
#define SEC_NFC_SET_MODE	_IOW(SEC_NFC_MAGIC, 1, unsigned int)
#define SEC_NFC_SLEEP		_IOW(SEC_NFC_MAGIC, 2, unsigned int)
#define SEC_NFC_WAKEUP		_IOW(SEC_NFC_MAGIC, 3, unsigned int)

#define SEC_NFC_MODE_OFF	0
#define SEC_NFC_MODE_FIRMWARE	1
#define SEC_NFC_MODE_BOOTLOADER	2

/* Hardware addresses (Exynos 7885 / 7904, Galaxy A40 dtbo1) */
#define PMU_NFC_BASE		0x11c86000
#define PMU_NFC_CLKCTRL		0x00c
#define CLKCTRL_PD_OFF		BIT(0)
#define CLKCTRL_REQ_POLA	BIT(4)
#define CLKCTRL_CLK_ENABLE	BIT(31)

#define PINCTRL_ALIVE_BASE	0x11cb0000
#define GPA1_OFF		0x060	/* gpa1-0: IRQ */
#define GPQ0_OFF		0x0a0	/* gpq0-0: nfc_clk */

#define PINCTRL_TOP_BASE	0x139b0000
#define GPP2_OFF		0x060	/* gpp2-2: nfc_pd, gpp2-3: nfc_clk_req */
#define GPP3_OFF		0x080	/* gpp3-2: nfc_firm / wake */
#define GPP6_OFF		0x0e0	/* gpp6-4: nfc_pvdd_en */
#define GPC2_OFF		0x200	/* gpc2-2: SDA, gpc2-3: SCL */

#define NFC_I2C_ADDR		0x27
#define NFC_MAX_MSG		512
#define I2C_HALF_US		3	/* ~150 kHz open-drain bit-bang */

struct a40_nfc_dev {
	void __iomem *pmu_nfc;
	void __iomem *alive;
	void __iomem *top;
	struct gpio_device *gpa1_gdev;
	struct gpio_desc *irq_desc;
	int irq;
	struct mutex lock;
	wait_queue_head_t read_wait;
	unsigned int mode;
	bool opened;
	u8 buf[NFC_MAX_MSG];
};

static struct a40_nfc_dev *g_nfc;

static inline void pin_cfg(void __iomem *base, u32 bank, int pin, int func,
			   int pud, int drv, int val)
{
	u32 v;

	if (val >= 0) {
		v = readl(base + bank + 0x04);
		if (val)
			v |= BIT(pin);
		else
			v &= ~BIT(pin);
		writel(v, base + bank + 0x04);
	}
	v = readl(base + bank + 0x00);
	v = (v & ~(0xfu << (pin * 4))) | ((u32)(func & 0xf) << (pin * 4));
	writel(v, base + bank + 0x00);

	if (pud >= 0) {
		v = readl(base + bank + 0x08);
		v = (v & ~(3u << (pin * 2))) | ((u32)(pud & 3) << (pin * 2));
		writel(v, base + bank + 0x08);
	}
	if (drv >= 0) {
		v = readl(base + bank + 0x0c);
		v = (v & ~(3u << (pin * 2))) | ((u32)(drv & 3) << (pin * 2));
		writel(v, base + bank + 0x0c);
	}
}

static inline bool nfc_irq_high(struct a40_nfc_dev *d)
{
	return !!(readl(d->alive + GPA1_OFF + 0x04) & BIT(0));
}

/* Open-drain bit-banged I2C on gpc2-2 (SDA) and gpc2-3 (SCL) */
static inline void sda_hi(struct a40_nfc_dev *d)
{
	pin_cfg(d->top, GPC2_OFF, 2, 0, -1, -1, -1);
	udelay(I2C_HALF_US);
}

static inline void sda_lo(struct a40_nfc_dev *d)
{
	pin_cfg(d->top, GPC2_OFF, 2, 1, -1, -1, 0);
	udelay(I2C_HALF_US);
}

static inline bool sda_rd(struct a40_nfc_dev *d)
{
	return !!(readl(d->top + GPC2_OFF + 0x04) & BIT(2));
}

static inline void scl_hi(struct a40_nfc_dev *d)
{
	int tries = 2000;

	pin_cfg(d->top, GPC2_OFF, 3, 0, -1, -1, -1);
	while (!(readl(d->top + GPC2_OFF + 0x04) & BIT(3)) && --tries)
		udelay(1);
	udelay(I2C_HALF_US);
}

static inline void scl_lo(struct a40_nfc_dev *d)
{
	pin_cfg(d->top, GPC2_OFF, 3, 1, -1, -1, 0);
	udelay(I2C_HALF_US);
}

static void i2c_start(struct a40_nfc_dev *d)
{
	sda_hi(d);
	scl_hi(d);
	sda_lo(d);
	scl_lo(d);
}

static void i2c_stop(struct a40_nfc_dev *d)
{
	sda_lo(d);
	scl_hi(d);
	sda_hi(d);
}

static bool i2c_tx_byte(struct a40_nfc_dev *d, u8 b)
{
	int i;
	bool ack;

	for (i = 7; i >= 0; i--) {
		if (b & BIT(i))
			sda_hi(d);
		else
			sda_lo(d);
		scl_hi(d);
		scl_lo(d);
	}
	sda_hi(d);
	scl_hi(d);
	ack = !sda_rd(d);
	scl_lo(d);
	return ack;
}

static u8 i2c_rx_byte(struct a40_nfc_dev *d, bool send_ack)
{
	int i;
	u8 val = 0;

	sda_hi(d);
	for (i = 0; i < 8; i++) {
		scl_hi(d);
		val = (val << 1) | (sda_rd(d) ? 1 : 0);
		scl_lo(d);
	}
	if (send_ack)
		sda_lo(d);
	else
		sda_hi(d);
	scl_hi(d);
	scl_lo(d);
	sda_hi(d);
	return val;
}

static int nfc_i2c_write(struct a40_nfc_dev *d, const u8 *buf, size_t len)
{
	size_t i;

	i2c_start(d);
	if (!i2c_tx_byte(d, NFC_I2C_ADDR << 1)) {
		i2c_stop(d);
		return -EREMOTEIO;
	}
	for (i = 0; i < len; i++) {
		if (!i2c_tx_byte(d, buf[i])) {
			i2c_stop(d);
			return -EREMOTEIO;
		}
	}
	i2c_stop(d);
	return (int)len;
}

static int nfc_i2c_read(struct a40_nfc_dev *d, u8 *buf, size_t len)
{
	size_t i;

	i2c_start(d);
	if (!i2c_tx_byte(d, (NFC_I2C_ADDR << 1) | 1)) {
		i2c_stop(d);
		return -EREMOTEIO;
	}
	for (i = 0; i < len; i++)
		buf[i] = i2c_rx_byte(d, i + 1 < len);
	i2c_stop(d);
	return (int)len;
}

static void nfc_set_wake(struct a40_nfc_dev *d, bool wake)
{
	pin_cfg(d->top, GPP3_OFF, 2, 1, 0, -1, wake ? 1 : 0);
}

static void nfc_set_mode_locked(struct a40_nfc_dev *d, unsigned int mode)
{
	u32 clk_base = CLKCTRL_CLK_ENABLE | CLKCTRL_REQ_POLA;

	/* Configure static pinmux for NFC clock, PD, CLK_REQ, and I2C lines */
	pin_cfg(d->alive, GPQ0_OFF, 0, 2, 0, -1, -1);	/* nfc_clk */
	pin_cfg(d->top, GPP2_OFF, 2, 2, 0, 0, -1);	/* nfc_pd */
	pin_cfg(d->top, GPP2_OFF, 3, 2, 1, 0, -1);	/* nfc_clk_req */
	pin_cfg(d->top, GPC2_OFF, 2, 0, 0, -1, -1);	/* SDA idle high */
	pin_cfg(d->top, GPC2_OFF, 3, 0, 0, -1, -1);	/* SCL idle high */

	if (mode == SEC_NFC_MODE_OFF) {
		nfc_set_wake(d, false);
		writel(clk_base | CLKCTRL_PD_OFF, d->pmu_nfc + PMU_NFC_CLKCTRL);
		pin_cfg(d->top, GPP6_OFF, 4, 1, 0, -1, 0);	/* pvdd_en = 0 */
		d->mode = SEC_NFC_MODE_OFF;
		return;
	}

	/* Ensure 1.8 V PVDD is on */
	pin_cfg(d->top, GPP6_OFF, 4, 1, 0, -1, 1);

	/* Pull PD low (off), set FIRM pin for target mode, wait, then power on */
	writel(clk_base | CLKCTRL_PD_OFF, d->pmu_nfc + PMU_NFC_CLKCTRL);
	nfc_set_wake(d, mode == SEC_NFC_MODE_BOOTLOADER);
	msleep(100);

	writel(clk_base, d->pmu_nfc + PMU_NFC_CLKCTRL);
	msleep(60);

	if (mode == SEC_NFC_MODE_FIRMWARE) {
		/* Wake S3NRN82 from post-boot sleep so I2C responds */
		nfc_set_wake(d, true);
		msleep(15);
	}

	d->mode = mode;
}

static irqreturn_t a40_nfc_irq_handler(int irq, void *dev_id)
{
	struct a40_nfc_dev *d = dev_id;

	wake_up_interruptible(&d->read_wait);
	return IRQ_HANDLED;
}

static int a40_nfc_open(struct inode *inode, struct file *file)
{
	struct a40_nfc_dev *d = g_nfc;
	int ret = 0;

	mutex_lock(&d->lock);
	if (d->opened) {
		ret = -EBUSY;
	} else {
		d->opened = true;
		file->private_data = d;
	}
	mutex_unlock(&d->lock);
	return ret;
}

static int a40_nfc_release(struct inode *inode, struct file *file)
{
	struct a40_nfc_dev *d = file->private_data;

	mutex_lock(&d->lock);
	nfc_set_mode_locked(d, SEC_NFC_MODE_OFF);
	d->opened = false;
	mutex_unlock(&d->lock);
	return 0;
}

static ssize_t a40_nfc_read(struct file *file, char __user *ubuf,
			    size_t count, loff_t *ppos)
{
	struct a40_nfc_dev *d = file->private_data;
	int ret;

	if (!count)
		return 0;
	if (count > NFC_MAX_MSG)
		count = NFC_MAX_MSG;

	if (!nfc_irq_high(d)) {
		if (file->f_flags & O_NONBLOCK)
			return -EAGAIN;
		if (d->irq > 0) {
			ret = wait_event_interruptible(d->read_wait,
						       nfc_irq_high(d) ||
						       d->mode == SEC_NFC_MODE_OFF);
		} else {
			ret = wait_event_interruptible_timeout(d->read_wait,
							       nfc_irq_high(d) ||
							       d->mode == SEC_NFC_MODE_OFF,
							       msecs_to_jiffies(10));
			if (ret == 0)
				return -EAGAIN;
			ret = ret < 0 ? ret : 0;
		}
		if (ret)
			return ret;
	}

	mutex_lock(&d->lock);
	if (d->mode == SEC_NFC_MODE_OFF) {
		ret = -ENODEV;
		goto out;
	}
	if (d->mode == SEC_NFC_MODE_FIRMWARE && count >= 3) {
		size_t plen;

		ret = nfc_i2c_read(d, d->buf, 3);
		if (ret == 3) {
			plen = d->buf[2];
			if (plen > 0) {
				if (3 + plen > count)
					plen = count - 3;
				ret = nfc_i2c_read(d, d->buf + 3, plen);
				if (ret >= 0)
					ret = 3 + ret;
			}
		}
	} else {
		ret = nfc_i2c_read(d, d->buf, count);
	}
	if (ret > 0 && copy_to_user(ubuf, d->buf, ret))
		ret = -EFAULT;
out:
	mutex_unlock(&d->lock);
	return ret;
}

static ssize_t a40_nfc_write(struct file *file, const char __user *ubuf,
			     size_t count, loff_t *ppos)
{
	struct a40_nfc_dev *d = file->private_data;
	int ret;

	if (!count || count > NFC_MAX_MSG)
		return -EINVAL;

	mutex_lock(&d->lock);
	if (d->mode == SEC_NFC_MODE_OFF) {
		ret = -ENODEV;
		goto out;
	}
	if (copy_from_user(d->buf, ubuf, count)) {
		ret = -EFAULT;
		goto out;
	}
	ret = nfc_i2c_write(d, d->buf, count);
out:
	mutex_unlock(&d->lock);
	return ret;
}

static __poll_t a40_nfc_poll(struct file *file, poll_table *wait)
{
	struct a40_nfc_dev *d = file->private_data;

	poll_wait(file, &d->read_wait, wait);
	if (d->mode == SEC_NFC_MODE_OFF)
		return EPOLLHUP;
	if (nfc_irq_high(d))
		return EPOLLIN | EPOLLRDNORM;
	return 0;
}

static long a40_nfc_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct a40_nfc_dev *d = file->private_data;
	int ret = 0;

	mutex_lock(&d->lock);
	switch (cmd) {
	case SEC_NFC_GET_MODE:
		ret = (int)d->mode;
		break;
	case SEC_NFC_SET_MODE:
		if (arg > SEC_NFC_MODE_BOOTLOADER) {
			ret = -EINVAL;
			break;
		}
		nfc_set_mode_locked(d, (unsigned int)arg);
		wake_up_interruptible(&d->read_wait);
		break;
	case SEC_NFC_SLEEP:
		if (d->mode == SEC_NFC_MODE_FIRMWARE)
			nfc_set_wake(d, false);
		break;
	case SEC_NFC_WAKEUP:
		if (d->mode == SEC_NFC_MODE_FIRMWARE) {
			nfc_set_wake(d, true);
			msleep(10);
		}
		break;
	default:
		ret = -ENOTTY;
		break;
	}
	mutex_unlock(&d->lock);
	return ret;
}

static const struct file_operations a40_nfc_fops = {
	.owner		= THIS_MODULE,
	.open		= a40_nfc_open,
	.release	= a40_nfc_release,
	.read		= a40_nfc_read,
	.write		= a40_nfc_write,
	.poll		= a40_nfc_poll,
	.unlocked_ioctl	= a40_nfc_ioctl,
};

static struct miscdevice a40_nfc_miscdev = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "sec-nfc",
	.fops	= &a40_nfc_fops,
	.mode	= 0600,
};

static int __init a40_nfc_init(void)
{
	struct a40_nfc_dev *d;
	int ret;

	d = kzalloc(sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;

	mutex_init(&d->lock);
	init_waitqueue_head(&d->read_wait);
	d->irq = -1;

	d->pmu_nfc = ioremap(PMU_NFC_BASE, 0x100);
	d->alive = ioremap(PINCTRL_ALIVE_BASE, 0x100);
	d->top = ioremap(PINCTRL_TOP_BASE, 0x300);
	if (!d->pmu_nfc || !d->alive || !d->top) {
		ret = -ENOMEM;
		goto err_map;
	}

	/* Configure gpa1-0 pull-down and claim its EINT for zero-CPU waiting */
	pin_cfg(d->alive, GPA1_OFF, 0, 0, 1, -1, -1);
	d->gpa1_gdev = gpio_device_find_by_label("gpa1");
	if (d->gpa1_gdev) {
		struct gpio_chip *gc = gpio_device_get_chip(d->gpa1_gdev);

		d->irq_desc = gpiochip_request_own_desc(gc, 0, "a40-nfc-irq",
							GPIO_ACTIVE_HIGH,
							GPIOD_IN);
		if (!IS_ERR(d->irq_desc)) {
			int irq = gpiod_to_irq(d->irq_desc);

			if (irq > 0) {
				ret = request_irq(irq, a40_nfc_irq_handler,
						  IRQF_TRIGGER_RISING,
						  "a40-nfc", d);
				if (!ret)
					d->irq = irq;
				else
					pr_warn("a40_nfc: request_irq(%d) failed: %d\n",
						irq, ret);
			}
		} else {
			pr_warn("a40_nfc: gpa1-0 desc failed: %ld\n",
				PTR_ERR(d->irq_desc));
			d->irq_desc = NULL;
		}
	}

	/* Keep NFC powered off at boot */
	nfc_set_mode_locked(d, SEC_NFC_MODE_OFF);
	g_nfc = d;

	ret = misc_register(&a40_nfc_miscdev);
	if (ret)
		goto err_irq;

	pr_info("a40_nfc: registered /dev/sec-nfc (S3NRN82 on gpc2-2/3 0x27, irq=%d)\n",
		d->irq);
	return 0;

err_irq:
	g_nfc = NULL;
	if (d->irq > 0)
		free_irq(d->irq, d);
	if (d->irq_desc)
		gpiochip_free_own_desc(d->irq_desc);
	if (d->gpa1_gdev)
		gpio_device_put(d->gpa1_gdev);
err_map:
	if (d->top)
		iounmap(d->top);
	if (d->alive)
		iounmap(d->alive);
	if (d->pmu_nfc)
		iounmap(d->pmu_nfc);
	kfree(d);
	return ret;
}

static void __exit a40_nfc_exit(void)
{
	struct a40_nfc_dev *d = g_nfc;

	misc_deregister(&a40_nfc_miscdev);
	mutex_lock(&d->lock);
	nfc_set_mode_locked(d, SEC_NFC_MODE_OFF);
	mutex_unlock(&d->lock);

	if (d->irq > 0)
		free_irq(d->irq, d);
	if (d->irq_desc)
		gpiochip_free_own_desc(d->irq_desc);
	if (d->gpa1_gdev)
		gpio_device_put(d->gpa1_gdev);
	iounmap(d->top);
	iounmap(d->alive);
	iounmap(d->pmu_nfc);
	kfree(d);
	g_nfc = NULL;
}

module_init(a40_nfc_init);
module_exit(a40_nfc_exit);
MODULE_DESCRIPTION("Galaxy A40 (Exynos 7904) Samsung S3NRN82 NFC driver");
MODULE_LICENSE("GPL");
