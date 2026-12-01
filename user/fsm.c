// SPDX-License-Identifier: GPL-2.0
/*
 * FSM description format:
 *
 *   { "states": ["open", "read", "write"] }
 *
 * or, with explicit state names:
 *
 *   { "states": [ { "name": "A", "syscall": "open" }, ... ] }
 *
 * States are visited in order; the last state loops back to the first.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <json-c/json.h>

#include "fsm.h"
#include "phx_user.h"

static int fsm_parse_state(json_object *item, size_t idx, struct fsm_state *st)
{
	json_object *jname = NULL, *jsys = NULL;
	const char *sys;

	if (json_object_is_type(item, json_type_string)) {
		jsys = item;
	} else if (json_object_is_type(item, json_type_object)) {
		json_object_object_get_ex(item, "syscall", &jsys);
		json_object_object_get_ex(item, "name", &jname);
	}
	if (!jsys || !json_object_is_type(jsys, json_type_string)) {
		fprintf(stderr, "state %zu: expected a syscall string or {\"syscall\": ...}\n", idx);
		return -1;
	}

	sys = json_object_get_string(jsys);
	if (phx_syscall_parse(sys, &st->syscall)) {
		fprintf(stderr, "state %zu: unknown syscall \"%s\" (open, read, write)\n", idx, sys);
		return -1;
	}
	if (jname && json_object_is_type(jname, json_type_string))
		snprintf(st->name, sizeof(st->name), "%s", json_object_get_string(jname));
	else
		snprintf(st->name, sizeof(st->name), "S%zu", idx);
	return 0;
}

int fsm_load(const char *path, struct fsm *fsm)
{
	json_object *root, *states;
	size_t i, n;
	int ret = -1;

	memset(fsm, 0, sizeof(*fsm));

	root = json_object_from_file(path);
	if (!root) {
		fprintf(stderr, "cannot parse %s: %s\n", path, json_util_get_last_err());
		return -1;
	}

	if (!json_object_object_get_ex(root, "states", &states) ||
	    !json_object_is_type(states, json_type_array)) {
		fprintf(stderr, "%s: missing \"states\" array\n", path);
		goto out;
	}

	n = json_object_array_length(states);
	if (n == 0) {
		fprintf(stderr, "%s: the FSM has no state\n", path);
		goto out;
	}

	fsm->states = calloc(n, sizeof(*fsm->states));
	if (!fsm->states) {
		perror("calloc");
		goto out;
	}
	fsm->count = n;

	for (i = 0; i < n; i++) {
		if (fsm_parse_state(json_object_array_get_idx(states, i), i, &fsm->states[i]))
			goto out;
	}
	ret = 0;
out:
	json_object_put(root);
	if (ret)
		fsm_free(fsm);
	return ret;
}

void fsm_free(struct fsm *fsm)
{
	free(fsm->states);
	fsm->states = NULL;
	fsm->count = 0;
}

static void fsm_print_state(const struct fsm *fsm, size_t cur)
{
	printf("[FSM] current state: %s (%zu/%zu), mode=log, watching %s\n",
	       fsm->states[cur].name, cur + 1, fsm->count,
	       phx_syscall_str(fsm->states[cur].syscall));
}

int fsm_run(int fd, const struct fsm *fsm, volatile sig_atomic_t *stop)
{
	unsigned long transitions = 0;
	struct phx_event ev;
	char desc[512];
	size_t cur = 0, i;

	printf("[FSM] loaded %zu states:", fsm->count);
	for (i = 0; i < fsm->count; i++)
		printf(" %s(%s)", fsm->states[i].name, phx_syscall_str(fsm->states[i].syscall));
	printf("\n");

	if (phx_set_syscall(fd, fsm->states[0].syscall) || phx_set_mode(fd, PHX_MODE_LOG))
		return -1;
	fsm_print_state(fsm, cur);

	while (!*stop) {
		ssize_t n = read(fd, &ev, sizeof(ev));
		uint64_t now = phx_now_ns();
		size_t next;

		if (n < 0) {
			if (errno == EINTR)
				continue;
			perror("read");
			return -1;
		}
		if ((size_t)n != sizeof(ev)) {
			fprintf(stderr, "short read from device (%zd bytes)\n", n);
			return -1;
		}
		/* Event recorded just before the previous transition took effect. */
		if (ev.syscall != fsm->states[cur].syscall)
			continue;

		phx_format_event(&ev, desc, sizeof(desc));
		printf("[FSM] observed %s: %s\n", phx_syscall_str(ev.syscall), desc);
		printf("[FSM] reaction latency: %.1f us (event #%llu)\n",
		       (now - ev.ts_ns) / 1000.0, (unsigned long long)ev.seq);

		next = (cur + 1) % fsm->count;
		if (phx_set_syscall(fd, fsm->states[next].syscall))
			return -1;
		transitions++;
		printf("[FSM] transition %s -> %s%s\n", fsm->states[cur].name,
		       fsm->states[next].name, next == 0 ? " (loop back to first state)" : "");
		cur = next;
		fsm_print_state(fsm, cur);
	}

	printf("[FSM] stopped after %lu transitions\n", transitions);
	return 0;
}
