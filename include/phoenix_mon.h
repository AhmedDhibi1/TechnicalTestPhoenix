/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Interface shared by the phoenix_mon kernel module and its userspace tools.
 * Only fixed-size __u32/__s32/__u64 types are used so that the layout is
 * identical on both sides of the ioctl()/read() boundary.
 */
#ifndef PHOENIX_MON_H
#define PHOENIX_MON_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define PHX_DEVICE_PATH		"/dev/phoenix_mon"
#define PHX_PROC_LOG_PATH	"/proc/phoenix_mon/log"

#define PHX_COMM_LEN		16
#define PHX_PATH_LEN		256

enum phx_mode {
	PHX_MODE_OFF = 0,
	PHX_MODE_LOG = 1,
	PHX_MODE_BLOCK = 2,
};

enum phx_syscall {
	PHX_SYS_NONE = 0,
	PHX_SYS_OPEN = 1,	/* open(2) and openat(2) */
	PHX_SYS_READ = 2,
	PHX_SYS_WRITE = 3,
};

struct phx_config {
	__u32 mode;
	__u32 syscall;
	__s32 pid;		/* target thread-group id, 0 = none/all */
	__u32 reserved;
};

#define PHX_EV_NOTIFY	(1U << 0)	/* delivered to readers of the device */
#define PHX_EV_BLOCKED	(1U << 1)	/* the call was forced to fail */

struct phx_event {
	__u64 seq;
	__u64 ts_ns;			/* CLOCK_MONOTONIC */
	__s32 tgid;
	__s32 pid;
	__u32 syscall;			/* enum phx_syscall */
	__u32 nr;			/* x86-64 syscall number */
	__u32 flags;
	__u32 reserved;
	__u64 args[4];
	char comm[PHX_COMM_LEN];
	char path[PHX_PATH_LEN];	/* open/openat only */
};

#define PHX_IOC_MAGIC		'P'
#define PHX_IOC_SET_MODE	_IOW(PHX_IOC_MAGIC, 1, __u32)
#define PHX_IOC_SET_SYSCALL	_IOW(PHX_IOC_MAGIC, 2, __u32)
#define PHX_IOC_SET_PID		_IOW(PHX_IOC_MAGIC, 3, __s32)
#define PHX_IOC_GET_CONFIG	_IOR(PHX_IOC_MAGIC, 4, struct phx_config)

#endif /* PHOENIX_MON_H */
