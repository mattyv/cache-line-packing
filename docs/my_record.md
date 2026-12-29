[linepack](index.md) / your own record

# Will packing help your record on your machine?

`my_record` answers this. It sends one message at a time from one core to another and times two ways of doing it:

- **copy**: `memcpy` the array of records into a buffer. The receiver reads the records where they lie.
- **packed**: [`encode`](encode.md) into the buffer. The receiver reads with [`visit`](visit.md).

The clock starts before the copy or the packing. It stops when the receiver has read every member of every record.

## Edit

Change [`bench/my_record.h`](../bench/my_record.h) and nothing else. It has these parts:

| Part | Put here |
|---|---|
| `struct Record` | your members |
| `LINEPACK_MEMBERS` | every member, in order |
| `Codec` | one [column](codec.md) per member |
| `max_records` | your largest message |
| `fill_message` | values like your real ones |
| `break_every` | N breaks one message in N, so that you see what failures cost. 0 is never |
| `break_a_claim` | a change that makes a message break a claim |

`fill_message` matters most. Give it values as close together, or as far apart, as yours. If they break a claim, those messages are sent raw, and the program warns you.

`break_every` is 0 or at most 64. Of the 64 messages of each size, numbers N-1, 2N-1 and so on break a claim, and the program says how many that is. Every such N breaks more than 1 message in 100, so `p99` and the verdict then describe only the messages that break.

## Build

You need Linux on x86-64 and CMake 3.24 or later.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DLINEPACK_BENCHMARKS=OFF
cmake --build build --target my_record
build/my_record --check
```

`-DLINEPACK_BENCHMARKS=OFF` leaves out the other two timing programs, so nothing is downloaded.

`--check` sends every size through both ways and compares the records. It times nothing. Run it after each edit.

## Run

Give two core numbers. `lscpu -e` lists them.

```sh
build/my_record 2 4
build/my_record 2 4 --all-sizes --csv results.csv
```

Use two full-size cores on separate physical cores, the ones your program will use. Keep other work off them.

A default run takes less than two minutes. It times sizes 1 to 8, 12, 16, 24 and 32 up to `max_records`, and `max_records` itself, in both directions, 45 times each. `--all-sizes` times every size up to `max_records` and takes longer. `--repetitions n` sets the number of repetitions, at least 5.

For steadier numbers, reserve a 2 MB huge page and allow the program to lock it (`ulimit -l`). Without them it warns and carries on. A large record needs more pages; the warning says how many.

This adds one page to those already reserved:

```sh
sudo sysctl vm.nr_hugepages=$(($(cat /proc/sys/vm/nr_hugepages)+1))
```

## Read the table

There is one table for each direction. Times are in nanoseconds.

| Column | Meaning |
|---|---|
| `records` | records in the message |
| `bytes copied` | size of the array |
| `bytes packed` | what `encode` sent, averaged over the messages |
| `p50`, `p99` | half, and 99 in 100, of the messages arrived within this time |
| `saving at p99` | copy minus packed. Positive means packing was faster |
| `verdict` | `pack`, `copy` or `unclear` |

Each number is the upper quartile over the repetitions. On the machine used for the [published results](../README.md#results), a repetition settles at one of two speeds about 45 ns apart, and most take the slower. The upper quartile reports that one.

The program counts the rows where more than 70% of repetitions were fast and warns once, because the upper quartile may then be a fast one. It judges this as [`report.py`](benchmark.md) does: it needs about a tenth of them (5 of 45) to be slower to find the usual speed. With fewer it stays quiet.

The clock is the processor's time-stamp counter. On some processors it moves in steps of about 10 ns. There, `p50` and `p99` of one repetition differ only by whole steps, and a saving smaller than a step can show as 0 or as a whole step.

The verdict splits the repetitions into five blocks in time order. It says `pack` or `copy` only if all five blocks agree by at least 2 ns. Otherwise it says `unclear`: run again with more repetitions, or treat the two as equal.

A record or a size that saves no bytes has nothing to gain. There `encode` copies the array itself, so both ways send the same bytes, and a verdict means that the noise is larger than the margin.

To act on the answer, give [`encode`](encode.md) a [`pack_counts`](pack_counts.md) value with a bit set for each size worth packing.

## What it does not tell you

- **Throughput.** One message is in flight at a time. A busy queue behaves differently.
- **Other cores.** The answer holds for the two cores you named. Another pair may differ.
- **Other values.** The answer holds for what `fill_message` produces. Unrealistic values give an unrealistic answer.
- **Your transport.** The count and packed flag travel in the word that says a message is ready. The message moves through 256 addresses. Yours may do otherwise.
- **Your receiver.** It reads each member and does nothing else with it.
