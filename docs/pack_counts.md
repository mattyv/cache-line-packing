[linepack](index.md) / pack_counts

# linepack::pack_counts

A table of the message sizes that the sender should pack.

## Declaration

```cpp
struct pack_counts {
    std::uint64_t bits = ~std::uint64_t{};
    constexpr bool operator[](std::size_t count) const;
};
```

## Members

| Member | Meaning |
|---|---|
| `bits` | bit n-1 allows packing a message of n records. Counts above 64 follow bit 63 |
| `operator[]` | the bit for `count`; false for 0 |

The default allows every count.

## Notes

- [`encode`](encode.md) packs when the schema saves a line at this count **and** the table allows it. The table can only turn packing off.
- Only the sender uses it. The receiver reads `message::packed`.
- Which counts are worth packing depends on the machine, the two cores and the record. Only a measurement answers it. The repository's `bench/calibrate.py` turns benchmark results into a value for `bits`; [Measuring on your machine](benchmark.md) describes how. The default is correct but is not claimed to be fastest.

## Example

<!-- example: pack_counts.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Key {
    std::uint64_t id;
    std::uint64_t pressed;
};
LINEPACK_MEMBERS(Key, id, pressed)
using Keys = linepack::codec<Key, linepack::delta<std::uint8_t>, linepack::bits<1>>;

int main() {
    Key keys[8]{};
    alignas(64) unsigned char storage[sizeof keys];

    // A made-up table that sends messages of exactly 8 records raw. A real one comes
    // from a measurement on the machine that will run the code.
    constexpr linepack::pack_counts table{~(std::uint64_t{1} << (8 - 1))};
    static_assert(table[7] && !table[8] && !table[0] && table[1000]);

    std::printf("default: packed %d\n", Keys::encode(storage, keys).packed);
    std::printf("table:   packed %d\n", Keys::encode(storage, keys, table).packed);
}
```

Output:

<!-- output: pack_counts.cpp -->
```text
default: packed 1
table:   packed 0
```

## See also

[`encode`](encode.md), [`tuned`](tuned.md)
