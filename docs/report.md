[linepack](index.md) / codec::report

# linepack::codec::report

Facts about a layout, to help choose columns and to find the value that broke a claim. A transport needs none of them.

## Declaration

```cpp
struct report {
    static constexpr std::size_t stride;
    static constexpr std::array<unsigned, N> width_bits;   // N = number of columns
    static constexpr std::size_t bits_to_lose(std::size_t records);
    struct misfit {
        std::size_t record, column;
        std::string_view member;
    };
    static std::optional<misfit> first_misfit(std::span<const T> records);
};
```

## Members

| Member | Meaning |
|---|---|
| `stride` | bytes each record takes in a line |
| `width_bits` | bits each column stores per record, including the widths [`tuned`](tuned.md) chose. 0 for `same` |
| `bits_to_lose(records)` | bits each record must lose for that many to fit in one line; 0 if they already fit, or if `records` is 0 |
| `first_misfit(records)` | where this message first breaks a claim, or empty if every claim holds |

`bits_to_lose` compares the bits of a record, including gaps left by columns that must start on a byte, with each record's share of the line in whole bytes. It keeps the per-line values as they are.

## Notes on first_misfit

- It takes a whole message and splits it into lines as [`encode`](encode.md) does, so each record is checked against the first record of its own line.
- A `misfit` holds the record's index in the message, the column number counted from 0, and the member's name as written in [`LINEPACK_MEMBERS`](members.md).
- It tries the records in order, and each record's columns in order. So it names the failing column of the first failing **record**, not the lowest failing column of all.
- It checks claims only. A message can be raw although every claim holds: see [why a message went raw](encode.md#why-a-message-went-raw).

## Exceptions

Throws nothing.

## Complexity

`first_misfit` is linear in the records it looks at. The rest are constant expressions.

## Example

<!-- example: report.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Sample {
    std::uint64_t time_us;
    std::uint32_t rpm;
    std::int32_t torque;
};
LINEPACK_MEMBERS(Sample, time_us, rpm, torque)
using Samples = linepack::codec<Sample,
    linepack::delta<std::uint16_t>, linepack::upto<8000>, linepack::sbits<11>>;

int main() {
    using Report = Samples::report;
    std::printf("stride %zu bytes, per_line %zu\n", Report::stride, Samples::per_line);
    for (unsigned width : Report::width_bits) std::printf("width %u\n", width);
    std::printf("bits to lose for %zu per line: %zu\n",
                Samples::per_line + 1, Report::bits_to_lose(Samples::per_line + 1));

    Sample data[20];
    for (std::uint32_t i = 0; i < 20; ++i) data[i] = {10 + i, 900 + i, 100};
    data[19].rpm = 9000;                // the last record, in the second line
    alignas(64) unsigned char storage[sizeof data];
    std::printf("packed %d\n", Samples::encode(storage, data).packed);
    if (const auto misfit = Report::first_misfit(data))
        std::printf("record %zu, column %zu, member %.*s\n", misfit->record, misfit->column,
                    static_cast<int>(misfit->member.size()), misfit->member.data());
}
```

Output:

<!-- output: report.cpp -->
```text
stride 5 bytes, per_line 11
width 16
width 13
width 11
bits to lose for 12 per line: 8
packed 0
record 19, column 1, member rpm
```

The message goes raw, and the diagnostic points at its last record: `rpm` is above 8000.

## See also

[sizes](sizing.md), [`codec`](codec.md)
