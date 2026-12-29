[linepack](index.md) / benchmark

# Measuring on your machine

This page covers the programs behind the [published numbers](../README.md#results). To learn whether packing pays for your own record, use [`my_record`](my_record.md).

Two Linux x86-64 programs, built on Google Benchmark, produce those numbers:

- **`ping_pong`** times one message at a time, one way, between two cores. It decides whether packing pays.
- **`multi_update`** times packing and unpacking alone, and streams through a ring.

## Build

CMake 3.24 or later downloads Google Benchmark and checks its hash.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

## Prepare the machine

- Reserve at least two free 2 MiB huge pages, and allow the process to lock its memory (`ulimit -l`). The programs stop if they cannot get either.
- Fix the core clocks and turn off deep sleep states if you can, or the clock speed will change during the test.
- Use two full-size cores that nothing else uses. With Hyper-Threading, leave their siblings idle.

## Run

Give the two core numbers. Each case runs in both directions. Launch at least three times, with a separate output file for each.

```sh
for i in 1 2 3; do
    build/ping_pong 5 4 \
        --benchmark_filter='/one_way/(rotating_)?spaced_(raw|pack4|pack6|control)/' \
        --benchmark_min_warmup_time=0.03 --benchmark_min_time=0.06s --benchmark_repetitions=3 \
        --benchmark_enable_random_interleaving=true \
        --benchmark_out_format=json --benchmark_out=ping-$i.json
done
```

`measure.sh` is the wrapper used for the published results. It refuses to run unless the machine is set up exactly as theirs was, so edit its checks before using it elsewhere.

## How the test machine is tuned

The [published results](../README.md#results) come from a machine on which little besides the test runs on the two cores. The library needs none of this.

**Processor and firmware**

| Setting | Why |
|---|---|
| All cores fixed at 3.0 GHz, Turbo unused | a clock the processor can hold under full load, so timings do not drift with heat or power |
| Link between cores (uncore) fixed at 3.4 GHz | it carries every cache line between cores, and otherwise sets its own speed |
| Sleep states off on every core (`cpuidle/state[123]/disable`) | cores going in and out of sleep paused the timed core for over a microsecond |
| Hyper-Threading off | nothing shares a timed core |
| Transfers measured only between performance cores; efficiency cores off | the remaining cores stay inside the power limit |

**Kernel boot options**

| Option | Why |
|---|---|
| `nohz_full=4-6` | stops the regular timer tick on the timed cores, about 1,000 interruptions a second |
| `rcu_nocb_poll` | keeps the kernel's deferred clean-up work from needing those cores |
| `transparent_hugepage=never` | no background thread merging pages |
| `hugepages=16384` | 2 MB pages set aside at boot, before memory fragments |
| `mitigations=off` | less work on entering the kernel. Only for a private machine that runs no untrusted code |

The kernel is the distribution's own, with a 1,000 Hz tick on the other cores. It is not a real-time kernel, and `isolcpus` is not used.

**System**

| Setting | Why |
|---|---|
| Services and logins kept on cores 0-3 and 7 (`CPUAffinity` in systemd) | nothing is scheduled on the timed cores by default |
| Periodic hardware error polling off (`machinecheck/check_interval=0`) | it interrupted every core every five minutes |
| `performance` frequency governor and energy preference | the processor is never asked to trade speed for power |
| No desktop: text-only boot | nothing drawing or polling in the background |
| Locked-memory limit raised to 24 GB per process | lets the test lock its memory, so nothing is paged out |
| Automatic firmware update check off | starting it made the firmware stop every core, for milliseconds at a time |
| Runs started between the kernel's clock checks | the check interrupts a core for about 10 microseconds, every ten minutes |

Interrupt counts are read before and after every launch. No disk, network or other device interrupt reached a timed core in the published runs, and about 15 to 25 timer interrupts a second did.

**In the benchmark itself**

- Both threads are pinned, and spin instead of sleeping.
- Stacks, buffers and timing arrays are on reserved 2 MB pages, touched and locked in memory before timing.
- Warm-up exchanges are thrown away, and rewarm exchanges run before every timed batch.
- Cases run in random order, so slow drift does not favour one format.
- A random pause before each message stops the two polling loops from falling into step.
- `measure.sh` records clocks, sleep settings, temperature and throttling before and after, and fails if the settings changed or the processor throttled.

## Case names

`ping/5to4/one_way/rotating_spaced_pack6/12` is core 5 to core 4, one way, 12 records.

| Part | Meaning |
|---|---|
| `raw` | plain copy, two records to a line |
| `pack4`, `pack6` | packed four or six to a line |
| `control` | the `pack6` code with packing off. It should match `raw` |
| `failsome_` | 8 of every 64 messages break a claim and go raw. Compare with `failsome_raw` |
| `failfirst_`, `faillast_` | not in the published tables: every message breaks a claim, at its second or its last record |
| `spaced_` | a pause of 128 to 383 ns before each message, outside the timed part, so the two cores do not fall into step |
| `rotating_` | the message moves through 256 addresses. Without it, every message uses the same one |

All formats get the same messages, and the records of one message share a timestamp. The `fail` cases then change some records so that they break a claim.

## What is timed

The clock starts before the sender packs and stops after the receiver has read the last field, so the time includes packing, transfer and unpacking. The receiver then acknowledges, and the next message starts. Both sides use the same loops and the same raw path for every format.

`encode` and `decode` cases in `multi_update` run on one core with the data already in its cache. Do not subtract them from one-way times.

## Choose which sizes to pack

[`calibrate.py`](../calibrate.py) compares raw with one packed format and prints a [`pack_counts`](pack_counts.md) value for the sender.

```sh
python3 calibrate.py --statistic p99 --family rotating_spaced --packed pack6 ping-1.json ping-2.json ping-3.json
```

Choose the family that resembles your transport: `rotating_spaced` for a ring, `spaced` for one fixed buffer. It turns a size off only if raw won by the margin (2 ns by default) in every launch and both directions. Give it different launches with the same input schedule. Every launch needs both formats in both directions, or it stops with an error. The result holds for that record, statistic and pair of cores.

## Two speeds

On the test machine each repetition settles at one of two speeds about 45 ns apart. That gap exceeds most of the savings. Every format shows it, `raw` and `control` included, so packing does not cause it. About a quarter of repetitions take the faster speed. We have not found the cause.

A median can land on either speed. `report.py` therefore gives the upper quartile over every repetition, launch and direction, which falls on the slower, usual speed. It is not an average. The `fast_share` column gives the share of repetitions at the faster speed, and at p50 and p99 the script warns when it is too high for the upper quartile to be safe. There it counts from the slower speed, so it still works when most repetitions are fast. It needs about a tenth of them to be slower to find that speed: 3 of 18, or 5 of 45. With fewer it reads as 0 and gives no warning, so a column of zeros does not rule out that nearly every repetition was fast. At p999 slow tails hide the speed, so the column there only compares with the upper quartile. `calibrate.py` takes medians instead, so it calls more sizes unclear, and an unclear size stays packed.

## Tables and charts

[`report.py`](../report.py) writes the tables and charts in [`results/`](../results/), then [results.md](results.md), which shows everything there.

```sh
python3 report.py --one-way ping-*.json --alone alone-*.json
```

`--alone` takes output from `multi_update` with `--benchmark_filter='(encode|decode)/'`. In [`one-way.csv`](../results/one-way.csv), `ns` is the upper quartile over every repetition, for the [reason above](#two-speeds). `saving_ns` is raw minus the format, and its minimum and maximum are over the launches. A launch with few repetitions can mix the two speeds, which widens that range.

Every case must be in every `--one-way` file, in both directions. Otherwise the script stops and writes nothing.

[`by-launch.csv`](../results/by-launch.csv) splits p50, p99 and p99.9 by launch and direction, and [`slow.csv`](../results/slow.csv) counts slow messages. To rebuild only the page, run `python3 results_page.py`.

`core-to-core.csv` and the heat map come from [core-to-core-latency](https://github.com/nviennot/core-to-core-latency) and its own plotting code: its first benchmark, `core-to-core-latency 5000 300 --csv`, median of 15 runs, on the eight P-cores (the E-cores are off).

`addresses.csv` comes from `ping_pong` with its number of addresses changed from 1 to 256, three launches. `simple-functions.csv` is three runs of [`my_record`](my_record.md) as it stands.
