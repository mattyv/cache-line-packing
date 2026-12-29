#include "linepack.h"
#include <cstdio>

namespace game {
struct World {
    struct Particle {
        std::uint16_t x, y;
        std::uint8_t colour;
    };
};
// A nested record is declared in the namespace around the outermost class.
LINEPACK_MEMBERS(World::Particle, x, y, colour)
}

int main() {
    using Particles = linepack::codec<game::World::Particle>;
    std::printf("sizeof %zu, packed %zu bytes per record, %zu per line\n",
                sizeof(game::World::Particle), Particles::report::stride, Particles::per_line);
}
