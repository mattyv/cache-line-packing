[linepack](index.md) / Choosing columns

# Choosing columns

A *record* is your struct. A *message* is a run of records sent together, and every record in a message has the same type. A *column* says how one field of that type is stored. Give one column for each field, in the struct's order. A packed message is a row of 64-byte *lines*, each holding as many records as fit.

Each column makes a *claim* about the field's values, such as "never above 1000". Every encode checks the claims. If all hold, the message is *packed*. If one fails, the whole message is sent *raw*, as a plain copy. A wrong claim costs speed, never data.

## Which column?

| The field | For example | Column |
|---|---|---|
| is the same for every record in a line, or in the whole message | a station, a symbol | [`same<>`](same.md) |
| only climbs, in small steps | a time, a sequence number | [`delta<std::uint16_t>`](delta.md) |
| stays near the first record's value, above or below | a pressure, a price | [`delta<sbits<12>>`](delta.md) |
| never passes a limit you know | a sensor number, 0 to 1000 | [`upto<1000>`](upto.md) |
| is small and never negative | a flag, a count | [`bits<1>`, `bits<10>`](bits.md) |
| is small and may be negative | a correction | [`sbits<8>`](sbits.md) |
| cannot be narrowed | a `double`, a `std::array` | its own type |

If two fit, compare what each costs. `same` stores nothing in each record, and `delta` often stores only a few bits, but both also keep one full value in every line. The other columns keep nothing extra. With only a few records to a line, that full value can cost more than it saves, so check `per_line` after each change.

To use up spare room, wrap a width in [`rest`](rest.md) and name the codec with [`tuned`](tuned.md), giving the number of records you usually send. The `rest` columns grow into the room left over, so they accept larger values than you asked for, and a message of the usual size takes no more lines than before. Messages of other sizes can take more lines: check them with [`packed_lines`](sizing.md).

## How wide?

N unsigned bits hold 0 to 2^N - 1. N signed bits hold -2^(N-1) to 2^(N-1) - 1.

| Bits | Unsigned | Signed |
|---:|---:|---:|
| 1 | 0 to 1 | |
| 8 | 0 to 255 | -128 to 127 |
| 10 | 0 to 1,023 | -512 to 511 |
| 12 | 0 to 4,095 | -2,048 to 2,047 |
| 16 | 0 to 65,535 | -32,768 to 32,767 |

For a `delta`, what counts is the distance from the first record in the line, not from the record before. Choose the width from real data and leave some room. A width that is too narrow sends messages raw, and packing that fails and starts again is slower than a plain copy.

## A record worked through

<!-- example: columns.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Reading {
    std::uint64_t time_us;
    std::int64_t pressure;
    std::uint32_t station;
    std::uint32_t sensor;
    std::int16_t trim;
    bool valid;
};
LINEPACK_MEMBERS(Reading, time_us, pressure, station, sensor, trim, valid)

using Readings = linepack::codec<Reading,
    linepack::delta<std::uint16_t>,        // time_us: climbs in small steps
    linepack::delta<linepack::sbits<12>>,  // pressure: moves a little, up or down
    linepack::same<>,                      // station: the same all along the line
    linepack::upto<1000>,                  // sensor: 0 to 1000
    linepack::sbits<8>,                    // trim: small, may be negative
    linepack::bits<1>>;                    // valid: yes or no

int main() {
    std::printf("bits:");
    for (unsigned width : Readings::report::width_bits) std::printf(" %u", width);
    std::printf("\n%zu bytes a record instead of %zu, %zu to a line instead of %zu\n",
                Readings::report::stride, sizeof(Reading), Readings::per_line,
                Readings::line_size / sizeof(Reading));

    Reading readings[7];
    for (std::uint32_t i = 0; i < 7; ++i)
        readings[i] = {5'000'000 + 40 * i, 101'325 - static_cast<int>(i), 12, 40 + i, -3, true};
    alignas(64) unsigned char storage[sizeof readings];
    std::printf("packed %d\n", Readings::encode(storage, readings).packed);

    readings[4].sensor = 1001;
    std::printf("packed %d", Readings::encode(storage, readings).packed);
    if (const auto misfit = Readings::report::first_misfit(readings))
        std::printf(": record %zu, %.*s\n", misfit->record,
                    static_cast<int>(misfit->member.size()), misfit->member.data());
}
```

Output:

<!-- output: columns.cpp -->
```text
bits: 16 12 0 10 8 1
6 bytes a record instead of 32, 7 to a line instead of 2
packed 1
packed 0: record 4, sensor
```

The columns take 16 + 12 + 0 + 10 + 8 + 1 = 47 bits, rounded up to 6 bytes. The line keeps one full `time_us`, `pressure` and `station`, 20 bytes in all. That leaves 44 bytes, room for 7 records.

The last line of output is the check to use on your own data. [`first_misfit`](report.md) names the first record and field that broke a claim: here `sensor`, because 1001 is above the 1000 promised.

## See also

[`codec`](codec.md), [`report`](report.md), [a packed line, byte by byte](how-it-works.md#a-packed-line-byte-by-byte), [test your own struct](my_record.md)
