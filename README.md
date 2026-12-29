# linepack

**Packing a message pays when it takes less time than sending the cache lines it saves.** As a rough guide:

> extra time to pack and unpack **<** lines saved × time per extra line

`linepack` is a C++20 header for messages that meet that test. It packs small arrays of structs into fewer cache lines, so that they pass between two cores sooner. You declare the range of each field. If a value falls outside its range, the message goes unpacked, and no data is lost.

On a [tuned Intel i7-13700](#test-machine), packing cut 99th percentile one-way time by **12%, or about 41 ns**. That is the typical saving for messages of 3 to 32 records, sent in turn through 256 addresses, as in a ring buffer. When every message reuses one address, it falls to about 8 ns, and some sizes get slower. [Through a real queue](#through-a-real-queue) at half load it saved far more: at the 99th percentile, plain messages of 16 and 32 records took over 2 µs, and six per line 0.3 to 0.5 µs.

## The trade-off

Cores exchange memory in whole lines of 64 bytes. Passing one line between two performance cores (P-cores) of the test machine takes 44 to 54 ns:

<img alt="Heat map of the time to pass one cache line between each pair of the eight P-cores: 44 to 54 ns." src="results/core-to-core.png" width="420">

**The map covers P-cores only.** The processor's eight efficiency cores (E-cores) were switched off and not measured.

Later lines of a message cost less than the first, because their transfers overlap. Here each added about 12 ns, taken from how the raw time grows with message size. Packing sends fewer lines but gives both cores more work.

Take 12 records of 32 bytes:

| | Plain copy | Packed |
|---|---:|---:|
| Lines to send | 6 | 2 |
| Saved by sending 4 fewer lines | | about 4 × 12 = 48 ns |
| Extra time to pack and unpack | | about 12 ns |

Packing costs 12 ns to save 48, so it wins. Two records already fit in one line; packing them could only lose, so `linepack` copies them.

The rule shows which way to lean. Only a measurement gives the saving, because packing, sending and unpacking overlap. At 32 records the rule promises about 85 ns; we measured 40.

## How it packs

A message is a run of records of one struct type. Most fields carry more bits than their values need. Take the record in the [example below](#use-it):

| Field | In the struct | Stored for each record | Packed |
|---|---:|---|---:|
| `time_us` | 64 bits | how long after the line's first record | 16 bits |
| `sensor` | 32 bits | the number itself, never above 1000 | 10 bits |
| `millidegrees` | 32 bits | the difference from the line's first record | 12 bits |
| `ok` | 8 bits | yes or no | 1 bit |
| padding | 56 bits | nothing | 0 |
| **Record** | **24 bytes** | | **39 bits, in 5 bytes** |

Each line also holds the first `time_us` and the first `millidegrees` in full. Eight records shrink from 192 bytes to one line of 64, which has room for ten.

The reader adds each difference back to the first value, so nothing is rounded or lost. If any value breaks its column's limit, the whole message is sent as a plain copy instead. [Choosing columns](docs/columns.md) helps you pick a width for each field.

## Results

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="results/changing-dark.svg">
  <img alt="99th percentile one-way time against message size, each message at a new address. Raw is slowest from 3 records up." src="results/changing-light.svg">
</picture>

99th percentile one-way time in ns, each message at a new address. The clock runs from before packing until the receiver has read the last field.

| Records | Raw | 4 per line | 6 per line | Saved by 6 per line (range) |
|---:|---:|---:|---:|---:|
| 3 | 207 | 195 | 187 | 21 (-23 to 64) |
| 4 | 211 | 196 | 195 | 15 (0 to 16) |
| 6 | 221 | 215 | 200 | 21 (8 to 24) |
| 8 | 236 | 225 | 214 | 22 (21 to 39) |
| 12 | 272 | 231 | 226 | 46 (2 to 57) |
| 16 | 302 | 255 | 248 | 54 (50 to 54) |
| 24 | 333 | 303 | 289 | 44 (29 to 51) |
| 32 | 376 | 335 | 336 | 40 (36 to 50) |

Raw puts two of these 32-byte records on a line. Six per line was faster at every size from 3 to 32, and won all six launches at 27 of those 30 sizes. The range is over the launches. It is wide where a launch happened to run at the [faster of two speeds](#how-to-read-the-numbers). As a control, we ran the same code with packing switched off; it typically differed from raw by about 1 ns.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="results/reused-dark.svg">
  <img alt="99th percentile one-way time against message size, every message at the same address. The three formats are close together." src="results/reused-light.svg">
</picture>

### Why the address matters

We varied how many addresses the messages rotate through. Median one-way time, ns:

| Addresses | 1 | 4 | 128 | 256 |
|---|---:|---:|---:|---:|
| 16 records, raw | 204 | 204 | 202 | 220 |
| 16 records, 6 per line | 208 | 180 | 181 | 183 |
| 24 records, raw | 244 | 244 | 244 | 260 |
| 24 records, 6 per line | 228 | 215 | 218 | 210 |

Two things happen. Reusing one address slows packed messages at some sizes, and that goes away with a few addresses. At 256 addresses plain copies get slower and packed ones barely change. We have not found the cause of either. It is not simply that the messages outgrow the 48 KB first-level cache: 128 addresses of 16 or 24 plain records already do, and are no slower.

### Through a real queue

We sent the same messages through [rigtorp/SPSCQueue](https://github.com/rigtorp/SPSCQueue), a widely used single-producer, single-consumer queue, with 1,024 slots. **Packing helped most when the queue was busy but not full.**

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="results/queue-simple-dark.svg">
  <img alt="99th percentile time for messages of 16 records, plain copy against packed 6 per line: 0.56 and 0.36 µs when quiet, 2.3 and 0.34 µs when half busy, 5.2 and 1.1 µs when nearly full." src="results/queue-simple-light.svg">
</picture>

Load is how fast messages are sent, as a share of the fastest rate that plain copies kept up with in a trial run. Every format is sent at the same rate.

The time within which 99 in 100 messages arrive, in ns:

| Records | One at a time: raw (plain copy) | 4 per line | 6 per line | Half load: raw | 4 per line | 6 per line |
|---:|---:|---:|---:|---:|---:|---:|
| 4 | 229 | 212 | 208 | 280 | 246 | 216 |
| 8 | 254 | 272 | 268 | unsteady | 390 | 487 |
| 16 | 321 | 303 | 295 | 2,328 | 974 | 341 |
| 32 | 429 | 403 | 405 | 2,362 | 1,077 | 508 |

One at a time, the clock starts before the sender packs and stops when the reader has unpacked the message and read every field. At half load it starts when the message was due, so a late sender counts against the time.

- **One at a time, packing saves a little.** Six per line saves 21 to 26 ns at 4, 16 and 32 records. At 16 and 32 that is about half what it saved without a queue. At 8 records the median falls by 14 ns, but the 99th percentile rises by as much.
- **At half load it saves far more, because plain copies queue up.** At 32 records about 18 are on their way at any moment, against 2 or 3 packed.
- **At 8 records, plain copies were unsteady at half load.** Their 99th percentile was anywhere from 670 ns to 42 µs, depending on the run of the program. Half load is about 15 million messages a second, just past the rate where plain copies start to fall behind, [as shown below](#where-plain-copies-fall-behind).
- **At 32 records, pack only if the queue stays about half busy or less.** At 70% load six per line was slower than a plain copy (3.6 µs against 2.3), and at 80% it could not keep up. [See the chart](docs/results.md#through-a-queue).

Next, the sender sends as fast as it can. The slower side then sets the speed. Millions of messages a second, median of 48 repetitions:

| Records | Raw | 4 per line | 6 per line |
|---:|---:|---:|---:|
| 4 | 16 or 63 | 18 | 27 |
| 8 | 31 | 30 | **40** |
| 16 | 22 | **26** | 22 |
| 32 | **17** | 16 | 13 |

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="results/queue-flat-dark.svg">
  <img alt="Messages a second through a queue, flat out. 6 per line leads at 8 records, 4 per line at 16 and raw at 32. Raw at 4 records ran at about 16 or 63 million." src="results/queue-flat-light.svg">
</picture>

- **Packing wins at 8 and 16 records.** With plain copies the reader could not keep up: the sender found the queue full on 48% of its tries at 8 records and 38% at 16. With packed messages it almost never did.
- **A plain copy wins at 32 records.** There the sender is the slower side, and packing six per line gives it the most work.
- **At 4 records, ignore the height of the plain bar.** Nearly every repetition ran at about 16 or about 63 million, and the bar falls between. Packing beats the first and loses to the second.
- **If the reader has other work, packing does not help.** With 10 ns of work for each record, the packed formats carried 2 to 5% less than a plain copy from 4 records up.

#### Where plain copies fall behind

We sent messages of 8 records at fixed rates, 48 repetitions each. The table shows the median 99th percentile time in ns, and how many repetitions had one above 1 µs:

| Messages a second | Raw | Above 1 µs | 6 per line | Above 1 µs |
|---:|---:|---:|---:|---:|
| 10 million | 407 | 0 | 299 | 0 |
| 12 million | 577 | 8 | 300 | 0 |
| 13 million | 1,368 | 40 | 329 | 0 |
| 14 million | 10,096 | 44 | 412 | 0 |
| 15 million | 194,925 | 44 | 513 | 0 |
| 16 million | 342,788 | 48 | 613 | 8 |

Plain copies stay steady up to about 10 million messages a second, and six per line up to about 15 million.

Yet plain copies reach 31 million when sent flat out. The likely reason is the queue's write index, the counter that tells the reader how far the sender has got. When the queue is nearly empty, the reader checks it for almost every message, so its cache line keeps crossing between the cores. With a backlog, one check covers many messages. The results fit this, but we did not measure that traffic itself.

### The simple functions

Apart from the queue's, the tables above come from a transport written for the test. It uses the low-level `pack_line` and `visit_line`, and puts the count and packed flag inside the first line. We also timed the functions in the [example below](#use-it), `encode` and `visit`, against `memcpy`, with a 24-byte record and 256 addresses. For messages of 3 to 32 records, **99th percentile time fell by 26 to 61 ns, typically 46 ns or 19%**, at all ten sizes tested, in both directions and in all three runs. With one or two records both send the same bytes, and they measured within 11 ns of each other. [Run the same test on your own struct](docs/my_record.md).

### When packing does not pay

- **The message already fits in one line.** `linepack` copies it.
- **Every message reuses one address.** Six per line typically saved about 8 ns, but some sizes gained nothing, and the worst lost 10 ns.
- **Large messages go flat out.** At 32 records, packing six per line cut the most a queue could carry by 27%.
- **Values often fall outside their range.** When one message in eight did, with one address reused, 99th percentile time was about 57 ns *worse* than plain copying. The sender packs, gives up and starts again.

### How to read the numbers

Every format, raw included, runs at one of two speeds about 45 ns apart, and each repetition keeps the speed it starts with. [core-to-core-latency](https://github.com/nviennot/core-to-core-latency), a separate tool, shows two speeds on this machine too. We have not found the cause. About three repetitions in four take the slower speed, so we report that one, as the upper quartile of 36 repetitions (48 in the queue test). [More on this](docs/benchmark.md#two-speeds).

Except in the queue test, one message is in flight at a time.

**[Results in full](docs/results.md)**: every percentile, both directions, every launch.

Data files: [all sizes and percentiles](results/one-way.csv) · [packing and unpacking alone](results/pack-unpack.csv) · [each pair of P-cores](results/core-to-core.csv) · [number of addresses](results/addresses.csv) · [simple functions](results/simple-functions.csv)

### Test machine

| | |
|---|---|
| Processor | Intel Core i7-13700 (Raptor Lake), one socket |
| Cores used | two P-cores, with the regular timer tick stopped (`nohz_full`) |
| Clocks | cores fixed at 3.0 GHz, the link between cores (uncore) fixed at 3.4 GHz, Turbo and sleep states off |
| Other cores | E-cores and Hyper-Threading off |
| Cache | 64-byte lines. Per core: 48 KB L1 data, 2 MB L2. Shared: 30 MB L3 |
| Memory | 64 GB, with the test's buffers in 2 MB huge pages, locked |
| System | Rocky Linux 10.3, kernel 6.12, CPU security mitigations off (`mitigations=off`) |
| Compiler | GCC 14.4.1, `-O3 -march=native` |

We tuned the machine to keep interruptions off the two cores, and [list every setting with its reason](docs/benchmark.md#how-the-test-machine-is-tuned). An ordinary machine will give different, more scattered numbers.

## Will it suit your data?

| Works well | Gains little or nothing | Does not work |
|---|---|---|
| Records whose integers are close together, small or shared: times, sequence numbers, sizes, flags | Mostly floating-point fields, or random 64-bit values | Strings, vectors and anything else that owns memory |
| Several records to a message | One or two records | Files, networks or two versions of a program: the bytes carry no version |

A record must be a plain struct: trivially copyable, default-constructible, with public members that can be assigned. `const` members and bit-fields do not work.

## Use it

Copy `linepack.h` into your project. It needs C++20, the standard library and a little-endian machine. It never allocates.

```cpp
#include "linepack.h"
#include <cstdio>

struct Sample {
    std::uint64_t time_us;
    std::uint32_t sensor;
    std::int32_t millidegrees;
    bool ok;
};
LINEPACK_MEMBERS(Sample, time_us, sensor, millidegrees, ok)

// One claim per field. A message that breaks a claim is sent raw.
using Samples = linepack::codec<Sample,
    linepack::delta<std::uint16_t>,     // at most 65535 us after the line's first
    linepack::upto<1000>,               // sensor number, 10 bits
    linepack::delta<linepack::sbits<12>>,  // within -2048..2047 of the line's first
    linepack::bits<1>>;

int main() {
    Sample input[8], output[8];
    for (unsigned i = 0; i < 8; ++i)
        input[i] = {1'000'000 + 250 * i, 40 + i, 21'500 - 15 * static_cast<int>(i), true};

    alignas(64) unsigned char storage[sizeof input];
    const linepack::message msg = Samples::encode(storage, input);
    std::printf("%zu records, %zu bytes raw, %zu bytes sent, packed %d\n",
                msg.count, sizeof input, msg.bytes.size(), msg.packed);

    if (!Samples::decode(msg, output)) return 1;
    std::printf("last: t=%llu sensor=%u value=%d ok=%d\n",
                static_cast<unsigned long long>(output[7].time_us),
                output[7].sensor, output[7].millidegrees, output[7].ok);
}
```

This sends 64 bytes instead of 192.

- **Columns follow the order of the struct's members.** `LINEPACK_MEMBERS` does not compile unless it names every member in that order, but nothing checks the columns. If you reorder the struct, reorder the columns, or messages may quietly stop packing.
- **Give the storage room for the plain copy**, even if you expect every message to pack. If it is too small, `encode` returns an empty message, so test `if (!msg)`.
- **You supply the queue or mailbox.** It must also carry the record count and the packed flag.
- **To fit more, or allow wider values,** [`tuned`](docs/tuned.md) chooses the widths from the number of records you usually send.

- [Choosing columns](docs/columns.md): which column suits which field, with a record worked through
- [Reference](docs/index.md): every name, with an example
- [How it works](docs/how-it-works.md): diagrams, cache lines and the layout of a line
- [Test your own struct](docs/my_record.md): put your struct in one file and run a benchmark of under two minutes. For each message size it says pack, copy or unclear
- [Why did it not pack?](docs/report.md): `first_misfit` names the first record and member that broke a claim
- [Measure your machine](docs/benchmark.md): the answer depends on the processor, the two cores and your data. The result is a [`pack_counts`](docs/pack_counts.md) table, which tells the sender which sizes to pack

## Prior art

The technique is old; `linepack` applies it to messages between cores.

- [Compressing Relations and Indexes](https://www.cs.tau.ac.il/~matias/courses/sem_fall98/Compress/compressing.html) (Goldstein, Ramakrishnan and Shaft, 1998) stores database fields relative to a base shared by a page.
- [Base-Delta-Immediate Compression](https://www.cs.toronto.edu/~pekhimenko/Papers/pact12_pekhimenko.pdf) (Pekhimenko and others, 2012) does it for each cache line, in hardware, and leaves a line alone if it does not fit.
- [Snapshot Compression](https://gafferongames.com/post/snapshot_compression/) (Fiedler, 2015) packs bounded fields and differences for game networking, with a fallback to full values.

## Licence

[MIT](LICENSE).
