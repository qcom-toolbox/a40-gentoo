// SPDX-License-Identifier: GPL-2.0
/*
 * a40_physbuf: a physically contiguous DMA buffer below 4 GiB for bring-up
 * experiments (e.g. CSIS raw frame capture) that are driven from userspace.
 * CONFIG_STRICT_DEVMEM keeps /dev/mem away from RAM, so the buffer is read and
 * written through sysfs instead:
 *
 *   /sys/devices/platform/a40-physbuf/phys   physical (= DMA) address
 *   /sys/devices/platform/a40-physbuf/data   the buffer contents (rw)
 *
 * The buffer is coherent (uncached on the CPU side), so no cache maintenance
 * is needed between device writes and reads.
 */
#include <linux/dma-mapping.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/sizes.h>

static unsigned int size_kb = 2048;
module_param(size_kb, uint, 0444);
MODULE_PARM_DESC(size_kb, "buffer size in KiB (default 2048)");

static struct platform_device *pdev;
static void *buf;
static dma_addr_t buf_phys;
static size_t buf_size;

static ssize_t phys_show(struct device *dev, struct device_attribute *a, char *b)
{
	return sysfs_emit(b, "%pad\n", &buf_phys);
}
static DEVICE_ATTR_RO(phys);

static ssize_t data_read(struct file *f, struct kobject *k, const struct bin_attribute *a,
			 char *b, loff_t off, size_t count)
{
	if (off >= buf_size)
		return 0;
	count = min_t(size_t, count, buf_size - off);
	memcpy(b, buf + off, count);
	return count;
}

static ssize_t data_write(struct file *f, struct kobject *k, const struct bin_attribute *a,
			  char *b, loff_t off, size_t count)
{
	if (off >= buf_size)
		return -ENOSPC;
	count = min_t(size_t, count, buf_size - off);
	memcpy(buf + off, b, count);
	return count;
}

static struct bin_attribute bin_attr_data = {
	.attr = { .name = "data", .mode = 0600 },
	.read = data_read,
	.write = data_write,
};

static int __init a40_physbuf_init(void)
{
	int ret;

	pdev = platform_device_register_simple("a40-physbuf", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	ret = dma_coerce_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	if (ret)
		goto err_dev;
	buf_size = (size_t)size_kb * SZ_1K;
	buf = dma_alloc_coherent(&pdev->dev, buf_size, &buf_phys, GFP_KERNEL);
	if (!buf) {
		ret = -ENOMEM;
		goto err_dev;
	}
	memset(buf, 0, buf_size);
	bin_attr_data.size = buf_size;
	ret = device_create_file(&pdev->dev, &dev_attr_phys);
	if (!ret)
		ret = device_create_bin_file(&pdev->dev, &bin_attr_data);
	if (ret)
		goto err_buf;
	dev_info(&pdev->dev, "%zu KiB at %pad\n", buf_size / SZ_1K, &buf_phys);
	return 0;
err_buf:
	device_remove_file(&pdev->dev, &dev_attr_phys);
	dma_free_coherent(&pdev->dev, buf_size, buf, buf_phys);
err_dev:
	platform_device_unregister(pdev);
	return ret;
}

static void __exit a40_physbuf_exit(void)
{
	device_remove_bin_file(&pdev->dev, &bin_attr_data);
	device_remove_file(&pdev->dev, &dev_attr_phys);
	dma_free_coherent(&pdev->dev, buf_size, buf, buf_phys);
	platform_device_unregister(pdev);
}

module_init(a40_physbuf_init);
module_exit(a40_physbuf_exit);
MODULE_DESCRIPTION("Galaxy A40 bring-up: physically contiguous DMA buffer in sysfs");
MODULE_LICENSE("GPL");
