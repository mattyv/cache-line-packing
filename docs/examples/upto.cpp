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
