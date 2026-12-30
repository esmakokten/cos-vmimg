/*
 * encnginx -- the guest process that carries the nginx enclave (w12).
 *
 *   encnginx info            GPA=... LEN=... of the shared buffer, for errandbuf's parameters
 *   encnginx serve           start nginx in the enclave and serve its system calls until it exits
 *   encnginx stats <label>   the enclave's counters (safe while `serve` sleeps in epoll_wait)
 *   encnginx time on|off     count cycles inside the errands and between them, both sides; off prints
 *   encnginx null [n]        the errand alone (ENC_OP_COUNTERS): cycles p50/p99, the crossing's floor
 *
 * To Linux this is one ordinary single-threaded process: its priority, affinity and sleep are
 * nginx's. Its address space holds none of nginx: no code, no heap, no key.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "enclave_nginx_abi.h"
#include "libErrand.h"

static volatile struct enc_gtime *gt; /* serve only: off unless `encnginx time on` */

static inline unsigned long
tsc(void)
{
	unsigned int a, d;

	__asm__ __volatile__("lfence\n\trdtsc" : "=a"(a), "=d"(d));

	return ((unsigned long)d << 32) | a;
}

static long
enc_errand(long op, long a, long b, long c)
{
	long fault = 0, r;
	unsigned long t0 = 0, t1;
	int  timed = gt && gt->on && op == ENC_OP_RESUME;

	if (timed) {
		t0 = tsc();
		if (gt->last) gt->outside += t0 - gt->last;
	}
	r = (long)errand_call_f(ERRAND_CAP(4 /* ENC_SLOT */), op, a, b, c, &fault);
	if (timed) {
		t1 = tsc();
		gt->in_errand += t1 - t0;
		gt->last = t1;
		gt->n++;
	}

	if (fault) {
		printf("encnginx: errand op %ld faulted (%ld): no enclave in slot 4?\n", op, r);
		exit(2);
	}

	return r;
}

#include "enclave_proxy.h"

static unsigned char *map;
static unsigned long  map_len;

static void
map_buffer(void)
{
	int fd = open("/dev/errandbuf", O_RDWR);

	map_len = (unsigned long)enc_errand(ENC_OP_INFO_LEN, 0, 0, 0);
	if (fd < 0 || (long)map_len <= 0) { perror("encnginx: /dev/errandbuf"); exit(1); }
	map = mmap(NULL, map_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) { perror("encnginx: mmap"); exit(1); }
}

static const struct { int nr; const char *n; } names[] = {
	{ 0, "read" }, { 1, "write" }, { 3, "close" }, { 5, "fstat" }, { 8, "lseek" }, { 16, "ioctl" }, { 17, "pread64" },
	{ 18, "pwrite64" }, { 33, "dup2" }, { 41, "socket" }, { 45, "recvfrom" }, { 48, "shutdown" }, { 49, "bind" },
	{ 50, "listen" }, { 53, "socketpair" }, { 54, "setsockopt" }, { 55, "getsockopt" }, { 72, "fcntl" }, { 83, "mkdir" },
	{ 87, "unlink" }, { 213, "epoll_create" }, { 232, "epoll_wait" }, { 233, "epoll_ctl" }, { 257, "openat" },
	{ 262, "newfstatat" }, { 288, "accept4" }, { 290, "eventfd2" },
};

static void
stats(const char *label)
{
	const unsigned long off = 0x100000; /* the second MiB: never used by a call */
	struct enc_stats s;
	unsigned long i, j;

	if (enc_errand(ENC_OP_STATS, (long)off, 0, 0)) { printf("ENCSTATS %s: failed\n", label); return; }
	memcpy(&s, map + off, sizeof(s));
	printf("ENCSTATS %s bounced %lu inside %lu refused %lu (last %lu) rejected %lu (last %lu) brk %lu KB map %lu KB peak %lu KB\n",
	       label, s.nbounces, s.nlocal, s.nrefused, s.last_refused_nr, s.nreject, s.last_reject_nr, s.heap_brk / 1024,
	       s.heap_map_pages * 4, s.heap_map_peak * 4);
	printf("ENCCALLS %s", label);
	for (i = 0; i < ENC_NR_MAX; i++) {
		const char *n = "?";

		if (!s.by_nr[i]) continue;
		for (j = 0; j < sizeof(names) / sizeof(names[0]); j++) if (names[j].nr == (int)i) n = names[j].n;
		printf(" %s(%lu)=%u", n, i, s.by_nr[i]);
	}
	printf("\n");
}

static int
timing(int on)
{
	volatile struct enc_gtime *g = (volatile struct enc_gtime *)(map + ENC_GTIME_OFF);
	const unsigned long off = 0x100000;
	struct enc_stats s;

	if (on) {
		memset((void *)g, 0, sizeof(*g));
		if (enc_errand(ENC_OP_TIMING, 1, 0, 0)) return 1;
		g->on = 1;
		return 0;
	}
	g->on = 0;
	if (enc_errand(ENC_OP_STATS, (long)off, 0, 0) || enc_errand(ENC_OP_TIMING, 0, 0, 0)) return 1;
	memcpy(&s, map + off, sizeof(s));
	printf("ENCTIME guest n %lu errand %lu outside %lu | enclave n %lu inside %lu cycles\n", g->n, g->in_errand,
	       g->outside, s.t_n, s.t_cycles);

	return 0;
}

static int
cmp(const void *a, const void *b)
{
	unsigned long x = *(const unsigned long *)a, y = *(const unsigned long *)b;

	return x < y ? -1 : x > y;
}

static void
null_errand(long n)
{
	unsigned long *s = calloc((size_t)n, sizeof(*s));
	unsigned int a, d, c;
	long i;

	for (i = 0; i < n; i++) {
		unsigned long t0, t1;

		__asm__ __volatile__("lfence\n\trdtsc" : "=a"(a), "=d"(d) : : "memory");
		t0 = ((unsigned long)d << 32) | a;
		enc_errand(ENC_OP_COUNTERS, 0, 0, 0);
		__asm__ __volatile__("rdtscp\n\tlfence" : "=a"(a), "=d"(d), "=c"(c) : : "memory");
		t1 = ((unsigned long)d << 32) | a;
		s[i] = t1 - t0;
	}
	qsort(s, (size_t)n, sizeof(*s), cmp);
	printf("ENCNULL n %ld p50 %lu p99 %lu min %lu max %lu cycles\n", n, s[n / 2], s[n * 99 / 100], s[0], s[n - 1]);
	free(s);
}

int
main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "";
	long r;

	setvbuf(stdout, NULL, _IONBF, 0);
	if (!strcmp(cmd, "info")) {
		printf("GPA=0x%lx LEN=0x%lx\n", enc_errand(ENC_OP_INFO_GPA, 0, 0, 0), enc_errand(ENC_OP_INFO_LEN, 0, 0, 0));
		return 0;
	}
	if (!strcmp(cmd, "null")) { null_errand(argc > 2 ? atol(argv[2]) : 10000); return 0; }
	map_buffer();
	if (!strcmp(cmd, "stats")) { stats(argc > 2 ? argv[2] : "-"); return 0; }
	if (!strcmp(cmd, "time")) return timing(argc > 2 && !strcmp(argv[2], "on"));
	if (strcmp(cmd, "serve")) { printf("usage: encnginx info|serve|stats <label>|time on|off|null [n]\n"); return 1; }
	gt = (volatile struct enc_gtime *)(map + ENC_GTIME_OFF);

	r = enc_proxy_run(map, map_len, (long)time(NULL));
	printf("encnginx: nginx left the enclave: %ld (%s), exit status %ld\n", r, r == ENC_EXITED ? "exit" : "error",
	       ((volatile struct enc_nreq *)map)->a[0]);

	return r == ENC_EXITED ? (int)((volatile struct enc_nreq *)map)->a[0] : 1;
}
