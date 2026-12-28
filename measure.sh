#!/bin/bash
set -euC
runner=$(realpath "$0")
python=$(dirname "$runner")/.venv/bin/python
test -x "$python" || { echo "Create .venv in the source directory before measuring." >&2; exit 1; }
target=${BENCHMARK_TARGET:-multi_update}
case "$target" in multi_update|ping_pong) ;; *) echo "Unknown benchmark target" >&2; exit 2 ;; esac
binary=$(dirname "$runner")/build/$target
test -x "$binary"
cpu=/sys/devices/system/cpu/cpu4
test "$#" = 0 || { echo "Run bash $runner without arguments in a fresh directory." >&2; exit 2; }
for file in initial final before after results.json console.txt; do
    if [ -e "$file" ] || [ -L "$file" ]; then
        echo "$file already exists; use a fresh directory." >&2
        exit 1
    fi
done
repetitions=${BENCHMARK_REPETITIONS:-10}
[[ "$repetitions" =~ ^[1-9][0-9]*$ ]] || { echo "Invalid BENCHMARK_REPETITIONS" >&2; exit 2; }
latency-mode status > initial
cat initial
grep -q 'No managed session' initial
grep -q 'CPU 4 ' initial
if grep -E 'CPU [^4]' initial; then exit 1; fi
test "$(cat /sys/devices/system/cpu/nohz_full)" = 4-6
test "$(cat /sys/devices/system/machinecheck/machinecheck4/check_interval)" = 0
test "$(grep -c mitigations=off /proc/cmdline)" = 1
grep -oE 'mitigations=off|nohz_full=[^ ]+|rcu_nocb_poll' /proc/cmdline
grep HugePages_ /proc/meminfo
test "$(ulimit -Sl)" = 25165824
test "$(ulimit -Hl)" = 25165824
sleep 6
for i in {1..30}; do
    if [ "$(cat /sys/class/hwmon/hwmon2/temp1_input)" -le 45000 ]; then break; fi
    sleep 1
done
cat /sys/class/hwmon/hwmon2/temp1_input
test "$(cat /sys/class/hwmon/hwmon2/temp1_input)" -le 46000
sha256sum "$binary"
rc=0
latency-mode run -- bash -c '
    set -euC
    state() {
        cat "$1/thermal_throttle/"{core,package}_throttle_count
        cat "$1/acpi_cppc/feedback_ctrs"
        cat /sys/class/hwmon/hwmon2/temp1_input
    }
    state "$1" > before
    rc=0
    taskset -c 4 "$2" 5 4 \
        --benchmark_min_warmup_time="$3" --benchmark_min_time="$4" \
        --benchmark_repetitions="$5" --benchmark_enable_random_interleaving=true \
        --benchmark_filter="$6" --benchmark_out_format=json --benchmark_out=/dev/fd/3 \
        3>results.json > console.txt || rc=$?
    state "$1" > after
    exit "$rc"
' _ "$cpu" "$binary" "${BENCHMARK_MIN_WARMUP_TIME:-0.5}" \
    "${BENCHMARK_MIN_TIME:-1s}" "$repetitions" "${BENCHMARK_FILTER:-.}" || rc=$?
latency-mode status > final
cat final
diff initial final
test "$rc" = 0
cat before after
diff <(head -2 before) <(head -2 after)
taskset -c 8-15 "$python" -I -c '
import json, sys
expected = int(sys.argv[1])
rows = [r for r in json.load(open("results.json"))["benchmarks"] if r["run_type"] == "iteration"]
assert rows and all(not r.get("error_occurred") and r["iterations"] > 0 for r in rows)
groups = {}
for row in rows:
    assert row.get("repetitions", 1) == expected
    groups.setdefault(row["run_name"], []).append(row.get("repetition_index", 0))
assert all(sorted(indices) == list(range(expected)) for indices in groups.values())
print(len(rows), "measurements")
' "$repetitions"
echo COMPLETE
