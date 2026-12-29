[linepack](index.md) / delta

# linepack::delta

A column that stores each value as its difference from the first record in the line.

## Declaration

```cpp
template<class Wire, class Base = void> struct delta {};
```

## Template parameters

| Parameter | Meaning |
|---|---|
| `Wire` | the stored difference: an integer type, `bits<N>`, `sbits<N>`, or `rest<>` of one of these. Narrower than the member |
| `Base` | type of the first value. `void` means the member's type. Otherwise a narrower integer type |

## Claim

The difference `value - first` fits `Wire`. An unsigned `Wire` allows values from the first upward, up to 2^N - 1. A signed `Wire` allows -2^(N-1) to 2^(N-1) - 1. The signedness of `Wire` sets the direction, not that of the member. With a `Base`, the first value of each line also fits `Base`.

## Storage

N bits per record, and one first value per line at the line's end. The first record stores zero in its difference.

## Preconditions

The member is an integer or character type of at most 64 bits, not `bool` and not an enum.

## Failure

The value is checked on every encode. If it does not fit, [`encode`](encode.md) sends the whole message raw and [`pack_line`](pack_line.md) returns false. A column that does not suit its member does not compile.

## Notes

The difference is computed in the member's unsigned type, so it wraps. In a 64-bit member, 5 is eight above 2^64 - 3. Each line has its own first value, so a long message may drift further than `Wire` allows.

## Example

<!-- example: delta.cpp -->
```cpp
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
```

Output:

<!-- output: delta.cpp -->
```text
18 per line
in range:           packed 1
time too far ahead: packed 0
time goes back:     packed 0
first id too wide:  packed 0
```

## See also

[`same`](same.md), [`zero_slot`](zero_slot.md)
