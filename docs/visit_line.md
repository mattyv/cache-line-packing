[linepack](index.md) / codec::visit_line

# linepack::codec::visit_line

Calls a function with each record of one packed line.

## Declaration

```cpp
template<class Sink>
[[nodiscard]] static bool visit_line(std::span<const unsigned char, line_size> line,
                                     std::size_t count, Sink&& sink);
```

## Parameters

| Parameter | Meaning |
|---|---|
| `line` | a line written by `pack_line` or `encode` of the same codec |
| `count` | the number of records written to it |
| `sink` | callable with a temporary `T`, as for [`visit`](visit.md) |

## Return value

False, with no calls, if `count` is 0 or more than `per_line`. Otherwise true.

## Preconditions

`count` is the number that was written. The line does not record it, and a larger number up to `per_line` yields meaningless records without an error. The line is trusted and unchanged during the call.

## Exceptions

An exception from `sink` propagates.

## Complexity

Linear in `count`.

## Example

<!-- example: visit_line.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Note {
    std::uint32_t tick;
    std::uint8_t pitch, velocity;
};
LINEPACK_MEMBERS(Note, tick, pitch, velocity)
using Notes = linepack::codec<Note, linepack::delta<std::uint16_t>, linepack::bits<7>, linepack::bits<7>>;

int main() {
    const Note chord[3] = {{480, 60, 90}, {480, 64, 80}, {482, 67, 85}};
    alignas(64) unsigned char line[Notes::line_size]{};
    if (!Notes::pack_line(line, chord)) return 1;

    // The receiver must be told that the line holds three records.
    const auto print = [](const Note& n) { std::printf("tick %u pitch %u\n", n.tick, n.pitch); };
    if (!Notes::visit_line(line, 3, print)) return 1;
    std::printf("count 0 refused: %d\n", !Notes::visit_line(line, 0, print));
}
```

Output:

<!-- output: visit_line.cpp -->
```text
tick 480 pitch 60
tick 480 pitch 64
tick 482 pitch 67
count 0 refused: 1
```

## See also

[`pack_line`](pack_line.md), [`visit`](visit.md)
