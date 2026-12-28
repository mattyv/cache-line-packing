#!/bin/bash
# Three launches of the 26 Dec mailbox test, same program and settings, on the permanent 3.0 GHz setup.
set -eu
src=$1; out=$2; mkdir -p "$out"
export BENCHMARK_TARGET=ping_pong
export BENCHMARK_FILTER='^ping/(5to4|4to5)/(rtt/(empty/[0-7]|(rotating_)?(raw|auto|padded)/(12|13))|one_way/(rotating_)?(raw|auto|padded)/(1|4|10|11|12|13|32))/'
export BENCHMARK_MIN_WARMUP_TIME=0.03 BENCHMARK_MIN_TIME=0.06s BENCHMARK_REPETITIONS=3
for i in 1 2 3; do
    mkdir "$out/$i"; cd "$out/$i"; cat /proc/interrupts > irq0; rc=0
    script -qec "bash $src/measure.sh" /dev/null </dev/null >run.log 2>&1 || rc=$?
    cat /proc/interrupts > irq1; echo "launch $i exit $rc" >> "$out/status"
done
echo DONE >> "$out/status"
