#include "linepack.h"
#include <cstdio>

struct Tile {
    std::uint32_t column, row, kind, flags;
};
LINEPACK_MEMBERS(Tile, column, row, kind, flags)
using Tiles = linepack::codec<Tile,
    linepack::delta<std::uint8_t>, linepack::delta<std::uint8_t>, std::uint8_t, std::uint8_t>;
static_assert(Tiles::saves_line(Tiles::per_line));   // this schema can save a line

int main() {
    std::printf("line_size %zu, per_line %zu\n", Tiles::line_size, Tiles::per_line);
    for (std::size_t n : {0, 1, 4, 5, 14, 15, 32})
        std::printf("n=%2zu: packed_lines %zu, saves_line %d\n",
                    n, Tiles::packed_lines(n), Tiles::saves_line(n));
}
