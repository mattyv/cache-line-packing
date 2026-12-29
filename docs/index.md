# linepack

`linepack.h` is a C++20 header that writes an array of records into fewer 64-byte cache lines, for passing messages between two cores of one machine. You state, for each member, what its values will be: a range, a shared value, or a distance from the first record in the line. Every encode checks those claims. A message that keeps them is *packed*; a message that breaks one is sent *raw*, as a copy of the array. A wrong claim therefore costs space and never data.

Whether a packed message travels faster depends on the machine and the pair of cores. [Measure it there](my_record.md) with your own record. [The benchmarks](benchmark.md) produce the published numbers.

The header needs only the standard library. It never allocates.

## Example

<!-- example: index.cpp -->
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

Output:

<!-- output: index.cpp -->
```text
8 records, 192 bytes raw, 64 bytes sent, packed 1
last: t=1001750 sensor=47 value=21395 ok=1
```

New here? Start with [choosing columns](columns.md).

## Names

| Name | What it is |
|---|---|
| [`LINEPACK_MEMBERS`](members.md) | macro that names a record's members |
| [`codec`](codec.md) | the schema: one column per member |
| [`tuned`](tuned.md) | a codec whose `rest` widths are chosen from the usual message size |
| [`bits`](bits.md) | column: unsigned, N bits |
| [`sbits`](sbits.md) | column: signed, N bits |
| [`upto`](upto.md) | column: 0..Max, in the bits that `Max` needs |
| [`same`](same.md) | column: one value per line |
| [`delta`](delta.md) | column: distance from the line's first value |
| [`rest`](rest.md) | column: at least this wide, wider if there is room |
| [`message`](message.md) | what `encode` returns and `visit` and `decode` take |
| [`pack_counts`](pack_counts.md) | which message sizes the sender packs |
| [`codec::encode`](encode.md) | write a message |
| [`codec::decode`](decode.md) | read a message into an array |
| [`codec::visit`](visit.md) | read a message one record at a time |
| [`codec::pack_line`](pack_line.md) | write one line |
| [`codec::visit_line`](visit_line.md) | read one line |
| [`codec::zero_slot`](zero_slot.md) | bits of a line that a transport may use |
| [`per_line`, `packed_lines`, `saves_line`, `line_size`](sizing.md) | sizes |
| [`codec::report`](report.md) | help with choosing columns, and finding the value that broke a claim |

[How it works](how-it-works.md): sequence diagrams, cache lines, compile time and the layout of a line.

## What the caller must guarantee

The codec checks values against the schema and checks some sizes. It cannot check the rest.

- **Alignment.** The buffer given to `encode` starts on a 64-byte boundary, so that each packed line is one cache line. Do the same for lines given to `pack_line`. Debug builds assert it in `encode`; with `NDEBUG` a misaligned buffer still carries a correct message, but its lines straddle cache lines.
- **No overlap.** The source records, the destination buffer and the `decode` array never overlap.
- **Count and form travel with you.** `message::count` and `message::packed` are not in the bytes. Your transport carries them.
- **No failed line is published.** After `pack_line` returns false the line is partly written.
- **One schema.** Sender and receiver use the same codec type, compiled with the same record layout.
- **Ownership.** You publish and reclaim the buffer with your own synchronisation. The codec has none. The bytes stay alive and unchanged while the receiver reads them.
- **Trusted data only.** `decode` and `visit` check the message's size, not its contents. A raw message is copied into objects as it is, and an invalid `bool` or enum in it is not caught.
- **Little-endian.** The header does not compile on a big-endian target. Both sides need the same ABI.

## Building the examples

Every example on these pages is a file in [examples/](examples/). CTest compiles and runs each one and checks that the page shows the file and its output exactly.
