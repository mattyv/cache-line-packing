#include "linepack.h"
#include <cstdio>

struct Reading {
    std::uint64_t time_us;
    std::uint16_t channel;
    std::int32_t value;
};
LINEPACK_MEMBERS(Reading, time_us, channel, value)

template<std::size_t Usual>
using Readings = linepack::tuned<Usual, Reading,
    linepack::delta<linepack::rest<std::uint16_t>>,
    linepack::upto<63>,
    linepack::delta<linepack::rest<linepack::sbits<8>>>>;

template<std::size_t Usual>
void show() {
    using C = Readings<Usual>;
    std::printf("usual %2zu: %2zu per line, time %2u bits, value %2u bits\n",
                Usual, C::per_line, C::report::width_bits[0], C::report::width_bits[2]);
}

int main() {
    show<4>();
    show<6>();
    show<10>();
    show<12>();
}
