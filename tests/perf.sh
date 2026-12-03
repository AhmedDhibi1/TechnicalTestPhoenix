#!/bin/bash
# Performance assessment for phoenix_mon (Part 3 of the assignment).
# Run as root from the repository root after `make`:  sudo ./tests/perf.sh [iterations]
set -u

CTL=./user/phoenixctl
BENCH=./tests/bench
SAMPLE=./tests/sample_io
KO=./module/phoenix_mon.ko
ITERS=${1:-200000}
TMP=$(mktemp -d)

cleanup() {
	kill $(jobs -p) 2>/dev/null
	wait 2>/dev/null
	lsmod | grep -q '^phoenix_mon' && rmmod phoenix_mon
	rm -rf "$TMP"
}
trap cleanup EXIT

[ "$(id -u)" -eq 0 ] || { echo "must be run as root" >&2; exit 1; }
for f in "$CTL" "$BENCH" "$SAMPLE" "$KO"; do
	[ -e "$f" ] || { echo "missing $f: run make first" >&2; exit 1; }
done
lsmod | grep -q '^phoenix_mon' && rmmod phoenix_mon

# Runs the benchmark; $1 is a shell snippet executed with $BPID set to the
# benchmark pid, during the start delay, to configure the module.
run_bench() {
	local label=$1 setup=$2
	"$BENCH" "$ITERS" 500 >"$TMP/bench.out" &
	local bpid=$!
	until grep -q '^pid=' "$TMP/bench.out" 2>/dev/null; do sleep 0.01; done
	BPID=$bpid eval "$setup"
	wait "$bpid"
	printf '%-36s %s\n' "$label" "$(tail -1 "$TMP/bench.out")"
}

echo "== Impact on a sample program ($ITERS iterations per syscall, average per call)"
run_bench "module not loaded" ":"
insmod "$KO"
run_bench "loaded, mode off" ":"
run_bench "log, other target pid" "$CTL --log --pid 1 >/dev/null"
run_bench "log, this process" "$CTL --log --pid \$BPID >/dev/null"
run_bench "log, all processes (pid 0)" "$CTL --log --pid 0 >/dev/null"
run_bench "block write, other target pid" "$CTL --block --syscall write --pid 1 >/dev/null"
run_bench "log + FSM running on this process" \
	"$CTL --off --pid \$BPID >/dev/null; ($CTL --log --pid \$BPID --file examples/fsm_open_read_write.json >/dev/null &)"
pkill -INT -f 'phoenixctl --log' 2>/dev/null
$CTL --off >/dev/null

echo
echo "== Userspace reaction latency (kernel event timestamp -> phoenixctl wake-up)"
"$SAMPLE" 200 >/dev/null &
SPID=$!
sleep 0.2
timeout -s INT 12 $CTL --log --pid "$SPID" --file examples/fsm_open_read_write.json >"$TMP/fsm.out"
kill "$SPID"
grep 'reaction latency' "$TMP/fsm.out" | awk '{ v = $4; s += v; n++;
	if (n == 1 || v < min) min = v; if (v > max) max = v }
	END { if (n) printf "%d samples: min %.1f us, avg %.1f us, max %.1f us\n", n, min, s / n, max }'
$CTL --off >/dev/null
