// SPDX-License-Identifier: GPL-2.0
/*
 * Galaxy A40 (Exynos 7904) ABOX bring-up helper: memory and SysMMU page table.
 *
 * Samsung's ABOX firmware (calliope) runs on the ABOX's Cortex-A7 and sees
 * DRAM through the ABOX SysMMU (0x14a30000): its 12 MiB working area at IOVA
 * 0x80000000 and the playback buffers from IOVA 0x81000000. This module only
 * prepares memory; the register work (SysMMU enable, firmware load, CA7 power,
 * IPC) is done from userspace (tools/a40-abox-boot.py) so a bad register
 * access cannot take the kernel down.
 *
 *  - IOVA 0x80000000-0x803fffff -> 0xe9400000 (the 4 MiB "abox" reserve)
 *  - IOVA 0x80400000-0x80bfffff -> 8 x 1 MiB pages allocated here (zeroed)
 *  - IOVA 0x81000000            -> 1 MiB playback buffer, pre-filled with a
 *                                  quiet 1 kHz test tone (48 kHz S16 stereo)
 *  - IOVA 0x11c00000, 0x12000000 -> identity (PMU, as Samsung maps them)
 *  - IOVA 0xa0600000            -> a zeroed 1 MiB block (VSS probe, no modem)
 *
 * The page-table and buffer addresses are printed and exposed in sysfs.
 */
#include <linux/dma-mapping.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/sizes.h>

#define RESERVE_PHYS	0xe9400000UL
#define RESERVE_SIZE	SZ_4M
#define EXTRA_BLOCKS	9	/* 8 for the firmware area + 1 zeroed block for the VSS window */
#define PT_SIZE		SZ_16K
#define PCM_SIZE	SZ_1M

#define IOVA_DRAM_FW	0x80000000UL
#define IOVA_RDMA_BUF	0x81000000UL

/* 1 kHz at 48 kHz: one cycle is 48 frames; values for amplitude 3277 (-20 dBFS) */
static const s16 sine48[48] = {
	0, 428, 848, 1253, 1638, 1995, 2317, 2600, 2838, 3027, 3165, 3249,
	3277, 3249, 3165, 3027, 2838, 2600, 2317, 1995, 1638, 1253, 848, 428,
	0, -428, -848, -1253, -1638, -1995, -2317, -2600, -2838, -3027, -3165, -3249,
	-3277, -3249, -3165, -3027, -2838, -2600, -2317, -1995, -1638, -1253, -848, -428,
};

struct a40_abox_mem {
	struct device *dev;
	u32 *pt;
	dma_addr_t pt_phys;
	s16 *pcm;
	dma_addr_t pcm_phys;
	struct page *blk[EXTRA_BLOCKS];
	dma_addr_t blk_phys[EXTRA_BLOCKS];
};

static void map_sect(u32 *pt, unsigned long iova, phys_addr_t pa)
{
	pt[iova >> 20] = (u32)(pa >> 4) | 2;
}

static ssize_t pt_phys_show(struct device *dev, struct device_attribute *a, char *buf)
{
	struct a40_abox_mem *m = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%pad\n", &m->pt_phys);
}
static DEVICE_ATTR_RO(pt_phys);

static ssize_t pcm_phys_show(struct device *dev, struct device_attribute *a, char *buf)
{
	struct a40_abox_mem *m = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%pad\n", &m->pcm_phys);
}
static DEVICE_ATTR_RO(pcm_phys);

/*
 * Read-only window on the allocated part of the firmware area, IOVA
 * 0x80400000-0x80bfffff (file offset 0 = IOVA 0x80400000), e.g. for the
 * firmware log the ABOX reports at IOVA 0x80b00000.
 */
static ssize_t fwmem_read(struct file *f, struct kobject *kobj,
			  const struct bin_attribute *attr, char *buf,
			  loff_t off, size_t count)
{
	struct a40_abox_mem *m = dev_get_drvdata(kobj_to_dev(kobj));
	unsigned int blk = off >> 20, pos = off & (SZ_1M - 1);

	if (blk >= 8)
		return 0;
	count = min_t(size_t, count, SZ_1M - pos);
	dma_sync_single_for_cpu(m->dev, m->blk_phys[blk] + pos, count, DMA_BIDIRECTIONAL);
	memcpy(buf, page_address(m->blk[blk]) + pos, count);
	return count;
}
static const BIN_ATTR_RO(fwmem, 8 * SZ_1M);

static struct attribute *a40_abox_attrs[] = {
	&dev_attr_pt_phys.attr,
	&dev_attr_pcm_phys.attr,
	NULL,
};
static const struct bin_attribute *const a40_abox_bin_attrs[] = {
	&bin_attr_fwmem,
	NULL,
};
static const struct attribute_group a40_abox_group = {
	.attrs = a40_abox_attrs,
	.bin_attrs = a40_abox_bin_attrs,
};
static const struct attribute_group *a40_abox_groups[] = {
	&a40_abox_group,
	NULL,
};

static void a40_abox_free(struct a40_abox_mem *m)
{
	int i;

	for (i = 0; i < EXTRA_BLOCKS; i++) {
		if (!m->blk[i])
			continue;
		dma_unmap_page(m->dev, m->blk_phys[i], SZ_1M, DMA_BIDIRECTIONAL);
		__free_pages(m->blk[i], get_order(SZ_1M));
	}
}

static int a40_abox_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct a40_abox_mem *m;
	int i, ret;
	size_t f;

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	m = devm_kzalloc(dev, sizeof(*m), GFP_KERNEL);
	if (!m)
		return -ENOMEM;
	m->dev = dev;
	platform_set_drvdata(pdev, m);

	m->pt = dmam_alloc_coherent(dev, PT_SIZE, &m->pt_phys, GFP_KERNEL);
	m->pcm = dmam_alloc_coherent(dev, PCM_SIZE, &m->pcm_phys, GFP_KERNEL);
	if (!m->pt || !m->pcm)
		return -ENOMEM;
	if ((m->pt_phys & (PT_SIZE - 1)) || (m->pcm_phys & (SZ_1M - 1))) {
		dev_err(dev, "misaligned: pt %pad pcm %pad\n", &m->pt_phys, &m->pcm_phys);
		return -EINVAL;
	}
	memset(m->pt, 0, PT_SIZE);

	for (i = 0; i < EXTRA_BLOCKS; i++) {
		m->blk[i] = alloc_pages(GFP_KERNEL | GFP_DMA32 | __GFP_ZERO,
					get_order(SZ_1M));
		if (!m->blk[i]) {
			ret = -ENOMEM;
			goto err;
		}
		/* Clean the zeroed lines out of the CPU caches; Linux never touches them again. */
		m->blk_phys[i] = dma_map_page(dev, m->blk[i], 0, SZ_1M, DMA_BIDIRECTIONAL);
		if (dma_mapping_error(dev, m->blk_phys[i])) {
			__free_pages(m->blk[i], get_order(SZ_1M));
			m->blk[i] = NULL;
			ret = -ENOMEM;
			goto err;
		}
	}

	for (i = 0; i < RESERVE_SIZE / SZ_1M; i++)
		map_sect(m->pt, IOVA_DRAM_FW + i * SZ_1M, RESERVE_PHYS + i * SZ_1M);
	for (i = 0; i < 8; i++)
		map_sect(m->pt, IOVA_DRAM_FW + RESERVE_SIZE + i * SZ_1M, m->blk_phys[i]);
	/* The firmware probes the modem-shared VSS area (IOVA 0xa06xxxxx) at boot; give it zeros. */
	map_sect(m->pt, 0xa0600000, m->blk_phys[8]);
	map_sect(m->pt, IOVA_RDMA_BUF, m->pcm_phys);
	map_sect(m->pt, 0x11c00000, 0x11c00000);
	map_sect(m->pt, 0x12000000, 0x12000000);

	for (f = 0; f < PCM_SIZE / 4; f++)
		m->pcm[2 * f] = m->pcm[2 * f + 1] = sine48[f % 48];

	dev_info(dev, "page table %pad, playback buffer %pad (1 kHz tone, -20 dBFS)\n",
		 &m->pt_phys, &m->pcm_phys);
	return 0;
err:
	a40_abox_free(m);
	return ret;
}

static void a40_abox_remove(struct platform_device *pdev)
{
	a40_abox_free(platform_get_drvdata(pdev));
}

static const struct of_device_id a40_abox_of_match[] = {
	{ .compatible = "samsung,a40-abox" },
	{ }
};
MODULE_DEVICE_TABLE(of, a40_abox_of_match);

static struct platform_driver a40_abox_driver = {
	.probe = a40_abox_probe,
	.remove = a40_abox_remove,
	.driver = {
		.name = "a40-abox",
		.of_match_table = a40_abox_of_match,
		.dev_groups = a40_abox_groups,
	},
};
module_platform_driver(a40_abox_driver);

MODULE_DESCRIPTION("Galaxy A40 ABOX memory and SysMMU page table");
MODULE_LICENSE("GPL");
