/*
 * filecheck -- fetch a file over TLS and compare every byte with the file on disk.
 *   filecheck <port> <url path> <file> <times>     prints FILECHECK ... PASS|FAIL
 * tlsbench checks lengths only; this is the correctness test.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <openssl/ssl.h>

int
main(int argc, char **argv)
{
	static char want[1 << 20], got[(1 << 20) + 4096], req[512];
	struct sockaddr_in sa = { .sin_family = AF_INET };
	long i, times, wl, good = 0;
	SSL_CTX *ctx;
	SSL *ssl;
	FILE *f;
	int fd, n;

	if (argc != 5 || !(f = fopen(argv[3], "r"))) return 2;
	wl    = (long)fread(want, 1, sizeof(want), f);
	times = atol(argv[4]);
	ctx   = SSL_CTX_new(TLS_client_method());
	sa.sin_port = htons((unsigned short)atoi(argv[1]));
	inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
	fd  = socket(AF_INET, SOCK_STREAM, 0);
	ssl = SSL_new(ctx);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) || !SSL_set_fd(ssl, fd) || SSL_connect(ssl) != 1) {
		printf("FILECHECK port %s %s: no connection FAIL\n", argv[1], argv[2]);
		return 1;
	}
	n = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: localhost\r\n\r\n", argv[2]);
	for (i = 0; i < times; i++) {
		long have = 0, body = -1;

		if (SSL_write(ssl, req, n) != n) break;
		while (body < 0 || have < body + wl) {
			int r = SSL_read(ssl, got + have, (int)(sizeof(got) - 1 - (size_t)have));
			char *e;

			if (r <= 0) break;
			have += r;
			got[have] = 0;
			if (body < 0 && (e = strstr(got, "\r\n\r\n"))) body = e + 4 - got;
		}
		if (body < 0 || have != body + wl || memcmp(got, "HTTP/1.1 200", 12) || memcmp(got + body, want, (size_t)wl)) break;
		good++;
	}
	printf("FILECHECK port %s %s: %ld of %ld identical %s\n", argv[1], argv[2], good, times, good == times ? "PASS" : "FAIL");

	return good != times;
}
