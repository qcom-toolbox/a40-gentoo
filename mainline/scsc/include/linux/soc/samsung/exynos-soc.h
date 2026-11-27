/* SPDX-License-Identifier: GPL-2.0-only */
/* Stub of Samsung's downstream SoC-info API (only used for logs / MAC fallback) */
#ifndef _A40_COMPAT_EXYNOS_SOC_H
#define _A40_COMPAT_EXYNOS_SOC_H
#include <linux/types.h>
struct a40_exynos_soc_info {
	u32 product_id;
	u32 revision;
	u64 unique_id;
};
static const struct a40_exynos_soc_info exynos_soc_info __maybe_unused = {
	.product_id = 0x07885000,	/* Exynos 7885 */
};
#endif
