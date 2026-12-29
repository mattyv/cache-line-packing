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
