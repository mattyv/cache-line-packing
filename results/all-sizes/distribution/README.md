# Why the mean saving changes with size

The [32-size report](../latency.html#sweep) subtracts the mean time with handwritten packing from the mean time with raw updates. A change in either measurement can move the saving. Positive means packing was faster. Each mean is weighted by measured messages.

## What changed between adjacent sizes

Rotating slots, CPU 5 sending to CPU 4, original sweep. Each row shows the change in nanoseconds when adding one update. Values use the unrounded means.

| Updates | Change in raw | Change in packed | Change in saving |
|---|---:|---:|---:|
| 4 → 5 | −5.8 | +16.4 | −22.2 |
| 11 → 12 | −15.4 | +6.7 | −22.1 |
| 27 → 28 | +1.6 | −17.6 | +19.2 |
| 31 → 32 | +4.0 | +18.1 | −14.1 |

At 4 → 5 both layouts start another cache line. For the other three transitions, neither layout starts another line. At 11 → 12 the raw time falls. At 27 → 28 the packed time falls. At 31 → 32 the packed time rises. All three are visible at p50, well before the rarest delays.

Raw updates fill a line every two records and packed updates every four. Across the original rotating sweep, when only raw needed another line the saving rose in 32 of 42 comparisons, with a median increase of 5.8 ns. When both needed another line, the saving fell in 30 of 42 comparisons, with a median decrease of 7.3 ns. These compare adjacent sizes starting at 3 → 4 within each direction and launch.

## Did the savings repeat?

CPU 5 → 4, rotating slots. Parentheses give the range of mean savings over three launches, in ns. The [comparison CSV](savings.csv) includes the two underlying means and both directions.

| Updates | Raw / packed lines | Report | Same executable | Histogram build |
|---:|---:|---:|---:|---:|
| 4 | 2 / 1 | +16.1 | +15.5 (+14.7 to +16.4) | +5.0 (+2.4 to +8.8) |
| 5 | 3 / 2 | -6.1 | -6.5 (-6.8 to -6.3) | +3.0 (-3.2 to +8.6) |
| 11 | 6 / 3 | +24.1 | +23.0 (+21.9 to +23.5) | +15.8 (+9.7 to +21.8) |
| 12 | 6 / 3 | +2.0 | +7.2 (+1.5 to +18.9) | +19.0 (+15.9 to +21.1) |
| 27 | 14 / 7 | +2.4 | +2.2 (+2.0 to +2.3) | +23.9 (+16.4 to +31.9) |
| 28 | 14 / 7 | +21.6 | +21.5 (+20.3 to +22.1) | +26.7 (+18.1 to +31.5) |
| 31 | 16 / 8 | +25.2 | +25.4 (+25.0 to +26.1) | +27.8 (+24.8 to +31.2) |
| 32 | 16 / 8 | +11.1 | +10.9 (+10.7 to +11.1) | +26.3 (+18.4 to +30.6) |

The large 27 → 28 swing repeated with the original executable. It shrank in the histogram build, and the reverse direction changed sign. At 5 updates, even the sign of the overall saving changed between builds. The diagnostic build's pooled 5 → 4 result at 5 updates also hides a negative launch.

The histogram build exports 5 ns bins after the timing loop. The timed source was unchanged but recompilation moved the sender from `0x414610` to `0x414ad0` and receiver from `0x410490` to `0x40bbe0`. The mailbox offset stayed at 1,675,264 bytes. That establishes a build difference without identifying its causal mechanism. Adding work after timing can change the generated executable and the spacing of benchmark cases.

The histograms contain fast and slow groups. If the slower group takes 40 ns longer, changing its share from 25% to 65% adds 16 ns to the mean even if neither group moves. This example illustrates sensitivity. We have no such bins for the original executable, so it cannot tell us which hardware event drove the original savings. The evidence supports measuring the actual production build before choosing per-size rules.

## Run checks

The original executable matched the SHA-256 in the [32-size sweep log](../1/run.log). Three pairs of launches alternated the original and histogram builds, with 30 ms warmup, a 40 ms manual target and three randomly interleaved repetitions per case. The original measured 106,856,448 transfers and the histogram build measured 109,608,960. CPU 4 CPPC was 5,087 MHz on every original launch and 5,087 / 5,087 / 5,086 MHz on the histogram launches. Huge stack setup and locking took 532–563 µs.

The [initial diagnostic](bins.csv) recorded raw 11–13 and packed 25–32 separately, with a 60 ms target, 100,515,840 transfers, CPU 4 at 5,091 / 5,092 / 5,092 MHz and setup at 533–561 µs. Its sizes do not overlap, so it contributes no savings estimates.

All launches used the Dell’s existing `mitigations=off` and `nohz_full=4-6` settings. Memory locking succeeded with 4 MiB of reserved huge pages and zero swap. Histogram overflow and throttle count increases were zero. The original idle and Turbo profile was restored after each launch. A status check fell during the cooldown before the third original launch.

[Measured diagnostic source](ping_pong.cpp) · [Field operations](direct.h) · [Original rerun logs](original/) · [Matched histogram logs](paired/)
