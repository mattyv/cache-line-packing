// The only file to edit. Put your own struct, columns and values here, then build and run
// my_record to see whether packing your messages pays on your machine. See docs/my_record.md.
//
// Keep the names Record, Codec, max_records, break_every, fill_message and break_a_claim:
// my_record.cpp uses them. Everything else is yours.
#pragma once
#include "linepack.h"
#include <cstdint>
#include <span>

namespace my_record {

// ---- 1. Your struct. The example is a sensor reading. ----
struct Record {
    std::uint64_t time_us;
    std::uint32_t sensor;
    std::int32_t millidegrees;
    bool ok;
};

// ---- 2. Every member of the struct, in the order it is declared. ----
LINEPACK_MEMBERS(Record, time_us, sensor, millidegrees, ok)

// ---- 3. Your columns: one claim per member, in the same order. ----
using Codec = linepack::codec<Record,
    linepack::delta<std::uint16_t>,         // at most 65535 us after the line's first
    linepack::upto<1000>,                   // sensor number
    linepack::delta<linepack::sbits<12>>,   // within -2048..2047 of the line's first
    linepack::bits<1>>;

// ---- 4. Message sizes and failures. ----
// The largest message. It is timed, with sizes 1-8, 12, 16, 24 and 32 below it, or every size
// with --all-sizes.
constexpr unsigned max_records = 32;
// 0: every message keeps your claims. N, at most 64: of the 64 messages of each size, numbers
// N-1, 2N-1 and so on break one and are sent raw. That is more than 1 in 100 for every such N, so
// p99 and the verdict then describe the messages that break.
constexpr unsigned break_every = 0;

// Some varied but repeatable bits for the example values. Replace or reuse as you like.
inline std::uint64_t scramble(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9;
    x = (x ^ (x >> 27)) * 0x94d049bb133111eb;
    return x ^ (x >> 31);
}

// ---- 5. Fill one message with values like your real ones. ----
// message.size() is the number of records, and number tells one message from another. Vary the
// values between records and between messages, as your real data does. This is not timed.
inline void fill_message(std::span<Record> message, std::uint64_t number) {
    const std::uint64_t start_us = 1'000'000 + 10'000 * number;
    const auto room = static_cast<std::int32_t>(18'000 + scramble(number) % 8'000);
    for (std::size_t i = 0; i < message.size(); ++i) {
        const std::uint64_t noise = scramble(number * 1000 + i);
        message[i].time_us = start_us + 250 * i + noise % 200;
        message[i].sensor = static_cast<std::uint32_t>((noise >> 8) % 1001);
        message[i].millidegrees = room + static_cast<std::int32_t>((noise >> 24) % 1001) - 500;
        message[i].ok = (noise >> 40) % 16 != 0;
    }
}

// ---- 6. Change a filled message so that it breaks a claim. ----
// Used when break_every is not 0, and by --check. Leave the body empty if nothing can break.
inline void break_a_claim(std::span<Record> message) {
    message.back().sensor = 5'000;   // above upto<1000>
}

}  // namespace my_record
