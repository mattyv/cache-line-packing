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

    const Sample data[3] = {{10, 900, 100}, {20, 950, 1200}, {30, 9000, 90}};
    std::printf("first unfit column: %zu\n", Report::first_unfit_column(data));
    std::printf("first record alone: %zu\n", Report::first_unfit_column({data, 1}));
}
