#include "linepack.h"
#include <cstdio>

struct Voxel {
    std::uint32_t x, y, z;
    bool solid;
    std::uint8_t material;
};
LINEPACK_MEMBERS(Voxel, x, y, z, solid, material)

using Plain = linepack::codec<Voxel>;   // keeps every width, removes padding
using Narrow = linepack::codec<Voxel,
    linepack::delta<std::uint8_t>, linepack::delta<std::uint8_t>, linepack::delta<std::uint8_t>,
    linepack::bits<1>, linepack::upto<15>>;

int main() {
    std::printf("sizeof(Voxel) %zu\n", sizeof(Voxel));
    std::printf("Plain:  %zu bytes per record, %zu per line\n", Plain::report::stride, Plain::per_line);
    std::printf("Narrow: %zu bytes per record, %zu per line\n", Narrow::report::stride, Narrow::per_line);
}
