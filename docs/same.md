[linepack](index.md) / same

# linepack::same

A column for a value that every record in a line shares.

## Declaration

```cpp
template<class Base = void> struct same {};
```

## Template parameters

| Parameter | Meaning |
|---|---|
| `Base` | type of the stored copy. `void` means the member's type. Otherwise an integer type narrower than an integer member |

## Claim

Every record in a line holds the same value as the first record of that line. With a `Base`, that value also fits `Base`.

## Storage

Nothing per record. One copy per line, at the line's end: `sizeof(Base)` bytes, or the size of the member.

## Preconditions

The member is an integer, `bool`, character or enum type of at most 64 bits. Values are compared as integers: an enum's own `==` is not used. A `Base` needs an integer member other than `bool`.

## Failure

The value is checked on every encode. If it does not fit, [`encode`](encode.md) sends the whole message raw and [`pack_line`](pack_line.md) returns false. A column that does not suit its member does not compile.

## Notes

The claim is per line, not per message: two lines of one message may hold different values. A schema cannot consist of `same` alone.

## Example

<!-- example: same.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Triangle {
    std::uint32_t material;
    std::uint16_t a, b, c;
};
LINEPACK_MEMBERS(Triangle, material, a, b, c)

// One material per line, stored once, and it must fit 16 bits.
using Batch = linepack::codec<Triangle,
    linepack::same<std::uint16_t>, std::uint16_t, std::uint16_t, std::uint16_t>;

int main() {
    Triangle mesh[10];
    for (std::uint16_t i = 0; i < 10; ++i)
        mesh[i] = {7, i, std::uint16_t(i + 1), std::uint16_t(i + 2)};
    alignas(64) unsigned char storage[sizeof mesh];

    std::printf("%zu per line\n", Batch::per_line);
    std::printf("one material:  packed %d\n", Batch::encode(storage, mesh).packed);
    mesh[3].material = 8;
    std::printf("two materials: packed %d\n", Batch::encode(storage, mesh).packed);
}
```

Output:

<!-- output: same.cpp -->
```text
10 per line
one material:  packed 1
two materials: packed 0
```

## See also

[`delta`](delta.md)
