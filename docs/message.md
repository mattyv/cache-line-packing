[linepack](index.md) / message

# linepack::message

A view of an encoded message.

## Declaration

```cpp
struct message {
    std::span<const unsigned char> bytes;
    std::size_t count;
    bool packed;
    explicit operator bool() const;
};
```

## Members

| Member | Meaning |
|---|---|
| `bytes` | the encoded bytes, inside the buffer given to [`encode`](encode.md) |
| `count` | records in the message |
| `packed` | whether the bytes are packed lines or a raw copy |
| `operator bool` | true if `count` is not 0 |

`bytes.size()` is `packed_lines(count) * line_size` for a packed message and `count * sizeof(T)` for a raw one.

## Preconditions

- A `message` owns nothing. The buffer must outlive it and stay unchanged while you read.
- The bytes do not record `count` or `packed`. Send both with your own framing, and rebuild the `message` at the receiver.

## Failure

A default-initialised `message{}` converts to false. `encode` returns one when it refuses. `decode` and `visit` refuse a message whose `bytes.size()` does not match its `count` and `packed`, or a packed one whose count saves no line. A true `operator bool` alone does not mean the message is consistent.

## Example

<!-- example: message.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>
#include <cstring>

struct Hit {
    std::uint32_t object;
    std::uint16_t damage;
};
LINEPACK_MEMBERS(Hit, object, damage)
using Hits = linepack::codec<Hit, linepack::delta<std::uint8_t>, linepack::upto<255>>;

// The transport's own header. The message bytes do not record count or packed.
struct Frame {
    std::size_t count;
    bool packed;
    alignas(64) unsigned char body[32 * sizeof(Hit)];
};

int main() {
    Hit hits[32];
    for (std::uint32_t i = 0; i < 32; ++i) hits[i] = {900 + i, std::uint16_t(i)};

    Frame wire;
    const linepack::message sent = Hits::encode(wire.body, hits);
    if (!sent) return 1;
    wire.count = sent.count;
    wire.packed = sent.packed;

    // The receiver rebuilds the message from the header.
    const std::size_t size = wire.packed ? Hits::packed_lines(wire.count) * Hits::line_size
                                         : wire.count * sizeof(Hit);
    const linepack::message received{{wire.body, size}, wire.count, wire.packed};
    Hit out[32];
    std::printf("decoded %d, %zu hits in %zu bytes\n",
                Hits::decode(received, out), received.count, received.bytes.size());
    std::printf("default message is valid: %d\n", static_cast<bool>(linepack::message{}));
}
```

Output:

<!-- output: message.cpp -->
```text
decoded 1, 32 hits in 128 bytes
default message is valid: 0
```

## See also

[`encode`](encode.md), [`decode`](decode.md), [`visit`](visit.md)
