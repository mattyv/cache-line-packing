[linepack](index.md) / bits

# linepack::bits

A column that stores an unsigned value in N bits.

## Declaration

```cpp
template<unsigned N> struct bits {};
```

## Template parameters

| Parameter | Meaning |
|---|---|
| `N` | bits per record, from 1 to the width of the member |

## Claim

The value is from 0 to 2^N - 1.

## Storage

N bits per record. Nothing per line.

## Preconditions

None beyond those of [`codec`](codec.md). The claim need not hold: it is checked.

## Failure

The value is checked on every encode. If it does not fit, [`encode`](encode.md) sends the whole message raw and [`pack_line`](pack_line.md) returns false. A column that does not suit its member does not compile.

## Notes

- The member is an integer, `bool`, character or enum type of at most 64 bits. A negative value of a signed member does not fit.
- An integer type as a column, such as `std::uint16_t`, means the same as `bits<16>`; a signed one means `sbits`.
- The member's own type as the column stores the value unchanged and checks nothing. Any trivially copyable member can use it.

## Example

<!-- example: bits.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Pixel {
    std::uint16_t red, green, blue;
};
LINEPACK_MEMBERS(Pixel, red, green, blue)

// Ten bits per channel.
using Pixels = linepack::codec<Pixel, linepack::bits<10>, linepack::bits<10>, linepack::bits<10>>;

int main() {
    Pixel pixels[32]{};
    pixels[0] = {1023, 512, 0};
    alignas(64) unsigned char storage[sizeof pixels];

    linepack::message msg = Pixels::encode(storage, pixels);
    std::printf("in range:    packed %d, %zu bytes\n", msg.packed, msg.bytes.size());

    pixels[31].blue = 1024;   // needs eleven bits
    msg = Pixels::encode(storage, pixels);
    std::printf("out of range: packed %d, %zu bytes\n", msg.packed, msg.bytes.size());
}
```

Output:

<!-- output: bits.cpp -->
```text
in range:    packed 1, 128 bytes
out of range: packed 0, 192 bytes
```

## See also

[`sbits`](sbits.md), [`upto`](upto.md)
