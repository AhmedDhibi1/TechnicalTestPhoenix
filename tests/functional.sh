#!/bin/bash
# Functional tests for phoenix_mon and phoenixctl.
# Run as root from the repository root after `make`:  sudo ./tests/functional.sh
set -u

CTL=./user/phoenixctl
SAMPLE=./tests/sample_io
KO=./module/phoenix_mon.ko
LOG=/proc/phoenix_mon/log
TMP=$(mktemp -d)
PASS=0
FAIL=0
PIDS=()

check() {
	local desc=$1
	shift
	if "$@" >/dev/null 2>&1; then
		echo "PASS  $desc"
		PASS=$((PASS + 1))
	else
		echo "FAIL  $desc"
		FAIL=$((FAIL + 1))
	fi
}

start_sample() {
	"$SAMPLE" 100 >"$1" 2>&1 &
	SAMPLE_PID=$!
	PIDS+=("$SAMPLE_PID")
	sleep 0.2
}

cleanup() {
	for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done
	wait 2>/dev/null
	lsmod | grep -q '^phoenix_mon' && rmmod phoenix_mon
	rm -rf "$TMP"
}
trap cleanup EXIT

if [ "$(id -u)" -ne 0 ]; then
	echo "must be run as root" >&2
	exit 1
fi
for f in "$CTL" "$SAMPLE" "$KO"; do
	[ -e "$f" ] || { echo "missing $f: run make first" >&2; exit 1; }
done
lsmod | grep -q '^phoenix_mon' && rmmod phoenix_mon
dmesg -C

echo "== loading"
check "insmod succeeds" insmod "$KO"
check "/dev/phoenix_mon exists" test -c /dev/phoenix_mon
check "$LOG exists" test -f "$LOG"
check "initial mode is off" bash -c "$CTL --status | grep -q 'mode=off'"
check "probes disabled in off mode" bash -c \
	"[ \$(grep -c '__x64_sys_\(open\|openat\|read\|write\)+0x0.*DISABLED' /sys/kernel/debug/kprobes/list) -eq 4 ]"

echo "== log mode"
start_sample "$TMP/log.out"
$CTL --log --pid "$SAMPLE_PID" >/dev/null
sleep 0.8
check "probes enabled in log mode" bash -c \
	"! grep -q '__x64_sys_read+0x0.*DISABLED' /sys/kernel/debug/kprobes/list"
check "openat logged with path" grep -q "tgid=$SAMPLE_PID .*openat(dfd=-100, path=\"/etc/hostname\"" "$LOG"
check "read logged with arguments" grep -q "tgid=$SAMPLE_PID .*read(fd=3, buf=0x[0-9a-f]*, count=64)" "$LOG"
check "write logged with arguments" grep -q "tgid=$SAMPLE_PID .*write(fd=1, " "$LOG"
check "only the target process is logged" bash -c "! grep -v 'tgid=$SAMPLE_PID ' $LOG | grep -q ."

echo "== off mode"
$CTL --off >/dev/null
n1=$(wc -l <"$LOG")
sleep 0.5
n2=$(wc -l <"$LOG")
check "nothing logged in off mode" test "$n1" -eq "$n2"
kill "$SAMPLE_PID"

for sc in read open write; do
	echo "== block $sc"
	start_sample "$TMP/block_$sc.out"
	$CTL --block --syscall "$sc" --pid "$SAMPLE_PID" >/dev/null
	sleep 0.8
	check "$sc blocked entries logged" bash -c \
		"grep 'tgid=$SAMPLE_PID ' $LOG | grep -q 'BLOCKED'"
	case $sc in
	read)  check "target sees EPERM on read" grep -q "read=Operation not permitted" "$TMP/block_$sc.out" ;;
	open)  check "target sees EPERM on open" grep -q "open=Operation not permitted" "$TMP/block_$sc.out" ;;
	write) check "target output suppressed" bash -c "[ \$(wc -l < $TMP/block_$sc.out) -le 2 ]" ;;
	esac
	check "other processes unaffected" bash -c "cat /etc/hostname | grep -q ."
	$CTL --off >/dev/null
	kill "$SAMPLE_PID"
done

echo "== FSM"
start_sample /dev/null
timeout -s INT 4 $CTL --log --pid "$SAMPLE_PID" --file examples/fsm_open_read_write.json >"$TMP/fsm.out"
check "FSM observes open" grep -q "observed open" "$TMP/fsm.out"
check "FSM transitions in order" bash -c \
	"grep 'transition' $TMP/fsm.out | head -3 | tr -d '\n' | grep -q 'S0 -> S1.*S1 -> S2.*S2 -> S0'"
check "FSM loops back to first state" grep -q "loop back to first state" "$TMP/fsm.out"
kill "$SAMPLE_PID"

echo "== argument validation"
check "--file without --log rejected" bash -c "! $CTL --file examples/fsm_open_read_write.json"
check "two modes rejected" bash -c "! $CTL --log --off"
check "unknown syscall rejected" bash -c "! $CTL --syscall close"
check "invalid pid rejected" bash -c "! $CTL --pid abc"
check "block without target rejected" bash -c "$CTL --off --pid 0 && ! $CTL --block --syscall read"
echo '{"states": ["open", "close"]}' >"$TMP/bad.json"
check "invalid FSM file rejected" bash -c "! $CTL --log --file $TMP/bad.json"

echo "== unloading"
$CTL --off >/dev/null
check "rmmod succeeds" rmmod phoenix_mon
check "no kernel warning or oops" bash -c "! dmesg | grep -qiE 'BUG|WARNING|Oops|general protection'"

echo
echo "$PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
