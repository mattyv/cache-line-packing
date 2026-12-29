#include "linepack.h"
#include <cstdio>
#include <cstring>

struct Packet {
    std::uint32_t sequence;
    std::uint16_t length;
};
LINEPACK_MEMBERS(Packet, sequence, length)
using Packets = linepack::codec<Packet, linepack::delta<std::uint16_t>, std::uint16_t>;
static_assert(Packets::zero_slot.bit == 0 && Packets::zero_slot.width == 16);

int main() {
    const Packet in[3] = {{7000, 64}, {7001, 1500}, {7003, 9}};
    alignas(64) unsigned char line[Packets::line_size]{};
    if (!Packets::pack_line(line, in)) return 1;

    // Record 0 left these 16 bits zero. The transport may use them.
    const std::uint16_t tag = 0xBEEF;
    std::memcpy(line + Packets::zero_slot.bit / 8, &tag, sizeof tag);

    const auto print = [](const Packet& p) { std::printf("sequence %u length %u\n", p.sequence, p.length); };
    if (!Packets::visit_line(line, 3, print)) return 1;
}
