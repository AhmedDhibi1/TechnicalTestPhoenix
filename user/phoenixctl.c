// SPDX-License-Identifier: GPL-2.0
/*
 * phoenixctl - userspace controller for the phoenix_mon kernel module.
 */
#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "fsm.h"
#include "phx_user.h"

static volatile sig_atomic_t stop;

static void on_signal(int sig)
{
	(void)sig;
	stop = 1;
}

static void usage(const char *prog)
{
	printf("Usage: %s [MODE] [OPTIONS]\n"
	       "\n"
	       "Modes (at most one):\n"
	       "  --off              disable the module\n"
	       "  --log              log open/read/write calls\n"
	       "  --block            block --syscall for the process --pid\n"
	       "\n"
	       "Options:\n"
	       "  --syscall <name>   open, read or write\n"
	       "  --pid <pid>        target process (0 = all processes, log mode only)\n"
	       "  --file <fsm.json>  run the FSM described in the file (requires --log)\n"
	       "  --watch            print the events reported by the module until Ctrl-C\n"
	       "  --status           print the current module configuration\n"
	       "  --help             show this help\n"
	       "\n"
	       "The full log is available in %s.\n",
	       prog, PHX_PROC_LOG_PATH);
}

static int parse_pid(const char *arg, int *pid)
{
	char *end;
	long val;

	errno = 0;
	val = strtol(arg, &end, 10);
	if (errno || *end || end == arg || val < 0 || val > 0x3fffffff)
		return -1;
	*pid = (int)val;
	return 0;
}

static int watch_events(int fd)
{
	struct phx_event ev;
	char desc[512];

	printf("[phoenixctl] watching events, Ctrl-C to stop\n");
	while (!stop) {
		ssize_t n = read(fd, &ev, sizeof(ev));

		if (n < 0) {
			if (errno == EINTR)
				continue;
			perror("read");
			return -1;
		}
		phx_format_event(&ev, desc, sizeof(desc));
		printf("[event #%llu] %s\n", (unsigned long long)ev.seq, desc);
	}
	return 0;
}

int main(int argc, char **argv)
{
	enum { OPT_OFF = 256, OPT_LOG, OPT_BLOCK, OPT_SYSCALL, OPT_PID, OPT_FILE,
	       OPT_WATCH, OPT_STATUS, OPT_HELP };
	static const struct option opts[] = {
		{ "off",     no_argument,       NULL, OPT_OFF },
		{ "log",     no_argument,       NULL, OPT_LOG },
		{ "block",   no_argument,       NULL, OPT_BLOCK },
		{ "syscall", required_argument, NULL, OPT_SYSCALL },
		{ "pid",     required_argument, NULL, OPT_PID },
		{ "file",    required_argument, NULL, OPT_FILE },
		{ "watch",   no_argument,       NULL, OPT_WATCH },
		{ "status",  no_argument,       NULL, OPT_STATUS },
		{ "help",    no_argument,       NULL, OPT_HELP },
		{ NULL, 0, NULL, 0 },
	};
	int mode = -1, modes = 0, pid = -1, watch = 0, status = 0, opt, fd, ret = 0;
	unsigned int syscall = PHX_SYS_NONE;
	const char *file = NULL;
	struct phx_config cfg;
	struct fsm fsm = { 0 };
	struct sigaction sa;

	setvbuf(stdout, NULL, _IOLBF, 0);

	while ((opt = getopt_long(argc, argv, "", opts, NULL)) != -1) {
		switch (opt) {
		case OPT_OFF:
		case OPT_LOG:
		case OPT_BLOCK:
			mode = opt - OPT_OFF;
			modes++;
			break;
		case OPT_SYSCALL:
			if (phx_syscall_parse(optarg, &syscall)) {
				fprintf(stderr, "invalid syscall '%s' (open, read, write)\n", optarg);
				return 1;
			}
			break;
		case OPT_PID:
			if (parse_pid(optarg, &pid)) {
				fprintf(stderr, "invalid pid '%s'\n", optarg);
				return 1;
			}
			break;
		case OPT_FILE:
			file = optarg;
			break;
		case OPT_WATCH:
			watch = 1;
			break;
		case OPT_STATUS:
			status = 1;
			break;
		case OPT_HELP:
			usage(argv[0]);
			return 0;
		default:
			usage(argv[0]);
			return 1;
		}
	}

	if (optind < argc || argc == 1) {
		usage(argv[0]);
		return 1;
	}
	if (modes > 1) {
		fprintf(stderr, "--off, --log and --block are mutually exclusive\n");
		return 1;
	}
	if (file && mode != PHX_MODE_LOG) {
		fprintf(stderr, "--file can only be used together with --log\n");
		return 1;
	}
	if (file && syscall != PHX_SYS_NONE) {
		fprintf(stderr, "--syscall cannot be combined with --file: the FSM states select the syscall\n");
		return 1;
	}
	if (file && watch) {
		fprintf(stderr, "--watch cannot be combined with --file\n");
		return 1;
	}

	/* Validate the FSM before changing anything in the module. */
	if (file && fsm_load(file, &fsm))
		return 1;

	fd = phx_dev_open();
	if (fd < 0) {
		fsm_free(&fsm);
		return 1;
	}

	/* Target and syscall first, so that entering block mode is validated against them. */
	if (pid >= 0) {
		if (phx_set_pid(fd, pid))
			goto fail;
		printf("[phoenixctl] target pid set to %d\n", pid);
	}
	if (syscall != PHX_SYS_NONE) {
		if (phx_set_syscall(fd, syscall))
			goto fail;
		printf("[phoenixctl] syscall set to %s\n", phx_syscall_str(syscall));
	}
	if (mode >= 0 && !file) {
		if (phx_set_mode(fd, mode)) {
			if (mode == PHX_MODE_BLOCK && errno == EINVAL)
				fprintf(stderr, "block mode needs a syscall (--syscall) and a target (--pid)\n");
			goto fail;
		}
		printf("[phoenixctl] mode set to %s\n", phx_mode_str(mode));
	}

	if (phx_get_config(fd, &cfg))
		goto fail;
	if (status || mode >= 0 || pid >= 0 || syscall != PHX_SYS_NONE)
		phx_print_config(&cfg);

	if (file || watch) {
		memset(&sa, 0, sizeof(sa));
		sa.sa_handler = on_signal;	/* no SA_RESTART: interrupt the blocking read() */
		sigaction(SIGINT, &sa, NULL);
		sigaction(SIGTERM, &sa, NULL);

		if (file)
			ret = fsm_run(fd, &fsm, &stop);
		else
			ret = watch_events(fd);
		if (ret)
			goto fail;
		if (!phx_get_config(fd, &cfg))
			phx_print_config(&cfg);
	}

	fsm_free(&fsm);
	close(fd);
	return 0;
fail:
	fsm_free(&fsm);
	close(fd);
	return 1;
}
