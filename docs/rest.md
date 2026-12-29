[linepack](index.md) / rest

# linepack::rest

A column with a minimum width, which [`tuned`](tuned.md) may widen.

## Declaration

```cpp
template<class Wire> struct rest {};
```

## Template parameters

| Parameter | Meaning |
|---|---|
| `Wire` | the minimum: an integer type, `bits<N>` or `sbits<N>` |

Use it as `rest<W>` or `delta<rest<W>>`, with or without a `Base`.

## Claim

At least the claim of `W`. After widening, the column accepts whatever its final width holds.

## Storage

Its final width. Read it from [`report::width_bits`](report.md).

## Preconditions

Only inside `tuned`.

## Failure

The value is checked on every encode. If it does not fit, [`encode`](encode.md) sends the whole message raw and [`pack_line`](pack_line.md) returns false. A column that does not suit its member does not compile. `rest` in a plain `codec` does not compile.

## Notes

`tuned` adds whole bytes, up to 56 bits and the member's width (one bit less inside `delta`). A step that would pass the limit is not taken: a minimum of 9 bits on a 16-bit member stays 9. A wider layout is not guaranteed by the claim `W`, so write `W` as the narrowest you can live with.

## Example

<!-- example: rest.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Span {
    std::uint64_t start_ns;
    std::uint64_t duration_ns;
    std::uint16_t thread;
};
LINEPACK_MEMBERS(Span, start_ns, duration_ns, thread)

// At least 16 bits for the start offset and 16 for the duration; more if there is room.
using Spans = linepack::tuned<5, Span,
    linepack::delta<linepack::rest<std::uint16_t>>,
    linepack::rest<std::uint16_t>,
    linepack::bits<8>>;

int main() {
    std::printf("%zu per line\n", Spans::per_line);
    for (unsigned width : Spans::report::width_bits) std::printf("%u bits\n", width);
}
```

Output:

<!-- output: rest.cpp -->
```text
5 per line
40 bits
40 bits
8 bits
```

## See also

[`tuned`](tuned.md), [`delta`](delta.md)
