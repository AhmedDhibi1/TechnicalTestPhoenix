// SPDX-License-Identifier: GPL-2.0
/*
 * Sample target process: performs exactly one open, one read and one write
 * per step, pausing between steps, so that every monitored call is easy to
 * correlate with the module output.
 *
 * Usage: sample_io [interval_ms] [file]
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void pause_ms(long ms)
{
	struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };

	while (nanosleep(&ts, &ts) && errno == EINTR)
		;
}

int main(int argc, char **argv)
{
	long interval = argc > 1 ? strtol(argv[1], NULL, 10) : 1000;
	const char *file = argc > 2 ? argv[2] : "/etc/hostname";
	char buf[64], line[160];
	unsigned long iter;

	printf("sample_io: pid=%d interval=%ldms file=%s\n", getpid(), interval, file);
	fflush(stdout);

	for (iter = 1;; iter++) {
		ssize_t nread = -1;
		int len, open_err, read_err = 0;
		int fd = open(file, O_RDONLY);

		open_err = fd < 0 ? errno : 0;
		pause_ms(interval);

		if (fd >= 0) {
			nread = read(fd, buf, sizeof(buf));
			read_err = nread < 0 ? errno : 0;
			close(fd);
		}
		pause_ms(interval);

		/* A single write(2) per iteration, so it is the only write observed. */
		len = snprintf(line, sizeof(line), "iter %lu: open=%s read=%s (%zd bytes)\n",
			       iter, open_err ? strerror(open_err) : "ok",
			       fd < 0 ? "skipped" : read_err ? strerror(read_err) : "ok",
			       nread);
		if (write(STDOUT_FILENO, line, len) != len) {
			/* write may be blocked on purpose: nothing to report to */
		}
		pause_ms(interval);
	}
	return 0;
}
