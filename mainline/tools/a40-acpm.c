/*
 * a40-acpm get DOMAIN | set DOMAIN KHZ : talk to the Exynos 7885 ACPM DVFS
 * firmware from userspace (via /dev/mem), for bring-up and testing.
 *
 * ACPM (the APM Cortex-M core) owns the CPU/GPU/bus clocks and their
 * voltages. Its IPC table lives in APM SRAM at 0x02052000 (stock
 * acpm_ipc reg[1]); the framework header is at +0x4b80 (initdata-base),
 * the channel table at +header.ipc_channels, the AP->APM mailbox at
 * 0x11c40000. DVFS is channel 5, a "buffer" channel (type 2, one 16-byte
 * slot): write the command to tx_base, ring the doorbell
 * ((1 << ch) << 16 to INTGR0), wait for INTSR1 bit ch, read rx_base,
 * clear INTCR1. Commands follow Samsung's cal-if/acpm_dvfs.c:
 *   { domain, kHz, 0 = FREQ_REQ | 1 = FREQ_GET, 0 } (+ 6-bit seq in cmd[0] bits 21:16).
 * Domains (same numbering as mainline's exynos850 ACPM clocks):
 *   0 mif, 1 int, 2 cpucl0 (A53 x6), 3 cpucl1 (A73 x2), 4 g3d, ...
 *
 * Freestanding (raw syscalls). Build on macOS:
 *   clang --target=aarch64-linux-gnu -ffreestanding -nostdlib -static \
 *     -fno-stack-protector -fno-builtin -O2 -fuse-ld=lld -o a40-acpm a40-acpm.c
 */
typedef long s64; typedef unsigned long u64; typedef unsigned int u32;

static s64 sc(s64 n, s64 a, s64 b, s64 c, s64 d, s64 e, s64 f)
{
	register s64 x8 asm("x8") = n, x0 asm("x0") = a, x1 asm("x1") = b,
		x2 asm("x2") = c, x3 asm("x3") = d, x4 asm("x4") = e, x5 asm("x5") = f;
	asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
	return x0;
}
static void w(const char *s) { u64 n = 0; while (s[n]) n++; sc(64, 1, (s64)s, n, 0, 0, 0); }
static void ph(u64 v) { char b[11] = "0x"; for (int i = 9; i >= 2; i--) { int x = v & 15; b[i] = x < 10 ? '0' + x : 'a' + x - 10; v >>= 4; } b[10] = 0; w(b); }
static void pd(u64 v) { char b[21]; int i = 20; b[i] = 0; do { b[--i] = '0' + v % 10; v /= 10; } while (v); w(b + i); }
static u64 num(const char *s) { u64 v = 0; for (; *s; s++) v = v * 10 + (*s - '0'); return v; }
static u64 now_us(void) { s64 ts[2]; sc(113, 1, (s64)ts, 0, 0, 0, 0); return ts[0] * 1000000UL + ts[1] / 1000; }
static void die(const char *m) { w(m); sc(93, 1, 0, 0, 0, 0, 0); }

#define SRAM_BASE	0x02052000UL
#define SRAM_SIZE	0x1b000UL
#define INITDATA	0x4b80UL
#define MBOX_BASE	0x11c40000UL
#define INTGR0		0x08
#define INTCR1		0x20
#define INTSR1		0x28
#define DVFS_CH		5

static volatile u32 *map(s64 fd, u64 pa, u64 len)
{
	s64 m = sc(222, 0, len, 3 /* RW */, 1 /* SHARED */, fd, pa);
	if (m < 0 && m > -4096) die("mmap failed\n");
	return (volatile u32 *)m;
}

__attribute__((naked)) void _start(void) { asm("mov x0, sp\n b cmain"); }

void cmain(s64 *sp)
{
	int argc = sp[0]; char **argv = (char **)(sp + 1);
	if (argc < 3) die("usage: a40-acpm get DOMAIN | set DOMAIN KHZ\n");
	int set = argv[1][0] == 's';
	u32 dom = num(argv[2]), khz = set && argc > 3 ? num(argv[3]) : 0;
	if (set && !khz) die("set needs a rate in kHz\n");

	s64 fd = sc(56, -100, (s64)"/dev/mem", 0x101002 /* O_RDWR|O_SYNC */, 0, 0, 0);
	if (fd < 0) die("open /dev/mem failed\n");
	volatile u32 *sram = map(fd, SRAM_BASE, SRAM_SIZE);
	volatile u32 *mbox = map(fd, MBOX_BASE, 0x1000);

	/* framework header: ipc_channels at +0x08, ipc_ap_max at +0x18 */
	volatile u32 *fw = sram + INITDATA / 4;
	u32 chans = fw[2], ap_max = fw[6];
	if (ap_max <= DVFS_CH || chans >= SRAM_SIZE) die("unexpected ACPM header\n");
	volatile u32 *ch = sram + (chans + DVFS_CH * 0x48) / 4;	/* struct ipc_channel */
	if (ch[0] != DVFS_CH || ch[14] != 16) die("unexpected DVFS channel\n");
	volatile u32 *tx = sram + ch[12] / 4, *rx = sram + ch[6] / 4;

	static u32 seq;
	seq = (now_us() & 0x3f) | 1;
	u32 cmd0 = (dom & 0xfff) | (seq << 16);
	mbox[INTCR1 / 4] = 1u << DVFS_CH;		/* drop any stale reply flag */
	rx[0] = 0; rx[1] = 0; rx[2] = 0; rx[3] = 0;
	tx[0] = cmd0; tx[1] = khz; tx[2] = set ? 0 : 1; tx[3] = 0;
	asm volatile("dsb sy" ::: "memory");
	mbox[INTGR0 / 4] = (1u << DVFS_CH) << 16;	/* doorbell to APM */

	u64 t0 = now_us();
	while (!(mbox[INTSR1 / 4] & (1u << DVFS_CH)))
		if (now_us() - t0 > 200000) {
			w("timeout; rx: "); ph(rx[0]); w(" "); ph(rx[1]); w(" "); ph(rx[2]); w(" "); ph(rx[3]);
			w(" INTSR1 "); ph(mbox[INTSR1 / 4]); w("\n");
			sc(93, 2, 0, 0, 0, 0, 0);
		}
	u64 us = now_us() - t0;
	u32 r0 = rx[0], r1 = rx[1], r2 = rx[2], r3 = rx[3];
	mbox[INTCR1 / 4] = 1u << DVFS_CH;

	w("reply after "); pd(us); w(" us: "); ph(r0); w(" "); ph(r1); w(" "); ph(r2); w(" "); ph(r3);
	if (((r0 >> 16) & 0x3f) != (seq & 0x3f)) w("  (seq mismatch!)");
	w("\n");
	if (!set) { w("domain "); pd(dom); w(": "); pd(r1); w(" kHz\n"); }
	sc(93, 0, 0, 0, 0, 0, 0);
}
