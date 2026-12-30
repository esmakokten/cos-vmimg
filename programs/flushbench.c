/*
 * flushbench -- controls the kernel's flush mode on the errand path, checks that the flushes
 * happen, and times the calls that never enter the guest kernel (w13).
 *
 *   flushbench mode <bits>   set the mode (flush_abi.h); prints it with the counters so far
 *   flushbench cost          mean cycles of each bare flush operation, timed inside the kernel
 *   flushbench check         per mode: does the guest's 16 KB still hit L1D after an errand?
 *   flushbench vdso [n]      the vDSO's symbols, then its calls beside the same calls as system calls
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#include <elf.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include "libErrand.h"
#include "enclave_abi.h"
#include "flush_abi.h"

static inline uint64_t t_begin(void) { unsigned a, d; asm volatile("lfence\n\trdtsc" : "=a"(a), "=d"(d) :: "memory"); return ((uint64_t)d << 32) | a; }
static inline uint64_t t_end(void)   { unsigned a, d, c; asm volatile("rdtscp\n\tlfence" : "=a"(a), "=d"(d), "=c"(c) :: "memory"); return ((uint64_t)d << 32) | a; }

static int cmp(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }

static long ctl(long cmd, long arg) { return (long)errand_call(FLUSH_CTL_SLOT, cmd, arg, 0, 0); }

static const char *
mname(unsigned long m)
{
	static const char *n[8] = { "none", "ibpb", "l1d", "ibpb+l1d", "verw", "ibpb+verw", "l1d", "ibpb+l1d" };
	return n[m & 7];
}

static int
cmd_mode(unsigned long m)
{
	long got = ctl(FLUSH_CTL_SET, m);

	printf("FLUSHMODE %s (asked %lu, in force %ld%s) | so far: ibpb %ld l1d %ld verw %ld\n", mname(got), m, got,
	       got == (long)m ? "" : ", UNSUPPORTED BITS DROPPED", ctl(FLUSH_CTL_COUNT, FLUSH_IBPB), ctl(FLUSH_CTL_COUNT, FLUSH_L1D),
	       ctl(FLUSH_CTL_COUNT, FLUSH_VERW));
	return got != (long)m;
}

static int
cmd_cost(void)
{
	long s = ctl(FLUSH_CTL_SUPPORT, 0);

	printf("FLUSHCOST supported bits %ld | bare operation, mean of 1,000: ibpb+rsb %ld, l1d %ld, verw %ld\n", s,
	       ctl(FLUSH_CTL_COST, FLUSH_IBPB), ctl(FLUSH_CTL_COST, FLUSH_L1D), ctl(FLUSH_CTL_COST, FLUSH_VERW));
	return 0;
}

/* A pointer chase over 16 KB in a shuffled line order; it stays in L1D unless something empties it. */
#define CL 64
#define NL 256
static int
cmd_check(void)
{
	static const unsigned long modes[] = { 0, FLUSH_VERW, FLUSH_IBPB, FLUSH_L1D };
	static uint64_t s[1000];
	char *b = aligned_alloc(4096, NL * CL);
	int order[NL];

	if (!b) return 1;
	for (int i = 0; i < NL; i++) order[i] = i;
	srand(1);
	for (int i = NL - 1; i > 0; i--) { int j = rand() % (i + 1), t = order[i]; order[i] = order[j]; order[j] = t; }
	for (int i = 0; i < NL; i++) *(char **)(b + order[i] * CL) = b + order[(i + 1) % NL] * CL;
	for (unsigned k = 0; k < sizeof(modes) / sizeof(modes[0]); k++) {
		long before = ctl(FLUSH_CTL_COUNT, modes[k]), after, got = ctl(FLUSH_CTL_SET, modes[k]);

		for (int r = 0; r < 1000; r++) {
			char *p = b;
			for (int i = 0; i < 2 * NL; i++) p = *(char *volatile *)p;
			errand_call(0, 1, 2, 3, 4);
			p = b;
			uint64_t t0 = t_begin();
			for (int i = 0; i < NL; i++) p = *(char *volatile *)p;
			s[r] = t_end() - t0;
		}
		ctl(FLUSH_CTL_SET, 0);
		after = ctl(FLUSH_CTL_COUNT, modes[k]);
		qsort(s, 1000, sizeof(s[0]), cmp);
		printf("FLUSHCHECK %-5s cycles per load after an errand: p50 %.1f | that flush ran %ld times%s\n", mname(modes[k]),
		       (double)s[500] / NL, modes[k] ? after - before : 0, got == (long)modes[k] ? "" : " (UNSUPPORTED)");
	}
	return 0;
}

/* The vDSO, parsed directly, so that a row named vdso cannot be a libc fallback to a system call. */
static void *
vdso_sym(const char *want, int list)
{
	unsigned char *base = (unsigned char *)getauxval(AT_SYSINFO_EHDR);
	Elf64_Ehdr *e = (Elf64_Ehdr *)base;
	Elf64_Shdr *sh;

	if (!base) return NULL;
	sh = (Elf64_Shdr *)(base + e->e_shoff);
	for (int i = 0; i < e->e_shnum; i++) {
		if (sh[i].sh_type != SHT_DYNSYM) continue;
		Elf64_Sym *sy = (Elf64_Sym *)(base + sh[i].sh_offset);
		const char *str = (const char *)(base + sh[sh[i].sh_link].sh_offset);
		for (unsigned j = 0; j < sh[i].sh_size / sizeof(*sy); j++) {
			const char *n = str + sy[j].st_name;
			if (list && *n) printf(" %s", n);
			if (!list && !strcmp(n, want)) return base + sy[j].st_value;
		}
	}
	return NULL;
}

#define ROW(name, call) do {                                                                    \
	for (long i = 0; i < n; i++) {                                                          \
		uint64_t t0 = t_begin();                                                        \
		call;                                                                           \
		s[i] = t_end() - t0;                                                            \
	}                                                                                       \
	qsort(s, n, sizeof(s[0]), cmp);                                                         \
	printf("VDSOROW %-24s n %ld | p50 %lu p99 %lu min %lu\n", name, n, s[n / 2], s[n * 99 / 100], s[0]); \
} while (0)

static int
cmd_vdso(long n)
{
	uint64_t *s;
	struct timespec ts;
	unsigned cpu;
	time_t tt;
	int (*v_gettime)(clockid_t, struct timespec *) = vdso_sym("__vdso_clock_gettime", 0);
	time_t (*v_time)(time_t *)                     = vdso_sym("__vdso_time", 0);
	long (*v_getcpu)(unsigned *, unsigned *, void *) = vdso_sym("__vdso_getcpu", 0);

	if (n <= 0) n = 10000;
	s = calloc(n, sizeof(*s));
	printf("VDSO symbols:");
	vdso_sym("", 1);
	printf("\n");
	if (!s || !v_gettime || !v_time || !v_getcpu) { printf("VDSO: missing a symbol\n"); return 1; }
	ROW("empty window", (void)0);
	ROW("vdso time", v_time(&tt));
	ROW("vdso getcpu", v_getcpu(&cpu, NULL, NULL));
	ROW("vdso clock_gettime", v_gettime(CLOCK_MONOTONIC, &ts));
	ROW("syscall clock_gettime", syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts));
	ROW("libc getpid", getpid());
	ROW("syscall getpid", syscall(SYS_getpid));
	ROW("syscall getppid", syscall(SYS_getppid));
	return 0;
}

int
main(int argc, char **argv)
{
	const char *c = argc > 1 ? argv[1] : "";
	cpu_set_t set;

	CPU_ZERO(&set);
	CPU_SET(0, &set);
	sched_setaffinity(0, sizeof(set), &set);
	mlockall(MCL_CURRENT | MCL_FUTURE);
	if (!strcmp(c, "mode") && argc > 2) return cmd_mode(strtoul(argv[2], NULL, 0));
	if (!strcmp(c, "cost")) return cmd_cost();
	if (!strcmp(c, "check")) return cmd_check();
	if (!strcmp(c, "vdso")) return cmd_vdso(argc > 2 ? strtol(argv[2], NULL, 0) : 0);
	fprintf(stderr, "usage: flushbench mode <bits> | cost | check | vdso [n]\n");
	return 2;
}
