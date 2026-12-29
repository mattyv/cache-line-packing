# linepack

**Packing a message pays when it takes less time than sending the cache lines it saves.** As a rough guide:

> extra time to pack and unpack **<** lines saved × time per extra line

`linepack` is a C++20 header for messages that meet that test. It packs small arrays of structs into fewer cache lines, so that they pass between two cores sooner. You declare the range of each field. If a value falls outside its range, the message goes unpacked, and no data is lost.

On a [tuned Intel i7-13700](#test-machine), packing cut 99th percentile one-way time by **12%, or about 41 ns**. That is the typical saving for messages of 3 to 32 records, sent in turn through 256 addresses, as in a ring buffer. When every message reuses one address, it falls to about 8 ns, and some sizes get slower.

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

### The simple functions

The tables above come from a transport written for the test. It uses the low-level `pack_line` and `visit_line`, and puts the count and packed flag inside the first line. We also timed the functions in the [example below](#use-it), `encode` and `visit`, against `memcpy`, with a 24-byte record and 256 addresses. For messages of 3 to 32 records, **99th percentile time fell by 26 to 61 ns, typically 46 ns or 19%**, at all ten sizes tested, in both directions and in all three runs. With one or two records both send the same bytes, and they measured within 11 ns of each other. [Run the same test on your own struct](docs/my_record.md).

### When packing does not pay

- **The message already fits in one line.** `linepack` copies it.
- **Every message reuses one address.** Six per line typically saved about 8 ns, but some sizes gained nothing, and the worst lost 10 ns.
- **Values often fall outside their range.** When one message in eight did, with one address reused, 99th percentile time was about 57 ns *worse* than plain copying. The sender packs, gives up and starts again.

### How to read the numbers

Every format, raw included, runs at one of two speeds about 45 ns apart, and each repetition keeps the speed it starts with. [core-to-core-latency](https://github.com/nviennot/core-to-core-latency), a separate tool, shows two speeds on this machine too. We have not found the cause. About three repetitions in four take the slower speed, so we report that one, as the upper quartile of 36 repetitions. [More on this](docs/benchmark.md#two-speeds).

The tests keep one message in flight. They do not measure the throughput of a queue.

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

- **Columns follow the order of the struct's members.** The names in `LINEPACK_MEMBERS` are only labels. If you reorder the struct, reorder the columns, or messages may quietly stop packing.
- **Give the storage room for the plain copy**, even if you expect every message to pack. If it is too small, `encode` returns an empty message, so test `if (!msg)`.
- **You supply the queue or mailbox.** It must also carry the record count and the packed flag.
- **To fit more, or allow wider values,** [`tuned`](docs/tuned.md) chooses the widths from the number of records you usually send.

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
