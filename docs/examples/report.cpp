#include "linepack.h"
#include <cstdio>

struct Sample {
    std::uint64_t time_us;
    std::uint32_t rpm;
    std::int32_t torque;
};
LINEPACK_MEMBERS(Sample, time_us, rpm, torque)
using Samples = linepack::codec<Sample,
    linepack::delta<std::uint16_t>, linepack::upto<8000>, linepack::sbits<11>>;

int main() {
    using Report = Samples::report;
    std::printf("stride %zu bytes, per_line %zu\n", Report::stride, Samples::per_line);
    for (unsigned width : Report::width_bits) std::printf("width %u\n", width);
    std::printf("bits to lose for %zu per line: %zu\n",
                Samples::per_line + 1, Report::bits_to_lose(Samples::per_line + 1));

    Sample data[20];
    for (std::uint32_t i = 0; i < 20; ++i) data[i] = {10 + i, 900 + i, 100};
    data[19].rpm = 9000;                // the last record, in the second line
    alignas(64) unsigned char storage[sizeof data];
    std::printf("packed %d\n", Samples::encode(storage, data).packed);
    if (const auto misfit = Report::first_misfit(data))
        std::printf("record %zu, column %zu, member %.*s\n", misfit->record, misfit->column,
                    static_cast<int>(misfit->member.size()), misfit->member.data());
}
