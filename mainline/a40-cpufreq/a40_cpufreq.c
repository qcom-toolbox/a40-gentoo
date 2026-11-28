// SPDX-License-Identifier: GPL-2.0
/*
 * Galaxy A40 (Exynos 7904) CPU frequency scaling through the APM's ACPM firmware.
 *
 * The CPU clocks and voltages belong to the ACPM firmware on the APM core.
 * Linux asks for a frequency over the ACPM IPC queues in APM SRAM (0x02052000)
 * and rings the AP->APM mailbox (0x11c40000):
 *  - the channel table names queues from the APM side: the AP writes to the
 *    "rx" queue and reads replies from the "tx" queue;
 *  - the FVP plugin (plugin 3) owns channels 0/1 and forwards CPU requests to
 *    the DVFS plugin; it is loaded by the bootloader but must be attached with
 *    a framework command on channel 4 first;
 *  - request: { domain | seq << 16, kHz, 0 (set), 0 }, reply low 16 bits = ret.
 *  - domain 3 = Cortex-A53 cpu0-5, domain 2 = Cortex-A73 cpu6-7.
 * The voltage for each step comes from the firmware's own table.
 */
#include <linux/cpufreq.h>
#include <linux/cpumask.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/mutex.h>

#define SRAM_BASE	0x02052000
#define SRAM_SIZE	0x1b000
#define MBOX_BASE	0x11c40000
#define MBOX_SIZE	0x1000

#define INTGR0		0x08
#define INTCR1		0x20

#define INITDATA	0x4b80
#define CH_TABLE	0x216c
#define CH_STRIDE	0x48
#define PLUGINS		0x2540
#define PLUGIN_STRIDE	0x2c
#define PLUGIN_ATTACHED	0x1c
#define FVP_PLUGIN	3

#define CH_FVP		0
#define CH_FRAMEWORK	4

#define CMD_ATTACH(id)	(BIT(25) | ((id) << 26))

static unsigned int max_a53 = 1690000;
module_param(max_a53, uint, 0444);
MODULE_PARM_DESC(max_a53, "Highest Cortex-A53 frequency in kHz (stock 1690000)");
static unsigned int max_a73 = 2184000;
module_param(max_a73, uint, 0444);
MODULE_PARM_DESC(max_a73, "Highest Cortex-A73 frequency in kHz (stock 2184000)");

struct acpm_q {
	u32 rear, front, base;
};

struct acpm_chan {
	struct acpm_q tx;	/* AP -> APM */
	struct acpm_q rx;	/* APM -> AP */
	u32 len, elem, id;
};

static void __iomem *sram;
static void __iomem *mbox;
static DEFINE_MUTEX(ipc_lock);
static u32 seq;

static void chan_get(unsigned int ch, struct acpm_chan *c)
{
	void __iomem *e = sram + CH_TABLE + ch * CH_STRIDE;

	c->id = readl(e);
	c->tx.rear = readl(e + 0x10);
	c->tx.front = readl(e + 0x14);
	c->tx.base = readl(e + 0x18);
	c->rx.rear = readl(e + 0x28);
	c->rx.front = readl(e + 0x2c);
	c->rx.base = readl(e + 0x30);
	c->len = readl(e + 0x34);
	c->elem = readl(e + 0x38);
}

/* Send one 4-word command and wait for its reply; returns the reply's ret. */
static int acpm_xfer(unsigned int ch, u32 *cmd)
{
	struct acpm_chan c;
	u32 front, next, rear, s, val;
	int i, ret;

	chan_get(ch, &c);
	if (!c.len || c.len > 16 || c.elem != 16)
		return -EINVAL;

	mutex_lock(&ipc_lock);
	s = seq = seq % 63 + 1;
	cmd[0] = (cmd[0] & ~GENMASK(21, 16)) | (s << 16);

	front = readl(sram + c.tx.front);
	next = (front + 1) % c.len;
	ret = readl_poll_timeout(sram + c.tx.rear, val, val != next, 10, 20000);
	if (ret)
		goto out;

	for (i = 0; i < 4; i++)
		writel(cmd[i], sram + c.tx.base + c.elem * front + 4 * i);
	writel(next, sram + c.tx.front);
	writel(BIT(c.id) << 16, mbox + INTGR0);

	ret = readl_poll_timeout(sram + c.rx.front, val,
				 val != readl(sram + c.rx.rear), 5, 20000);
	if (ret)
		goto out;

	/* Drain the reply queue, keeping the reply that carries our sequence. */
	ret = -EIO;
	rear = readl(sram + c.rx.rear);
	while (rear != readl(sram + c.rx.front)) {
		u32 w0 = readl(sram + c.rx.base + c.elem * rear);

		if (((w0 >> 16) & 0x3f) == s) {
			for (i = 0; i < 4; i++)
				cmd[i] = readl(sram + c.rx.base + c.elem * rear + 4 * i);
			ret = (s16)(w0 & 0xffff);
		}
		rear = (rear + 1) % c.len;
	}
	writel(rear, sram + c.rx.rear);
	writel(BIT(c.id), mbox + INTCR1);
out:
	mutex_unlock(&ipc_lock);
	return ret;
}

static int fvp_attach(void)
{
	u32 cmd[4] = { CMD_ATTACH(FVP_PLUGIN), 0, 0, 0 };
	void __iomem *p = sram + PLUGINS + FVP_PLUGIN * PLUGIN_STRIDE;
	int ret;

	if (readl(p + PLUGIN_ATTACHED))
		return 0;
	ret = acpm_xfer(CH_FRAMEWORK, cmd);
	if (ret)
		return ret;
	return readl(p + PLUGIN_ATTACHED) ? 0 : -ENODEV;
}

static int fvp_set_rate(unsigned int domain, unsigned int khz)
{
	u32 cmd[4] = { domain, khz, 0, 0 };

	return acpm_xfer(CH_FVP, cmd);
}

/* Steps from the firmware's frequency/voltage table, up to the stock limits. */
static const unsigned int a53_khz[] = {
	208000, 343000, 449000, 546000, 676000, 757000, 839000, 902000,
	1014000, 1144000, 1248000, 1352000, 1482000, 1586000, 1690000,
};
static const unsigned int a73_khz[] = {
	208000, 312000, 520000, 728000, 936000, 1144000, 1352000,
	1560000, 1664000, 1768000, 1872000, 1976000, 2080000, 2184000,
};

struct cluster {
	unsigned int domain, first, last, max, boot;
	const unsigned int *khz;
	unsigned int n;
	struct cpufreq_frequency_table *table;
	unsigned int cur;
};

static struct cluster clusters[] = {
	{ .domain = 3, .first = 0, .last = 5, .boot = 1014000,
	  .khz = a53_khz, .n = ARRAY_SIZE(a53_khz) },
	{ .domain = 2, .first = 6, .last = 7, .boot = 1352000,
	  .khz = a73_khz, .n = ARRAY_SIZE(a73_khz) },
};

static struct cluster *cluster_of(unsigned int cpu)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(clusters); i++)
		if (cpu >= clusters[i].first && cpu <= clusters[i].last)
			return &clusters[i];
	return NULL;
}

static int a40_cpufreq_init(struct cpufreq_policy *policy)
{
	struct cluster *cl = cluster_of(policy->cpu);
	unsigned int cpu;

	if (!cl)
		return -ENODEV;
	for (cpu = cl->first; cpu <= cl->last; cpu++)
		cpumask_set_cpu(cpu, policy->cpus);
	policy->freq_table = cl->table;
	policy->cpuinfo.transition_latency = 300 * NSEC_PER_USEC;
	policy->cur = cl->cur;
	policy->driver_data = cl;
	return 0;
}

static int a40_cpufreq_target(struct cpufreq_policy *policy, unsigned int index)
{
	struct cluster *cl = policy->driver_data;
	unsigned int khz = cl->table[index].frequency;
	int ret;

	ret = fvp_set_rate(cl->domain, khz);
	if (ret) {
		pr_warn_ratelimited("a40-cpufreq: domain %u -> %u kHz failed: %d\n",
				    cl->domain, khz, ret);
		return -EIO;
	}
	cl->cur = khz;
	return 0;
}

static unsigned int a40_cpufreq_get(unsigned int cpu)
{
	struct cluster *cl = cluster_of(cpu);

	return cl ? cl->cur : 0;
}

static struct cpufreq_driver a40_cpufreq_driver = {
	.name		= "a40-acpm",
	.flags		= CPUFREQ_NEED_INITIAL_FREQ_CHECK,
	.init		= a40_cpufreq_init,
	.verify		= cpufreq_generic_frequency_table_verify,
	.target_index	= a40_cpufreq_target,
	.get		= a40_cpufreq_get,
};

static int __init a40_cpufreq_module_init(void)
{
	int i, j, n, ret;

	clusters[0].max = max_a53;
	clusters[1].max = max_a73;

	sram = ioremap(SRAM_BASE, SRAM_SIZE);
	mbox = ioremap(MBOX_BASE, MBOX_SIZE);
	if (!sram || !mbox) {
		ret = -ENOMEM;
		goto err_map;
	}

	if (readl(sram + INITDATA) != PLUGINS ||
	    readl(sram + INITDATA + 8) != CH_TABLE) {
		pr_err("a40-cpufreq: unexpected ACPM layout\n");
		ret = -ENODEV;
		goto err_map;
	}

	ret = fvp_attach();
	if (ret) {
		pr_err("a40-cpufreq: FVP plugin attach failed: %d\n", ret);
		goto err_map;
	}

	for (i = 0; i < ARRAY_SIZE(clusters); i++) {
		struct cluster *cl = &clusters[i];

		cl->table = kcalloc(cl->n + 1, sizeof(*cl->table), GFP_KERNEL);
		if (!cl->table) {
			ret = -ENOMEM;
			goto err_tables;
		}
		for (j = 0, n = 0; j < cl->n; j++)
			if (cl->khz[j] <= cl->max)
				cl->table[n++].frequency = cl->khz[j];
		cl->table[n].frequency = CPUFREQ_TABLE_END;

		/* Put the cluster in a known state; the firmware has no "get". */
		ret = fvp_set_rate(cl->domain, cl->boot);
		if (ret) {
			pr_err("a40-cpufreq: domain %u set failed: %d\n", cl->domain, ret);
			ret = -EIO;
			goto err_tables;
		}
		cl->cur = cl->boot;
	}

	ret = cpufreq_register_driver(&a40_cpufreq_driver);
	if (ret)
		goto err_tables;
	pr_info("a40-cpufreq: A53 up to %u kHz, A73 up to %u kHz\n", max_a53, max_a73);
	return 0;

err_tables:
	for (i = 0; i < ARRAY_SIZE(clusters); i++)
		kfree(clusters[i].table);
err_map:
	if (mbox)
		iounmap(mbox);
	if (sram)
		iounmap(sram);
	return ret;
}

static void __exit a40_cpufreq_module_exit(void)
{
	int i;

	cpufreq_unregister_driver(&a40_cpufreq_driver);
	for (i = 0; i < ARRAY_SIZE(clusters); i++) {
		fvp_set_rate(clusters[i].domain, clusters[i].boot);
		kfree(clusters[i].table);
	}
	iounmap(mbox);
	iounmap(sram);
}

module_init(a40_cpufreq_module_init);
module_exit(a40_cpufreq_module_exit);
MODULE_DESCRIPTION("Galaxy A40 CPU frequency scaling through ACPM");
MODULE_LICENSE("GPL");
