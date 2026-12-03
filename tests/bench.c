// SPDX-License-Identifier: GPL-2.0
/*
 * Micro-benchmark: average latency of the monitored system calls.
 *
 * Usage: bench [iterations] [start_delay_ms]
 *
 * The optional start delay lets a script configure the module for this
 * process (whose pid is printed first) before the measurement starts.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static double now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1e9 + ts.tv_nsec;
}

int main(int argc, char **argv)
{
	long iters = argc > 1 ? strtol(argv[1], NULL, 10) : 200000;
	long delay_ms = argc > 2 ? strtol(argv[2], NULL, 10) : 0;
	int zero = open("/dev/zero", O_RDONLY);
	int null = open("/dev/null", O_WRONLY);
	double t0, t_open, t_read, t_write;
	char c = 0;
	long i;

	if (zero < 0 || null < 0) {
		perror("open");
		return 1;
	}

	printf("pid=%d\n", getpid());
	fflush(stdout);
	if (delay_ms > 0)
		usleep(delay_ms * 1000);

	t0 = now_ns();
	for (i = 0; i < iters; i++) {
		int fd = open("/etc/hostname", O_RDONLY);

		if (fd >= 0)
			close(fd);
	}
	t_open = (now_ns() - t0) / iters;

	t0 = now_ns();
	for (i = 0; i < iters; i++) {
		if (read(zero, &c, 1) != 1)
			break;
	}
	t_read = (now_ns() - t0) / iters;

	t0 = now_ns();
	for (i = 0; i < iters; i++) {
		if (write(null, &c, 1) != 1)
			break;
	}
	t_write = (now_ns() - t0) / iters;

	printf("open+close %.0f ns  read %.0f ns  write %.0f ns  (%ld iterations)\n",
	       t_open, t_read, t_write, iters);
	return 0;
}
