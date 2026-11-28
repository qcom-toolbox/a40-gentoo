/*
 * a40-chgwdt [DEV] [ONCE]: keep the S2MU106 charger's watchdog fed.
 *
 * The S2MU106 charger (I2C 0x3d; i2c_1 = 13840000.i2c on the A40) has a
 * watchdog that Samsung's driver kicks; S-Boot enables it at 80 s
 * (CHG_CTRL12 = 0x1a). On the mainline kernel nothing kicks it, so it
 * expires, CHG_STATUS1 reports WD_SUSPEND and the battery stops charging.
 *
 * Every 30 s this does what s2mu106_wdt_clear() in Samsung's
 * drivers/battery_v2/s2mu106_charger.c does:
 *   - set WDT_CLR (CHG_CTRL12 bit 0),
 *   - if CHG_STATUS1 reports WD_SUSPEND/WD_RST and CHG_CTRL0 is in charge
 *     mode (3), toggle the mode 3 -> 1 (buck only) -> 3 to restart charging.
 * It never changes voltage or current limits (S-Boot leaves 4.35 V float,
 * 500 mA input, 450 mA fast charge).
 *
 * Freestanding (raw syscalls). Build on macOS:
 *   clang --target=aarch64-linux-gnu -ffreestanding -nostdlib -static \
 *     -fno-stack-protector -fno-builtin -O2 -fuse-ld=lld -o a40-chgwdt a40-chgwdt.c
 */
typedef long s64; typedef unsigned char u8;

static s64 sc(s64 n, s64 a, s64 b, s64 c)
{
	register s64 x8 asm("x8") = n, x0 asm("x0") = a, x1 asm("x1") = b, x2 asm("x2") = c;
	asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
	return x0;
}
#define SYS_ioctl 29
#define SYS_openat 56
#define SYS_read 63
#define SYS_write 64
#define SYS_exit 93
#define SYS_nanosleep 101
#define I2C_SLAVE 0x0703

#define CHG_ADDR	0x3d
#define CHG_STATUS1	0x0f	/* bits 7:4 fault: 1 = WD_SUSPEND, 2 = WD_RST */
#define CHG_CTRL0	0x18	/* bits 3:0 mode: 1 = buck, 3 = charge */
#define CHG_CTRL12	0x24	/* bit 0 WDT_CLR, bit 4 SET_EN_WDT */

static void w(const char *s) { s64 n = 0; while (s[n]) n++; sc(SYS_write, 1, (s64)s, n); }
static void hx(u8 v) { const char *h = "0123456789abcdef"; char b[3] = { h[v >> 4], h[v & 15], 0 }; w(b); }
static void nap(s64 s) { s64 ts[2] = { s, 0 }; sc(SYS_nanosleep, (s64)ts, 0, 0); }

static s64 fd;
static int rd(u8 reg, u8 *v)
{
	return sc(SYS_write, fd, (s64)&reg, 1) == 1 && sc(SYS_read, fd, (s64)v, 1) == 1 ? 0 : -1;
}
static int wr(u8 reg, u8 v)
{
	u8 b[2] = { reg, v };
	return sc(SYS_write, fd, (s64)b, 2) == 2 ? 0 : -1;
}

__attribute__((naked)) void _start(void) { asm("mov x0, sp\n b cmain"); }

void cmain(s64 *sp)
{
	int argc = sp[0]; char **argv = (char **)(sp + 1);
	const char *dev = argc > 1 ? argv[1] : "/dev/i2c-1";
	int once = argc > 2;

	fd = sc(SYS_openat, -100, (s64)dev, 2 /* O_RDWR */);
	if (fd < 0 || sc(SYS_ioctl, fd, I2C_SLAVE, CHG_ADDR) < 0) { w("cannot open charger\n"); sc(SYS_exit, 1, 0, 0); }

	for (;;) {
		u8 c12, st1, c0;
		if (rd(CHG_CTRL12, &c12) == 0 && (c12 & 0x10)) {
			wr(CHG_CTRL12, c12 | 0x01);			/* watchdog kick */
			if (rd(CHG_STATUS1, &st1) == 0 && rd(CHG_CTRL0, &c0) == 0) {
				u8 fault = st1 >> 4;
				if ((fault == 1 || fault == 2) && (c0 & 0x0f) == 3) {
					w("watchdog fault 0x"); hx(st1); w(": toggling charger\n");
					wr(CHG_CTRL0, (c0 & 0xf0) | 1);	/* buck only */
					nap(1);
					wr(CHG_CTRL0, c0);		/* back to charge */
				}
				if (once) { w("CTRL12 0x"); hx(c12); w(" STATUS1 0x"); hx(st1); w(" CTRL0 0x"); hx(c0); w("\n"); }
			}
		}
		if (once) break;
		nap(30);
	}
	sc(SYS_exit, 0, 0, 0);
}
