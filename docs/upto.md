[linepack](index.md) / upto

# linepack::upto

A column for a value from 0 to `Max`, in the narrowest width that holds `Max`.

## Declaration

```cpp
template<auto Max>
using upto = /* bits<N> when Max is 2^N - 1, else an N-bit column limited to Max */;
```

N is the bit width of `Max`.

## Template parameters

| Parameter | Meaning |
|---|---|
| `Max` | a positive integer or enumerator |

## Claim

The value is from 0 to `Max`. `upto<1000>` takes 10 bits, as `bits<10>` does, and rejects 1001.

## Storage

N bits per record. The bytes are those of `bits<N>`.

## Cost

When `Max` is 2^N - 1, `upto<Max>` is `bits<N>` itself. Otherwise each value is compared with `Max` on encode. Decoding is that of `bits<N>` and does not check the limit: bytes that this codec did not write can decode to a value above `Max`.

## Failure

The value is checked on every encode. If it does not fit, [`encode`](encode.md) sends the whole message raw and [`pack_line`](pack_line.md) returns false. A column that does not suit its member does not compile. A floating-point or negative `Max`, `upto<0>` and a `Max` wider than 64 bits do not compile.

## Notes

For an enum member, pass the last enumerator: `upto<Suit::spades>`.

`upto<Max>` limits a field's own value, so it cannot go inside [`delta`](delta.md) or [`rest`](rest.md), which would not keep the limit: use [`bits<N>`](bits.md) there. When `Max` is 2^N - 1, `upto<Max>` is `bits<N>` and works there too.

## Example

<!-- example: upto.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>
#include <type_traits>

enum class Suit : std::uint8_t { clubs, diamonds, hearts, spades };

struct Card {
    std::uint32_t rank;
    Suit suit;
};
LINEPACK_MEMBERS(Card, rank, suit)

static_assert(std::is_same_v<linepack::upto<15>, linepack::bits<4>>);
using Cards = linepack::codec<Card, linepack::upto<13>, linepack::upto<Suit::spades>>;

int main() {
    std::printf("rank %u bits, suit %u bits, %zu byte per card\n",
                Cards::report::width_bits[0], Cards::report::width_bits[1], Cards::report::stride);

    // 14 would fit in 4 bits, but upto<13> stops at 13.
    Card hand[1] = {{13, Suit::clubs}};
    alignas(64) unsigned char line[64];
    std::printf("rank 13 accepted: %d\n", Cards::pack_line(line, hand));
    hand[0].rank = 14;
    std::printf("rank 14 accepted: %d\n", Cards::pack_line(line, hand));
}
```

Output:

<!-- output: upto.cpp -->
```text
rank 4 bits, suit 2 bits, 1 byte per card
rank 13 accepted: 1
rank 14 accepted: 0
```

## See also

[`bits`](bits.md)
