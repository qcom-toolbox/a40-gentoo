// SPDX-License-Identifier: GPL-2.0
/*
 * a40_tmu: CPU and GPU temperature for the Galaxy A40 (Exynos 7904) on
 * mainline Linux, with CPU throttling.
 *
 * The Exynos 7885 TMU blocks (stock DT: BIG/LITTLE at 0x10070000, G3D at
 * 0x10074000, probe 0 each) are already set up and running when Linux starts
 * (S-Boot/APM), so this only reads them, as Samsung's exynos_tmu.c does for
 * SOC_ARCH_EXYNOS7885 (exynos8895_tmu_read):
 *   CURRENT_TEMP1_0 (0x40) bits 8:0 = temperature code of probe 0
 *   TRIMINFO (0x00): bit 23 calibration type, bits 8:0 temp_error1 (25 C
 *   point), bits 17:9 temp_error2 (85 C point); one-point trimming:
 *   T = code - temp_error1 + 25.
 *
 * Thermal zones (no DT needed, so the module works on the running kernel):
 *   cpu-thermal: passive trips at 76 C and 86 C (stock BIG zone starts
 *     stepping at 76 C), bound to cpufreq cooling on both clusters; critical
 *     at 110 C (stock "hot" is 115 C) = orderly shutdown
 *   gpu-thermal: monitoring and a 110 C critical trip
 * Both get hwmon entries (cpu_thermal, gpu_thermal).
 */
#include <linux/cpu_cooling.h>
#include <linux/cpufreq.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/thermal.h>

#define TMU_CPU_BASE	0x10070000
#define TMU_GPU_BASE	0x10074000
#define TMU_TRIMINFO	0x00
#define TMU_CURRENT	0x40
#define TEMP_MASK	0x1ff
#define FIRST_TRIM	25
#define SECOND_TRIM	85
#define EFUSE_FALLBACK	0x13a		/* stock samsung,tmu_efuse_value */

struct a40_tmu {
	const char *name;
	phys_addr_t base;
	void __iomem *regs;
	int cal_two_point, err1, err2;
	struct thermal_zone_device *tz;
};

static struct a40_tmu tmus[] = {
	{ .name = "cpu-thermal", .base = TMU_CPU_BASE },
	{ .name = "gpu-thermal", .base = TMU_GPU_BASE },
};

static struct thermal_cooling_device *cpu_cdev[2];
static struct cpufreq_policy *cpu_policy[2];

static const struct thermal_trip cpu_trips[] = {
	{ .temperature = 76000, .hysteresis = 5000, .type = THERMAL_TRIP_PASSIVE },
	{ .temperature = 86000, .hysteresis = 5000, .type = THERMAL_TRIP_PASSIVE },
	{ .temperature = 110000, .hysteresis = 0, .type = THERMAL_TRIP_CRITICAL },
};

static const struct thermal_trip gpu_trips[] = {
	{ .temperature = 110000, .hysteresis = 0, .type = THERMAL_TRIP_CRITICAL },
};

static int a40_tmu_get_temp(struct thermal_zone_device *tz, int *temp)
{
	struct a40_tmu *t = thermal_zone_device_priv(tz);
	int code = readl(t->regs + TMU_CURRENT) & TEMP_MASK, c;

	if (t->cal_two_point && t->err2 > t->err1)
		c = (code - t->err1) * (SECOND_TRIM - FIRST_TRIM) / (t->err2 - t->err1) + FIRST_TRIM;
	else
		c = code - t->err1 + FIRST_TRIM;
	*temp = clamp(c, -40, 125) * 1000;
	return 0;
}

static bool a40_tmu_should_bind(struct thermal_zone_device *tz, const struct thermal_trip *trip,
				struct thermal_cooling_device *cdev, struct cooling_spec *spec)
{
	int i;

	if (trip->type != THERMAL_TRIP_PASSIVE)
		return false;
	for (i = 0; i < ARRAY_SIZE(cpu_cdev); i++)
		if (cdev == cpu_cdev[i])
			return true;
	return false;
}

static const struct thermal_zone_device_ops cpu_ops = {
	.get_temp = a40_tmu_get_temp,
	.should_bind = a40_tmu_should_bind,
};

static const struct thermal_zone_device_ops gpu_ops = {
	.get_temp = a40_tmu_get_temp,
};

static const struct thermal_zone_params tzp = {
	.governor_name = "step_wise",
};

static void a40_tmu_cleanup(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(tmus); i++) {
		if (!IS_ERR_OR_NULL(tmus[i].tz))
			thermal_zone_device_unregister(tmus[i].tz);
		tmus[i].tz = NULL;
		if (tmus[i].regs)
			iounmap(tmus[i].regs);
		tmus[i].regs = NULL;
	}
	for (i = 0; i < ARRAY_SIZE(cpu_cdev); i++) {
		if (!IS_ERR_OR_NULL(cpu_cdev[i]))
			cpufreq_cooling_unregister(cpu_cdev[i]);
		cpu_cdev[i] = NULL;
		if (cpu_policy[i])
			cpufreq_cpu_put(cpu_policy[i]);
		cpu_policy[i] = NULL;
	}
}

static int __init a40_tmu_init(void)
{
	static const int first_cpu[] = { 0, 6 };	/* LITTLE policy0, big policy6 */
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(tmus); i++) {
		struct a40_tmu *t = &tmus[i];
		u32 trim;

		t->regs = ioremap(t->base, 0x400);
		if (!t->regs) {
			ret = -ENOMEM;
			goto err;
		}
		trim = readl(t->regs + TMU_TRIMINFO);
		t->cal_two_point = (trim >> 23) & 1;
		t->err1 = trim & TEMP_MASK;
		t->err2 = (trim >> 9) & TEMP_MASK;
		if (!t->err1)
			t->err1 = EFUSE_FALLBACK & TEMP_MASK;
		pr_info("a40_tmu: %s TRIMINFO %#010x (%s-point, err1 %d err2 %d)\n", t->name, trim,
			t->cal_two_point ? "two" : "one", t->err1, t->err2);
	}

	/* cpufreq cooling: one device per cluster (a40_cpufreq policies) */
	for (i = 0; i < ARRAY_SIZE(first_cpu); i++) {
		cpu_policy[i] = cpufreq_cpu_get(first_cpu[i]);
		if (!cpu_policy[i]) {
			pr_warn("a40_tmu: no cpufreq policy for cpu%d, no throttling there\n", first_cpu[i]);
			continue;
		}
		cpu_cdev[i] = cpufreq_cooling_register(cpu_policy[i]);
		if (IS_ERR(cpu_cdev[i])) {
			pr_warn("a40_tmu: cpufreq cooling for cpu%d failed (%ld)\n", first_cpu[i],
				PTR_ERR(cpu_cdev[i]));
			cpu_cdev[i] = NULL;
		}
	}

	tmus[0].tz = thermal_zone_device_register_with_trips(tmus[0].name, cpu_trips,
			ARRAY_SIZE(cpu_trips), &tmus[0], &cpu_ops, &tzp, 250, 1000);
	if (IS_ERR(tmus[0].tz)) {
		ret = PTR_ERR(tmus[0].tz);
		goto err;
	}
	tmus[1].tz = thermal_zone_device_register_with_trips(tmus[1].name, gpu_trips,
			ARRAY_SIZE(gpu_trips), &tmus[1], &gpu_ops, &tzp, 0, 2000);
	if (IS_ERR(tmus[1].tz)) {
		ret = PTR_ERR(tmus[1].tz);
		goto err;
	}
	for (i = 0; i < ARRAY_SIZE(tmus); i++) {
		ret = thermal_zone_device_enable(tmus[i].tz);
		if (ret)
			goto err;
	}
	return 0;
err:
	a40_tmu_cleanup();
	return ret;
}

static void __exit a40_tmu_exit(void)
{
	a40_tmu_cleanup();
}

module_init(a40_tmu_init);
module_exit(a40_tmu_exit);
MODULE_DESCRIPTION("Galaxy A40 (Exynos 7904) CPU/GPU temperature and CPU throttling");
MODULE_LICENSE("GPL");
