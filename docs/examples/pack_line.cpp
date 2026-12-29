#include "linepack.h"
#include <cstdio>

struct Point {
    std::uint32_t x, y;
};
LINEPACK_MEMBERS(Point, x, y)
using Points = linepack::codec<Point, linepack::delta<std::uint8_t>, linepack::delta<std::uint8_t>>;

int main() {
    Point points[Points::per_line];
    for (std::uint32_t i = 0; i < Points::per_line; ++i) points[i] = {100 + i, 200 + i};
    alignas(64) unsigned char line[Points::line_size]{};

    std::printf("%zu per line\n", Points::per_line);
    std::printf("fits:        %d\n", Points::pack_line(line, points));
    points[5].x = 1000;
    // The line is now half written. Do not publish it.
    std::printf("x too far:   %d\n", Points::pack_line(line, points));
    std::printf("no records:  %d\n", Points::pack_line(line, {}));
}
