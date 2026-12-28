# Why p99 moved on a raw cache line

**The gap can occur with identical instructions and no packing.** Three benchmark names ran exactly the same two-update sender and receiver on the Dell. Each message occupied one 64-byte line. The fastest label changed between launches.

## Identical raw code

The table gives median p99 in ns across seven interleaved repetitions per launch. Each row is an alias of the same function with the same settings.

| CPU 5 → 4 | Launch 1 | Launch 2 | Launch 3 |
|---|---:|---:|---:|
| Raw A | 102 | 130 | 131 |
| Raw B | 131 | 102 | 131 |
| Raw C | 102 | 130 | 131 |

The [histograms](summary.csv) show two groups around 90–100 and 120–135 ns. Splitting them at 110 ns reveals why p99 jumps even as p50 barely moves.

| Direction | Raw repetitions | Messages ≥110 ns per repetition | p50 (ns) | p99 (ns) |
|---|---:|---:|---:|---:|
| 5 → 4 | 20 | 0.037–0.051% | 94–95 | 102 |
| 5 → 4 | 43 | 14.33–33.58% | 94–96 | 130–131 |
| 4 → 5 | 63 | 33.31–33.64% | 95–96 | 131–133 |

In 42 of the 43 slower repetitions on 5 → 4, about one third of messages landed in the slower group. The other repetition had 14.33%. Once that group contains over 1% of messages, p99 falls inside it. A median of three repetition p99s then depends heavily on which group dominated two of those repetitions.

## Receiver fence

Adding an x86 `LFENCE` immediately after observing the ready signal pushed every measured transfer to at least 110 ns. On 5 → 4 the pooled mean rose from 100.7 to 126.5 ns. On 4 → 5 it rose from 104.6 to 127.8 ns. This is consistent with some payload access overlapping the wait for ready. The fence also adds work and changes the timing of later exchanges, so it cannot identify the hardware cause on its own.

The fence is confined to the diagnostic. The [original benchmark](../../../ping_pong.cpp) and [codec](../../../pod_codec.h) are unchanged.

## Does every third message stall?

No. In a [second series](lag/summary.csv), the receiver and sender used the same source for the timed loop. After each batch the sender compared timestamps in exchange order, including across the end of the timestamp array. A delayed exchange took at least 110 ns. Only starting points with all 256 subsequent exchanges in the same measured batch were eligible.

The table covers raw repetitions with p99 at least 110 ns. Each percentage is the fraction of eligible delayed exchanges followed by another delayed exchange at the given distance, pooled across labels and launches.

| Direction | Repetitions | Next | 3 later | 6 later | 9 later | 256 later |
|---|---:|---:|---:|---:|---:|---:|
| 5 → 4 | 45 | 33.6% | 36.5% | 31.6% | 42.2% | 21.5% |
| 4 → 5 | 62 | 33.5% | 36.9% | 31.9% | 44.0% | 21.3% |

A strict three-exchange cycle would give 100% at distances 3, 6 and 9. Returning to the same payload address after 256 exchanges also failed to reproduce the delay consistently. The measurements establish that the mixture changes between repetitions. They leave the underlying microarchitectural cause open.

**Implication for packing.** Keep the two-update control and report per-repetition distributions alongside p99. A single median p99 difference of this size can appear with three identical implementations. These raw controls do not measure the cost of packing larger messages.

## Reproduction and checks

In a fresh copy of the project, apply the [diagnostic patch](diagnostic.patch) with `patch -p1 < results/pod/control/diagnostic.patch`. For the second series apply the [recurrence patch](lag/recurrence.patch) on top. Follow the [Dell instructions](../../../README.md#build-on-the-dell) for each build, using a fresh directory per launch and no benchmark filter.

```sh
export BENCHMARK_TARGET=ping_pong
export BENCHMARK_MIN_WARMUP_TIME=0.03
export BENCHMARK_MIN_TIME=0.04s
export BENCHMARK_REPETITIONS=7
```

Each series ran three processes with six cases in both directions and randomized interleaving. The three raw aliases share one compiled sender and receiver. The remaining cases use the receiver fence, handwritten auto policy and generic policy. All send the same two raw updates. The [first series CSV](summary.csv) pools 5 ns histogram bins by case. Each bin includes its lower bound. The last bin includes everything at or above 160 ns. The [second series CSV](lag/summary.csv) gives individual repetitions. Raw Google Benchmark JSON and machine checks are in directories 1–3 under each series.

| Series | Samples | CPU 4 CPPC MHz by launch | Huge stack setup and lock (µs) |
|---|---:|---|---|
| Histogram | 135,331,840 | 5078 / 5078 / 5078 | 567 / 528 / 540 |
| Recurrence | 135,446,528 | 5078 / 5078 / 5078 | 574 / 545 / 551 |

All six launches used the Dell's existing `mitigations=off` and `nohz_full=4-6` settings. Memory locking succeeded with 4 MiB of reserved huge pages and zero swap. Histogram overflow and increases in throttle counters were zero. Power settings matched before and after each launch. The two diagnostic builds change code layout, so keep their absolute times separate from the original codec sweep.
