[linepack](index.md) / codec::report

# linepack::codec::report

Facts about a layout, to help choose columns. A transport needs none of them.

## Declaration

```cpp
struct report {
    static constexpr std::size_t stride;
    static constexpr std::array<unsigned, N> width_bits;   // N = number of columns
    static constexpr std::size_t bits_to_lose(std::size_t records);
    static std::size_t first_unfit_column(std::span<const T> records);
};
```

## Members

| Member | Meaning |
|---|---|
| `stride` | bytes each record takes in a line |
| `width_bits` | bits each column stores per record, including the widths [`tuned`](tuned.md) chose. 0 for `same` |
| `bits_to_lose(records)` | bits each record must lose for that many to fit in one line; 0 if they already fit, or if `records` is 0 |
| `first_unfit_column(records)` | the column that made these records fail to pack as one line, or the number of columns if they fit |

`bits_to_lose` compares the bits of a record, including gaps left by columns that must start on a byte, with each record's share of the line in whole bytes. It keeps the per-line values as they are.

## Notes on first_unfit_column

- It tries the records in order, and each record's columns in order, and reports the first failure. So it names the failing column of the first failing **record**, not the lowest failing column of all.
- It looks at the first `per_line` records only. For a longer sample, call it on each group of `per_line`.
- It returns the number of columns for an empty span.
- Columns are numbered from 0.

## Exceptions

Throws nothing.

## Complexity

`first_unfit_column` is linear in the records it looks at. The rest are constant expressions.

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

    const Sample data[3] = {{10, 900, 100}, {20, 950, 1200}, {30, 9000, 90}};
    std::printf("first unfit column: %zu\n", Report::first_unfit_column(data));
    std::printf("first record alone: %zu\n", Report::first_unfit_column({data, 1}));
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
first unfit column: 2
first record alone: 3
```

In the second record, `torque` (column 2) does not fit. The third record's `rpm` (column 1) does not fit either, but it comes later.

## See also

[sizes](sizing.md), [`codec`](codec.md)
