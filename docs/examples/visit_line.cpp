#include "linepack.h"
#include <cstdio>

struct Note {
    std::uint32_t tick;
    std::uint8_t pitch, velocity;
};
LINEPACK_MEMBERS(Note, tick, pitch, velocity)
using Notes = linepack::codec<Note, linepack::delta<std::uint16_t>, linepack::bits<7>, linepack::bits<7>>;

int main() {
    const Note chord[3] = {{480, 60, 90}, {480, 64, 80}, {482, 67, 85}};
    alignas(64) unsigned char line[Notes::line_size]{};
    if (!Notes::pack_line(line, chord)) return 1;

    // The receiver must be told that the line holds three records.
    const auto print = [](const Note& n) { std::printf("tick %u pitch %u\n", n.tick, n.pitch); };
    if (!Notes::visit_line(line, 3, print)) return 1;
    std::printf("count 0 refused: %d\n", !Notes::visit_line(line, 0, print));
}
