# Packing multi-update messages

## Dell rerun, 26 December 2026

Packing every message over 64 bytes helped peak throughput for 3, 4, 16 and 32 updates in all 18 comparisons per size. It hurt peak throughput for every five-update comparison. With extra consumer work, packing reduced throughput for every tested size over two except four, where the result was mixed. Eight updates stood out for latency, with lower p99 in all 18 pairs.

Three suites each ran six alternating raw/auto pairs per condition. Entries show **minimum / median / maximum** across the 18 paired changes. Throughput is 100 × (auto / raw − 1). Latency is auto minus raw in nanoseconds at a 5 µs message interval, so negative is faster. Work 32 adds 32 dependent multiply-adds per update. One and two updates take the same raw path in both versions.

| Updates | Peak throughput (%) | Work 32 throughput (%) | Paced p50 (ns) | Paced p99 (ns) |
|---:|---:|---:|---:|---:|
| 1 | -13.5 / +0.1 / +11.2 | -17.5 / +0.1 / +19.5 | -1.0 / +0.0 / +0.0 | -11.0 / +0.0 / +10.0 |
| 2 | -1.7 / +0.3 / +1.9 | -6.8 / +0.4 / +8.2 | -4.0 / -1.0 / +3.0 | -2.0 / +0.0 / +2.0 |
| 3 | +4.1 / +27.8 / +50.0 | -7.1 / -5.2 / -3.3 | +2.0 / +7.0 / +8.0 | -3.0 / +4.5 / +8.0 |
| 4 | +76.0 / +87.6 / +198.3 | -4.5 / +2.1 / +3.4 | -5.0 / -3.0 / +1.0 | -4.0 / +0.0 / +3.0 |
| 5 | -11.1 / -7.0 / -2.4 | -7.3 / -4.8 / -3.6 | -26.0 / -2.5 / +45.0 | -28.0 / -8.5 / +3.0 |
| 8 | -5.6 / -2.3 / +14.2 | -11.3 / -10.0 / -9.4 | -27.0 / -23.5 / +10.0 | -36.0 / -18.0 / -3.0 |
| 16 | +10.4 / +13.8 / +17.6 | -10.1 / -8.9 / -6.9 | -33.0 / +8.0 / +15.0 | +15.0 / +30.0 / +37.0 |
| 32 | +52.2 / +70.3 / +74.6 | -13.0 / -9.0 / -7.1 | -16.0 / -8.5 / -5.0 | +31.0 / +36.5 / +47.0 |

The median four-update throughput gain by suite was 78%, 151% and 80%. Suites two and three used the exact same executable. Treat the magnitude as variable. The earlier CPU pairs, memory placement and host profile differed, so these runs cannot identify which change reversed the earlier result. The synthetic work loop does not establish matching-engine performance.

### Host and verification

The i7-13700 ran the producer on CPU 5 and consumer on CPU 4 under `latency-mode run`. The host reported `nohz_full=4-6`, `rcu_nocb_poll`, a zero machine-check polling interval and `mitigations=off`. Each session used two prefaulted 2 MiB HugeTLB thread stacks holding the ring, input and latency samples. Process-wide memory locking succeeded and swap was zero. No measured region includes thread creation or stack setup.

| Suite | CPU 4 CPPC | Package °C | Huge-page setup and locking | Output |
|---|---:|---:|---:|---|
| 1 | 5097 MHz | 41 → 48 | 545 µs | [CSV](i7-5-4-first.csv) · [Log](i7-5-4-first.log) |
| 2 | 5097 MHz | 43 → 50 | 543 µs | [CSV](i7-5-4.csv) · [Log](i7-5-4.log) |
| 3 | 5097 MHz | 45 → 52 | 546 µs | [CSV](i7-5-4-repeat.csv) · [Log](i7-5-4-repeat.log) |

CPPC averages use 2100 MHz × Δdel / Δref. CPU 4 and package throttle counts stayed at 1437 and 1492 across each suite. All checksums matched. After each run the idle states and Turbo permission matched the initial status and all 16,384 reserved pages were free. In suite one seven diagnostic lines preceded the CSV header, so the wrapper's line-count check failed. Those lines are in the local log. All 144 pairs were present. Subsequent runs redirected diagnostics to stderr.

### Reproduce on the Dell

Follow `~/AGENTS.md` on the host for preflight, cooldown, detached timing and restoration. The three run directories under `~/benchmarks/` are `cache-line-packing.0RztWZI5`, `cache-line-packing.EnRgPnvu` and `cache-line-packing.A840zWfJ`. Use a fresh directory for new output. The second and third directories include the same `measure.sh` wrapper.

```sh
taskset -c 8-15 g++ -std=c++20 -O3 -march=native -Wall -Wextra -pthread -DBENCH_HUGETLB multi_update.cpp -o multi_update
taskset -c 8-15 ./multi_update
# Inside the latency-mode session, the wrapper executes
taskset -c 4 ./multi_update 5 4 > results.csv
```

## Earlier exploratory runs on other core pairs

The following measurements predate the Dell profile and explicit huge-page allocation. They are retained for comparison.

### Reproduce the earlier setup on x86-64 Linux

Choose two distinct physical cores sharing L3. These runs used an i7-13700, GCC 14.4.1, 64-byte cache lines and pinned threads without OS isolation.

```sh
g++ -std=c++20 -O3 -march=native -Wall -Wextra -pthread multi_update.cpp -o multi_update
./multi_update
./multi_update 4 6 > run-4-6.csv
./multi_update 2 5 > run-2-5.csv
```

Keep assertions enabled. Running without arguments checks every count from 1 to 32, wraparound, offset boundaries and raw fallback. Each timed pair also checks matching consumer hashes.

## Method

One thread writes whole messages into a 4096-line ring. The other reads each message and folds its updates into a checksum. Both policies advance the tail and head once per message. Neither waits for another message.

- Raw stores two updates per line.
- Auto passes through messages up to 64 bytes. Larger messages use four 12-byte slots and two 8-byte bases per line. Any overflow causes the whole message to be written raw before publication. The first update carries the count and format in existing space.
- Each size uses 64 repeating synthetic messages with shared timestamps and nearby IDs. All timed values fit. Inputs are already normalized before encoding.
- Each cell below uses six runs per pair with alternating policy order. Throughput is the ratio of median updates per second, auto divided by raw. The two values in each cell follow core pairs 4/6 and 2/5 respectively. Work 32 adds a chain of 32 multiply-adds per update. Queue occupancy was not measured.
- Paced runs start messages at least 5 µs apart and measure from producer timestamp before timestamp assignment to consumer clock read after decoding, dropping the first 10%. The last column gives the difference between median run p50s. Negative means faster with auto.

| Updates | Lines raw → auto | Throughput, work 0 | Throughput, work 32 | Paced p50 change (ns) |
|---:|---:|---:|---:|---:|
| 1 | 1 → 1 | 1.00 / 1.00 | 1.00 / 1.00 | +0.5 / 0 |
| 2 | 1 → 1 | 1.00 / 1.03 | 1.00 / 1.00 | +0.5 / 0 |
| 3 | 2 → 1 | 0.47 / 0.25 | 0.77 / 0.72 | +4 / +3 |
| 4 | 2 → 1 | 0.69 / 0.51 | 0.79 / 0.79 | −1 / +3 |
| 5 | 3 → 2 | 0.83 / 0.62 | 0.82 / 0.76 | +2.5 / +18.5 |
| 8 | 4 → 2 | 0.85 / 0.78 | 0.85 / 0.85 | −8 / −3.5 |
| 16 | 8 → 4 | 1.07 / 0.98 | 0.90 / 0.89 | +6.5 / +21 |
| 32 | 16 → 8 | 0.85 / 0.74 | 0.93 / 0.93 | +4 / +24 |

See [cores 4/6](i7-4-6.csv) and [cores 2/5](i7-2-5.csv) for individual runs. Use Mups (millions of updates per second) for gap 0 and latency columns for gap 5000. Eight updates improved median latency on both pairs, but p99 moved from 219 to 217 ns on one pair and 216 to 231 ns on the other.

These counts describe occupied ring lines. No hardware counters measured actual cache transfers. The three-update throughput varied substantially even on the same cores. This experiment does not establish the cause or predict results with real feed traffic.
