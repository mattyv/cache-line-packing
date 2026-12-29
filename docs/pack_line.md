[linepack](index.md) / codec::pack_line

# linepack::codec::pack_line

Writes up to `per_line` records into one line, for a transport that does its own framing.

## Declaration

```cpp
[[nodiscard]] static bool pack_line(std::span<unsigned char, line_size> line,
                                    std::span<const T> records);
```

## Parameters

| Parameter | Meaning |
|---|---|
| `line` | 64 bytes |
| `records` | from 1 to `per_line` records |

## Return value

True if every record was written. False if `records` is empty or longer than `per_line`, or a value breaks a claim.

## Preconditions

- `line` should start on a 64-byte boundary, so that the record stays on one cache line. Unlike `encode`, this function does not assert it: a span cannot carry the alignment, so the check would run in every build that keeps `assert`, on the path where this function is used for speed. A misaligned line is still written correctly.
- `line` and `records` do not overlap.
- **Never publish a line after a false return.** It may be partly written.

## Effects

Writes the records and the per-line values. Other bytes of the line are left as they were: zero them first if stale bytes matter. There is no raw fallback; decide yourself what to send instead. If a message takes several lines, do not publish any of it until every line has succeeded, or make sure the receiver can discard the earlier ones.

## Exceptions

Throws nothing of its own.

## Complexity

Linear in `records.size()`, stopping at the first failing value.

## Notes

`pack_line` does not consult `saves_line` or `pack_counts`. A message that you build from lines for a count where `saves_line` is false is refused by `visit` and `decode`; read it with `visit_line`.

## Example

<!-- example: pack_line.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Point {
    std::uint32_t x, y;
};
LINEPACK_MEMBERS(Point, x, y)
using Points = linepack::codec<Point, linepack::delta<std::uint8_t>, linepack::delta<std::uint8_t>>;

int main() {
    Point points[Points::per_line];
    for (std::uint32_t i = 0; i < Points::per_line; ++i) points[i] = {100 + i, 200 + i};
    alignas(64) unsigned char line[Points::line_size]{};

    std::printf("%zu per line\n", Points::per_line);
    std::printf("fits:        %d\n", Points::pack_line(line, points));
    points[5].x = 1000;
    // The line is now half written. Do not publish it.
    std::printf("x too far:   %d\n", Points::pack_line(line, points));
    std::printf("no records:  %d\n", Points::pack_line(line, {}));
}
```

Output:

<!-- output: pack_line.cpp -->
```text
28 per line
fits:        1
x too far:   0
no records:  0
```

## See also

[`visit_line`](visit_line.md), [`zero_slot`](zero_slot.md)
