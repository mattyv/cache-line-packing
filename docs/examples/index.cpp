#include "linepack.h"
#include <cstdio>

struct Sample {
    std::uint64_t time_us;
    std::uint32_t sensor;
    std::int32_t millidegrees;
    bool ok;
};
LINEPACK_MEMBERS(Sample, time_us, sensor, millidegrees, ok)

// One claim per field. A message that breaks a claim is sent raw.
using Samples = linepack::codec<Sample,
    linepack::delta<std::uint16_t>,     // at most 65535 us after the line's first
    linepack::upto<1000>,               // sensor number, 10 bits
    linepack::delta<linepack::sbits<12>>,  // within -2048..2047 of the line's first
    linepack::bits<1>>;

int main() {
    Sample input[8], output[8];
    for (unsigned i = 0; i < 8; ++i)
        input[i] = {1'000'000 + 250 * i, 40 + i, 21'500 - 15 * static_cast<int>(i), true};

    alignas(64) unsigned char storage[sizeof input];
    const linepack::message msg = Samples::encode(storage, input);
    std::printf("%zu records, %zu bytes raw, %zu bytes sent, packed %d\n",
                msg.count, sizeof input, msg.bytes.size(), msg.packed);

    if (!Samples::decode(msg, output)) return 1;
    std::printf("last: t=%llu sensor=%u value=%d ok=%d\n",
                static_cast<unsigned long long>(output[7].time_us),
                output[7].sensor, output[7].millidegrees, output[7].ok);
}
