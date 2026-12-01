# phoenix_mon — kprobe-based syscall monitor and controller

Technical test for the Security Research Lab (Concordia University), related to the
Phoenix paper (Kermabon-Bobinnec et al., NDSS 2024). The assignment is described in
[`TechnicalTestPhoenix.pdf`](TechnicalTestPhoenix.pdf).

The project has two parts:

- **`phoenix_mon`**, a Linux kernel module that uses **kprobes** on the `open`/`openat`,
  `read` and `write` system calls. It has three runtime modes:
  - **off:** the probes are disabled and the module does nothing.
  - **log:** every call made by the target process is recorded with its arguments. The log
    is readable as a text file at `/proc/phoenix_mon/log`.
  - **block:** one chosen syscall fails with `-EPERM` for one chosen process.
- **`phoenixctl`**, a userspace utility in C. It configures the module through **ioctl**
  on `/dev/phoenix_mon`. With `--file`, it drives a finite state machine (FSM) described
  in a JSON file, advancing each time the module reports the watched syscall.

> Status: work in progress, following the roadmap below.

## Requirements (from the assignment)

| Part | Requirement |
|------|-------------|
| 0 | Describe the development environment (distribution, kernel, VM, resources). |
| 1 | Kernel module using kprobes, with modes `off` / `log` / `block`. Log open/read/write with the process and the arguments. Block one syscall for one process. Syscall, process and mode are set at runtime via ioctl. |
| 2 | C utility with `--syscall <name>`, `--block`, `--log`, `--off` and `--file <fsm.json>` (`--file` only with `--log`). The FSM state "A" means log mode watching syscall A; the FSM advances after A is observed once and loops back from the last state. Console reporting with printf. |
| 3 | List the design choices that affect performance, with alternatives. Measure the userspace reaction latency and the overhead on a sample program. |
| Report | Thought process, design choices, snippets, captures and links. Concise and presentable. |

### Interpretation of ambiguous points

| Point | Interpretation |
|-------|----------------|
| "open, read, or call" (block mode) | Read as open, read or **write**. |
| "open" syscall | `open` and `openat`. glibc's `open()` issues `openat` on x86-64. |
| Selecting "a particular process" | By PID (thread-group id), set through ioctl with an additional `--pid` flag. |
| Log scope | Only the target process when a PID is set. All processes except the controller when the PID is 0. |
| "Log to a simple file" | Entries are kept in an in-kernel ring buffer and exposed as the text file `/proc/phoenix_mon/log`. The kprobe handlers run in atomic context, where writing to a filesystem directly is not possible. |
| Blocking | The syscall body is skipped and the call returns `-EPERM`. |

## Planned repository layout

```
include/phoenix_mon.h     shared ioctl/event definitions (kernel <-> user ABI)
module/phoenix_mon.c      kernel module
module/Makefile           Kbuild makefile
user/phoenixctl.c         command-line utility
user/fsm.c, user/fsm.h    JSON FSM parsing and execution
examples/*.json           FSM examples
tests/                    sample programs, functional and performance scripts
REPORT.md                 assignment report (Parts 0-3)
```

## Development environment

The module is built and tested inside an Ubuntu 24.04 virtual machine (Multipass on KVM),
as recommended by the assignment. A faulty kernel module can then only crash the VM, not
the host. The exact environment details are in the report (Part 0).

## Roadmap

Deadline: **Thursday, December 3, 2026, 23:59 (Montreal time)**.

### Day 1 — Tuesday, December 1: environment, kernel module, utility

| Task | Done when |
|------|-----------|
| Repository setup: README, `.gitignore`, git remote | Repository initialised and the plan committed. |
| VM setup: Multipass VM, build tools, kernel headers, json-c | A test module builds and loads inside the VM. |
| Module core: shared header, kprobes, ioctl interface, ring buffer, `/proc` and `/dev` interfaces | Builds without warnings. `insmod`/`rmmod` leave no errors in `dmesg`. `/proc/phoenix_mon/log` shows the open/read/write calls of the target PID with their arguments. |
| Block mode | The target process gets `EPERM` on the selected syscall. Other syscalls and other processes are unaffected. |
| `phoenixctl` utility and FSM | All flags work. The FSM loops open → read → write → open on a sample program, printing each transition. |

### Day 2 — Wednesday, December 2: tests, performance, documentation

| Task | Done when |
|------|-----------|
| Functional test script | Each mode and each error case is checked automatically in the VM. |
| Performance benchmarks | Reaction latency and per-syscall overhead are measured for each configuration (no module, off, log, block). |
| Report (`REPORT.md`) | Parts 0–3 written. Every number comes from a run in the VM. |
| Code documentation | Detailed code guide and full codebase listing, consistent with the final code. |
| Final validation | A fresh clone builds and passes the tests in the VM. Pushed to GitHub. |

### Thursday, December 3: buffer

Reserved for fixes and the final review before the deadline.
