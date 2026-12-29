#include "linepack.h"
#include <cstdio>

struct Sample {
    std::uint64_t time_us;
    std::uint32_t sensor;
    std::int32_t millidegrees;
    bool ok;
};
LINEPACK_MEMBERS(Sample, time_us, sensor, millidegrees, ok)
using Samples = linepack::codec<Sample, linepack::delta<std::uint16_t>, linepack::upto<1000>,
    linepack::delta<linepack::sbits<12>>, linepack::bits<1>>;

int main() {
    Sample samples[8];
    for (std::uint32_t i = 0; i < 8; ++i)
        samples[i] = {std::uint64_t{0x1122334455} + i, 40 + i, 0x5566 + static_cast<int>(i), true};
    alignas(64) unsigned char storage[sizeof samples];
    const auto msg = Samples::encode(storage, samples);
    if (!msg.packed) return 1;

    std::printf("per_line %zu, stride %zu, widths", Samples::per_line, Samples::report::stride);
    for (unsigned width : Samples::report::width_bits) std::printf(" %u", width);
    std::printf("\n");
    for (std::size_t i = 0; i < msg.bytes.size(); ++i)
        std::printf("%s%02x%s", i % 10 ? " " : "", msg.bytes[i], i % 10 == 9 || i == 63 ? "\n" : "");
}
