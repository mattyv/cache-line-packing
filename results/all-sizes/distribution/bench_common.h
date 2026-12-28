#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#ifdef NDEBUG
#error This benchmark requires assertions
#endif
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <benchmark/benchmark.h>
#include <charconv>
#include <string>
#include <new>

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
#include "dell_stacks.h"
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

// Count occupies former padding in the first update. High bit signals packed.
struct Update {
    uint16_t count;
    uint8_t kind, side;
    uint32_t qty;
    uint64_t ts, id, val;
    bool operator==(const Update&) const = default;
};
struct Slot {
    uint16_t dt;
    int16_t di;
    uint32_t val;
    uint16_t qty;
    uint8_t kind, side;
};
struct Packed {
    Slot slots[4];
    uint64_t ts, id;
};
struct alignas(64) Line { unsigned char bytes[64]; };
static_assert(sizeof(Update)==32 && sizeof(Packed)==64 && sizeof(Line)==64);
constexpr unsigned flag = 0x8000, capacity = 4096, max_updates = 32;
using Message = array<Update, max_updates>;
using Buffer = array<Line, capacity>;

static Message sample(unsigned n, unsigned seed) {
    Message m{};
    for (unsigned i=0; i<n; ++i)
        m[i] = {uint16_t(i ? 0 : n), uint8_t(1+i%3), uint8_t(i%2),
                1+(seed*37+i)%1000, 1000000+seed+i, 100000+seed-i, 7700000+seed+i};
    return m;
}
#include "direct.h"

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

static void check_tails() {
    Latencies h;
    for (unsigned i=0; i<100000; ++i) h.record(i/10);
    assert(h.percentile(50000)==4999 && h.percentile(99000)==9899);
    assert(h.percentile(99900)==9989 && h.percentile(99990)==9998);
    assert(h.percentile(99999)==9999);
    h.record(1000000);
    assert(h.percentile(99999)==9999 && h.bins.back()==1 && h.maximum==1000000);
    assert(h.percentile(50000)==5000);
}

static void report_tails(benchmark::State& state, const Latencies& hist) {
    assert(hist.count==uint64_t(state.iterations()));
    state.counters["p50_ns"]=hist.percentile(50000);
    state.counters["p90_ns"]=hist.percentile(90000);
    state.counters["p95_ns"]=hist.percentile(95000);
    state.counters["p99_ns"]=hist.percentile(99000);
    state.counters["p999_ns"]=hist.percentile(99900);
    state.counters["p9999_ns"]=hist.percentile(99990);
    state.counters["p99999_ns"]=hist.percentile(99999);
    state.counters["max_ns"]=hist.maximum;
    state.counters["overflow"]=hist.bins.back();
}

static int core(const char* arg) {
    int id;
    auto end=arg+strlen(arg);
    auto parsed=from_chars(arg,end,id);
    if (parsed.ec!=errc{} || parsed.ptr!=end || id<0 || id>=CPU_SETSIZE) exit(2);
    return id;
}
