// The clock, core pinning and latency percentiles that the three timing programs share.
// It needs no library, so my_record builds without Google Benchmark.
#pragma once
#include <algorithm>
#include <array>
#include <cassert>
#ifdef NDEBUG
#error This benchmark requires assertions
#endif
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#ifdef __linux__
#include <sched.h>
#endif
#ifdef __x86_64__
#include <immintrin.h>
#endif

using namespace std;
using Clock = chrono::steady_clock;
static uint64_t now_ns() {
    return chrono::duration_cast<chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}
static void pin(int core) {
#ifdef __linux__
    cpu_set_t s;
    CPU_ZERO(&s);
    CPU_SET(core, &s);
    if (sched_setaffinity(0, sizeof s, &s)) { perror("sched_setaffinity"); exit(1); }
#else
    (void)core;
#endif
}

static inline uint64_t stamp() {
#ifdef __x86_64__
    _mm_lfence();
#endif
    auto t=now_ns();
#ifdef __x86_64__
    _mm_lfence();
#endif
    return t;
}

struct Latencies {
    array<uint64_t,65536> bins{};
    uint64_t count=0, maximum=0;

    void record(uint64_t ns) {
        ++bins[min<uint64_t>(ns,bins.size()-1)];
        maximum=max(maximum,ns);
        ++count;
    }

    // Nearest rank, in hundred-thousandths. Never report a clipped percentile.
    uint64_t percentile(uint64_t rank) const {
        uint64_t target=(count*rank+99999)/100000, seen=0;
        for (size_t i=0; i<bins.size()-1; ++i) {
            seen+=bins[i];
            if (seen>=target) return i;
        }
        fprintf(stderr,"Latency percentile exceeded histogram range\n");
        abort();
    }
};
