/* SPDX-License-Identifier: GPL-2.0 */
#ifndef PHX_FSM_H
#define PHX_FSM_H

#include <signal.h>
#include <stddef.h>

#define FSM_NAME_LEN	32

struct fsm_state {
	char name[FSM_NAME_LEN];
	unsigned int syscall;	/* enum phx_syscall */
};

struct fsm {
	size_t count;
	struct fsm_state *states;
};

int fsm_load(const char *path, struct fsm *fsm);
void fsm_free(struct fsm *fsm);
int fsm_run(int fd, const struct fsm *fsm, volatile sig_atomic_t *stop);

#endif /* PHX_FSM_H */
