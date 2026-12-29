[linepack](index.md) / codec::zero_slot

# linepack::codec::zero_slot

Bits of every packed line that carry no information, so a transport may keep a tag in them.

## Declaration

```cpp
static constexpr /* unnamed type */ zero_slot;   // members: std::size_t bit, width
```

The type is private. Name it with `auto` or `decltype` if you must.

## Value

The difference field of the first [`delta`](delta.md) column in record 0. The first record of a line is the base, so its difference is always zero and the decoder ignores it.

| Member | Meaning |
|---|---|
| `bit` | bit offset from the start of the line |
| `width` | width in bits; 0 if the schema has no `delta` column |

## Preconditions

- Write only those `width` bits. The offset need not be on a byte, and the width need not be a whole number of bytes.
- Write after `pack_line` or `encode`, which store zero there.
- Use it only in **packed** lines. A raw message has record data at that place.

## Example

<!-- example: zero_slot.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>
#include <cstring>

struct Packet {
    std::uint32_t sequence;
    std::uint16_t length;
};
LINEPACK_MEMBERS(Packet, sequence, length)
using Packets = linepack::codec<Packet, linepack::delta<std::uint16_t>, std::uint16_t>;
static_assert(Packets::zero_slot.bit == 0 && Packets::zero_slot.width == 16);

int main() {
    const Packet in[3] = {{7000, 64}, {7001, 1500}, {7003, 9}};
    alignas(64) unsigned char line[Packets::line_size]{};
    if (!Packets::pack_line(line, in)) return 1;

    // Record 0 left these 16 bits zero. The transport may use them.
    const std::uint16_t tag = 0xBEEF;
    std::memcpy(line + Packets::zero_slot.bit / 8, &tag, sizeof tag);

    const auto print = [](const Packet& p) { std::printf("sequence %u length %u\n", p.sequence, p.length); };
    if (!Packets::visit_line(line, 3, print)) return 1;
}
```

Output:

<!-- output: zero_slot.cpp -->
```text
sequence 7000 length 64
sequence 7001 length 1500
sequence 7003 length 9
```

## See also

[`pack_line`](pack_line.md), [`delta`](delta.md)
