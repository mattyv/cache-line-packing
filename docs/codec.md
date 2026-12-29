[linepack](index.md) / codec

# linepack::codec

The schema for one record type, and the functions that write and read it.

## Declaration

```cpp
template<class T, class... Columns>
struct codec;

template<class T>
struct codec<T>;    // every member keeps its width
```

## Template parameters

| Parameter | Meaning |
|---|---|
| `T` | the record. It is trivially copyable, default constructible, standard layout, and declared with [`LINEPACK_MEMBERS`](members.md) |
| `Columns` | one column for each member, in declaration order |

A column is one of the following. [Choosing columns](columns.md) says which to use when.

| Column | Claim | Stored per record |
|---|---|---|
| the member's own type | none | the value, unchanged |
| a narrower integer type | the value fits that type | its width |
| [`bits<N>`](bits.md), [`sbits<N>`](sbits.md) | the value fits N bits | N bits |
| [`upto<Max>`](upto.md) | the value is from 0 to `Max` | the bits that `Max` needs |
| [`same<Base>`](same.md) | all records in a line hold one value | nothing |
| [`delta<W,Base>`](delta.md) | the value is within `W` of the line's first | `W` |
| [`rest<W>`](rest.md) | at least `W`; only with [`tuned`](tuned.md) | `W` or wider |

An integer or enum wider than 64 bits, such as `__int128`, is not treated as a number. Give it its own type as the column: it is copied as bytes. It cannot be narrowed, and `delta`, `same` and `upto` do not take it.

A member needs no default constructor of its own.

With no columns, `codec<T>` keeps every member's width, except that a `bool` takes one bit. It only removes padding. `codec<T>` derives from the codec it stands for.

## Member constants and functions

| Member | Page |
|---|---|
| `line_size`, `per_line`, `packed_lines`, `saves_line` | [sizes](sizing.md) |
| `encode` | [encode](encode.md) |
| `decode` | [decode](decode.md) |
| `visit` | [visit](visit.md) |
| `pack_line` | [pack_line](pack_line.md) |
| `visit_line` | [visit_line](visit_line.md) |
| `zero_slot` | [zero_slot](zero_slot.md) |
| `report` | [report](report.md) |

All functions are static. A codec holds no state and you never need an object.

## Layout

Each line holds `per_line` records, packed from its start, one after another in whole bytes. The values stored once per line (for `same` and `delta`) sit together at its end. Within a record, columns are adjacent bit fields in member order. A column copied as bytes (a `double`, a `std::array`, a struct) starts on a byte, and so does one that could not be loaded as 64 bits from where it would start. See [the byte map](how-it-works.md#a-packed-line-byte-by-byte).

## Errors

A schema that cannot work does not compile. The messages name these cases:

- the number of columns differs from the number of members (one message, "wrong number of columns");
- a member is a C array;
- a column does not suit its member, is wider than it, or has zero bits;
- `upto<Max>` is inside `delta<>` or `rest<>`, unless `Max` is 2^N - 1;
- `rest<>` is used without `tuned`;
- every column is `same<>`, so a record stores nothing;
- one record and the per-line values do not fit in 64 bytes.

## Notes

A schema can compile and still never save a line. All its messages then go raw. Check yours:

```cpp
static_assert(MyCodec::saves_line(MyCodec::per_line));
```

## Example

<!-- example: codec.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Voxel {
    std::uint32_t x, y, z;
    bool solid;
    std::uint8_t material;
};
LINEPACK_MEMBERS(Voxel, x, y, z, solid, material)

using Plain = linepack::codec<Voxel>;   // keeps every width, removes padding
using Narrow = linepack::codec<Voxel,
    linepack::delta<std::uint8_t>, linepack::delta<std::uint8_t>, linepack::delta<std::uint8_t>,
    linepack::bits<1>, linepack::upto<15>>;

int main() {
    std::printf("sizeof(Voxel) %zu\n", sizeof(Voxel));
    std::printf("Plain:  %zu bytes per record, %zu per line\n", Plain::report::stride, Plain::per_line);
    std::printf("Narrow: %zu bytes per record, %zu per line\n", Narrow::report::stride, Narrow::per_line);
}
```

Output:

<!-- output: codec.cpp -->
```text
sizeof(Voxel) 16
Plain:  14 bytes per record, 4 per line
Narrow: 4 bytes per record, 13 per line
```

## See also

[`tuned`](tuned.md), [sizes](sizing.md), [`report`](report.md)
