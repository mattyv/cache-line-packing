[linepack](index.md) / tuned

# linepack::tuned

A [`codec`](codec.md) whose [`rest`](rest.md) widths are chosen at compile time from the number of records you usually send.

## Declaration

```cpp
template<std::size_t Usual, class T, class... Columns>
using tuned = codec<T, /* the columns, with each rest<> replaced by a width */>;
```

## Template parameters

| Parameter | Meaning |
|---|---|
| `Usual` | the record count the sender mostly sends in one message. At least 1 |
| `T` | the record, as for `codec` |
| `Columns` | one column for each member. At least one must be given; there is no columnless form |

## How the widths are chosen

1. With every `rest<W>` at its minimum `W`, find how many records fit in a line, and from that the fewest lines that hold `Usual` records.
2. Find the smallest number of records per line that still needs only that many lines. If raw lines hold nearly as many, raise it so that a packed line beats a raw one, when the minimum widths allow.
3. Widen the `rest` columns one byte at a time, in turn, in column order, while that many records still fit.

The result may hold more records per line than step 2 asked for. A `rest` column grows by whole bytes only, to at most 56 bits and at most the member's width (one bit less inside `delta`).

## Return value

A `codec` type. Nothing is decided at run time. Sender and receiver must name the same type.

## Errors

Compile errors:

- `Usual` is 0;
- packing `Usual` records never saves a line with these columns, though it would at other counts, and `Usual * sizeof(T)` is over 64 bytes;
- any error that the resulting `codec` reports.

Too few columns, too many, or none give one message from this header, "wrong number of columns". `upto<Max>` inside `rest<>` or `delta<>` is refused the same way as in `codec`.

## Notes

The layout can change sharply between neighbouring values of `Usual`. Check the other counts you send with [`packed_lines`](sizing.md), and the chosen widths with [`report::width_bits`](report.md).

## Example

<!-- example: tuned.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Reading {
    std::uint64_t time_us;
    std::uint16_t channel;
    std::int32_t value;
};
LINEPACK_MEMBERS(Reading, time_us, channel, value)

template<std::size_t Usual>
using Readings = linepack::tuned<Usual, Reading,
    linepack::delta<linepack::rest<std::uint16_t>>,
    linepack::upto<63>,
    linepack::delta<linepack::rest<linepack::sbits<8>>>>;

template<std::size_t Usual>
void show() {
    using C = Readings<Usual>;
    std::printf("usual %2zu: %2zu per line, time %2u bits, value %2u bits\n",
                Usual, C::per_line, C::report::width_bits[0], C::report::width_bits[2]);
}

int main() {
    show<4>();
    show<6>();
    show<10>();
    show<12>();
}
```

Output:

<!-- output: tuned.cpp -->
```text
usual  4:  5 per line, time 48 bits, value 24 bits
usual  6:  6 per line, time 32 bits, value 24 bits
usual 10: 10 per line, time 24 bits, value  8 bits
usual 12: 13 per line, time 16 bits, value  8 bits
```

## See also

[`rest`](rest.md), [`codec`](codec.md), [`pack_counts`](pack_counts.md)
