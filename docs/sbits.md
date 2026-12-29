[linepack](index.md) / sbits

# linepack::sbits

A column that stores a two's-complement signed value in N bits.

## Declaration

```cpp
template<unsigned N> struct sbits {};
```

## Template parameters

| Parameter | Meaning |
|---|---|
| `N` | bits per record, including the sign, from 1 to the width of the member |

## Claim

The value is from -2^(N-1) to 2^(N-1) - 1.

## Storage

N bits per record. Nothing per line.

## Preconditions

None beyond those of [`codec`](codec.md). The claim need not hold: it is checked.

## Failure

The value is checked on every encode. If it does not fit, [`encode`](encode.md) sends the whole message raw and [`pack_line`](pack_line.md) returns false. A column that does not suit its member does not compile.

## Notes

The member may be unsigned; only its values from 0 to 2^(N-1) - 1 then fit. A `bool` member needs N of 2 or more: `sbits<1>` holds only -1 and 0, so it does not compile. A signed integer type as a column, such as `std::int16_t`, means the same as `sbits<16>`.

## Example

<!-- example: sbits.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Velocity {
    std::int32_t dx, dy;
};
LINEPACK_MEMBERS(Velocity, dx, dy)

// -512..511 in each direction.
using Velocities = linepack::codec<Velocity, linepack::sbits<10>, linepack::sbits<10>>;

int main() {
    Velocity v[24]{};
    v[0] = {-512, 511};
    alignas(64) unsigned char storage[sizeof v];
    Velocity out[24];

    const auto msg = Velocities::encode(storage, v);
    if (!Velocities::decode(msg, out)) return 1;
    std::printf("packed %d, first = (%d, %d)\n", msg.packed, out[0].dx, out[0].dy);

    v[1].dx = 512;
    std::printf("after dx=512: packed %d\n", Velocities::encode(storage, v).packed);
}
```

Output:

<!-- output: sbits.cpp -->
```text
packed 1, first = (-512, 511)
after dx=512: packed 0
```

## See also

[`bits`](bits.md), [`delta`](delta.md)
