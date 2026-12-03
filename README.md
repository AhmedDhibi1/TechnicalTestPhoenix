# phoenix_mon

A Linux kernel module that monitors and blocks system calls with **kprobes**, and a
userspace utility, **phoenixctl**, that controls it through **ioctl**.

The module watches the `open`/`openat`, `read` and `write` system calls and has three
runtime modes:

| Mode | Behaviour |
|------|-----------|
| `off` | The probes are disabled. The module does nothing. |
| `log` | Every call made by the target process is recorded with its arguments. The log is a text file: `/proc/phoenix_mon/log`. |
| `block` | One chosen syscall fails with `EPERM` for one chosen process. Other processes are unaffected. |

`phoenixctl` changes the mode, the syscall and the target process at runtime. It can also
drive a finite state machine (FSM) described in a JSON file: in each state it waits until the
module observes the state's syscall, then moves to the next state.

The design choices, test results and performance measurements are described in the
[report](REPORT.pdf).

## Requirements

- Linux on x86-64 with `CONFIG_KPROBES=y`. Tested on Ubuntu 24.04 (kernel 6.8).
- Root access to load the module. Secure Boot must be disabled, or the module must be
  signed.
- Build tools, the headers of the running kernel, and json-c:

  ```bash
  sudo apt-get install build-essential linux-headers-$(uname -r) libjson-c-dev
  ```

The module hooks system calls of every process, so using a virtual machine is recommended.

## Build

```bash
git clone https://github.com/AhmedDhibi1/TechnicalTestPhoenix.git
cd TechnicalTestPhoenix
make
```

This builds:

| Output | Description |
|--------|-------------|
| `module/phoenix_mon.ko` | the kernel module |
| `user/phoenixctl` | the control utility |
| `tests/sample_io` | a sample target program (one open, read and write per cycle) |
| `tests/bench` | a syscall latency benchmark |

`make clean` removes them.

> The kernel build system does not support spaces in the project path. If the project is in
> a folder shared with a VM, copy it to a local directory before building, since shared
> folders may reject the hidden files the build creates.

## Quick start

```bash
sudo insmod module/phoenix_mon.ko        # the module starts in off mode
./tests/sample_io 1000 &                 # a target program; it prints its pid
```

**Log the target's system calls:**

```bash
sudo ./user/phoenixctl --log --pid <PID>
sudo cat /proc/phoenix_mon/log
```
```
[528.433178] tgid=53590 pid=53590 comm=sample_io read(fd=3, buf=0x7ffc6e617070, count=64)
[529.433829] tgid=53590 pid=53590 comm=sample_io write(fd=1, buf=0x7ffc6e6170b0, count=34)
[530.434032] tgid=53590 pid=53590 comm=sample_io openat(dfd=-100, path="/etc/hostname", flags=0x0, mode=00)
```

To save the log to a file: `sudo cat /proc/phoenix_mon/log > phoenix.log`.

**Block a syscall for the target:**

```bash
sudo ./user/phoenixctl --block --syscall read --pid <PID>
```

The target's `read()` calls now fail with `Operation not permitted`. Blocked attempts appear in
the log with `= BLOCKED`.

**Run an FSM** (log mode only; stop with Ctrl-C):

```bash
sudo ./user/phoenixctl --log --pid <PID> --file examples/fsm_open_read_write.json
```
```
[FSM] current state: S0 (1/3), mode=log, watching open
[FSM] observed open: pid=4695 tid=4695 comm=sample_io openat(dfd=-100, path="/etc/hostname", flags=0x0, mode=00)
[FSM] reaction latency: 60.9 us (event #2)
[FSM] transition S0 -> S1
[FSM] current state: S1 (2/3), mode=log, watching read
```

**Stop and unload:**

```bash
sudo ./user/phoenixctl --off
kill %1
sudo rmmod phoenix_mon
```

## phoenixctl options

| Option | Description |
|--------|-------------|
| `--off`, `--log`, `--block` | Set the module mode (only one at a time). |
| `--syscall <open\|read\|write>` | Syscall to block (block mode) or to watch (log mode). |
| `--pid <pid>` | Target process. `0` means all processes (log mode only). |
| `--file <fsm.json>` | Run the FSM described in the file. Only valid with `--log`. |
| `--watch` | Print the events reported by the module until Ctrl-C. |
| `--status` | Print the current module configuration. |
| `--help` | Show the help. |

Block mode requires both a syscall and a pid. All options are applied in one command, for
example `--block --syscall write --pid 1234`.

## FSM file format

A list of syscalls, visited in order and looping back to the first:

```json
{ "states": ["open", "read", "write"] }
```

or named states:

```json
{
  "states": [
    { "name": "A", "syscall": "open" },
    { "name": "B", "syscall": "write" },
    { "name": "C", "syscall": "read" }
  ]
}
```

Examples are in [`examples/`](examples/).

## Tests

```bash
sudo ./tests/functional.sh    # automated checks of every mode, the FSM and error cases
sudo ./tests/perf.sh          # syscall overhead per mode and FSM reaction latency
```

Kernel messages from the module: `sudo dmesg | grep phoenix_mon`.

## Repository layout

```
include/phoenix_mon.h   interface shared by the module and the utility (ioctl, event format)
module/                 kernel module and its Kbuild makefile
user/                   phoenixctl: command line, ioctl helpers, JSON FSM
examples/               FSM description files
tests/                  sample program, benchmark, functional and performance scripts
REPORT.pdf              assignment report
```

## Troubleshooting

| Problem | Solution |
|---------|----------|
| `insmod: Invalid module format` | The module was built for another kernel. Run `make clean && make` on the target machine. |
| `insmod: Key was rejected by service` | Secure Boot requires signed modules. Disable it or sign the module. |
| `cannot open /dev/phoenix_mon` | Load the module first, and run `phoenixctl` with `sudo`. |
| `ioctl SET_MODE failed: Invalid argument` with `--block` | Give both `--syscall` and `--pid`. |
| `rmmod: Module phoenix_mon is in use` | Stop any running `phoenixctl --watch` or FSM first. |
