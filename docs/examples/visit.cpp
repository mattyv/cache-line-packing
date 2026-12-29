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
