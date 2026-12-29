#include "linepack.h"
#include <cstdio>

struct Span {
    std::uint64_t start_ns;
    std::uint64_t duration_ns;
    std::uint16_t thread;
};
LINEPACK_MEMBERS(Span, start_ns, duration_ns, thread)

// At least 16 bits for the start offset and 16 for the duration; more if there is room.
using Spans = linepack::tuned<5, Span,
    linepack::delta<linepack::rest<std::uint16_t>>,
    linepack::rest<std::uint16_t>,
    linepack::bits<8>>;

int main() {
    std::printf("%zu per line\n", Spans::per_line);
    for (unsigned width : Spans::report::width_bits) std::printf("%u bits\n", width);
}
