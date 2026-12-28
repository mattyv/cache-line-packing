# Compile-time POD packing on the Dell

[Side-by-side results](comparison.csv) · [Summary](summary.csv) · [Assembly](assembly.txt) · [Codec and example](../../README.md#compile-time-pod-codec)

**Keep the handwritten version as the baseline.** Generic packing beat raw p99 in all 54 comparisons where packing saved space. Against handwritten packing the median p99 difference was zero, but generic p99.99 was higher in 46 of 54 comparisons. The two-update control also moved substantially, so these timings cannot isolate the cost of the generated instructions.

## One-way latency

Each cell shows the median of the paired differences in nanoseconds, followed by the number of comparisons where generic was faster, tied or slower. Negative differences favor generic. Each comparison pairs the same update count, direction and process launch.

| Metric | Generic minus raw (ns) | Faster / tied / slower | Generic minus handwritten (ns) | Faster / tied / slower |
|---|---:|---:|---:|---:|
| Mean | −17.54 | 53 / 0 / 1 | −3.31 | 43 / 0 / 11 |
| p50 | −29.5 | 53 / 0 / 1 | −19.5 | 43 / 0 / 11 |
| p99 | −23.5 | 54 / 0 / 0 | 0 | 20 / 10 / 24 |
| p99.9 | −23 | 52 / 2 / 0 | +2 | 18 / 3 / 33 |
| p99.99 | −43 | 39 / 0 / 15 | +70.5 | 7 / 1 / 46 |
| p99.999 | −19.5 | 43 / 0 / 11 | +4.5 | 24 / 0 / 30 |

Generic also had more delays of at least 300 ns than handwritten in 46 of 54 comparisons. The median increase was 20.56 delays per million messages. That matters at p99.99, where 100 delays per million can move the percentile across 300 ns.

## Two-update control

Two updates fit in one raw cache line. All three policies send the same representation. The table shows median p99 across nine repetitions, excluding these controls from the paired differences above.

| Sender → receiver | Raw (ns) | Handwritten (ns) | Generic (ns) |
|---|---:|---:|---:|
| CPU 5 → CPU 4 | 131 | 101 | 103 |
| CPU 4 → CPU 5 | 131 | 132 | 131 |

The 30 ns spread in one direction is larger than the median p99 saving against raw. In the [follow-up control](control/README.md), three labels running identical raw code reproduced a 29 ns spread. The raw and handwritten paths in this build also branch to the same instructions for two updates before the packing flag is tested. A constant correction would assume the effect persists across sizes and directions.

## What ran

The sender constructs each message in the mailbox. The timer starts before construction and ends when the receiver has read every field into registers. Only one message is outstanding. The payload rotates through 256 slots spaced 17 cache lines apart. Each slot sees all 64 source messages over 64 laps.

The [transport](../../direct.h) uses the generic codec's `pack_line` and `visit_line` with the existing message tag and fallback. Both packing implementations fit four 32-byte updates in 64 bytes using two 64-bit bases and four 12-byte records. All measured values fit. The timings exclude the standalone API's array reconstruction and the cost of retrying an out-of-range message as raw.

The [disassembly](assembly.txt) shows the handwritten (`false`) and generic (`true`) specializations. Both inline field operations without calls or runtime schema traversal. Record counts and range checks remain dynamic. The final build and the measured build had identical executable `.text` contents.

The [first prototype](initial/comparison.csv) had a median p99 difference of +4 ns against handwritten. The revised version bounds the inner loop by the compile-time line capacity and handles the first record's zero delta explicitly. The two builds ran separately, so the change in timing cannot be attributed to those edits alone.

## Reproduction

Follow the [Dell build](../../README.md#build-on-the-dell) and [run instructions](../../README.md#run) with these settings. Launch [measure.sh](../../measure.sh) three times in separate fresh directories.

```sh
export BENCHMARK_TARGET=ping_pong
export BENCHMARK_FILTER='^ping/(5to4|4to5)/one_way/rotating_(raw|auto|generic)/(2|3|4|8|10|12|13|16|25|32)/'
export BENCHMARK_MIN_WARMUP_TIME=0.03
export BENCHMARK_MIN_TIME=0.06s
export BENCHMARK_REPETITIONS=3
```

The three launches on the i7-13700 produced 540 interleaved measurements and 352,419,840 one-way samples, including controls. Memory locking succeeded, histogram overflows were zero, throttle counters stayed unchanged and the idle settings were restored after each launch.

The [first](1/summary.csv), [second](2/summary.csv) and [third](3/summary.csv) summaries each combine three repetitions. The [comparison CSV](comparison.csv) combines all nine for each size and direction. Means are weighted by message count, percentiles are medians of repetition percentiles, and delay rates use pooled counts.

```sh
.venv/bin/python -B ping_summary.py results/pod/[123]/results.json > results/pod/summary.csv
```
