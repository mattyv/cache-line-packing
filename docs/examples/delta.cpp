#include "linepack.h"
#include <cstdio>

struct Event {
    std::uint64_t time_ns;
    std::uint32_t id;
};
LINEPACK_MEMBERS(Event, time_ns, id)

// time: 0..65535 after the line's first. id: -128..127 from the line's first,
// and the first id of each line must fit 16 bits.
using Events = linepack::codec<Event,
    linepack::delta<std::uint16_t>,
    linepack::delta<linepack::sbits<8>, std::uint16_t>>;

bool packs(const Event (&events)[20]) {
    alignas(64) unsigned char storage[sizeof events];
    return Events::encode(storage, events).packed;
}

int main() {
    Event events[20];
    for (std::uint32_t i = 0; i < 20; ++i) events[i] = {std::uint64_t{5'000'000'000} + 100 * i, 300 - i};

    std::printf("%zu per line\n", Events::per_line);
    std::printf("in range:           packed %d\n", packs(events));
    events[1].time_ns = events[0].time_ns + 65'536;
    std::printf("time too far ahead: packed %d\n", packs(events));
    events[1].time_ns = events[0].time_ns - 1;
    std::printf("time goes back:     packed %d\n", packs(events));
    events[1].time_ns = events[0].time_ns;
    events[0].id = 70'000;
    std::printf("first id too wide:  packed %d\n", packs(events));
}
