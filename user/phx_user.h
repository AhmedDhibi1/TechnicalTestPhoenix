/* SPDX-License-Identifier: GPL-2.0 */
#ifndef PHX_USER_H
#define PHX_USER_H

#include <stddef.h>
#include <stdint.h>

#include "phoenix_mon.h"

const char *phx_mode_str(unsigned int mode);
const char *phx_syscall_str(unsigned int syscall);
int phx_syscall_parse(const char *name, unsigned int *syscall);

int phx_dev_open(void);
int phx_set_mode(int fd, unsigned int mode);
int phx_set_syscall(int fd, unsigned int syscall);
int phx_set_pid(int fd, int pid);
int phx_get_config(int fd, struct phx_config *cfg);
void phx_print_config(const struct phx_config *cfg);

uint64_t phx_now_ns(void);
void phx_format_event(const struct phx_event *ev, char *buf, size_t len);

#endif /* PHX_USER_H */
