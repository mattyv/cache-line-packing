[linepack](index.md) / how it works

# How it works

## The parts

Start here. This library shrinks batches of small records so they occupy fewer cache lines, the 64-byte chunks in which a processor moves memory. Follow a batch from the sender, through packing, to the receiver. The library only prepares and reads the bytes; the application carries them across.

```mermaid
%%{init: {"flowchart": {"curve": "basis"}}}%%
flowchart LR
  subgraph senders["Sender"]
    sender["Sending Application
Produces batches of small records"]
  end
  subgraph compile["linepack.h: decided at compile time"]
    schema["Record Schema
Claims how each field behaves"]
    planner["Layout Planner
Fits records into 64-byte lines"]
  end
  subgraph runtime["linepack.h: runs per message"]
    encoder["Encoder
Packs records or copies raw"]
    message["Message
Bytes, record count, packed flag"]
    decoder["Decoder
Checks size and rebuilds records"]
  end
  subgraph receivers["Receiver"]
    receiver["Receiving Application
Uses the original records"]
  end
  sender -->|"declares fields and claims"| schema
  schema -->|"supplies column widths"| planner
  planner -->|"fixes the write layout"| encoder
  planner -->|"fixes the same read layout"| decoder
  sender -->|"passes a batch of records"| encoder
  encoder -->|"produces packed or raw"| message
  message -->|"is carried by app's transport"| decoder
  decoder -->|"returns the original records"| receiver
```

1. **Sending Application.** The sender starts with a batch of small records, such as sensor readings. In the project's mailbox example, eight readings take 192 bytes as they stand and 64 bytes once packed.
2. **Record Schema.** The schema is the author's description of each field, such as "never above 1000" or "close to the first value". These claims are where most of the space saving comes from: a small range needs fewer bits. The library checks every claim as it packs.
3. **Layout Planner.** The planner turns the schema into a fixed position for every field and works out how many records fit in 64 bytes. It runs while the program is being built, so a schema whose single record cannot fit stops the build.
4. **Encoder.** The encoder packs a batch when that saves at least one 64-byte line and the sender's settings allow it. Otherwise, or if any value breaks its claim, it copies the whole batch unchanged. A wrong claim costs space, never data.
5. **Message.** A message is the encoder's result: where the bytes are, how many records they hold, and whether they are packed. It points at the sender's buffer and does not own it. The application must keep that buffer intact until the receiver finishes.
6. **Decoder.** The decoder first checks that the byte size matches the record count, and refuses the message if it does not. It then rebuilds each record from the packed or unpacked bytes.
7. **Receiving Application.** The receiver gets the original field values back, whichever form the message took. In the mailbox example it adds up the temperatures, then tells the sender that the buffer is free to reuse.

## Inside the library

This view opens up the library. Read it in three parts: describe the records, plan the layout, then pack and unpack. The first two parts finish while the program is being built; packing and unpacking run for each message.

```mermaid
%%{init: {"flowchart": {"curve": "basis"}}}%%
flowchart LR
  subgraph schema["Schema declaration"]
    members["Record Declaration
Names every record field"]
    columns["Column Vocabulary
Claims each field's value range"]
    tuner["Width Tuner
Shares spare bytes among columns"]
  end
  subgraph planning["Compile-time planning"]
    checks["Schema Checks
Rejects invalid columns at compile time"]
    layout["Line Layout
Places fields within 64 bytes"]
    report["Schema Report
Helps authors choose columns"]
  end
  subgraph sending["Sending"]
    packcounts["Pack Counts
Calibrated packing choice per count"]
    encoder["Message Encoder
Packs or falls back to raw"]
    packer["Line Packer
Checks and packs one line"]
  end
  subgraph wire["Wire representation"]
    message["Message
Holds bytes, count, packed flag"]
    bits["Bit Storage
Loads and stores bit fields"]
  end
  subgraph receiving["Receiving"]
    reader["Message Reader
Validates, then visits or decodes"]
    unpacker["Line Unpacker
Rebuilds records from one line"]
  end
  members -->|"supplies field types"| checks
  columns -->|"supplies minimum widths"| tuner
  columns -->|"supplies fixed column claims"| checks
  tuner -->|"supplies widened columns"| checks
  checks -->|"passes valid column specs"| layout
  layout -->|"tells whether packing saves lines"| encoder
  layout -->|"supplies write offsets"| packer
  layout -->|"supplies read offsets"| unpacker
  layout -->|"supplies widths and stride"| report
  report -->|"trial-packs sample records"| packer
  packcounts -->|"allows or vetoes packing"| encoder
  encoder -->|"sends records per line"| packer
  packer -->|"returns packed or unfit"| encoder
  packer -->|"stores fields through"| bits
  encoder -->|"produces packed or raw"| message
  message -->|"delivers bytes and count"| reader
  reader -->|"passes each packed line"| unpacker
  unpacker -->|"loads fields through"| bits
```

1. **Record Declaration.** The author lists every field of a record once, in order. The library needs this list to reach each field. Leaving a field out stops the build, so none can be dropped by accident.
2. **Column Vocabulary.** A column is a claim about one field's values. A field can keep its full size, use fewer bits, store only its difference from the first record in the line, or be stored once when every record shares it. Tighter claims can fit more records in a line, but reject more values.
3. **Width Tuner.** The tuner is optional. Given the batch size the sender usually sends, it hands spare space to the columns marked as flexible. Wider columns accept more values, so fewer batches need a plain copy.
4. **Schema Checks.** These checks reject a schema that makes no sense, such as a column wider than its field. They run while the program is being built, and the error message explains the mistake.
5. **Line Layout.** The layout gives every field a fixed place in the 64-byte line. Records sit at the front, and values stored once per line sit at the end. It also tells the encoder whether a given batch would use fewer lines.
6. **Schema Report.** The report helps an author choose columns; sending and receiving do not need it. It shows how much space each column takes, how much must go to fit more records, and which record and member first break a claim in a sample message.
7. **Pack Counts.** Saving a line does not always save time. This setting lets the sender say which batch sizes are worth packing, based on measurements from the actual machine. By default it allows every size.
8. **Message Encoder.** The encoder chooses for the whole batch: pack it or copy it. It packs only if that saves a line and the batch size is allowed. If any line fails, it starts again with a plain copy, so a message is never half packed.
9. **Line Packer.** The packer writes a group of records into one line and tests the values against their claims. It stops at the first value that does not fit and reports failure.
10. **Bit Storage.** Fields can start and end partway through a byte, but memory is written in whole bytes. These helpers handle that detail for both sides, so the rest of the library can think in whole fields.
11. **Message.** The message holds the location of the bytes, the record count and the packed-or-not flag. The library does not write the count or flag into the bytes, so the application must deliver them too.
12. **Message Reader.** The reader refuses a message whose size does not match its count. It then either hands records to the application one at a time or fills an array supplied by the application.
13. **Line Unpacker.** The unpacker reverses the packer. It reads each field from its fixed place, adds back the first record's value where only a difference was stored, and rebuilds the record.

## One message, step by step

This flow follows one batch from the sender's request to the receiver's records. Look for the two routes that lead to a plain copy: packing is not worthwhile, or a value does not fit. Both still deliver the data.

```mermaid
%%{init: {"flowchart": {"curve": "basis"}}}%%
flowchart TD
  subgraph checks["Sender Checks"]
    start["Encode records into buffer"]
    room{"Records present, raw copy fits?"}
    empty["Return empty message"]
    worth{"Saves a line, count allowed?"}
  end
  subgraph build["Build Message"]
    pack["Pack next 64-byte line"]
    fits{"Every value fits its column?"}
    more{"More records left?"}
    raw["Copy whole message raw"]
    msg["Return bytes, count, packed flag"]
  end
  subgraph read["Receiver: Visit or Decode"]
    valid{"Size, count and room valid?"}
    refuse["Return false"]
    form{"Message packed?"}
    unpack["Rebuild records line by line"]
    rawread["Read records from raw bytes"]
  end
  start --> room
  room -->|"no"| empty
  room -->|"yes"| worth
  worth -->|"yes"| pack
  worth -->|"no"| raw
  pack --> fits
  fits -->|"yes"| more
  fits -->|"no, abandon packing"| raw
  more -->|"yes"| pack
  more -->|"no, packed = true"| msg
  raw -->|"packed = false"| msg
  msg -->|"caller transports message"| valid
  valid -->|"no"| refuse
  valid -->|"yes"| form
  form -->|"yes"| unpack
  form -->|"no"| rawread
```

1. **Encode records into buffer.** The sender supplies a batch of records and a buffer to write into. The buffer should begin on a 64-byte boundary, so that each packed line occupies exactly one cache line.
2. **Records present, raw copy fits?.** The batch must contain at least one record, and the buffer must have room for a plain copy. That room is required even if packing would need less, so the fallback always works.
3. **Return empty message.** If either condition fails, the sender gets an empty message and the buffer is untouched. The sender should check for this.
4. **Saves a line, count allowed?.** Packing goes ahead only if it uses fewer 64-byte lines and the sender's settings allow this batch size. Otherwise the batch goes straight to a plain copy.
5. **Pack next 64-byte line.** The library takes as many records as fit in one line and writes them in their compact form.
6. **Every value fits its column?.** The library tests values against the author's claims as it writes them. One value that does not fit ends packing for the whole batch, including lines already finished.
7. **More records left?.** If records remain, the library fills another line. If not, the packed message is complete.
8. **Copy whole message raw.** The library copies all the records unchanged. The copy starts at the front of the same buffer and replaces any abandoned packing attempt.
9. **Return bytes, count, packed flag.** The sender receives the location of the bytes, the record count and whether they are packed. The application then passes all of this to the receiver in its own way.
10. **Size, count and room valid?.** The receiver checks that the number of bytes is right for the record count and form. If it wants the records placed in an array, that array must also be large enough. These checks cover sizes only, so they cannot detect altered contents.
11. **Return false.** A message that fails the check is refused, and the receiver gets no records from it.
12. **Message packed?.** The packed flag that travelled with the message decides how the bytes are read. The receiving application does not have to choose.
13. **Rebuild records line by line.** For a packed message, the library works through each line and rebuilds the original field values. The receiver can take records one at a time or have them all written to an array.
14. **Read records from raw bytes.** For a plain copy, the records are already in their original form, so the library only copies them out.

## A small transport

The codec only writes and reads bytes. The flags in these diagrams belong to the transport. This program is the smallest such transport: one message at a time, one flag written by the sender and one by the receiver. The [benchmark](../bench/ping_pong.cpp) uses the same protocol.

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
