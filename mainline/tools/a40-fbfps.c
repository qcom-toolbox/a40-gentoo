/*
 * a40-fbfps [SECONDS]: count how often the visible framebuffer changes.
 *
 * Maps the bootloader framebuffer the panel scans out (simple-framebuffer at
 * 0xec000000, 1080x2340 XRGB8888, stride 4320) through /dev/mem and, every
 * millisecond, checksums a few sampled rows. Each change counts as one
 * displayed frame, so during an animation the result is the real on-screen
 * frame rate, whatever the compositor thinks it renders. Needs root.
 *
 * Freestanding like a40-peek.c / a40-memscan.c. Build on macOS:
 *   clang --target=aarch64-linux-gnu -ffreestanding -nostdlib -static \
 *     -fno-stack-protector -fno-builtin -O2 -fuse-ld=lld -o a40-fbfps a40-fbfps.c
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
static void pd(u64 v) { char b[21]; int i = 20; b[i] = 0; do { b[--i] = '0' + v % 10; v /= 10; } while (v); w(b + i); }
static u64 num(const char *s) { u64 v = 0; for (; *s; s++) v = v * 10 + (*s - '0'); return v; }
static u64 now_us(void) { s64 ts[2]; sc(113, 1 /* CLOCK_MONOTONIC */, (s64)ts, 0, 0, 0, 0); return ts[0] * 1000000UL + ts[1] / 1000; }

#define FB_BASE 0xec000000UL
#define STRIDE 4320UL
#define HEIGHT 2340UL

__attribute__((naked)) void _start(void) { asm("mov x0, sp\n b cmain"); }

void cmain(s64 *sp)
{
	int argc = sp[0]; char **argv = (char **)(sp + 1);
	u64 secs = argc > 1 ? num(argv[1]) : 5;
	s64 fd = sc(56, -100, (s64)"/dev/mem", 0x101000 /* O_RDONLY|O_SYNC */, 0, 0, 0);
	if (fd < 0) { w("open /dev/mem failed\n"); sc(93, 1, 0, 0, 0, 0, 0); }
	volatile u32 *fb = (volatile u32 *)sc(222, 0, STRIDE * HEIGHT, 1 /* PROT_READ */, 1 /* MAP_SHARED */, fd, FB_BASE);
	if ((s64)fb < 0 && (s64)fb > -4096) { w("mmap failed\n"); sc(93, 1, 0, 0, 0, 0, 0); }

	u64 last = 0, frames = 0, t0 = now_us(), end = t0 + secs * 1000000UL, maxgap = 0, tl = t0;
	while (now_us() < end) {
		u64 h = 0;
		/* 24 rows spread over the screen, every 8th pixel */
		for (u64 r = 50; r < HEIGHT; r += 95)
			for (u64 x = 0; x < 1080; x += 8)
				h = h * 31 + fb[r * (STRIDE / 4) + x];
		if (h != last) {
			u64 t = now_us();
			if (frames && t - tl > maxgap) maxgap = t - tl;
			frames++; last = h; tl = t;
		}
		s64 ts[2] = { 0, 1000000 };
		sc(101, (s64)ts, 0, 0, 0, 0, 0);
	}
	w("changes: "); pd(frames); w(" in "); pd(secs); w(" s = "); pd(frames / secs);
	w(" fps avg, longest gap "); pd(maxgap / 1000); w(" ms\n");
	sc(93, 0, 0, 0, 0, 0, 0);
}
