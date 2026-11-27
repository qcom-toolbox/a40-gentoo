/* SPDX-License-Identifier: GPL-2.0-only */
/* SCSC build options for the Galaxy A40 (Exynos 7885, mx140) on mainline */
#ifndef A40_SCSC_CONFIG_H
#define A40_SCSC_CONFIG_H
#include <linux/version.h>
#include <linux/device.h>
#include <linux/pm_wakeup.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include "a40-compat.h"
#define CONFIG_SOC_EXYNOS7885 1
#define CONFIG_SCSC_CORE 1
#define CONFIG_SCSC_CORE_CM 1
#define CONFIG_SCSC_PLATFORM 1
#define CONFIG_SCSC_WLAN 1
#define CONFIG_SCSC_BT 1
#define CONFIG_SCSC_BT_BLUEZ 1
#define CONFIG_SCSC_WLAN_SG 1
#define CONFIG_SCSC_WLAN_HIP_SUPPORT_SCATTER_GATHER_API 1
#define CONFIG_SCSC_WLAN_MAX_INTERFACES 3
#define CONFIG_SCSC_WLAN_SINGLE_ANTENNA 1
/* absolute: mx140_file.c opens files directly */
#define CONFIG_SCSC_CORE_FW_LOCATION "/lib/firmware/postmarketos/mx140"
#define CONFIG_SCSC_CORE_TOOL_LOCATION "/usr/bin"
#define CONFIG_SCSC_WLAN_MAC_ADDRESS_FILENAME "/lib/firmware/postmarketos/mx140/conf/wlan/mac.txt"
#define CONFIG_SCSC_WLBT_CONFIG_PLATFORM "lassen_univ"
#define CONFIG_SCSC_BUILD_TYPE "upstream-port"
#define CONFIG_SCSC_AP_INTERFACE_NAME "swlan0"
#endif
