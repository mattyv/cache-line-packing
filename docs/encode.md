[linepack](index.md) / codec::encode

# linepack::codec::encode

Writes records into a buffer, packed if possible and raw otherwise.

## Declaration

```cpp
[[nodiscard]] static message encode(std::span<unsigned char> dst,
                                    std::span<const T> src,
                                    pack_counts pays = {});
```

## Parameters

| Parameter | Meaning |
|---|---|
| `dst` | destination buffer |
| `src` | records to send |
| `pays` | counts the sender may pack; see [`pack_counts`](pack_counts.md) |

## Return value

A [`message`](message.md) over the start of `dst`. An empty message (false) if `src` is empty or `dst` is smaller than `src.size() * sizeof(T)`. The buffer must hold the raw size **even if the message would pack**.

The message is packed if all of these hold:

1. `saves_line(src.size())`,
2. `pays[src.size()]`,
3. every record keeps every claim.

Otherwise it is raw. A broken claim is not an error.

### Why a message went raw

Ask in this order:

| Test | If so |
|---|---|
| `!msg` | the message is not raw but empty: `src` is empty, or `dst` is too small |
| `!Codec::saves_line(src.size())` | packing this many records saves no line |
| `!pays[src.size()]` | your [`pack_counts`](pack_counts.md) turned this size off |
| `Codec::report::first_misfit(src)` has a value | a record [breaks a claim](report.md), and the value says which |

## Preconditions

- `dst` starts on a 64-byte boundary. Asserted unless `NDEBUG` is defined.
- `dst` and `src` do not overlap.

## Effects

A packed message has its unused bytes set to zero. A raw message is a byte copy of `src`, including any padding inside the records. Bytes of `dst` past the returned size are unspecified after a failed packing attempt.

## Exceptions

The function throws nothing of its own. It is not declared `noexcept`.

## Complexity

Linear in `src.size()`. A message that fails to pack costs the attempt, up to the first failing value, and then the raw copy.

## Example

<!-- example: encode.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Entity {
    std::uint32_t id;
    std::int32_t x, y;
    std::uint8_t health;
};
LINEPACK_MEMBERS(Entity, id, x, y, health)
using Entities = linepack::codec<Entity,
    linepack::delta<std::uint16_t>, linepack::delta<std::int16_t>,
    linepack::delta<std::int16_t>, linepack::upto<100>>;

void report(const char* label, linepack::message msg) {
    std::printf("%-18s valid %d, packed %d, %3zu bytes\n",
                label, static_cast<bool>(msg), msg.packed, msg.bytes.size());
}

int main() {
    Entity world[16];
    for (std::uint32_t i = 0; i < 16; ++i)
        world[i] = {i, 10'000 + static_cast<int>(i), -500, 100};
    alignas(64) unsigned char storage[sizeof world];

    report("all claims hold:", Entities::encode(storage, world));
    report("one record:", Entities::encode(storage, {world, 1}));
    world[15].health = 200;
    report("a claim fails:", Entities::encode(storage, world));
    report("buffer too small:", Entities::encode({storage, sizeof storage - 1}, world));
    report("no records:", Entities::encode(storage, {}));
}
```

Output:

<!-- output: encode.cpp -->
```text
all claims hold:   valid 1, packed 1, 192 bytes
one record:        valid 1, packed 0,  16 bytes
a claim fails:     valid 1, packed 0, 256 bytes
buffer too small:  valid 0, packed 0,   0 bytes
no records:        valid 0, packed 0,   0 bytes
```

## See also

[`decode`](decode.md), [`visit`](visit.md), [`report`](report.md)
