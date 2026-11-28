/*
 * a40-memscan MB [PASSES] [SLEEP_S]: find RAM corruption by physical address.
 *
 * Fills MB megabytes of locked anonymous memory with a pattern derived from
 * each word's virtual address and the pass number, waits SLEEP_S seconds
 * (to catch DMA from firmware/devices writing into Linux RAM), then checks
 * every word. Each mismatch is printed with its physical address (from
 * /proc/self/pagemap, needs root), the expected and the read value.
 *
 * Freestanding (raw syscalls, no libc), like a40-peek.c. Build on macOS:
 *   clang --target=aarch64-linux-gnu -ffreestanding -nostdlib -static \
 *     -fno-stack-protector -fno-builtin -O2 -fuse-ld=lld -o a40-memscan a40-memscan.c
 */
typedef long s64; typedef unsigned long u64; typedef unsigned int u32;

static s64 sc(s64 n, s64 a, s64 b, s64 c, s64 d, s64 e, s64 f)
{
	register s64 x8 asm("x8") = n, x0 asm("x0") = a, x1 asm("x1") = b,
		x2 asm("x2") = c, x3 asm("x3") = d, x4 asm("x4") = e, x5 asm("x5") = f;
	asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
	return x0;
}
#define SYS_openat 56
#define SYS_pread64 67
#define SYS_write 64
#define SYS_exit 93
#define SYS_nanosleep 101
#define SYS_mmap 222

static void w(const char *s) { u64 n = 0; while (s[n]) n++; sc(SYS_write, 1, (s64)s, n, 0, 0, 0); }
static void ph(u64 v, int d)
{
	char b[17];
	for (int i = d - 1; i >= 0; i--) { int x = v & 15; b[i] = x < 10 ? '0' + x : 'a' + x - 10; v >>= 4; }
	b[d] = 0; w(b);
}
static void pd(u64 v) { char b[21]; int i = 20; b[i] = 0; do { b[--i] = '0' + v % 10; v /= 10; } while (v); w(b + i); }
static u64 num(const char *s) { u64 v = 0; for (; *s; s++) v = v * 10 + (*s - '0'); return v; }

/* splitmix64: a pattern that changes every word and every pass */
static inline u64 pat(u64 a, u64 p)
{
	u64 z = a + p * 0x9e3779b97f4a7c15UL;
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9UL;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebUL;
	return z ^ (z >> 31);
}

static s64 pm_fd;
static u64 phys(u64 va)
{
	u64 e = 0;
	if (sc(SYS_pread64, pm_fd, (s64)&e, 8, (s64)((va >> 12) * 8), 0, 0) != 8 || !(e >> 63))
		return ~0UL;
	return ((e & ((1UL << 55) - 1)) << 12) | (va & 0xfff);
}

__attribute__((naked)) void _start(void) { asm("mov x0, sp\n b cmain"); }

void cmain(s64 *sp)
{
	int argc = sp[0]; char **argv = (char **)(sp + 1);
	u64 mb = argc > 1 ? num(argv[1]) : 1024, passes = argc > 2 ? num(argv[2]) : 3;
	u64 slp = argc > 3 ? num(argv[3]) : 10, len = mb << 20, n = len / 8, bad = 0, shown = 0;

	pm_fd = sc(SYS_openat, -100, (s64)"/proc/self/pagemap", 0, 0, 0, 0);
	if (pm_fd < 0) { w("open pagemap failed (need root)\n"); sc(SYS_exit, 1, 0, 0, 0, 0, 0); }
	/* PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS|MAP_POPULATE|MAP_LOCKED */
	volatile u64 *m = (volatile u64 *)sc(SYS_mmap, 0, len, 3, 0x02 | 0x20 | 0x8000 | 0x2000, -1, 0);
	if ((s64)m < 0 && (s64)m > -4096) { w("mmap failed\n"); sc(SYS_exit, 1, 0, 0, 0, 0, 0); }
	w("scanning "); pd(mb); w(" MB, first page at phys 0x"); ph(phys((u64)m), 10); w("\n");

	for (u64 p = 1; p <= passes; p++) {
		for (u64 i = 0; i < n; i++) m[i] = pat((u64)&m[i], p);
		if (slp) { s64 ts[2] = { (s64)slp, 0 }; sc(SYS_nanosleep, (s64)ts, 0, 0, 0, 0, 0); }
		u64 pbad = 0;
		for (u64 i = 0; i < n; i++) {
			u64 e = pat((u64)&m[i], p), g = m[i];
			if (g == e) continue;
			pbad++;
			if (shown++ < 40) {
				w("BAD phys 0x"); ph(phys((u64)&m[i]), 10);
				w(" exp "); ph(e, 16); w(" got "); ph(g, 16); w(" xor "); ph(e ^ g, 16); w("\n");
			}
		}
		/* one line per bad 4 KiB page (first pass only), to merge into ranges */
		if (p == 1 && pbad)
			for (u64 pg = 0; pg < n; pg += 512) {
				u64 cnt = 0;
				for (u64 i = pg; i < pg + 512 && i < n; i++)
					cnt += m[i] != pat((u64)&m[i], p);
				if (cnt) { w("PAGE 0x"); ph(phys((u64)&m[pg]) >> 12 << 12, 10); w(" "); pd(cnt); w("\n"); }
			}
		bad += pbad;
		w("pass "); pd(p); w(": "); pd(pbad); w(" bad words\n");
	}
	w("total bad words: "); pd(bad); w("\n");
	sc(SYS_exit, bad ? 2 : 0, 0, 0, 0, 0, 0);
}
