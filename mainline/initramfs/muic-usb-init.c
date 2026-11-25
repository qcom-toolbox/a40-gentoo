/* A40 mainline: first-stage /init.
 * Routes the USB D+/D- lines to the SoC through the S2MU106 MUIC switch
 * (i2c-1, address 0x3e), the way Samsung's s2mu106-muic driver does, then
 * execs the real Gentoo init (/init.gentoo, the user's initramfs/init.c).
 * Build: clang --target=aarch64-linux-gnu -ffreestanding -nostdlib -static
 *        -fno-stack-protector -fno-builtin -O2 -fuse-ld=lld */
typedef long s64;
#define AT_FDCWD -100
static s64 sc(s64 n, s64 a, s64 b, s64 c, s64 d, s64 e) {
	register s64 x8 asm("x8") = n, x0 asm("x0") = a, x1 asm("x1") = b,
		x2 asm("x2") = c, x3 asm("x3") = d, x4 asm("x4") = e;
	asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4) : "memory");
	return x0;
}
enum { SYS_mkdirat = 34, SYS_umount2 = 39, SYS_mount = 40, SYS_openat = 56, SYS_close = 57,
	SYS_read = 63, SYS_write = 64, SYS_ioctl = 29, SYS_execve = 221 };
#define I2C_SLAVE_FORCE 0x0706
#define MUIC_ADDR 0x3e
#define REG_MUIC_CTRL1 0x6d		/* bit 2: 1 = auto switching, 0 = manual */
#define REG_MANUAL_SW_CTRL 0x70	/* DM [7:5], DP [4:2]: 1 = USB */
void *memcpy(void *d, const void *s, unsigned long n) { char *a = d; const char *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int c, unsigned long n) { char *a = d; while (n--) *a++ = c; return d; }

static int kmsg = -1;
static unsigned long sl(const char *s) { unsigned long n = 0; while (s[n]) n++; return n; }
static void L(const char *s) { if (kmsg >= 0) sc(SYS_write, kmsg, (s64)s, sl(s), 0, 0); }
static void hex8(char *b, int v) { const char *h = "0123456789abcdef"; b[0] = h[(v >> 4) & 15]; b[1] = h[v & 15]; }
static int rd(int fd, int reg) {
	unsigned char r = reg, v;
	if (sc(SYS_write, fd, (s64)&r, 1, 0, 0) != 1) return -1;
	if (sc(SYS_read, fd, (s64)&v, 1, 0, 0) != 1) return -1;
	return v;
}
static int wr(int fd, int reg, int val) {
	unsigned char b[2] = { reg, val };
	return sc(SYS_write, fd, (s64)b, 2, 0, 0) == 2 ? 0 : -1;
}
static void report(const char *what, int ctrl1, int sw) {
	char m[96] = "A40-MUIC: ";
	unsigned long n = 10, k = sl(what);
	memcpy(m + n, what, k); n += k;
	memcpy(m + n, " ctrl1=0x", 9); n += 9; hex8(m + n, ctrl1); n += 2;
	memcpy(m + n, " manual_sw=0x", 13); n += 13; hex8(m + n, sw); n += 2;
	m[n++] = '\n'; m[n] = 0;
	L(m);
}

void _start(void) {
	sc(SYS_mkdirat, AT_FDCWD, (s64)"/dev", 0755, 0, 0);
	sc(SYS_mount, (s64)"devtmpfs", (s64)"/dev", (s64)"devtmpfs", 0, 0);
	kmsg = sc(SYS_openat, AT_FDCWD, (s64)"/dev/kmsg", 1, 0, 0);

	s64 fd = sc(SYS_openat, AT_FDCWD, (s64)"/dev/i2c-1", 2 /*O_RDWR*/, 0, 0);
	if (fd < 0) {
		L("A40-MUIC: cannot open /dev/i2c-1, USB path left as is\n");
	} else if (sc(SYS_ioctl, fd, I2C_SLAVE_FORCE, MUIC_ADDR, 0, 0) < 0) {
		L("A40-MUIC: I2C_SLAVE_FORCE 0x3e failed\n");
	} else {
		int c1 = rd(fd, REG_MUIC_CTRL1), sw = rd(fd, REG_MANUAL_SW_CTRL);
		if (c1 < 0 || sw < 0) {
			L("A40-MUIC: no answer from S2MU106 MUIC at i2c-1 0x3e\n");
		} else {
			report("before", c1, sw);
			wr(fd, REG_MANUAL_SW_CTRL, (sw & ~0xfc) | (1 << 5) | (1 << 2));	/* DM=USB, DP=USB */
			wr(fd, REG_MUIC_CTRL1, c1 & ~(1 << 2));				/* manual mode */
			report("after ", rd(fd, REG_MUIC_CTRL1), rd(fd, REG_MANUAL_SW_CTRL));
		}
	}
	if (fd >= 0) sc(SYS_close, fd, 0, 0, 0, 0);
	if (kmsg >= 0) sc(SYS_close, kmsg, 0, 0, 0, 0);
	/* the Gentoo init mounts devtmpfs itself */
	sc(SYS_umount2, (s64)"/dev", 0, 0, 0, 0);

	const char *argv[] = { "/init.gentoo", 0 };
	const char *envp[] = { "HOME=/", "TERM=linux", 0 };
	sc(SYS_execve, (s64)"/init.gentoo", (s64)argv, (s64)envp, 0, 0);
	for (;;) ;
}
