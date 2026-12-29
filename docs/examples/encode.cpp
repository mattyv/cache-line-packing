#include "linepack.h"
#include <cstdio>

struct Entity {
    std::uint32_t id;
    std::int32_t x, y;
    std::uint8_t health;
};
LINEPACK_MEMBERS(Entity, id, x, y, health)
using Entities = linepack::codec<Entity,
    linepack::delta<std::uint16_t>, linepack::delta<std::int16_t>,
    linepack::delta<std::int16_t>, linepack::upto<100>>;

void report(const char* label, linepack::message msg) {
    std::printf("%-18s valid %d, packed %d, %3zu bytes\n",
                label, static_cast<bool>(msg), msg.packed, msg.bytes.size());
}

int main() {
    Entity world[16];
    for (std::uint32_t i = 0; i < 16; ++i)
        world[i] = {i, 10'000 + static_cast<int>(i), -500, 100};
    alignas(64) unsigned char storage[sizeof world];

    report("all claims hold:", Entities::encode(storage, world));
    report("one record:", Entities::encode(storage, {world, 1}));
    world[15].health = 200;
    report("a claim fails:", Entities::encode(storage, world));
    report("buffer too small:", Entities::encode({storage, sizeof storage - 1}, world));
    report("no records:", Entities::encode(storage, {}));
}
