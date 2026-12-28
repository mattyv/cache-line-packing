# When does packing help a core-to-core handoff?

[Interactive comparison](latency.html) · [Summary CSV](summary.csv) · [Method and reproduction](../../README.md#matched-ping-pong-controls) · [Measured loop](../all-sizes/before/ping_pong.cpp) · [Assembly](assembly.txt)

**Historical controls.** Each rotating slot received the same data on every lap. The [updated 32-size sweep](../all-sizes/latency.html) changes the data on each reuse.

**With rotating addresses, packing lowered one-way p99 in all 36 comparisons** across six packable sizes (4, 10, 11, 12, 13 and 32 updates), two directions and three launches. With one fixed address it won 30 of 36. All six losses were at 13 updates. The one-update control sent raw data on both paths and gave identical overall p99 values within each layout and direction.

The sender constructs one message directly in the mailbox. The receiver reads all six fields in place and acknowledges before the sender can start the next message. The rotating case walks 256 payload addresses, 17 lines apart, while the flags stay put. This isolates address reuse with one outstanding message. The inputs fit the packed representation. Queue backlog, parsing, fallback cost and application work are outside this test.

## The 12 to 13 update boundary

Each cell shows raw → packed in ns. Values are medians of nine repetitions, three per launch. One-way timing starts before construction and ends after the receiver reads the fields. Round trip is a separate pass measuring the mean per exchange in batches of 1,000, including acknowledgement. Its loop has fewer clock reads.

Address | Updates | CPUs | Round trip | One-way p99 | p99.99 | p99.999
---|---:|:---:|---:|---:|---:|---:
Fixed | 12 | 5 → 4 | 172.8 → 166.3 | 161 → 148 | 280 → 246 | 549 → 510
Fixed | 12 | 4 → 5 | 181.7 → 171.4 | 166 → 153 | 265 → 250 | 583 → 511
Fixed | 13 | 5 → 4 | 183.8 → 166.8 | 169 → 173 | 267 → 271 | 548 → 515
Fixed | 13 | 4 → 5 | 186.0 → 172.7 | 180 → 181 | 293 → 280 | 558 → 557
Rotating | 12 | 5 → 4 | 182.0 → 167.6 | 171 → 154 | 413 → 252 | 702 → 667
Rotating | 12 | 4 → 5 | 182.4 → 165.9 | 173 → 156 | 425 → 259 | 693 → 665
Rotating | 13 | 5 → 4 | 190.1 → 169.1 | 183 → 163 | 437 → 277 | 696 → 671
Rotating | 13 | 4 → 5 | 190.1 → 169.5 | 186 → 166 | 440 → 272 | 699 → 678

Comparing medians **within each launch** gives the following ranges. Subtracting the two overall medians above can give a different result.

- At 12 updates (6 → 3 lines), packing saved 12–18 ns at fixed p99 and 17–19 ns at rotating p99.
- At 13 updates (7 → 4 lines), packing cost 2–4 ns at fixed p99 and saved 20–21 ns at rotating p99. The fixed round trip still improved in all six comparisons.

Both sizes save three lines. At the measured CPU 4 frequency, the rotating 13-update p99 gain is equivalent to about 102–107 core cycles **after** packing and reading the fields. It describes the margin observed in this loop. A universal compression budget per line would miss the reversal at the fixed address.

## Batch starts and rare delays

The earlier sender skipped timestamps during the 1,024 exchanges that rewarm each batch. The current sender uses the same clock reads and timestamp stores throughout. **The concentration of slow raw messages persisted.** At 10–13 updates, the first 64 of 16,384 measured exchanges accounted for 0.39% of traffic but 557 of 8,746 raw delays of at least 300 ns (6.37%). The [earlier runs](before/latency.html) had 593 of 9,763 (6.07%). Packed messages gave 35 of 7,597 (0.46%) in the current runs. The change rules out the sender's transition to timed code as a necessary cause. The remaining cause is unknown.

The table pools counts for sizes 10–13, both directions and all launches. Rates are delays of at least 300 ns per million messages. The primary results retain every sample. The sensitivity check subtracts `ge300_first64` from `ge300` and multiplies the sample denominator by 255/256. [Earlier counts](before/summary.csv) and [current counts](summary.csv) are separate.

Address | Format | Earlier, all | Current, all | Current, excluding first 64 | Current ≥500 ns, all
---|---|---:|---:|---:|---:
Fixed | Raw | 105.8 | 96.3 | 90.3 | 25.1
Fixed | Packed | 79.6 | 79.0 | 79.0 | 14.9
Fixed | Padded | 89.8 | 89.7 | 89.8 | 21.0
Rotating | Raw | 122.1 | 107.1 | 100.9 | 77.0
Rotating | Packed | 96.3 | 88.7 | 88.6 | 64.5
Rotating | Padded | 114.4 | 106.9 | 106.8 | 75.3

Across the 48 comparisons at 10–13 updates (4 sizes × 2 layouts × 2 directions × 3 launches), packing lowered p99 in 42, p99.99 in 43 and the ≥500 ns rate in 43. It lowered the ≥300 ns rate in **47 of 48** with all samples and **45 of 48** after excluding batch starts. These are descriptive counts. Each comparison uses three repetitions per format, with medians for percentiles and pooled counts for rates.

**Why p99.99 jumps around.** A nearest-rank p99.99 reaches 300 ns if more than one sample per 10,000 is at least that slow. Many cases sit close to this boundary. At 10–13 updates, 78 of 144 raw repetitions crossed it, falling to 53 after excluding batch starts. Packed crossed it in 9 of 144 either way. Counts identify which side of 300 ns the percentile falls on. They cannot recover its exact adjusted value. Only about 3–9 observations per repetition determine the extreme end around p99.999.

## What the controls tell us

- **Matching the line count.** Padded uses packed fields and fills and reads the remaining lines to match raw width. It beat raw at p99 in only 1 of the 48 comparisons. Packing without padding beat padded in 47. This supports a benefit from touching fewer lines. Padding also adds explicit loads and stores, so the difference includes that work.
- **Moving only the flags.** Across eight positions in one huge page, empty round-trip medians spanned 15.7–18.4 ns within a launch and direction. Payload tests all use position zero. Placement alone can change the baseline even with no message.
- **Sequence effects.** At 32 updates, sequence positions 0 and 4 modulo 8 account for 93.9% of fixed and 91.3% of rotating padded delays ≥300 ns. This pattern warrants caution when interpreting the padded tail. The measurements do not isolate a hardware cause.

## Run checks

The same i7-13700 binary ran 120 cases per launch, with three randomly interleaved repetitions per case, a 30 ms Google Benchmark warmup and a 60 ms manual-time target. All 1,080 measurements completed, covering 425,705,472 one-way samples and 201,699,000 separately timed round trips. No histogram overflow occurred. The largest one-way sample was 4,641 ns.

Launch | Local date | Temperature | Huge stack setup and mlockall | Data
---|---|---:|---:|---
[1](1/run.log) | Dec 26, 2026 | 45 → 60 °C | 562 µs | [CSV](1/summary.csv) · [JSON](1/results.json)
[2](2/run.log) | Dec 27, 2026 | 40 → 52 °C | 565 µs | [CSV](2/summary.csv) · [JSON](2/results.json)
[3](3/run.log) | Dec 27, 2026 | 45 → 58 °C | 539 µs | [CSV](3/summary.csv) · [JSON](3/results.json)

CPU 4 CPPC averaged 5,089 MHz in each launch. Turbo and ASLR were enabled with `nohz_full=4-6`, `mitigations=off` and the CPU 4 idle limit active during timing. Each process used 4,096 KiB of reserved huge pages. Both throttle counters stayed unchanged and the initial idle and Turbo settings were restored after every launch.
