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
