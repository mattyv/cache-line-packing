#include "linepack.h"
#include <cstdio>

struct Velocity {
    std::int32_t dx, dy;
};
LINEPACK_MEMBERS(Velocity, dx, dy)

// -512..511 in each direction.
using Velocities = linepack::codec<Velocity, linepack::sbits<10>, linepack::sbits<10>>;

int main() {
    Velocity v[24]{};
    v[0] = {-512, 511};
    alignas(64) unsigned char storage[sizeof v];
    Velocity out[24];

    const auto msg = Velocities::encode(storage, v);
    if (!Velocities::decode(msg, out)) return 1;
    std::printf("packed %d, first = (%d, %d)\n", msg.packed, out[0].dx, out[0].dy);

    v[1].dx = 512;
    std::printf("after dx=512: packed %d\n", Velocities::encode(storage, v).packed);
}
