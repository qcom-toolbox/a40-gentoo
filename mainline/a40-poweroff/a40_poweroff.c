// SPDX-License-Identifier: GPL-2.0
/*
 * a40_poweroff: power-off handler for the Galaxy A40 (Exynos 7904) on
 * mainline Linux.
 *
 * The running 7.4 kernel has CONFIG_POWER_RESET_SYSCON_POWEROFF=y, but its
 * DTB predates the syscon-poweroff node under &pmu_system_controller. This
 * out-of-tree module registers a SYS_OFF_MODE_POWER_OFF handler directly so
 * poweroff works without reflashing boot.img.
 *
 * Exynos 7885/7904 powers down by clearing PS_HOLD data bit 8 in
 * PMU_PS_HOLD_CONTROL (0x11c8330c: 0x5300 -> 0x5200), matching Samsung's
 * sec_reboot.c and mainline exynos-syscon-restart.dtsi. The S2MPU08 PMIC
 * sees PS_HOLD go low and sequences all SoC rails off (WTSR_EN and SMPL_EN
 * in S2MPU08 RTC reg 0x01 are already 0 under S-Boot).
 */
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/irqflags.h>
#include <linux/module.h>
#include <linux/notifier.h>
#include <linux/reboot.h>

#define PMU_PS_HOLD_PAGE	0x11c83000
#define PMU_PS_HOLD_OFF		0x30c		/* PMU + 0x330c: PS_HOLD_CONTROL */
#define PS_HOLD_DATA_BIT	BIT(8)

#define GPA1_BASE		0x11cb0000	/* pinctrl_alive */
#define GPA1_DAT_OFF		0x64		/* gpa1-7: Power key, active-low */
#define POWER_KEY_BIT		BIT(7)

static void __iomem *pmu;
static void __iomem *gpa1;
static struct sys_off_handler *poweroff_handler;

static int a40_power_off(struct sys_off_data *data)
{
	int waited = 0;
	u32 val, next;

	/*
	 * Wait for the power button to be released before dropping PS_HOLD,
	 * like Samsung's sec_power_off(); otherwise S2MPU08 sees PWRON still
	 * asserted and powers back on.
	 */
	while (!(readl(gpa1 + GPA1_DAT_OFF) & POWER_KEY_BIT) && waited < 5000) {
		if (!waited)
			pr_emerg("a40_poweroff: waiting for power key release\n");
		mdelay(50);
		waited += 50;
	}

	local_irq_disable();

	val = readl(pmu + PMU_PS_HOLD_OFF);
	next = val & ~PS_HOLD_DATA_BIT;
	pr_emerg("a40_poweroff: pulling PS_HOLD low (%#x -> %#x)\n", val, next);
	writel(next, pmu + PMU_PS_HOLD_OFF);
	(void)readl(pmu + PMU_PS_HOLD_OFF);

	mdelay(1000);

	pr_emerg("a40_poweroff: PS_HOLD low (%#x) did not power off\n",
		 readl(pmu + PMU_PS_HOLD_OFF));
	return NOTIFY_DONE;
}

static int __init a40_poweroff_init(void)
{
	pmu = ioremap(PMU_PS_HOLD_PAGE, 0x1000);
	if (!pmu)
		return -ENOMEM;

	gpa1 = ioremap(GPA1_BASE, 0x100);
	if (!gpa1) {
		iounmap(pmu);
		return -ENOMEM;
	}

	poweroff_handler = register_sys_off_handler(SYS_OFF_MODE_POWER_OFF,
						    SYS_OFF_PRIO_DEFAULT + 1,
						    a40_power_off, NULL);
	if (IS_ERR(poweroff_handler)) {
		int ret = PTR_ERR(poweroff_handler);

		iounmap(gpa1);
		iounmap(pmu);
		return ret;
	}

	pr_info("a40_poweroff: registered PS_HOLD power-off handler (PS_HOLD_CONTROL=%#x)\n",
		readl(pmu + PMU_PS_HOLD_OFF));
	return 0;
}

static void __exit a40_poweroff_exit(void)
{
	unregister_sys_off_handler(poweroff_handler);
	iounmap(gpa1);
	iounmap(pmu);
}

module_init(a40_poweroff_init);
module_exit(a40_poweroff_exit);
MODULE_DESCRIPTION("Galaxy A40 (Exynos 7904) PS_HOLD power-off handler");
MODULE_LICENSE("GPL");
