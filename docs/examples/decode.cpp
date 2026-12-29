#include "linepack.h"
#include <array>
#include <cstdio>

struct Vertex {
    std::int32_t x, y, z;
    std::array<std::uint8_t, 4> rgba;
};
LINEPACK_MEMBERS(Vertex, x, y, z, rgba)
using Vertices = linepack::codec<Vertex,
    linepack::delta<std::int16_t>, linepack::delta<std::int16_t>,
    linepack::delta<std::int16_t>, std::array<std::uint8_t, 4>>;

int main() {
    Vertex in[12];
    for (int i = 0; i < 12; ++i) in[i] = {1000 + i, 2000 - i, -3000, {255, 128, 0, std::uint8_t(i)}};
    alignas(64) unsigned char storage[sizeof in];
    const auto msg = Vertices::encode(storage, in);

    Vertex out[12];
    std::printf("room for 11: %d\n", Vertices::decode(msg, {out, 11}));
    std::printf("room for 12: %d\n", Vertices::decode(msg, out));
    std::printf("last vertex: %d %d %d alpha %u\n", out[11].x, out[11].y, out[11].z, out[11].rgba[3]);
}
