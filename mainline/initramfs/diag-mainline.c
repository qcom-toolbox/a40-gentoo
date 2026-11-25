/* A40 mainline bring-up init (freestanding, no libc).
 * Mounts userdata (mmcblk0p32, ext4), dumps kernel log + hardware info into
 * /a40-mainline/ on it, then reboots into recovery (TWRP) so the logs can be
 * pulled with adb. Never switches root: Gentoo itself is not touched except
 * for that one directory.
 * Build: clang --target=aarch64-linux-gnu -ffreestanding -nostdlib -static
 *        -fno-stack-protector -O2 -fuse-ld=lld -o init diag-mainline.c */
typedef long s64;
#define AT_FDCWD -100
static s64 sc(s64 n, s64 a, s64 b, s64 c, s64 d, s64 e) {
	register s64 x8 asm("x8") = n, x0 asm("x0") = a, x1 asm("x1") = b,
		x2 asm("x2") = c, x3 asm("x3") = d, x4 asm("x4") = e;
	asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4) : "memory");
	return x0;
}
enum { SYS_mkdirat = 34, SYS_umount2 = 39, SYS_mount = 40, SYS_openat = 56, SYS_close = 57, SYS_getdents64 = 61,
	SYS_read = 63, SYS_write = 64, SYS_sync = 81, SYS_nanosleep = 101, SYS_syslog = 116,
	SYS_reboot = 142 };
void *memcpy(void *d, const void *s, unsigned long n) { char *a = d; const char *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int c, unsigned long n) { char *a = d; while (n--) *a++ = c; return d; }

static char buf[4 << 20];
static int tty = -1, kmsg = -1;
static unsigned long sl(const char *s) { unsigned long n = 0; while (s[n]) n++; return n; }
static void out(int fd, const char *s) { if (fd >= 0) sc(SYS_write, fd, (s64)s, sl(s), 0, 0); }
static void L(const char *s) { out(tty, s); out(kmsg, s); }
static void LN(s64 v) { char b[24]; int i = 23, neg = v < 0; if (neg) v = -v; b[i] = 0;
	do { b[--i] = '0' + v % 10; v /= 10; } while (v); if (neg) b[--i] = '-'; L(b + i); }
static void sleep_ms(s64 ms) { struct { s64 s, n; } t = { ms / 1000, (ms % 1000) * 1000000 }; sc(SYS_nanosleep, (s64)&t, 0, 0, 0, 0); }
static void cat(const char *dst, const char *d, s64 n) {
	s64 fd = sc(SYS_openat, AT_FDCWD, (s64)dst, 01 | 0100 | 01000, 0644, 0);
	if (fd < 0) return;
	while (n > 0) { s64 w = sc(SYS_write, fd, (s64)d, n, 0, 0); if (w <= 0) break; d += w; n -= w; }
	sc(SYS_close, fd, 0, 0, 0, 0);
}
static void copy(const char *src, const char *dst) {
	s64 fd = sc(SYS_openat, AT_FDCWD, (s64)src, 0, 0, 0), n = 0, r;
	if (fd < 0) return;
	while (n < (s64)sizeof buf && (r = sc(SYS_read, fd, (s64)buf + n, sizeof buf - n, 0, 0)) > 0) n += r;
	sc(SYS_close, fd, 0, 0, 0, 0);
	cat(dst, buf, n);
}
static void join(char *o, const char *a, const char *b) { unsigned long x = sl(a), y = sl(b); memcpy(o, a, x); memcpy(o + x, b, y + 1); }
/* copy every file of a directory (pstore records from the previous boot) */
static void copydir(const char *src, const char *dst) {
	static char d[8192]; char s[256], t[256];
	s64 fd = sc(SYS_openat, AT_FDCWD, (s64)src, 040000 /*O_DIRECTORY on arm64*/, 0, 0), n;
	if (fd < 0) return;
	sc(SYS_mkdirat, AT_FDCWD, (s64)dst, 0755, 0, 0);
	while ((n = sc(SYS_getdents64, fd, (s64)d, sizeof d, 0, 0)) > 0)
		for (s64 p = 0; p < n;) {
			unsigned short len = *(unsigned short *)(d + p + 16);
			char *name = d + p + 19;
			if (name[0] != '.') { join(s, src, "/"); join(s, s, name); join(t, dst, "/"); join(t, t, name); copy(s, t); }
			p += len;
		}
	sc(SYS_close, fd, 0, 0, 0, 0);
}
static void dump_dmesg(const char *dst) { s64 n = sc(SYS_syslog, 3, (s64)buf, sizeof buf, 0, 0); if (n > 0) cat(dst, buf, n); }
static void reboot_recovery(s64 wait) {
	L("A40-MAINLINE: rebooting to recovery in "); LN(wait / 1000); L("s\n");
	sleep_ms(wait);
	sc(SYS_sync, 0, 0, 0, 0, 0);
	sc(SYS_umount2, (s64)"/mnt", 0, 0, 0, 0);
	sc(SYS_sync, 0, 0, 0, 0, 0);
	sc(SYS_reboot, 0xfee1dead, 672274793, 0xA1B2C3D4 /*RESTART2*/, (s64)"recovery", 0);
	for (;;) sleep_ms(1000000);
}

void _start(void) {
	static const char *mk[] = { "/dev", "/proc", "/sys", "/mnt", 0 };
	for (int i = 0; mk[i]; i++) sc(SYS_mkdirat, AT_FDCWD, (s64)mk[i], 0755, 0, 0);
	sc(SYS_mount, (s64)"devtmpfs", (s64)"/dev", (s64)"devtmpfs", 0, 0);
	sc(SYS_mount, (s64)"proc", (s64)"/proc", (s64)"proc", 0, 0);
	sc(SYS_mount, (s64)"sysfs", (s64)"/sys", (s64)"sysfs", 0, 0);
	sc(SYS_mount, (s64)"debugfs", (s64)"/sys/kernel/debug", (s64)"debugfs", 0, 0);
	sc(SYS_mkdirat, AT_FDCWD, (s64)"/sys/fs/pstore", 0755, 0, 0);
	sc(SYS_mount, (s64)"pstore", (s64)"/sys/fs/pstore", (s64)"pstore", 0, 0);
	tty = sc(SYS_openat, AT_FDCWD, (s64)"/dev/tty0", 1, 0, 0);
	kmsg = sc(SYS_openat, AT_FDCWD, (s64)"/dev/kmsg", 1, 0, 0);
	L("\n\nA40-MAINLINE: diag init started\n");

	s64 r = -1; int i;
	for (i = 0; i < 40; i++) {
		r = sc(SYS_mount, (s64)"/dev/mmcblk0p32", (s64)"/mnt", (s64)"ext4", 0, (s64)"");
		if (r == 0) break;
		sleep_ms(500);
	}
	if (r != 0) {
		L("A40-MAINLINE: mount /dev/mmcblk0p32 FAILED err "); LN(r); L("\n");
		L("A40-MAINLINE: eMMC did not come up. Take a photo of this screen.\n");
		reboot_recovery(60000);
	}
	L("A40-MAINLINE: userdata mounted after "); LN(i); L(" tries\n");

	sc(SYS_mkdirat, AT_FDCWD, (s64)"/mnt/a40-mainline", 0755, 0, 0);
	static const char *f[][2] = {
		{ "/proc/cpuinfo", "cpuinfo" }, { "/proc/interrupts", "interrupts" },
		{ "/proc/iomem", "iomem" }, { "/proc/meminfo", "meminfo" },
		{ "/proc/cmdline", "cmdline" }, { "/proc/partitions", "partitions" },
		{ "/sys/kernel/debug/devices_deferred", "devices_deferred" },
		{ "/proc/version", "version" }, { 0, 0 } };
	char dst[256];
	for (i = 0; f[i][0]; i++) { join(dst, "/mnt/a40-mainline/", f[i][1]); copy(f[i][0], dst); }
	copydir("/sys/fs/pstore", "/mnt/a40-mainline/pstore-previous-boot");
	/* let deferred probes settle, then take the final log */
	sleep_ms(5000);
	dump_dmesg("/mnt/a40-mainline/dmesg");
	sc(SYS_sync, 0, 0, 0, 0, 0);
	L("A40-MAINLINE: logs written to userdata:/a40-mainline/\n");
	reboot_recovery(15000);
}
