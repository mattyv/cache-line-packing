#include "linepack.h"
#include <cstdio>

struct Reading {
    std::uint64_t time_us;
    std::int64_t pressure;
    std::uint32_t station;
    std::uint32_t sensor;
    std::int16_t trim;
    bool valid;
};
LINEPACK_MEMBERS(Reading, time_us, pressure, station, sensor, trim, valid)

using Readings = linepack::codec<Reading,
    linepack::delta<std::uint16_t>,        // time_us: climbs in small steps
    linepack::delta<linepack::sbits<12>>,  // pressure: moves a little, up or down
    linepack::same<>,                      // station: the same all along the line
    linepack::upto<1000>,                  // sensor: 0 to 1000
    linepack::sbits<8>,                    // trim: small, may be negative
    linepack::bits<1>>;                    // valid: yes or no

int main() {
    std::printf("bits:");
    for (unsigned width : Readings::report::width_bits) std::printf(" %u", width);
    std::printf("\n%zu bytes a record instead of %zu, %zu to a line instead of %zu\n",
                Readings::report::stride, sizeof(Reading), Readings::per_line,
                Readings::line_size / sizeof(Reading));

    Reading readings[7];
    for (std::uint32_t i = 0; i < 7; ++i)
        readings[i] = {5'000'000 + 40 * i, 101'325 - static_cast<int>(i), 12, 40 + i, -3, true};
    alignas(64) unsigned char storage[sizeof readings];
    std::printf("packed %d\n", Readings::encode(storage, readings).packed);

    readings[4].sensor = 1001;
    std::printf("packed %d", Readings::encode(storage, readings).packed);
    if (const auto misfit = Readings::report::first_misfit(readings))
        std::printf(": record %zu, %.*s\n", misfit->record,
                    static_cast<int>(misfit->member.size()), misfit->member.data());
}
