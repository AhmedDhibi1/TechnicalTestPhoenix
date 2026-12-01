// SPDX-License-Identifier: GPL-2.0
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <time.h>

#include "phx_user.h"

static const char *const mode_names[] = { "off", "log", "block" };
static const char *const syscall_names[] = { "none", "open", "read", "write" };

const char *phx_mode_str(unsigned int mode)
{
	return mode < 3 ? mode_names[mode] : "unknown";
}

const char *phx_syscall_str(unsigned int syscall)
{
	return syscall < 4 ? syscall_names[syscall] : "unknown";
}

int phx_syscall_parse(const char *name, unsigned int *syscall)
{
	unsigned int i;

	for (i = PHX_SYS_OPEN; i <= PHX_SYS_WRITE; i++) {
		if (!strcmp(name, syscall_names[i])) {
			*syscall = i;
			return 0;
		}
	}
	return -1;
}

int phx_dev_open(void)
{
	int fd = open(PHX_DEVICE_PATH, O_RDONLY | O_CLOEXEC);

	if (fd < 0) {
		fprintf(stderr, "cannot open %s: %s\n", PHX_DEVICE_PATH, strerror(errno));
		if (errno == ENOENT)
			fprintf(stderr, "is the module loaded? (sudo insmod module/phoenix_mon.ko)\n");
		else if (errno == EACCES)
			fprintf(stderr, "the device is root-only: run with sudo\n");
	}
	return fd;
}

static int phx_ioctl(int fd, unsigned long cmd, void *arg, const char *what)
{
	if (ioctl(fd, cmd, arg) < 0) {
		int err = errno;

		fprintf(stderr, "ioctl %s failed: %s\n", what, strerror(err));
		errno = err;	/* callers inspect errno */
		return -1;
	}
	return 0;
}

int phx_set_mode(int fd, unsigned int mode)
{
	__u32 val = mode;

	return phx_ioctl(fd, PHX_IOC_SET_MODE, &val, "SET_MODE");
}

int phx_set_syscall(int fd, unsigned int syscall)
{
	__u32 val = syscall;

	return phx_ioctl(fd, PHX_IOC_SET_SYSCALL, &val, "SET_SYSCALL");
}

int phx_set_pid(int fd, int pid)
{
	__s32 val = pid;

	return phx_ioctl(fd, PHX_IOC_SET_PID, &val, "SET_PID");
}

int phx_get_config(int fd, struct phx_config *cfg)
{
	return phx_ioctl(fd, PHX_IOC_GET_CONFIG, cfg, "GET_CONFIG");
}

void phx_print_config(const struct phx_config *cfg)
{
	printf("[phoenixctl] module: mode=%s syscall=%s pid=%d%s\n",
	       phx_mode_str(cfg->mode), phx_syscall_str(cfg->syscall), cfg->pid,
	       cfg->pid ? "" : " (all processes)");
}

uint64_t phx_now_ns(void)
{
	struct timespec ts;

	/* Same clock as ktime_get_ns() in the module. */
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ULL + ts.tv_nsec;
}

void phx_format_event(const struct phx_event *ev, char *buf, size_t len)
{
	int n = snprintf(buf, len, "pid=%d tid=%d comm=%.16s ", ev->tgid, ev->pid, ev->comm);

	if (n < 0 || (size_t)n >= len)
		return;
	buf += n;
	len -= n;

	switch (ev->nr) {
	case SYS_openat:
		snprintf(buf, len, "openat(dfd=%d, path=\"%s\", flags=0x%llx, mode=0%llo)%s",
			 (int)ev->args[0], ev->path, (unsigned long long)ev->args[2],
			 (unsigned long long)ev->args[3],
			 (ev->flags & PHX_EV_BLOCKED) ? " = BLOCKED" : "");
		break;
	case SYS_open:
		snprintf(buf, len, "open(path=\"%s\", flags=0x%llx, mode=0%llo)%s",
			 ev->path, (unsigned long long)ev->args[1],
			 (unsigned long long)ev->args[2],
			 (ev->flags & PHX_EV_BLOCKED) ? " = BLOCKED" : "");
		break;
	default:
		snprintf(buf, len, "%s(fd=%d, buf=0x%llx, count=%llu)%s",
			 ev->nr == SYS_read ? "read" : "write", (int)ev->args[0],
			 (unsigned long long)ev->args[1], (unsigned long long)ev->args[2],
			 (ev->flags & PHX_EV_BLOCKED) ? " = BLOCKED" : "");
	}
}
