[linepack](index.md) / how it works

# How it works

The diagrams are also kept as an archi-techture bundle in [`.archi/linepack.json`](../.archi/linepack.json). The blocks below are its Mermaid rendering.

The codec only writes and reads bytes. The flags in these diagrams belong to the transport. This program is the smallest such transport: one message at a time, one flag written by the sender and one by the receiver. The [benchmark](../ping_pong.cpp) uses the same protocol.

<!-- example: mailbox.cpp -->
```cpp
#include "linepack.h"
#include <atomic>
#include <cstdio>
#include <thread>

struct Sample {
    std::uint64_t time_us;
    std::uint32_t sensor;
    std::int32_t millidegrees;
    bool ok;
};
LINEPACK_MEMBERS(Sample, time_us, sensor, millidegrees, ok)
using Samples = linepack::codec<Sample, linepack::delta<std::uint16_t>, linepack::upto<1000>,
    linepack::delta<linepack::sbits<12>>, linepack::bits<1>>;

// One message at a time. Only the sender writes ready, only the receiver writes ack.
struct Mailbox {
    alignas(64) unsigned char body[8 * sizeof(Sample)];
    linepack::message message;   // count, packed and where the bytes are
    alignas(128) std::atomic<std::uint64_t> ready{0};
    alignas(128) std::atomic<std::uint64_t> ack{0};
};

void receive(Mailbox& box) {
    for (std::uint64_t seq = 1; seq <= 2; ++seq) {
        while (box.ready.load(std::memory_order_acquire) != seq) std::this_thread::yield();
        std::int64_t sum = 0;
        const bool ok = Samples::visit(box.message, [&](const Sample& s) { sum += s.millidegrees; });
        std::printf("message %llu: ok %d, packed %d, %zu bytes, sum %lld\n",
                    static_cast<unsigned long long>(seq), ok, box.message.packed,
                    box.message.bytes.size(), static_cast<long long>(sum));
        box.ack.store(seq, std::memory_order_release);
    }
}

int main() {
    Mailbox box;
    std::thread receiver(receive, std::ref(box));
    Sample samples[8];
    for (std::uint32_t i = 0; i < 8; ++i) samples[i] = {1000 + i, i, 20'000, true};

    for (std::uint64_t seq = 1; seq <= 2; ++seq) {
        if (seq == 2) samples[7].millidegrees = 90'000;   // breaks a claim
        box.message = Samples::encode(box.body, samples);
        box.ready.store(seq, std::memory_order_release);
        while (box.ack.load(std::memory_order_acquire) != seq) std::this_thread::yield();
    }
    receiver.join();
}
```

Output:

<!-- output: mailbox.cpp -->
```text
message 1: ok 1, packed 1, 64 bytes, sum 160000
message 2: ok 1, packed 0, 192 bytes, sum 230000
```

## A message that fits

```mermaid
sequenceDiagram
  participant sender as Sender
  participant codec as Codec
  participant shm as Shared memory
  participant receiver as Receiver
  sender->>codec: encode(body, records)
  codec->>shm: write packed lines
  codec->>sender: message: bytes, count, packed = true
  sender->>shm: write count and packed
  sender->>shm: ready.store(seq, release)
  shm->>receiver: ready.load(acquire) returns seq
  receiver->>codec: visit(message, sink)
  shm->>receiver: records read in place from the lines
  receiver->>shm: ack.store(seq, release)
  shm->>sender: ack.load(acquire) returns seq: buffer is free
```

The sender encodes into the shared buffer. It writes `count` and `packed` where the receiver can find them, then stores the sequence number with release order. The receiver's acquire load of that number guarantees that it sees every byte written before the store. It reads the records from the lines, without first copying the message elsewhere; each record is rebuilt as a temporary. Its release store of `ack` tells the sender that the buffer may be reused.

## A message that does not fit

```mermaid
sequenceDiagram
  participant sender as Sender
  participant codec as Codec
  participant shm as Shared memory
  participant receiver as Receiver
  sender->>codec: encode(body, records)
  codec->>shm: pack records in order
  codec->>codec: a value breaks a claim: stop packing
  codec->>shm: rewrite the whole message raw
  codec->>sender: message: bytes, count, packed = false
  sender->>shm: write count and packed
  sender->>shm: ready.store(seq, release), once
  shm->>receiver: ready.load(acquire) returns seq
  receiver->>codec: visit(message, sink)
  shm->>receiver: raw records copied out one at a time
  receiver->>shm: ack.store(seq, release)
  shm->>sender: ack.load(acquire) returns seq: buffer is free
```

Packing stops at the first value that breaks a claim. `encode` then copies the whole message raw over the same buffer, and only then returns. The sender stores the flag once, after that, so the receiver cannot see the abandoned lines.

## Cache lines between the two cores

```mermaid
sequenceDiagram
  participant s as Sender core cache
  participant r as Receiver core cache
  s->>s: before: payload and flag lines Shared in both caches
  s->>r: write payload lines: invalidate your copies
  s->>s: payload lines Modified here, Invalid there
  s->>r: store flag (release): invalidate your copy of the flag line
  s->>s: flag line Modified here, Invalid there
  r->>s: load flag (acquire): miss, send the flag line
  s->>r: flag line now Shared in both
  r->>s: read each payload line: miss, send it
  s->>r: one transfer per line: 3 raw, 1 packed, then Shared
```

This is simplified. It uses three states: **Modified** (this core has the only copy and has changed it), **Shared** (one or more caches hold the same unchanged copy) and **Invalid** (no usable copy here). Real processors have more states, and may evict or prefetch a line at any time. The protocol guarantees only that a core holds a line exclusively when it writes, which removes the other copies, and that a later read gets the current data. The order in which the receiver sees the payload and the flag comes from release and acquire, not from the diagram.

Take the eight-record message from the [first example](index.md): 192 bytes raw, three lines, or one line packed. Assume the receiver has read the previous message from the same buffer.

| Line | Before the write | After the sender writes | After the sender stores the flag | After the receiver reads |
|---|---|---|---|---|
| raw, payload line 1 | sender S, receiver S | sender M, receiver I | sender M, receiver I | sender S, receiver S |
| raw, payload line 2 | sender S, receiver S | sender M, receiver I | sender M, receiver I | sender S, receiver S |
| raw, payload line 3 | sender S, receiver S | sender M, receiver I | sender M, receiver I | sender S, receiver S |
| packed, the one payload line | sender S, receiver S | sender M, receiver I | sender M, receiver I | sender S, receiver S |
| flag line (either form) | sender S, receiver S | sender S, receiver S | sender M, receiver I | sender S, receiver S |

A raw message moves three payload lines and a packed one moves one. The receiver polls the flag, so it may fetch the flag line at any time. `count` and `packed` must cross too: they can sit on the flag's line, on a payload line (a packed line has [`zero_slot`](zero_slot.md) for a tag), or on a line of their own, as in the program above. What the difference in lines is worth in time is for a measurement to say.

## Compile time

```mermaid
%%{init: {"flowchart": {"curve": "basis"}}}%%
flowchart TD
  record["Record struct"]
  members["LINEPACK_MEMBERS"]
  columns["Column claims"]
  usual["Usual count"]
  tuned["tuned chooses rest widths"]
  layout["Stride, bases,
records per line"]
  codec["Codec type"]
  table["pack_counts
(per machine)"]
  encode["encode (run time)"]
  record -->|"name the members"| members
  members -->|"one column per member"| columns
  columns -->|"minimum widths"| tuned
  usual -->|"records usually sent"| tuned
  tuned -->|"final widths"| layout
  columns -->|"without tuned"| layout
  layout -->|"fixed offsets"| codec
  codec -->|"same type on both sides"| encode
  table -->|"pack this count or not"| encode
```

The compiler turns the record and the columns into fixed offsets. [`tuned`](tuned.md) adds one step: it picks the widths of the [`rest`](rest.md) columns from the usual count. At run time, `encode` checks values against the chosen widths. The only run-time input to the decision to pack is the sender's [`pack_counts`](pack_counts.md) table, which you fill from a calibration run on each machine.

## A packed line, byte by byte

The program prints the line that eight records of the example schema produce.

<!-- example: byte_map.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

struct Sample {
    std::uint64_t time_us;
    std::uint32_t sensor;
    std::int32_t millidegrees;
    bool ok;
};
LINEPACK_MEMBERS(Sample, time_us, sensor, millidegrees, ok)
using Samples = linepack::codec<Sample, linepack::delta<std::uint16_t>, linepack::upto<1000>,
    linepack::delta<linepack::sbits<12>>, linepack::bits<1>>;

int main() {
    Sample samples[8];
    for (std::uint32_t i = 0; i < 8; ++i)
        samples[i] = {std::uint64_t{0x1122334455} + i, 40 + i, 0x5566 + static_cast<int>(i), true};
    alignas(64) unsigned char storage[sizeof samples];
    const auto msg = Samples::encode(storage, samples);
    if (!msg.packed) return 1;

    std::printf("per_line %zu, stride %zu, widths", Samples::per_line, Samples::report::stride);
    for (unsigned width : Samples::report::width_bits) std::printf(" %u", width);
    std::printf("\n");
    for (std::size_t i = 0; i < msg.bytes.size(); ++i)
        std::printf("%s%02x%s", i % 10 ? " " : "", msg.bytes[i], i % 10 == 9 || i == 63 ? "\n" : "");
}
```

Output:

<!-- output: byte_map.cpp -->
```text
per_line 10, stride 5, widths 16 10 12 1
00 00 28 00 40 01 00 29 04 40
02 00 2a 08 40 03 00 2b 0c 40
04 00 2c 10 40 05 00 2d 14 40
06 00 2e 18 40 07 00 2f 1c 40
00 00 00 00 00 00 00 00 00 00
00 00 55 44 33 22 11 00 00 00
66 55 00 00
```

The columns are 16, 10, 12 and 1 bits: 39 bits, so a record takes 5 bytes. The line holds 10 records; 8 are used here.

| Bytes | Contents |
|---|---|
| 0-4 | record 0 |
| 5-9 | record 1 |
| 10-39 | records 2 to 7, 5 bytes each |
| 40-49 | room for records 8 and 9, zeroed by `encode` |
| 50-51 | spare, zeroed by `encode` |
| 52-59 | first `time_us` of the line (8 bytes, `0x1122334455`) |
| 60-63 | first `millidegrees` of the line (4 bytes, `0x5566`) |

Within a record, counting from the lowest bit of its first byte (the data is little-endian):

| Bits | Member | Column |
|---|---|---|
| 0-15 | `time_us` minus the line's first | `delta<std::uint16_t>` |
| 16-25 | `sensor` | `upto<1000>` |
| 26-37 | `millidegrees` minus the line's first | `delta<sbits<12>>` |
| 38 | `ok` | `bits<1>` |
| 39 | unused | |

Bits 0-15 of record 0 are [`zero_slot`](zero_slot.md). The per-line values follow member order. The layout is an implementation detail: both sides must be built from the same header.

## See also

[linepack](index.md), [`codec`](codec.md), [`encode`](encode.md)
