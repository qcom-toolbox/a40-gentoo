// SPDX-License-Identifier: GPL-2.0
/*
 * Galaxy A40 (Exynos 7904) speaker sound card: ABOX + calliope firmware + SMA1301.
 *
 * Playback runs through Samsung's ABOX firmware ("calliope", from the stock
 * vendor.img: /lib/firmware/abox/calliope_{sram,dram}.bin) on the ABOX
 * Cortex-A7, as on stock Android:
 *
 *   ALSA buffer (IOVA 0x81000000) -> RDMA0 -> SPUS0 -> SIFS1 -> UAIF3 (I2S
 *   master, 48 kHz S16 stereo) -> Silicon Mitus SMA1301 amp (i2c 13860000, 0x1e)
 *
 * The firmware sees DRAM through the ABOX SysMMU: its 12 MiB working area at
 * IOVA 0x80000000 is the 4 MiB "abox" DT reserve (0xe9400000) plus 8 MiB
 * allocated here. The boot follows abox_enable() in Samsung's abox.c; the
 * playback messages follow abox_rdma.c. The firmware is booted when the PCM is
 * first opened and again after a system suspend. The playback position is
 * read from RDMA0's status (16-byte units), polled by an hrtimer.
 *
 * The amp's hardware volume is limited to -10 dB.
 */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/firmware.h>
#include <linux/hrtimer.h>
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/sizes.h>
#include <linux/workqueue.h>
#include <sound/control.h>
#include <sound/core.h>
#include <sound/initval.h>
#include <sound/pcm.h>
#include <sound/tlv.h>

/* memory map */
#define RESERVE_PHYS	0xe9400000UL
#define RESERVE_SIZE	SZ_4M
#define EXTRA_BLOCKS	9		/* 8 MiB firmware area + 1 zeroed VSS block */
#define PT_SIZE		SZ_16K
#define PCM_SIZE	SZ_1M
#define IOVA_DRAM_FW	0x80000000UL
#define IOVA_RDMA_BUF	0x81000000UL
#define IOVA_WDMA_BUF	0x82000000UL

/* register blocks */
#define ABOX_SFR	0x14a50000
#define ABOX_SRAM	0x14b00000
#define ABOX_SRAM_SIZE	0x28000
#define ABOX_MMU	0x14a30000
#define ABOX_GICD	0x14af1000
#define ABOX_GICC	0x14af2000
#define CMU_DISPAUD	0x14800000
#define PMU_BASE	0x11c80000

/* ABOX SFR */
#define SYSPOWER_CTRL	0x0010
#define REMAP_ADDR	0x0028
#define ROUTE_CTRL0	0x0040
#define SPUS_CTRL0	0x0200
#define SPUS_CTRL1	0x0204
#define ROUTE_CTRL1	0x0044
#define SPUM_CTRL0	0x0300
#define UAIF0_CTRL0	0x0500
#define UAIF0_CTRL1	0x0504
#define UAIF2_CTRL0	0x0520
#define UAIF3_CTRL0	0x0530
#define UAIF3_CTRL1	0x0534
#define RDMA0		0x1000
#define RDMA_SBANK	0x20
#define RDMA_STATUS	0x30
#define WDMA0		0x2000	/* records from RECP, unused */
#define WDMA1		0x2100	/* fed by SIFM0 <- NSRC0 (Samsung abox.c DAPM routes) */
#define WDMA_SBANK	0x20
#define WDMA_STATUS	0x30

/* audio pin controller: gpb0-0 codec MCLK, gpb0-1..4 codec I2S (stock aud_codec_*) */
#define PINCTRL_AUD	0x148f0000

/*
 * ACPM IPC channel 2: the APM's SPEEDY bridge to the S2MPU08 PMIC and the
 * COD3035X codec (Samsung acpm_mfd.c, stock DT "s2mpu08mfd" acpm-ipc-channel).
 * The AP writes the channel's rx_* queue and reads replies from tx_*.
 */
#define ACPM_SRAM	0x02052000
#define ACPM_SRAM_SIZE	0x1b000
#define ACPM_MBOX	0x11c40000
#define ACPM_CHAN	2
#define ACPM_CHTAB	0x216c
#define SPEEDY_CODEC	0x03	/* COD3035X: DT cod3035x@03 (i2c-speedy-address); 0x07 is LassenA */

/* SRAM IPC layout (stock DT abox node) */
#define IPC_TX		0x22000
#define IPC_RX		0x22300
#define TX_ACK		0x222fc
#define RX_ACK		0x225fc
#define BOOTARGS	0x22e00
#define IPC_MSG_SIZE	764

/* PMU */
#define CA7_CFG		0x2520
#define CA7_STATUS	0x2524
#define CA7_OPT		0x2528
#define PAD_RET_ABOX	0x3048

enum { IPC_SYSTEM = 1, IPC_PCMPLAYBACK = 2, IPC_PCMCAPTURE = 3, IPC_ABOX_CONFIG = 0xa };
enum { SET_INMUX1_SAMPLE_RATE = 6, SET_INMUX1_FORMAT = 0x15 };
#define CAP_CH		1	/* firmware input channel = WDMA index */
enum { ABOX_RESUME = 2, ABOX_CHANGE_GEAR = 4 };
enum { PCM_OPEN = 11, PCM_CLOSE = 12, PCM_HW_PARAMS = 14, PCM_HW_FREE = 15,
       PCM_PREPARE = 16, PCM_TRIGGER = 17, PCM_SET_BUFFER = 20 };

/* SMA1301 volume register: 0x00 = +23.5 dB ... 0xa7 = -60 dB, 0.5 dB steps */
#define AMP_ADDR	0x1e
#define AMP_REG_MIN_DB	0xa7		/* -60 dB */
#define AMP_REG_MAX	0x46		/* -10 dB: the loudest this driver allows */
#define AMP_STEPS	(AMP_REG_MIN_DB - AMP_REG_MAX)
#define AMP_DEFAULT	(AMP_REG_MIN_DB - 0x60)	/* -24.5 dB */

struct a40_abox {
	struct device *dev;
	void __iomem *sfr, *sram, *mmu, *gicd, *gicc, *cmu, *pmu;
	void *dram;			/* the 4 MiB reserve (write-combined) */
	u32 *pt;
	dma_addr_t pt_phys;
	void *pcm_buf;
	dma_addr_t pcm_phys;
	struct page *blk[EXTRA_BLOCKS];
	dma_addr_t blk_phys[EXTRA_BLOCKS];

	struct mutex lock;		/* boot and amp */
	spinlock_t ipc_lock;
	bool booted;
	struct delayed_work rx_work;

	struct i2c_client *amp;
	int volume;			/* 0..AMP_STEPS */
	bool mute;

	struct snd_card *card;
	struct snd_pcm_substream *substream;
	struct hrtimer timer;
	unsigned int period_bytes, buffer_bytes, last_period;
	bool running;
	struct snd_dma_buffer pb_dmab;

	/* capture: main mic -> COD3035X -> UAIF0 -> NSRC0 -> SIFM0 -> WDMA1 */
	void *cap_buf;
	dma_addr_t cap_phys;
	void __iomem *acpm, *mbox, *pinaud;
	u32 q_rr, q_rf, q_rb, q_tr, q_tf, q_tb, q_len, q_elem;
	unsigned int acpm_seq;
	bool codec_ready, mic_on;
	struct snd_pcm_substream *cap_ss;
	struct hrtimer cap_timer;
	unsigned int cap_period_bytes, cap_buffer_bytes, cap_last_period;
	bool cap_running;
	struct snd_dma_buffer cap_dmab;
};

#include "cod3035x_seq.h"

static bool mic = true;
module_param(mic, bool, 0444);
MODULE_PARM_DESC(mic, "main-mic capture stream (default on; mic=0 for playback only)");

/* ---------------------------------------------------------------- IPC */

static void abox_rx_drain(struct a40_abox *a)
{
	while (readl(a->sram + RX_ACK)) {
		u32 id = readl(a->sram + IPC_RX), type = readl(a->sram + IPC_RX + 8);

		writel(0, a->sram + RX_ACK);
		dev_dbg(a->dev, "fw msg ipcid %u type %u\n", id, type);
	}
}

static void abox_rx_work(struct work_struct *w)
{
	struct a40_abox *a = container_of(to_delayed_work(w), struct a40_abox, rx_work);

	abox_rx_drain(a);
	if (a->booted)
		schedule_delayed_work(&a->rx_work, msecs_to_jiffies(50));
}

/* Send one message and wait (busy, up to 2 ms) for the firmware's ack. */
static int abox_ipc(struct a40_abox *a, unsigned int irq, const u32 *w, int n)
{
	unsigned long flags;
	int i, ret = 0;

	spin_lock_irqsave(&a->ipc_lock, flags);
	for (i = 0; i < IPC_MSG_SIZE / 4; i++)
		writel(i < n ? w[i] : 0, a->sram + IPC_TX + 4 * i);
	writel(1, a->sram + TX_ACK);
	writel((1 << 16) | (irq & 0xf), a->gicd + 0xf00);	/* GICD_SGIR */
	for (i = 2000; i && readl(a->sram + TX_ACK); i--)
		udelay(1);
	if (!i) {
		writel(0, a->sram + TX_ACK);
		ret = -ETIMEDOUT;
	}
	spin_unlock_irqrestore(&a->ipc_lock, flags);
	return ret;
}

static int abox_pcm_msg(struct a40_abox *a, u32 type, u32 p0, u32 p1, u32 p2)
{
	u32 w[7] = { IPC_PCMPLAYBACK, 0, type, 0, p0, p1, p2 };

	return abox_ipc(a, IPC_PCMPLAYBACK, w, ARRAY_SIZE(w));
}

static int abox_config_msg(struct a40_abox *a, u32 type, u32 p1, u32 p2)
{
	u32 w[5] = { IPC_ABOX_CONFIG, 0, type, p1, p2 };

	return abox_ipc(a, IPC_ABOX_CONFIG, w, ARRAY_SIZE(w));
}

/* ---------------------------------------------------------------- codec (ACPM) */

static void upd(void __iomem *r, u32 mask, u32 val)
{
	writel((readl(r) & ~mask) | val, r);
}

/* One request/reply on ACPM channel 2. Called with a->lock held. */
static int acpm_call(struct a40_abox *a, u32 c0, u32 c1, u32 *reply)
{
	u32 f = readl(a->acpm + a->q_rf), r = readl(a->acpm + a->q_rr);
	void __iomem *e;
	unsigned int seq, i;
	int t;

	if ((f + 1) % a->q_len == r)
		return -EBUSY;
	a->acpm_seq = a->acpm_seq % 63 + 1;
	seq = a->acpm_seq;
	e = a->acpm + a->q_rb + a->q_elem * f;
	writel(c0 | seq << 16, e);
	writel(c1, e + 4);
	writel(0, e + 8);
	writel(0, e + 12);
	writel((f + 1) % a->q_len, a->acpm + a->q_rf);
	writel(BIT(ACPM_CHAN) << 16, a->mbox + 0x08);		/* INTGR0 */
	for (t = 20000; t && readl(a->acpm + a->q_tf) == readl(a->acpm + a->q_tr); t--)
		udelay(1);
	if (!t)
		return -ETIMEDOUT;
	*reply = 0xff000000;
	for (i = readl(a->acpm + a->q_tr); i != readl(a->acpm + a->q_tf); i = (i + 1) % a->q_len) {
		e = a->acpm + a->q_tb + a->q_elem * i;
		if (((readl(e) >> 16) & 0x3f) == seq)
			*reply = readl(e + 4);
	}
	writel(readl(a->acpm + a->q_tf), a->acpm + a->q_tr);
	writel(BIT(ACPM_CHAN), a->mbox + 0x20);			/* INTCR1 */
	return 0;
}

static int codec_rd(struct a40_abox *a, u8 reg)
{
	u32 rep;
	int ret = acpm_call(a, SPEEDY_CODEC << 8 | reg, 0, &rep);

	if (ret)
		return ret;
	return (rep >> 24) ? -EIO : (rep >> 8) & 0xff;
}

static int codec_wr(struct a40_abox *a, u8 reg, u8 val)
{
	u32 rep;
	int ret = acpm_call(a, SPEEDY_CODEC << 8 | reg, 1 | val << 8, &rep);

	if (ret)
		return ret;
	return (rep >> 24) ? -EIO : 0;
}

static int codec_seq(struct a40_abox *a, const struct cod_seq *s, int n)
{
	int i, v, ret;

	for (i = 0; i < n; i++) {
		if (s[i].reg == SEQ_DELAY) {
			msleep(s[i].val);
			continue;
		}
		if (s[i].mask == 0xff) {
			ret = codec_wr(a, s[i].reg, s[i].val);
		} else {
			v = codec_rd(a, s[i].reg);
			if (v < 0)
				return v;
			ret = codec_wr(a, s[i].reg, (v & ~s[i].mask) | s[i].val);
		}
		if (ret) {
			dev_err(a->dev, "codec reg %#04x: %d\n", s[i].reg, ret);
			return ret;
		}
	}
	return 0;
}

/* Main microphone on: codec MCLK and pins, one-time init, then the mic path. */
static int mic_power(struct a40_abox *a, bool on)
{
	int ret;

	if (on == a->mic_on)
		return 0;
	if (!on) {
		ret = codec_seq(a, cod_mic_off, ARRAY_SIZE(cod_mic_off));
		writel(0, a->sfr + UAIF2_CTRL0);			/* codec MCLK off */
		a->mic_on = false;
		return ret;
	}
	upd(a->pinaud + 0x0, 0xfffff, 0x22222);			/* gpb0-0..4: AUD codec */
	writel(0x2, a->sfr + UAIF2_CTRL0);			/* abox_enable_mclk() */
	usleep_range(1000, 2000);
	if (!a->codec_ready) {
		ret = codec_seq(a, cod_init, ARRAY_SIZE(cod_init));
		if (ret)
			return ret;
		a->codec_ready = true;
	}
	ret = codec_seq(a, cod_mic_on, ARRAY_SIZE(cod_mic_on));
	/*
	 * ADC digital gain +12 dB (0x47/0x48 DVOL_ADL/ADR, 0x00 = +12 dB, 0.5 dB
	 * steps down; cod_init leaves 0x18 = 0 dB). With the +20 dB MIC1 boost
	 * of cod_init, speech at arm's length peaked near -30 dBFS at 0 dB.
	 */
	if (!ret)
		ret = codec_wr(a, 0x47, 0x00);
	if (!ret)
		ret = codec_wr(a, 0x48, 0x00);
	if (!ret)
		a->mic_on = true;
	return ret;
}

/* ---------------------------------------------------------------- boot */

static void abox_cpu_off(struct a40_abox *a)
{
	int i;

	cancel_delayed_work_sync(&a->rx_work);
	upd(a->pmu + CA7_OPT, 0x8000, 0);
	upd(a->pmu + CA7_CFG, 1, 0);
	for (i = 1000; i && (readl(a->pmu + CA7_STATUS) & 1); i--)
		udelay(10);
	writel(0, a->mmu + 0x0);		/* SysMMU off */
	writel(0xffffffff, a->mmu + 0x64);	/* clear faults */
	writel(0, a->sfr + SYSPOWER_CTRL);
	a->booted = false;
}

static int abox_boot(struct a40_abox *a)
{
	const struct firmware *fs, *fd;
	unsigned long end;
	bool done = false;
	int i, ret;

	if (a->booted)
		return 0;

	ret = request_firmware(&fs, "abox/calliope_sram.bin", a->dev);
	if (ret)
		return ret;
	ret = request_firmware(&fd, "abox/calliope_dram.bin", a->dev);
	if (ret) {
		release_firmware(fs);
		return ret;
	}
	if (fs->size > ABOX_SRAM_SIZE || fd->size > RESERVE_SIZE) {
		ret = -EINVAL;
		goto out;
	}

	abox_cpu_off(a);
	writel(0x14b00000, a->sfr + REMAP_ADDR);
	upd(a->cmu + 0x1800, 0x1ff, 47);			/* AUDIF 24.576 MHz */

	writel(0xff, a->gicc + 0x4);				/* ABOX GIC */
	writel(0x3, a->gicd + 0x0);
	for (i = 0; i < 40; i++)
		writel(0x10101010, a->gicd + 0x400 + 4 * i);

	memset_io(a->sram, 0, ABOX_SRAM_SIZE);
	memcpy_toio(a->sram, fs->data, fs->size);
	memset(a->dram, 0, RESERVE_SIZE);
	memcpy(a->dram, fd->data, fd->size);
	memcpy_toio(a->sram + BOOTARGS, "init=ab0x vss=0", 16);
	wmb();

	upd(a->mmu + 0x4, 0, BIT(20) | BIT(24));		/* SysMMU */
	writel(a->pt_phys >> 12, a->mmu + 0xc);
	writel(a->pt_phys >> 12, a->mmu + 0x1020);
	writel(1, a->mmu + 0x10);
	writel(BIT(4) | 1, a->mmu + 0x10);
	writel(0x7, a->mmu + 0x0);
	for (i = 4096; i && !(readl(a->mmu + 0x8) & 1); i--)
		;
	writel(0x5, a->mmu + 0x0);

	writel(1, a->sfr + SYSPOWER_CTRL);			/* DRAM access */
	upd(a->pmu + CA7_CFG, 1, 1);
	upd(a->pmu + CA7_OPT, 0x8000, 0x8000);
	upd(a->pmu + PAD_RET_ABOX, BIT(28), BIT(28));

	/* Wait for the CPU-gear request the firmware sends when it is up. */
	end = jiffies + msecs_to_jiffies(2000);
	while (!done && time_before(jiffies, end)) {
		if (readl(a->sram + RX_ACK)) {
			u32 id = readl(a->sram + IPC_RX), type = readl(a->sram + IPC_RX + 8);
			u32 p2 = readl(a->sram + IPC_RX + 16);

			writel(0, a->sram + RX_ACK);
			if (id == IPC_SYSTEM && type == ABOX_CHANGE_GEAR && p2 == 0xb00d)
				done = true;
		} else {
			usleep_range(500, 1000);
		}
	}
	if (!done) {
		dev_err(a->dev, "calliope did not boot (CA7 status %#x)\n",
			readl(a->pmu + CA7_STATUS));
		abox_cpu_off(a);
		ret = -ETIMEDOUT;
		goto out;
	}
	/* It then reports its log and dump buffers (~2.3 s); wait until it is quiet. */
	{
		unsigned long quiet = jiffies + msecs_to_jiffies(400);

		end = jiffies + msecs_to_jiffies(5000);
		while (time_before(jiffies, quiet) && time_before(jiffies, end)) {
			if (readl(a->sram + RX_ACK)) {
				writel(0, a->sram + RX_ACK);
				quiet = jiffies + msecs_to_jiffies(400);
			} else {
				usleep_range(1000, 2000);
			}
		}
	}
	a->booted = true;
	schedule_delayed_work(&a->rx_work, msecs_to_jiffies(50));

	{
		u32 w[3] = { IPC_SYSTEM, 0, ABOX_RESUME };

		abox_ipc(a, IPC_SYSTEM, w, 3);
	}
	abox_config_msg(a, 1, 48000, 0);	/* mixer rate */
	abox_config_msg(a, 2, 48000, 0);	/* SIFS1 rate */
	abox_config_msg(a, 3, 48000, 0);	/* SIFS2 rate */
	abox_config_msg(a, 0x10, 16, 2);	/* mixer format */
	dev_info(a->dev, "calliope firmware running\n");
out:
	release_firmware(fd);
	release_firmware(fs);
	return ret;
}

/* ---------------------------------------------------------------- amp */

static int amp_rd(struct a40_abox *a, u8 r)
{
	return i2c_smbus_read_byte_data(a->amp, r);
}

static void amp_wr(struct a40_abox *a, u8 r, u8 v)
{
	i2c_smbus_write_byte_data(a->amp, r, v);
}

static void amp_upd(struct a40_abox *a, u8 r, u8 mask, u8 v)
{
	int old = amp_rd(a, r);

	if (old >= 0)
		amp_wr(a, r, (old & ~mask) | v);
}

static u8 amp_vol_reg(struct a40_abox *a)
{
	return AMP_REG_MIN_DB - a->volume;
}

/* sma1301_reset + sma1301_setup_pll (1.536 MHz BCLK) + sma1301_startup */
static void amp_on(struct a40_abox *a)
{
	static const u8 pll_es0[5] = { 0x07, 0xe0, 0x00, 0x00, 0x03 };
	static const u8 pll_es1[5] = { 0x06, 0xc0, 0x00, 0x00, 0x03 };
	bool es0 = (amp_rd(a, 0xfa) & 0x38) <= 0x20;
	const u8 *pll = es0 ? pll_es0 : pll_es1;
	int i;

	amp_wr(a, 0x00, 0x80);
	amp_wr(a, 0x0a, amp_vol_reg(a));
	amp_wr(a, 0x0e, 0xff);
	amp_wr(a, 0x10, 0x04);
	amp_upd(a, 0x11, 1, 1);
	amp_wr(a, 0x14, 0x12);
	for (i = 0x2c; i <= 0x30; i++)
		amp_upd(a, i, BIT(5), BIT(5));
	amp_wr(a, 0x3b, 0x5a);
	amp_upd(a, 0x3c, BIT(5), BIT(5));
	amp_upd(a, 0x3f, BIT(2) | BIT(3) | (3 << 5), BIT(2) | BIT(3) | (2 << 5));
	amp_wr(a, 0x91, 0x42);
	amp_wr(a, 0x92, 0x80);
	amp_wr(a, 0x94, 0x05);
	if (es0) {
		amp_wr(a, 0x37, 0x38);
		amp_wr(a, 0x95, 0x21);
		amp_wr(a, 0x97, 0xa6);
	} else {
		amp_wr(a, 0x37, 0x00);
		amp_upd(a, 0x3f, 1, 1);
		amp_wr(a, 0x95, 0x29);
		amp_wr(a, 0x97, 0x86);
	}
	amp_wr(a, 0x96, 0xf3);
	amp_upd(a, 0x03, BIT(4), 0);
	amp_upd(a, 0x01, 0xf8, 0x00);		/* I2S slave */
	amp_upd(a, 0xa2, 0x7d, 0x08);		/* PLL from BCLK */
	for (i = 0; i < 5; i++)
		amp_wr(a, 0x8b + i, pll[i]);
	amp_upd(a, 0x8b, BIT(5), BIT(5));
	amp_upd(a, 0x00, 1, 1);			/* power on */
	amp_upd(a, 0x10, 7 << 2, 1 << 2);	/* mono */
	amp_upd(a, 0x0e, 1, a->mute ? 1 : 0);
}

static void amp_off(struct a40_abox *a)
{
	amp_upd(a, 0x0e, 1, 1);
	msleep(55);				/* boost release + mute slope */
	amp_upd(a, 0x10, 7 << 2, 0);
	amp_upd(a, 0x00, 1, 0);
	amp_upd(a, 0x8b, BIT(5), 0);
}

static int amp_match(struct device *dev, const void *data)
{
	struct i2c_adapter *adap = i2c_verify_adapter(dev);

	return adap && adap->dev.parent && adap->dev.parent->of_node &&
	       !strcmp(dev_name(adap->dev.parent), "13860000.i2c");
}

/* ---------------------------------------------------------------- PCM */

static const struct snd_pcm_hardware a40_pcm_hw = {
	.info = SNDRV_PCM_INFO_MMAP | SNDRV_PCM_INFO_MMAP_VALID |
		SNDRV_PCM_INFO_INTERLEAVED | SNDRV_PCM_INFO_BLOCK_TRANSFER,
	.formats = SNDRV_PCM_FMTBIT_S16_LE,
	.rates = SNDRV_PCM_RATE_48000,
	.rate_min = 48000,
	.rate_max = 48000,
	.channels_min = 2,
	.channels_max = 2,
	/* RDMA's status offset wraps at 64 KiB, so keep the ring below that */
	.buffer_bytes_max = 61440,
	.period_bytes_min = 960,
	.period_bytes_max = 30720,
	.periods_min = 2,
	.periods_max = 32,
};

static enum hrtimer_restart a40_timer_fn(struct hrtimer *t)
{
	struct a40_abox *a = container_of(t, struct a40_abox, timer);
	u32 st = readl(a->sfr + RDMA0 + RDMA_STATUS);
	unsigned int off = ((st >> 16) & 0x1fff) << 4, period;

	if (!a->running)
		return HRTIMER_NORESTART;
	period = (off % 0x10000) / a->period_bytes;
	if (period != a->last_period) {
		a->last_period = period;
		snd_pcm_period_elapsed(a->substream);
	}
	hrtimer_forward_now(t, ms_to_ktime(5));
	return HRTIMER_RESTART;
}

static int a40_pcm_open(struct snd_pcm_substream *ss)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);
	int ret;

	mutex_lock(&a->lock);
	ret = abox_boot(a);
	mutex_unlock(&a->lock);
	if (ret)
		return ret;

	ss->runtime->hw = a40_pcm_hw;
	snd_pcm_hw_constraint_integer(ss->runtime, SNDRV_PCM_HW_PARAM_PERIODS);
	snd_pcm_hw_constraint_step(ss->runtime, 0, SNDRV_PCM_HW_PARAM_PERIOD_BYTES, 64);
	a->substream = ss;
	return abox_pcm_msg(a, PCM_OPEN, 0, 0, 0);
}

static int a40_pcm_close(struct snd_pcm_substream *ss)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);

	if (a->booted)
		abox_pcm_msg(a, PCM_CLOSE, 0, 0, 0);
	a->substream = NULL;
	return 0;
}

static int a40_pcm_hw_params(struct snd_pcm_substream *ss, struct snd_pcm_hw_params *p)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);
	struct snd_dma_buffer *buf = &a->pb_dmab;

	buf->dev.type = SNDRV_DMA_TYPE_DEV;
	buf->dev.dev = a->dev;
	buf->area = a->pcm_buf;
	buf->addr = a->pcm_phys;
	buf->bytes = params_buffer_bytes(p);
	snd_pcm_set_runtime_buffer(ss, buf);
	return 0;
}

static int a40_pcm_hw_free(struct snd_pcm_substream *ss)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);

	mutex_lock(&a->lock);
	amp_off(a);
	mutex_unlock(&a->lock);
	if (a->booted)
		abox_pcm_msg(a, PCM_HW_FREE, 0, 0, 0);
	snd_pcm_set_runtime_buffer(ss, NULL);
	return 0;
}

static int a40_pcm_prepare(struct snd_pcm_substream *ss)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);
	int ret;

	a->period_bytes = snd_pcm_lib_period_bytes(ss);
	a->buffer_bytes = snd_pcm_lib_buffer_bytes(ss);

	/* clocks, route and UAIF3 (abox.c dai ops + mixer_paths) */
	upd(a->cmu + 0x1800, 0x1ff, 47);
	upd(a->cmu + 0x1824, 0x1f, 15);		/* BCLK 1.536 MHz */
	upd(a->cmu + 0x1014, 1, 0);
	upd(a->sfr + ROUTE_CTRL0, 0xf << 12, 2 << 12);	/* UAIF SPK3 <- SIFS1 */
	upd(a->sfr + SPUS_CTRL0, 0xf, 1);		/* SPUS0: RDMA in, SIFS1 out, ASRC */
	upd(a->sfr + SPUS_CTRL1, 7 << 16, 0);		/* SIFS1 <- SPUS OUT0 */
	writel(0x0904f000 | BIT(23), a->sfr + UAIF3_CTRL1);	/* I2S S16 2 slots */
	writel(0x01000004, a->sfr + UAIF3_CTRL0);	/* master, output off */

	ret = abox_pcm_msg(a, PCM_SET_BUFFER, IOVA_RDMA_BUF, a->period_bytes,
			   a->buffer_bytes / a->period_bytes);
	if (!ret)
		ret = abox_pcm_msg(a, PCM_HW_PARAMS, 48000, 16, 2);
	if (!ret)
		ret = abox_pcm_msg(a, PCM_PREPARE, 0, 0, 0);
	if (ret)
		return ret;

	/* the amp's PLL locks to the BCLK, which runs from here on */
	mutex_lock(&a->lock);
	amp_on(a);
	mutex_unlock(&a->lock);
	return 0;
}

static int a40_pcm_trigger(struct snd_pcm_substream *ss, int cmd)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);
	int ret;

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
		ret = abox_pcm_msg(a, PCM_TRIGGER, 1, 0, 0);
		if (ret)
			return ret;
		writel(0x80, a->sfr + RDMA0 + RDMA_SBANK);	/* larger values stall */
		upd(a->sfr + UAIF3_CTRL0, 1, 1);		/* speaker output on */
		a->last_period = 0;
		a->running = true;
		hrtimer_start(&a->timer, ms_to_ktime(5), HRTIMER_MODE_REL);
		return 0;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		a->running = false;
		hrtimer_try_to_cancel(&a->timer);
		upd(a->sfr + UAIF3_CTRL0, 1, 0);
		return abox_pcm_msg(a, PCM_TRIGGER, 0, 0, 0);
	}
	return -EINVAL;
}

static snd_pcm_uframes_t a40_pcm_pointer(struct snd_pcm_substream *ss)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);
	u32 st = readl(a->sfr + RDMA0 + RDMA_STATUS);
	unsigned int off = (((st >> 16) & 0x1fff) << 4) % 0x10000;
	unsigned int cnt = (st & 0x1fff) << 4;

	off = off - off % a->period_bytes + min(cnt, a->period_bytes - 4);
	return bytes_to_frames(ss->runtime, off % a->buffer_bytes);
}

static const struct snd_pcm_ops a40_pcm_ops = {
	.open = a40_pcm_open,
	.close = a40_pcm_close,
	.hw_params = a40_pcm_hw_params,
	.hw_free = a40_pcm_hw_free,
	.prepare = a40_pcm_prepare,
	.trigger = a40_pcm_trigger,
	.pointer = a40_pcm_pointer,
};

/* ---------------------------------------------------------------- capture */

/*
 * Main microphone (stock mixer_paths "media-mic"): MIC1 -> COD3035X ADC L/R ->
 * I2S (codec slave) -> UAIF0 -> NSRC0 -> SPUM ASRC1 -> SIFM0 -> WDMA1, the WDMA
 * driven by the firmware (input channel 1) as in Samsung's abox_wdma.c. WDMA0
 * is not on this path: it records from RECP (RSRC/PIFS), see abox.c's DAPM
 * routes; with channel 0 the firmware started WDMA0 and nothing arrived. The
 * position comes from WDMA1's status, polled like playback.
 */
static int abox_cap_msg(struct a40_abox *a, u32 type, u32 p0, u32 p1, u32 p2)
{
	/* ABOX_IPC_MSG: ipcid, task_id, msgtype, channel_id (both = WDMA index) */
	u32 w[7] = { IPC_PCMCAPTURE, CAP_CH, type, CAP_CH, p0, p1, p2 };

	return abox_ipc(a, IPC_PCMCAPTURE, w, ARRAY_SIZE(w));
}

static enum hrtimer_restart a40_cap_timer_fn(struct hrtimer *t)
{
	struct a40_abox *a = container_of(t, struct a40_abox, cap_timer);
	u32 st = readl(a->sfr + WDMA1 + WDMA_STATUS);
	unsigned int off = ((st >> 16) & 0x1fff) << 4, period;

	if (!a->cap_running)
		return HRTIMER_NORESTART;
	period = (off % 0x10000) / a->cap_period_bytes;
	if (period != a->cap_last_period) {
		a->cap_last_period = period;
		snd_pcm_period_elapsed(a->cap_ss);
	}
	hrtimer_forward_now(t, ms_to_ktime(5));
	return HRTIMER_RESTART;
}

static int a40_cap_open(struct snd_pcm_substream *ss)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);
	int ret;

	mutex_lock(&a->lock);
	ret = abox_boot(a);
	mutex_unlock(&a->lock);
	if (ret)
		return ret;

	ss->runtime->hw = a40_pcm_hw;
	snd_pcm_hw_constraint_integer(ss->runtime, SNDRV_PCM_HW_PARAM_PERIODS);
	snd_pcm_hw_constraint_step(ss->runtime, 0, SNDRV_PCM_HW_PARAM_PERIOD_BYTES, 64);
	a->cap_ss = ss;
	return abox_cap_msg(a, PCM_OPEN, 0, 0, 0);
}

static int a40_cap_close(struct snd_pcm_substream *ss)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);

	if (a->booted)
		abox_cap_msg(a, PCM_CLOSE, 0, 0, 0);
	a->cap_ss = NULL;
	return 0;
}

static int a40_cap_hw_params(struct snd_pcm_substream *ss, struct snd_pcm_hw_params *p)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);
	struct snd_dma_buffer *buf = &a->cap_dmab;

	buf->dev.type = SNDRV_DMA_TYPE_DEV;
	buf->dev.dev = a->dev;
	buf->area = a->cap_buf;
	buf->addr = a->cap_phys;
	buf->bytes = params_buffer_bytes(p);
	snd_pcm_set_runtime_buffer(ss, buf);
	return 0;
}

static int a40_cap_hw_free(struct snd_pcm_substream *ss)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);

	mutex_lock(&a->lock);
	mic_power(a, false);
	mutex_unlock(&a->lock);
	if (a->booted)
		abox_cap_msg(a, PCM_HW_FREE, 0, 0, 0);
	snd_pcm_set_runtime_buffer(ss, NULL);
	return 0;
}

static int a40_cap_prepare(struct snd_pcm_substream *ss)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);
	int ret;

	a->cap_period_bytes = snd_pcm_lib_period_bytes(ss);
	a->cap_buffer_bytes = snd_pcm_lib_buffer_bytes(ss);

	/* UAIF0 clock and route (abox.c uaif ops, mixer_paths route-ap-record) */
	upd(a->cmu + 0x1800, 0x1ff, 47);
	upd(a->cmu + 0x181c, 0x1f, 15);			/* BCLK 1.536 MHz */
	upd(a->cmu + 0x100c, 1, 0);
	upd(a->sfr + ROUTE_CTRL1, 0xf, 8);			/* NSRC0 <- UAIF0 */
	upd(a->sfr + SPUM_CTRL0, BIT(7) | BIT(4), BIT(4));	/* SIFM0 -> WDMA1, ASRC1 on */
	writel(0x0904f000 | BIT(23), a->sfr + UAIF0_CTRL1);	/* I2S S16 2 slots */
	writel(0x01000004, a->sfr + UAIF0_CTRL0);	/* master, mic input off */

	mutex_lock(&a->lock);
	ret = mic_power(a, true);
	mutex_unlock(&a->lock);
	if (ret)
		return ret;

	abox_config_msg(a, SET_INMUX1_SAMPLE_RATE, 48000, 0);
	abox_config_msg(a, SET_INMUX1_FORMAT, 16, 2);
	ret = abox_cap_msg(a, PCM_SET_BUFFER, IOVA_WDMA_BUF, a->cap_period_bytes,
			   a->cap_buffer_bytes / a->cap_period_bytes);
	if (!ret)
		ret = abox_cap_msg(a, PCM_HW_PARAMS, 48000, 16, 2);
	if (!ret)
		ret = abox_cap_msg(a, PCM_PREPARE, 0, 0, 0);
	return ret;
}

static int a40_cap_trigger(struct snd_pcm_substream *ss, int cmd)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);
	int ret;

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
		upd(a->sfr + UAIF0_CTRL0, BIT(1), BIT(1));	/* mic input on */
		ret = abox_cap_msg(a, PCM_TRIGGER, 1, 0, 0);
		if (ret)
			return ret;
		writel(0x80, a->sfr + WDMA1 + WDMA_SBANK);
		a->cap_last_period = 0;
		a->cap_running = true;
		hrtimer_start(&a->cap_timer, ms_to_ktime(5), HRTIMER_MODE_REL);
		return 0;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		a->cap_running = false;
		hrtimer_try_to_cancel(&a->cap_timer);
		upd(a->sfr + UAIF0_CTRL0, BIT(1), 0);
		return abox_cap_msg(a, PCM_TRIGGER, 0, 0, 0);
	}
	return -EINVAL;
}

static snd_pcm_uframes_t a40_cap_pointer(struct snd_pcm_substream *ss)
{
	struct a40_abox *a = snd_pcm_substream_chip(ss);
	u32 st = readl(a->sfr + WDMA1 + WDMA_STATUS);
	unsigned int off = (((st >> 16) & 0x1fff) << 4) % 0x10000;

	off -= off % a->cap_period_bytes;
	return bytes_to_frames(ss->runtime, off % a->cap_buffer_bytes);
}

static const struct snd_pcm_ops a40_cap_ops = {
	.open = a40_cap_open,
	.close = a40_cap_close,
	.hw_params = a40_cap_hw_params,
	.hw_free = a40_cap_hw_free,
	.prepare = a40_cap_prepare,
	.trigger = a40_cap_trigger,
	.pointer = a40_cap_pointer,
};

/* ---------------------------------------------------------------- mixer */

static const DECLARE_TLV_DB_SCALE(a40_vol_tlv, -6000, 50, 0);

static int a40_vol_info(struct snd_kcontrol *k, struct snd_ctl_elem_info *u)
{
	u->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	u->count = 1;
	u->value.integer.min = 0;
	u->value.integer.max = AMP_STEPS;
	return 0;
}

static int a40_vol_get(struct snd_kcontrol *k, struct snd_ctl_elem_value *u)
{
	struct a40_abox *a = snd_kcontrol_chip(k);

	u->value.integer.value[0] = a->volume;
	return 0;
}

static int a40_vol_put(struct snd_kcontrol *k, struct snd_ctl_elem_value *u)
{
	struct a40_abox *a = snd_kcontrol_chip(k);
	int v = clamp_t(long, u->value.integer.value[0], 0, AMP_STEPS);

	if (v == a->volume)
		return 0;
	mutex_lock(&a->lock);
	a->volume = v;
	if (amp_rd(a, 0x00) & 1)
		amp_wr(a, 0x0a, amp_vol_reg(a));
	mutex_unlock(&a->lock);
	return 1;
}

static int a40_sw_get(struct snd_kcontrol *k, struct snd_ctl_elem_value *u)
{
	struct a40_abox *a = snd_kcontrol_chip(k);

	u->value.integer.value[0] = !a->mute;
	return 0;
}

static int a40_sw_put(struct snd_kcontrol *k, struct snd_ctl_elem_value *u)
{
	struct a40_abox *a = snd_kcontrol_chip(k);
	bool mute = !u->value.integer.value[0];

	if (mute == a->mute)
		return 0;
	mutex_lock(&a->lock);
	a->mute = mute;
	if (amp_rd(a, 0x00) & 1)
		amp_upd(a, 0x0e, 1, mute ? 1 : 0);
	mutex_unlock(&a->lock);
	return 1;
}

static const struct snd_kcontrol_new a40_controls[] = {
	{
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.name = "Speaker Playback Volume",
		.access = SNDRV_CTL_ELEM_ACCESS_READWRITE | SNDRV_CTL_ELEM_ACCESS_TLV_READ,
		.info = a40_vol_info, .get = a40_vol_get, .put = a40_vol_put,
		.tlv.p = a40_vol_tlv,
	},
	{
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.name = "Speaker Playback Switch",
		.info = snd_ctl_boolean_mono_info, .get = a40_sw_get, .put = a40_sw_put,
	},
};

/* ---------------------------------------------------------------- probe */

static void map_sect(u32 *pt, unsigned long iova, phys_addr_t pa)
{
	pt[iova >> 20] = (u32)(pa >> 4) | 2;
}

static void a40_free_blocks(struct a40_abox *a)
{
	int i;

	for (i = 0; i < EXTRA_BLOCKS; i++) {
		if (!a->blk[i])
			continue;
		dma_unmap_page(a->dev, a->blk_phys[i], SZ_1M, DMA_BIDIRECTIONAL);
		__free_pages(a->blk[i], get_order(SZ_1M));
	}
}

static void __iomem *map(struct device *dev, phys_addr_t pa, size_t sz)
{
	return devm_ioremap(dev, pa, sz);
}

/* calliope's log buffer: IOVA 0x80b00000 = firmware block 7 (debugging aid) */
static ssize_t fwlog_read(struct file *f, struct kobject *k, const struct bin_attribute *attr,
			  char *buf, loff_t off, size_t count)
{
	struct a40_abox *a = dev_get_drvdata(kobj_to_dev(k));

	if (off >= SZ_1M)
		return 0;
	count = min_t(size_t, count, SZ_1M - off);
	dma_sync_single_for_cpu(a->dev, a->blk_phys[7] + off, count, DMA_BIDIRECTIONAL);
	memcpy(buf, page_address(a->blk[7]) + off, count);
	return count;
}
static const BIN_ATTR_ADMIN_RO(fwlog, SZ_1M);

static int a40_abox_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct i2c_adapter *adap;
	struct a40_abox *a;
	struct snd_pcm *pcm;
	struct device *ad;
	int i, ret;

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	a = devm_kzalloc(dev, sizeof(*a), GFP_KERNEL);
	if (!a)
		return -ENOMEM;
	a->dev = dev;
	a->volume = AMP_DEFAULT;
	mutex_init(&a->lock);
	spin_lock_init(&a->ipc_lock);
	INIT_DELAYED_WORK(&a->rx_work, abox_rx_work);
	hrtimer_setup(&a->timer, a40_timer_fn, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	hrtimer_setup(&a->cap_timer, a40_cap_timer_fn, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	platform_set_drvdata(pdev, a);

	ad = bus_find_device(&i2c_bus_type, NULL, NULL, amp_match);
	if (!ad)
		return dev_err_probe(dev, -EPROBE_DEFER, "speaker amp I2C bus not ready\n");
	adap = to_i2c_adapter(ad);
	a->amp = i2c_new_dummy_device(adap, AMP_ADDR);
	put_device(ad);
	if (IS_ERR(a->amp))
		return PTR_ERR(a->amp);

	a->sfr = map(dev, ABOX_SFR, 0x3000);
	a->sram = map(dev, ABOX_SRAM, ABOX_SRAM_SIZE);
	a->mmu = map(dev, ABOX_MMU, 0x2000);
	a->gicd = map(dev, ABOX_GICD, 0x1000);
	a->gicc = map(dev, ABOX_GICC, 0x1000);
	a->cmu = map(dev, CMU_DISPAUD, 0x8000);
	a->pmu = map(dev, PMU_BASE, 0x4000);
	a->dram = devm_memremap(dev, RESERVE_PHYS, RESERVE_SIZE, MEMREMAP_WC);
	a->acpm = map(dev, ACPM_SRAM, ACPM_SRAM_SIZE);
	a->mbox = map(dev, ACPM_MBOX, 0x1000);
	a->pinaud = map(dev, PINCTRL_AUD, 0x1000);
	if (!a->sfr || !a->sram || !a->mmu || !a->gicd || !a->gicc || !a->cmu ||
	    !a->pmu || IS_ERR(a->dram) || !a->acpm || !a->mbox || !a->pinaud) {
		ret = -ENOMEM;
		goto err_amp;
	}

	a->pt = dmam_alloc_coherent(dev, PT_SIZE, &a->pt_phys, GFP_KERNEL);
	a->pcm_buf = dmam_alloc_coherent(dev, PCM_SIZE, &a->pcm_phys, GFP_KERNEL);
	a->cap_buf = dmam_alloc_coherent(dev, PCM_SIZE, &a->cap_phys, GFP_KERNEL);
	if (!a->pt || !a->pcm_buf || !a->cap_buf || (a->pt_phys & (PT_SIZE - 1)) ||
	    (a->pcm_phys & (SZ_1M - 1)) || (a->cap_phys & (SZ_1M - 1))) {
		ret = -ENOMEM;
		goto err_amp;
	}
	memset(a->pt, 0, PT_SIZE);
	memset(a->pcm_buf, 0, PCM_SIZE);
	memset(a->cap_buf, 0, PCM_SIZE);

	/* ACPM channel 2 queue layout (APM SRAM channel table, stride 0x48) */
	{
		void __iomem *c = a->acpm + ACPM_CHTAB + 0x48 * ACPM_CHAN;

		a->q_rr = readl(c + 16);
		a->q_rf = readl(c + 20);
		a->q_rb = readl(c + 24);
		a->q_tr = readl(c + 40);
		a->q_tf = readl(c + 44);
		a->q_tb = readl(c + 48);
		a->q_len = readl(c + 52);
		a->q_elem = readl(c + 56);
		if (a->q_len < 2 || a->q_len > 16 || a->q_elem != 16 ||
		    a->q_rb >= ACPM_SRAM_SIZE || a->q_tb >= ACPM_SRAM_SIZE) {
			dev_err(dev, "unexpected ACPM channel %d layout\n", ACPM_CHAN);
			ret = -ENODEV;
			goto err_amp;
		}
	}

	for (i = 0; i < EXTRA_BLOCKS; i++) {
		a->blk[i] = alloc_pages(GFP_KERNEL | GFP_DMA32 | __GFP_ZERO, get_order(SZ_1M));
		if (!a->blk[i]) {
			ret = -ENOMEM;
			goto err_blocks;
		}
		a->blk_phys[i] = dma_map_page(dev, a->blk[i], 0, SZ_1M, DMA_BIDIRECTIONAL);
		if (dma_mapping_error(dev, a->blk_phys[i])) {
			__free_pages(a->blk[i], get_order(SZ_1M));
			a->blk[i] = NULL;
			ret = -ENOMEM;
			goto err_blocks;
		}
	}
	for (i = 0; i < RESERVE_SIZE / SZ_1M; i++)
		map_sect(a->pt, IOVA_DRAM_FW + i * SZ_1M, RESERVE_PHYS + i * SZ_1M);
	for (i = 0; i < 8; i++)
		map_sect(a->pt, IOVA_DRAM_FW + RESERVE_SIZE + i * SZ_1M, a->blk_phys[i]);
	map_sect(a->pt, 0xa0600000, a->blk_phys[8]);	/* VSS probe: no modem */
	map_sect(a->pt, IOVA_RDMA_BUF, a->pcm_phys);
	map_sect(a->pt, IOVA_WDMA_BUF, a->cap_phys);
	map_sect(a->pt, 0x11c00000, 0x11c00000);
	map_sect(a->pt, 0x12000000, 0x12000000);

	/* A CPU left running by an earlier module or script uses old memory. */
	abox_cpu_off(a);

	ret = snd_card_new(dev, SNDRV_DEFAULT_IDX1, "A40", THIS_MODULE, 0, &a->card);
	if (ret)
		goto err_blocks;
	strscpy(a->card->driver, "a40-abox", sizeof(a->card->driver));
	strscpy(a->card->shortname, "Galaxy A40", sizeof(a->card->shortname));
	strscpy(a->card->longname, "Galaxy A40 speaker and main mic (ABOX + SMA1301 + COD3035X)",
		sizeof(a->card->longname));
	ret = snd_pcm_new(a->card, "A40", 0, 1, mic ? 1 : 0, &pcm);
	if (ret)
		goto err_card;
	pcm->private_data = a;
	strscpy(pcm->name, "Speaker and main mic", sizeof(pcm->name));
	snd_pcm_set_ops(pcm, SNDRV_PCM_STREAM_PLAYBACK, &a40_pcm_ops);
	if (mic)
		snd_pcm_set_ops(pcm, SNDRV_PCM_STREAM_CAPTURE, &a40_cap_ops);
	for (i = 0; i < ARRAY_SIZE(a40_controls); i++) {
		ret = snd_ctl_add(a->card, snd_ctl_new1(&a40_controls[i], a));
		if (ret)
			goto err_card;
	}
	ret = snd_card_register(a->card);
	if (ret)
		goto err_card;
	if (device_create_bin_file(dev, &bin_attr_fwlog))
		dev_warn(dev, "no fwlog file\n");
	dev_info(dev, "sound card registered (speaker, max %d dB; main mic)\n",
		 -60 + (AMP_STEPS / 2));
	return 0;

err_card:
	snd_card_free(a->card);
err_blocks:
	a40_free_blocks(a);
err_amp:
	i2c_unregister_device(a->amp);
	return ret;
}

static void a40_abox_remove(struct platform_device *pdev)
{
	struct a40_abox *a = platform_get_drvdata(pdev);

	device_remove_bin_file(&pdev->dev, &bin_attr_fwlog);
	snd_card_free(a->card);
	mutex_lock(&a->lock);
	amp_off(a);
	mic_power(a, false);
	mutex_unlock(&a->lock);
	abox_cpu_off(a);
	a40_free_blocks(a);
	i2c_unregister_device(a->amp);
}

static int a40_abox_suspend(struct device *dev)
{
	struct a40_abox *a = dev_get_drvdata(dev);

	snd_power_change_state(a->card, SNDRV_CTL_POWER_D3hot);
	mutex_lock(&a->lock);
	if (a->booted)
		abox_cpu_off(a);	/* DISPAUD may lose power; boot again on next use */
	a->codec_ready = false;	/* re-run the codec init after resume */
	mutex_unlock(&a->lock);
	return 0;
}

static int a40_abox_resume(struct device *dev)
{
	struct a40_abox *a = dev_get_drvdata(dev);

	snd_power_change_state(a->card, SNDRV_CTL_POWER_D0);
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(a40_abox_pm, a40_abox_suspend, a40_abox_resume);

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
		.pm = pm_sleep_ptr(&a40_abox_pm),
	},
};
module_platform_driver(a40_abox_driver);

MODULE_FIRMWARE("abox/calliope_sram.bin");
MODULE_FIRMWARE("abox/calliope_dram.bin");
MODULE_DESCRIPTION("Galaxy A40 speaker sound card (ABOX + calliope + SMA1301)");
MODULE_LICENSE("GPL");
