[linepack](index.md) / codec::decode

# linepack::codec::decode

Reads a whole message into your array.

## Declaration

```cpp
[[nodiscard]] static bool decode(message m, std::span<T> dst);
```

## Parameters

| Parameter | Meaning |
|---|---|
| `m` | a message produced by `encode` of the same codec, possibly rebuilt at the receiver |
| `dst` | array for at least `m.count` records |

## Return value

True on success. False if `dst.size() < m.count`, or if `m` is empty or its size does not match its `count` and `packed`. Nothing is written when it returns false.

## Preconditions

- `m.bytes` comes from the same codec and is trusted. The contents are not checked.
- `m.bytes` and `dst` do not overlap.

## Effects

Writes `dst[0]` to `dst[m.count - 1]`. Member values equal those encoded. Padding bytes in these elements are unspecified.

## Exceptions

Throws nothing of its own.

## Complexity

Linear in `m.count`.

## Example

<!-- example: decode.cpp -->
```cpp
#include "linepack.h"
#include <array>
#include <cstdio>

struct Vertex {
    std::int32_t x, y, z;
    std::array<std::uint8_t, 4> rgba;
};
LINEPACK_MEMBERS(Vertex, x, y, z, rgba)
using Vertices = linepack::codec<Vertex,
    linepack::delta<std::int16_t>, linepack::delta<std::int16_t>,
    linepack::delta<std::int16_t>, std::array<std::uint8_t, 4>>;

int main() {
    Vertex in[12];
    for (int i = 0; i < 12; ++i) in[i] = {1000 + i, 2000 - i, -3000, {255, 128, 0, std::uint8_t(i)}};
    alignas(64) unsigned char storage[sizeof in];
    const auto msg = Vertices::encode(storage, in);

    Vertex out[12];
    std::printf("room for 11: %d\n", Vertices::decode(msg, {out, 11}));
    std::printf("room for 12: %d\n", Vertices::decode(msg, out));
    std::printf("last vertex: %d %d %d alpha %u\n", out[11].x, out[11].y, out[11].z, out[11].rgba[3]);
}
```

Output:

<!-- output: decode.cpp -->
```text
room for 11: 0
room for 12: 1
last vertex: 1011 1989 -3000 alpha 11
```

## See also

[`visit`](visit.md), [`encode`](encode.md)
