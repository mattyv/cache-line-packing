[linepack](index.md) / sizes

# line_size, per_line, packed_lines, saves_line

Compile-time sizes of a [`codec`](codec.md).

## Declaration

```cpp
static constexpr std::size_t line_size = 64;
static constexpr std::size_t per_line;
static constexpr std::size_t packed_lines(std::size_t count);
static constexpr bool saves_line(std::size_t count);
```

## Values

| Member | Meaning |
|---|---|
| `line_size` | bytes in a line |
| `per_line` | records in one packed line: the space left after the per-line values, divided by the bytes per record. At least 1 |
| `packed_lines(count)` | lines that `count` records take when packed: `count / per_line`, rounded up; 0 for 0 |
| `saves_line(count)` | whether `packed_lines(count)` is less than the raw size, `count * sizeof(T)`, in 64-byte lines rounded up |

## Preconditions

For `saves_line`, `count * sizeof(T)` fits in `std::size_t`.

## Notes

- `packed_lines` answers even for counts that `encode` would send raw.
- `saves_line` need not be true for every count above the first one where it is true. Rounding can make the two forms take the same number of lines again.
- If `saves_line(per_line)` is false, no count saves a line.

All are constant expressions and take constant time.

## Example

<!-- example: sizing.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Tile {
    std::uint32_t column, row, kind, flags;
};
LINEPACK_MEMBERS(Tile, column, row, kind, flags)
using Tiles = linepack::codec<Tile,
    linepack::delta<std::uint8_t>, linepack::delta<std::uint8_t>, std::uint8_t, std::uint8_t>;
static_assert(Tiles::saves_line(Tiles::per_line));   // this schema can save a line

int main() {
    std::printf("line_size %zu, per_line %zu\n", Tiles::line_size, Tiles::per_line);
    for (std::size_t n : {0, 1, 4, 5, 14, 15, 32})
        std::printf("n=%2zu: packed_lines %zu, saves_line %d\n",
                    n, Tiles::packed_lines(n), Tiles::saves_line(n));
}
```

Output:

<!-- output: sizing.cpp -->
```text
line_size 64, per_line 14
n= 0: packed_lines 0, saves_line 0
n= 1: packed_lines 1, saves_line 0
n= 4: packed_lines 1, saves_line 0
n= 5: packed_lines 1, saves_line 1
n=14: packed_lines 1, saves_line 1
n=15: packed_lines 2, saves_line 1
n=32: packed_lines 3, saves_line 1
```

## See also

[`encode`](encode.md), [`report`](report.md)
