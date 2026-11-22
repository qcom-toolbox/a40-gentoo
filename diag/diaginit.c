/* Freestanding diagnostic init for the Galaxy A40 (no libc). */
typedef unsigned long u64; typedef long s64;
#define AT_FDCWD -100
static s64 sc(s64 n, s64 a, s64 b, s64 c, s64 d, s64 e) {
	register s64 x8 asm("x8") = n, x0 asm("x0") = a, x1 asm("x1") = b,
		x2 asm("x2") = c, x3 asm("x3") = d, x4 asm("x4") = e;
	asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4) : "memory");
	return x0;
}
#define SYS_openat 56
#define SYS_close 57
#define SYS_getdents64 61
#define SYS_readlinkat 78
#define SYS_write 64
#define SYS_execve 221
#define SYS_mount 40
#define SYS_nanosleep 101
#define SYS_faccessat 48
void *memcpy(void *d, const void *s, unsigned long n) { char *a = d; const char *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int c, unsigned long n) { char *a = d; while (n--) *a++ = c; return d; }
static int out = -1;
static unsigned long sl(const char *s) { unsigned long n = 0; while (s[n]) n++; return n; }
static void p(const char *s) { sc(SYS_write, out, (s64)s, sl(s), 0, 0); }
static void pn(s64 v) { char b[24]; int i = 23; int neg = v < 0; if (neg) v = -v; b[i] = 0;
	do { b[--i] = '0' + v % 10; v /= 10; } while (v); if (neg) b[--i] = '-'; p(b + i); }
static void flush(void) { struct { s64 s, n; } t = { 0, 300000000 }; sc(SYS_nanosleep, (s64)&t, 0, 0, 0, 0); }
static void ls(const char *dir) {
	char buf[2048]; s64 fd = sc(SYS_openat, AT_FDCWD, (s64)dir, 0x10000 /*O_DIRECTORY*/, 0, 0);
	p("DIAG ls "); p(dir); p(": ");
	if (fd < 0) { p("open err "); pn(fd); p("\n"); return; }
	for (;;) { s64 n = sc(SYS_getdents64, fd, (s64)buf, sizeof buf, 0, 0); if (n <= 0) break;
		for (s64 o = 0; o < n;) { unsigned short rl = *(unsigned short *)(buf + o + 16);
			p(buf + o + 19); p(" "); o += rl; } }
	p("\n"); sc(SYS_close, fd, 0, 0, 0, 0);
}
static void chk(const char *path) {
	char l[256]; s64 r = sc(SYS_faccessat, AT_FDCWD, (s64)path, 1 /*X_OK*/, 0, 0);
	p("DIAG "); p(path); p(" access="); pn(r);
	s64 n = sc(SYS_readlinkat, AT_FDCWD, (s64)path, (s64)l, 255, 0);
	if (n > 0) { l[n] = 0; p(" -> "); p(l); }
	p("\n");
}
void _start(void) {
	sc(SYS_mount, (s64)"devtmpfs", (s64)"/dev", (s64)"devtmpfs", 0, 0);
	out = sc(SYS_openat, AT_FDCWD, (s64)"/dev/kmsg", 1, 0, 0);
	if (out < 0) out = sc(SYS_openat, AT_FDCWD, (s64)"/dev/console", 1, 0, 0);
	p("DIAG ===== a40 diag init running =====\n");
	ls("/"); ls("/sbin"); flush();
	const char *c[] = { "/sbin", "/bin", "/lib", "/lib64", "/usr/lib64", "/bin/sh", "/sbin/init",
		"/sbin/a40-init", "/lib/ld-linux-aarch64.so.1", "/lib64/ld-linux-aarch64.so.1",
		"/usr/lib64/ld-linux-aarch64.so.1", "/usr/bin/bash", "/etc/gentoo-release", 0 };
	for (int i = 0; c[i]; i++) chk(c[i]);
	flush();
	const char *argv[] = { "/sbin/init", 0 }; const char *envp[] = { "HOME=/", "TERM=linux", 0 };
	const char *tries[] = { "/usr/lib64/ld-linux-aarch64.so.1", "/sbin/init", 0 };
	/* 1: run the dynamic loader directly with --version-ish args to prove it loads */
	const char *ldargv[] = { "/usr/lib64/ld-linux-aarch64.so.1", "--list", "/sbin/init", 0 };
	(void)tries; (void)ldargv;
	s64 r = sc(SYS_execve, (s64)"/sbin/init", (s64)argv, (s64)envp, 0, 0);
	p("DIAG execve /sbin/init failed: "); pn(r); p("\n"); flush();
	argv[0] = "/usr/lib64/ld-linux-aarch64.so.1"; const char *a2[] = { argv[0], "/sbin/init", 0 };
	r = sc(SYS_execve, (s64)a2[0], (s64)a2, (s64)envp, 0, 0);
	p("DIAG execve via loader failed: "); pn(r); p("\n");
	p("DIAG ===== done, sleeping =====\n");
	for (;;) { struct { s64 s, n; } t = { 3600, 0 }; sc(SYS_nanosleep, (s64)&t, 0, 0, 0, 0); }
}
