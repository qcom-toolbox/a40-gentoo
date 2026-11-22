/* Minimal initramfs /init for Galaxy A40 Gentoo (freestanding, no libc).
 * Mounts /dev/mmcblk0p32, saves kernel log, switches root, execs /sbin/init.
 * On failure: logs, syncs, reboots into recovery. */
typedef long s64;
#define AT_FDCWD -100
#define MS_MOVE 8192
static s64 sc(s64 n, s64 a, s64 b, s64 c, s64 d, s64 e) {
	register s64 x8 asm("x8") = n, x0 asm("x0") = a, x1 asm("x1") = b,
		x2 asm("x2") = c, x3 asm("x3") = d, x4 asm("x4") = e;
	asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4) : "memory");
	return x0;
}
enum { SYS_mknodat = 33, SYS_mkdirat = 34, SYS_mount = 40, SYS_faccessat = 48, SYS_chdir = 49,
	SYS_chroot = 51, SYS_openat = 56, SYS_close = 57, SYS_write = 64, SYS_sync = 81,
	SYS_nanosleep = 101, SYS_syslog = 116, SYS_reboot = 142, SYS_execve = 221 };
void *memcpy(void *d, const void *s, unsigned long n) { char *a = d; const char *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int c, unsigned long n) { char *a = d; while (n--) *a++ = c; return d; }

static char logbuf[16384]; static unsigned long loglen;
static char kbuf[2 << 20];
static int kmsg = -1;
static unsigned long sl(const char *s) { unsigned long n = 0; while (s[n]) n++; return n; }
static void L(const char *s) {
	unsigned long n = sl(s);
	if (kmsg >= 0) sc(SYS_write, kmsg, (s64)s, n, 0, 0);
	if (loglen + n < sizeof logbuf) { memcpy(logbuf + loglen, s, n); loglen += n; }
}
static void LN(s64 v) { char b[24]; int i = 23, neg = v < 0; if (neg) v = -v; b[i] = 0;
	do { b[--i] = '0' + v % 10; v /= 10; } while (v); if (neg) b[--i] = '-'; L(b + i); }
static void sleep_ms(s64 ms) { struct { s64 s, n; } t = { ms / 1000, (ms % 1000) * 1000000 }; sc(SYS_nanosleep, (s64)&t, 0, 0, 0, 0); }
static void wfile(const char *path, const char *d, unsigned long n) {
	s64 fd = sc(SYS_openat, AT_FDCWD, (s64)path, 01 | 0100 | 01000 /*WRONLY|CREAT|TRUNC*/, 0644, 0);
	if (fd < 0) { L("A40-INIT: cannot write "); L(path); L(" err "); LN(fd); L("\n"); return; }
	while (n) { s64 w = sc(SYS_write, fd, (s64)d, n, 0, 0); if (w <= 0) break; d += w; n -= w; }
	sc(SYS_close, fd, 0, 0, 0, 0);
}
static void save_logs(const char *prefix) {
	char p1[64], p2[64]; unsigned long k = sl(prefix);
	memcpy(p1, prefix, k); memcpy(p1 + k, "/a40-dmesg.log", 15);
	memcpy(p2, prefix, k); memcpy(p2 + k, "/a40-initramfs.log", 19);
	s64 n = sc(SYS_syslog, 3 /*READ_ALL*/, (s64)kbuf, sizeof kbuf, 0, 0);
	if (n > 0) wfile(p1, kbuf, n);
	wfile(p2, logbuf, loglen);
	sc(SYS_sync, 0, 0, 0, 0, 0);
}
static void fail(const char *prefix) {
	L("A40-INIT: FAILED, rebooting to recovery in 10s\n");
	if (prefix) save_logs(prefix);
	sleep_ms(10000);
	sc(SYS_sync, 0, 0, 0, 0, 0);
	sc(SYS_reboot, 0xfee1dead, 672274793, 0xA1B2C3D4 /*RESTART2*/, (s64)"recovery", 0);
	for (;;) sleep_ms(1000000);
}
void _start(void) {
	sc(SYS_mkdirat, AT_FDCWD, (s64)"/dev", 0755, 0, 0);
	sc(SYS_mkdirat, AT_FDCWD, (s64)"/proc", 0755, 0, 0);
	sc(SYS_mkdirat, AT_FDCWD, (s64)"/sys", 0755, 0, 0);
	sc(SYS_mkdirat, AT_FDCWD, (s64)"/newroot", 0755, 0, 0);
	sc(SYS_mount, (s64)"devtmpfs", (s64)"/dev", (s64)"devtmpfs", 0, 0);
	sc(SYS_mount, (s64)"proc", (s64)"/proc", (s64)"proc", 0, 0);
	sc(SYS_mount, (s64)"sysfs", (s64)"/sys", (s64)"sysfs", 0, 0);
	kmsg = sc(SYS_openat, AT_FDCWD, (s64)"/dev/kmsg", 1, 0, 0);
	L("A40-INIT: initramfs init started\n");

	s64 r = -1; int i;
	for (i = 0; i < 60; i++) {
		r = sc(SYS_mount, (s64)"/dev/mmcblk0p32", (s64)"/newroot", (s64)"ext4", 0, (s64)"");
		if (r == 0) break;
		if (i == 0 || i % 10 == 9) { L("A40-INIT: mount /dev/mmcblk0p32 err "); LN(r); L(" (retrying)\n"); }
		sleep_ms(500);
	}
	if (r != 0) { L("A40-INIT: giving up on root mount\n"); fail(0); }
	L("A40-INIT: mounted /dev/mmcblk0p32 rw after "); LN(i); L(" retries\n");

	r = sc(SYS_faccessat, AT_FDCWD, (s64)"/newroot/sbin/init", 1, 0, 0);
	L("A40-INIT: access(/newroot/sbin/init) = "); LN(r); L("\n");
	r = sc(SYS_faccessat, AT_FDCWD, (s64)"/newroot/etc/gentoo-release", 0, 0, 0);
	L("A40-INIT: access(/newroot/etc/gentoo-release) = "); LN(r); L("\n");
	save_logs("/newroot");

	sc(SYS_mount, (s64)"/dev", (s64)"/newroot/dev", 0, MS_MOVE, 0);
	sc(SYS_mount, (s64)"/proc", (s64)"/newroot/proc", 0, MS_MOVE, 0);
	sc(SYS_mount, (s64)"/sys", (s64)"/newroot/sys", 0, MS_MOVE, 0);
	if ((r = sc(SYS_chdir, (s64)"/newroot", 0, 0, 0, 0))) { L("A40-INIT: chdir err "); LN(r); L("\n"); fail("/newroot"); }
	if ((r = sc(SYS_mount, (s64)".", (s64)"/", 0, MS_MOVE, 0))) { L("A40-INIT: move root err "); LN(r); L("\n"); fail("."); }
	if ((r = sc(SYS_chroot, (s64)".", 0, 0, 0, 0))) { L("A40-INIT: chroot err "); LN(r); L("\n"); fail("."); }
	sc(SYS_chdir, (s64)"/", 0, 0, 0, 0);
	L("A40-INIT: switched root, exec /sbin/init\n");
	wfile("/a40-initramfs.log", logbuf, loglen);
	sc(SYS_sync, 0, 0, 0, 0, 0);

	const char *argv[] = { "/sbin/init", 0 };
	const char *envp[] = { "HOME=/", "TERM=linux", "PATH=/usr/sbin:/usr/bin:/sbin:/bin", 0 };
	r = sc(SYS_execve, (s64)"/sbin/init", (s64)argv, (s64)envp, 0, 0);
	L("A40-INIT: execve /sbin/init err "); LN(r); L("\n");
	fail("");
}
