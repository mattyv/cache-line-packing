# Whole-message core-to-core transfers

## Results on the i7-13700, 26 December 2026

**Keep raw as the default.** With one message in flight, packing reduced median latency most at 12 updates, saving 11 ns. At four updates it saved 9 ns and improved p99 in all 18 pairs. For every size from 13 to 32, packing increased both p50 and p99 latency and reduced throughput in every pair. These results apply to this 12-byte slot format, CPU pair and queue.

The three runs used the same executable. Each included six alternating raw/auto pairs per size with the size order reversed on alternate passes. The table gives medians of the individual measurements. The [full CSV](summary.csv) also gives min, median and max of paired differences across 18 comparisons. The median of paired differences can differ from the difference of medians.

| Updates | Lines raw → auto | p50 ns raw → auto | p99 ns raw → auto | Million updates/s raw → auto |
|---:|---:|---:|---:|---:|
| 3 | 2 → 1 | 110 → 103 | 118 → 115 | 413 → 99 |
| 4 | 2 → 1 | 113 → 104 | 119 → 116 | 512 → 141 |
| 8 | 4 → 2 | 124 → 118 | 131 → 125 | 580 → 239 |
| 12 | 6 → 3 | 131 → 120 | 142 → 134 | 809 → 229 |
| 13 | 7 → 4 | 133 → 140.5 | 147 → 210 | 785 → 132 |
| 16 | 8 → 4 | 136 → 145 | 149 → 201 | 887 → 188 |
| 32 | 16 → 8 | 208 → 226 | 222 → 270 | 914 → 282 |

**Limits.** One- and two-update controls use the same raw path. Their paired median latency differences were zero, but streaming rates were unstable. One-update throughput ratios ranged from 0.12× to 8.69×. Treat precise speed ratios with caution. The direction of the throughput loss held across all pairs for five updates and for 7–32 updates. At 12 updates the median paired p99 difference was −8 ns, with a range of −11 to +31 ns. The median latency improvement does not guarantee better tails.

**Costs and queue state.** For 12 updates, raw copying took 4.6 ns to encode and 4.6 ns to decode in isolation. Packing took 18.9 ns and 13.3 ns respectively. The separate diagnostic pass showed a median of 281 empty waits per 100,000 messages for raw and 13,842 for packed. Those measurements show the reader often waited for the packed producer. They do not isolate a hardware cause. No cache-transfer counters were collected.

### Machine checks

CPU 4 CPPC averaged 5,111 MHz in each suite, using 2,100 MHz × Δdel / Δref. CPU 4 and package throttle counters stayed at 1437 and 1492. The machine reported `nohz_full=4-6`, `rcu_nocb_poll`, `mitigations=off` and a disabled hardware-error poll. The program locked memory and verified 4,096 KiB of reserved huge pages. All 16,384 pages were free after the runs and the idle profile and Turbo permission were restored.

| Run | Directory under ~/benchmarks | Package °C | Stack setup and locking | Evidence |
|---|---|---:|---:|---|
| 1 | core-transfer.8IE3AZNc | 42 → 51 | 545 µs | [CSV](transfer-1.csv) · [Log](transfer-1.log) |
| 2 | core-transfer.ZnQP4Wl8 | 44 → 52 | 547 µs | [CSV](transfer-2.csv) · [Log](transfer-2.log) |
| 3 | core-transfer.IaBHeKQs | 44 → 51 | 526 µs | [CSV](transfer-3.csv) · [Log](transfer-3.log) |

## Measurement

A producer on CPU 5 sends a prepared message to a consumer on CPU 4 through a single-producer, single-consumer ring of 4,096 aligned 64-byte lines. The consumer reconstructs all fields in a local array of 32-byte updates for both policies. Neither thread runs a checksum, simulated workload or application logic during timing.

- **Raw** copies up to two updates per line.
- **Auto** copies messages of one or two updates unchanged. Larger messages use a 16-byte base and up to four 12-byte slots per line. Any field overflow falls back to raw for the entire message. The timed inputs fit. Each message advances the shared tail and head once, regardless of its line count.
- **Latency** allows one outstanding message. The producer timestamps just before encoding, after the previous acknowledgement. The consumer timestamps after reconstructing the last field, before acknowledging. Both use the same monotonic clock with x86 load fences. Timestamps are stored separately and paired after joining. The 24,000 samples per case include timing overhead and exclude the return acknowledgement. There is no fixed interarrival gap.
- **Throughput** streams approximately three million updates per case. The interval runs from releasing the producer to the last consumer release. Each transfer test warms up with 4,096 messages and drains before measuring.
- **Encode and decode** time 100,000 calls each on the respective core, reusing one hot message and buffer. Raw costs are copies. Both tests call the same routines as the transfer test. These standalone rates cannot be subtracted from pipeline times to infer a cache-line transfer cost.
- **Queue diagnostics** run separately for 100,000 messages. Every 64th dequeue samples published but unreleased lines, including the current message. Full and empty counts are messages that required waiting for raw fallback space or data. Head and tail reads count polling loads, excluding the sampling reads. Diagnostic reads can affect the queue, so use them as supporting evidence only.

All 32 sizes use 64 prebuilt messages in rotation. Before timing, a separate cross-core pass compares each field of every update with the expected message over multiple ring wraps. Local tests cover field overflow and wraparound. Timed decode output is visible to the compiler through a memory operand with no arithmetic. Producer configuration is passed by value to a separate function, and its input is on its own prefaulted stack. The previous checksum-based experiment is archived in [previous/](../README.md). Its numbers are not directly comparable.

## Reproduction on the Dell

Use a fresh directory under `~/benchmarks` for each run. Follow the host's `~/AGENTS.md` preflight, verify no competing benchmarks or builds, and let the package cool. The wrapper checks the profile, runs the benchmark under latency-mode in the foreground inside a detached terminal and checks restoration and throttle counters. Leave the host quiet until completion.

```sh
taskset -c 8-15 g++ -std=c++20 -O3 -fno-ipa-cp -march=native -Wall -Wextra -pthread -DBENCH_HUGETLB multi_update.cpp -o multi_update
taskset -c 8-15 ./multi_update
setsid nohup taskset -c 8-15 script -qec 'bash measure.sh' /dev/null </dev/null > run.log 2>&1 &
```

Check for COMPLETE in each log. Save each results.csv as transfer-N.csv and run `python3 summarize.py transfer-*.csv > summary.csv`. The GCC flag `-fno-ipa-cp` prevents separate specialized copies of the codec for the standalone test. Disassembly confirmed shared encode and decode calls.
