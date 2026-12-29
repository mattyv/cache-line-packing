#include "linepack.h"
#include <cstdio>
#include <cstring>

struct Hit {
    std::uint32_t object;
    std::uint16_t damage;
};
LINEPACK_MEMBERS(Hit, object, damage)
using Hits = linepack::codec<Hit, linepack::delta<std::uint8_t>, linepack::upto<255>>;

// The transport's own header. The message bytes do not record count or packed.
struct Frame {
    std::size_t count;
    bool packed;
    alignas(64) unsigned char body[32 * sizeof(Hit)];
};

int main() {
    Hit hits[32];
    for (std::uint32_t i = 0; i < 32; ++i) hits[i] = {900 + i, std::uint16_t(i)};

    Frame wire;
    const linepack::message sent = Hits::encode(wire.body, hits);
    if (!sent) return 1;
    wire.count = sent.count;
    wire.packed = sent.packed;

    // The receiver rebuilds the message from the header.
    const std::size_t size = wire.packed ? Hits::packed_lines(wire.count) * Hits::line_size
                                         : wire.count * sizeof(Hit);
    const linepack::message received{{wire.body, size}, wire.count, wire.packed};
    Hit out[32];
    std::printf("decoded %d, %zu hits in %zu bytes\n",
                Hits::decode(received, out), received.count, received.bytes.size());
    std::printf("default message is valid: %d\n", static_cast<bool>(linepack::message{}));
}
