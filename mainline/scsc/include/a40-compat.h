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

/* mmiowb() was removed (a no-op on arm64: spinlocks order MMIO) */
#define mmiowb()		do { } while (0)

/* timers: Linux 6.2+ names */
#define del_timer_sync(t)	timer_delete_sync(t)
#define del_timer(t)		timer_delete(t)

/*
 * File access relative to init's root. The A40 initramfs switches root by
 * MS_MOVE + chroot in PID 1, so kernel threads (kworkers: hci power-on,
 * mxman failure work, ...) keep the old, empty initramfs root and cannot see
 * /lib/firmware. Resolve every driver path from PID 1's root instead.
 */
#include <linux/fs.h>
#include <linux/fs_struct.h>
#include <linux/namei.h>
#include <linux/pid.h>
#include <linux/sched/task.h>

static inline int a40_init_root(struct path *root)
{
	struct pid *pid = find_get_pid(1);
	struct task_struct *t = pid ? get_pid_task(pid, PIDTYPE_PID) : NULL;
	int r = -ESRCH;

	put_pid(pid);
	if (!t)
		return r;
	task_lock(t);
	if (t->fs) {
		get_fs_root(t->fs, root);
		r = 0;
	}
	task_unlock(t);
	put_task_struct(t);
	return r;
}

static inline struct file *a40_filp_open(const char *name, int flags, umode_t mode)
{
	struct path root;
	struct file *f;

	if (a40_init_root(&root))
		return filp_open(name, flags, mode);
	f = file_open_root(&root, name, flags, mode);
	path_put(&root);
	return f;
}

static inline int a40_kern_path(const char *name, unsigned int flags, struct path *p)
{
	struct path root;
	int r;

	if (a40_init_root(&root))
		return kern_path(name, flags, p);
	r = vfs_path_lookup(root.dentry, root.mnt, name, flags, p);
	path_put(&root);
	return r;
}
#define filp_open(n, f, m)	a40_filp_open((n), (f), (m))
#define kern_path(n, f, p)	a40_kern_path((n), (f), (p))

#endif
