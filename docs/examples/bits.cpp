#include "linepack.h"
#include <cstdio>

struct Pixel {
    std::uint16_t red, green, blue;
};
LINEPACK_MEMBERS(Pixel, red, green, blue)

// Ten bits per channel.
using Pixels = linepack::codec<Pixel, linepack::bits<10>, linepack::bits<10>, linepack::bits<10>>;

int main() {
    Pixel pixels[32]{};
    pixels[0] = {1023, 512, 0};
    alignas(64) unsigned char storage[sizeof pixels];

    linepack::message msg = Pixels::encode(storage, pixels);
    std::printf("in range:    packed %d, %zu bytes\n", msg.packed, msg.bytes.size());

    pixels[31].blue = 1024;   // needs eleven bits
    msg = Pixels::encode(storage, pixels);
    std::printf("out of range: packed %d, %zu bytes\n", msg.packed, msg.bytes.size());
}
