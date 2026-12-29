#include "linepack.h"
#include <cstdio>

struct Key {
    std::uint64_t id;
    std::uint64_t pressed;
};
LINEPACK_MEMBERS(Key, id, pressed)
using Keys = linepack::codec<Key, linepack::delta<std::uint8_t>, linepack::bits<1>>;

int main() {
    Key keys[8]{};
    alignas(64) unsigned char storage[sizeof keys];

    // A made-up table that sends messages of exactly 8 records raw. A real one comes
    // from a measurement on the machine that will run the code.
    constexpr linepack::pack_counts table{~(std::uint64_t{1} << (8 - 1))};
    static_assert(table[7] && !table[8] && !table[0] && table[1000]);

    std::printf("default: packed %d\n", Keys::encode(storage, keys).packed);
    std::printf("table:   packed %d\n", Keys::encode(storage, keys, table).packed);
}
