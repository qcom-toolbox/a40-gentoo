/* a40-cpuspeed: estimate a core's clock speed with a chain of dependent adds.
 * Usage: a40-cpuspeed CPU...   (prints MHz per CPU; 1 add per cycle assumed) */
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

int main(int argc, char **argv) {
	for (int i = 1; i < argc; i++) {
		int cpu = atoi(argv[i]);
		cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpu, &s);
		if (sched_setaffinity(0, sizeof s, &s)) { perror("affinity"); return 1; }
		long n = 200000000; unsigned long x = 0;
		double t0 = now();
		__asm__ volatile(
			"1: add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n"
			"subs %1, %1, #4\n b.ne 1b\n" : "+r"(x), "+r"(n));
		double dt = now() - t0;
		printf("cpu%d %.0f MHz\n", cpu, 200000000 / dt / 1e6);
	}
	return 0;
}
