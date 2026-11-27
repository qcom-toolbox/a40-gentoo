/* SPDX-License-Identifier: GPL-2.0-only */
/* Old-kernel API names used by the A40 SCSC 5.62 driver, mapped for Linux 7.x */
#ifndef A40_SCSC_COMPAT_H
#define A40_SCSC_COMPAT_H
#include <linux/netdevice.h>
#include <linux/timekeeping.h>
#include <linux/timer.h>
#include <linux/sched/clock.h>
#include <linux/string.h>
#include <net/cfg80211.h>

#define ieee80211_band		nl80211_band
#define IEEE80211_BAND_2GHZ	NL80211_BAND_2GHZ
#define IEEE80211_BAND_5GHZ	NL80211_BAND_5GHZ
#define IEEE80211_NUM_BANDS	NUM_NL80211_BANDS

#define netif_rx_ni(skb)	netif_rx(skb)

/* struct timespec is gone: the driver only uses it for boottime stamps */
#define timespec		timespec64
#define get_monotonic_boottime(ts)	ktime_get_boottime_ts64(ts)

#ifndef strlcpy
#define strlcpy			strscpy
#endif

/* strncpy() was removed; the driver never uses its return value */
#define strncpy(d, s, n)	((void)strscpy_pad((d), (s), (n)))

/* timers: Linux 6.2+ names */
#define del_timer_sync(t)	timer_delete_sync(t)
#define del_timer(t)		timer_delete(t)

#endif
