#!/bin/bash
set -euC
runner=$(realpath "$0")
root=$(dirname "$(dirname "$runner")")
python=$root/.venv/bin/python
test -x "$python" || { echo "Create .venv in the source directory before measuring." >&2; exit 1; }
target=${BENCHMARK_TARGET:-multi_update}
case "$target" in multi_update|ping_pong) ;; *) echo "Unknown benchmark target" >&2; exit 2 ;; esac
binary=$root/build/$target
test -x "$binary"
cpu=/sys/devices/system/cpu/cpu4
for sensor in /sys/class/hwmon/hwmon*; do
    if [ "$(cat "$sensor/name")" = coretemp ]; then temperature=$sensor/temp1_input; fi
done
test -r "$temperature"

# Every distinct speed limit, and whether every sleep state is off. The shared-link (uncore) limits are only recorded.
power_state() {
    echo "core kHz limits: $(cat /sys/devices/system/cpu/cpu*/cpufreq/scaling_{min,max}_freq | sort -u | xargs)"
    echo "sleep states disabled: $(cat /sys/devices/system/cpu/cpu*/cpuidle/state[123]/disable | sort -u | xargs)"
    grep -H . /sys/devices/system/cpu/intel_uncore_frequency/*/{min,max}_freq_khz 2>/dev/null || true
}
test "$#" = 0 || { echo "Run bash $runner without arguments in a fresh directory." >&2; exit 2; }
for file in initial final before after results.json console.txt; do
    if [ -e "$file" ] || [ -L "$file" ]; then
        echo "$file already exists; use a fresh directory." >&2
        exit 1
    fi
done
repetitions=${BENCHMARK_REPETITIONS:-10}
[[ "$repetitions" =~ ^[1-9][0-9]*$ ]] || { echo "Invalid BENCHMARK_REPETITIONS" >&2; exit 2; }
power_state > initial
cat initial
grep -qx 'core kHz limits: 3000000' initial
grep -qx 'sleep states disabled: 1' initial
test "$(cat /sys/devices/system/cpu/nohz_full)" = 4-6
test "$(cat /sys/devices/system/machinecheck/machinecheck4/check_interval)" = 0
test "$(grep -c mitigations=off /proc/cmdline)" = 1
grep -oE 'mitigations=off|nohz_full=[^ ]+|rcu_nocb_poll' /proc/cmdline
grep HugePages_ /proc/meminfo
test "$(ulimit -Sl)" = 25165824
test "$(ulimit -Hl)" = 25165824
sleep 6
cat "$temperature"
sha256sum "$binary"
rc=0
state() {
    cat "$cpu/thermal_throttle/"{core,package}_throttle_count
    cat "$cpu/acpi_cppc/feedback_ctrs"
    cat "$temperature"
}
state > before
taskset -c 4 "$binary" 5 4 \
    --benchmark_min_warmup_time="${BENCHMARK_MIN_WARMUP_TIME:-0.5}" --benchmark_min_time="${BENCHMARK_MIN_TIME:-1s}" \
    --benchmark_repetitions="$repetitions" --benchmark_enable_random_interleaving=true \
    --benchmark_filter="${BENCHMARK_FILTER:-.}" --benchmark_out_format=json --benchmark_out=/dev/fd/3 \
    3>results.json > console.txt || rc=$?
state > after
power_state > final
cat final
diff initial final
test "$rc" = 0
cat before after
diff <(head -2 before) <(head -2 after)
taskset -c 0-3,7 "$python" -I -c '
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
