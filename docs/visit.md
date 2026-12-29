[linepack](index.md) / codec::visit

# linepack::codec::visit

Calls a function with each record of a message, without an array.

## Declaration

```cpp
template<class Sink>
[[nodiscard]] static bool visit(message m, Sink&& sink);
```

## Parameters

| Parameter | Meaning |
|---|---|
| `m` | the message |
| `sink` | callable with a `T` passed as a temporary, so take `const T&` or `T`, not `T&` |

## Return value

False, with no calls, if `m` is empty or its size does not match its `count` and `packed`. True after `sink` has seen all `m.count` records, in order.

## Preconditions

As for [`decode`](decode.md): same codec, trusted bytes. The bytes stay unchanged until `visit` returns.

## Exceptions

An exception from `sink` propagates. The remaining records are not visited.

## Complexity

Linear in `m.count`. Each record is rebuilt as a temporary `T`, valid for one call.

## Example

<!-- example: visit.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Call {
    std::uint64_t start_ns;
    std::uint32_t duration_ns;
    std::uint16_t function;
};
LINEPACK_MEMBERS(Call, start_ns, duration_ns, function)
using Calls = linepack::codec<Call,
    linepack::delta<std::uint32_t>, linepack::upto<1'000'000>, linepack::upto<4095>>;

int main() {
    Call calls[10];
    for (std::uint16_t i = 0; i < 10; ++i) calls[i] = {90'000 + 1000u * i, 100u + i, i};
    alignas(64) unsigned char storage[sizeof calls];
    const auto msg = Calls::encode(storage, calls);

    std::uint64_t total = 0;
    const bool ok = Calls::visit(msg, [&](const Call& call) { total += call.duration_ns; });
    std::printf("visited %d, packed %d, total %llu ns\n",
                ok, msg.packed, static_cast<unsigned long long>(total));
}
```

Output:

<!-- output: visit.cpp -->
```text
visited 1, packed 1, total 1045 ns
```

## See also

[`decode`](decode.md), [`visit_line`](visit_line.md)
