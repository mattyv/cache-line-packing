// Whole-message SPSC comparison. Each message is committed exactly once.
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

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
#ifdef BENCH_HUGETLB
#include "dell_stacks.h"
#endif
static void relax_cpu() {
#ifdef __x86_64__
    _mm_pause();
#else
    asm volatile("yield");
#endif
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

static unsigned encode(Buffer& buf, uint64_t pos, const Message& msg, bool pack) {
    unsigned n = msg[0].count;
    if (pack && n > 2) {
        for (unsigned i=0; i<n; i+=4) {
            Packed block{};
            block.ts = msg[i].ts;
            block.id = msg[i].id;
            for (unsigned j=0; j<4 && i+j<n; ++j) {
                auto& m = msg[i+j];
                auto dt = m.ts - block.ts;
                auto di = m.id - block.id;
                if (dt > UINT16_MAX || di + 32768 > UINT16_MAX ||
                    m.val > UINT32_MAX || m.qty > UINT16_MAX) goto raw;
                block.slots[j] = {uint16_t(dt), int16_t(di), uint32_t(m.val),
                                  uint16_t(m.qty), m.kind, m.side};
            }
            // First offset is always zero, so it can carry the tag and count.
            if (!i) block.slots[0].dt = flag | n;
            memcpy(buf[(pos+i/4)%capacity].bytes, &block, 64);
        }
        return (n+3)/4;
    }
raw:
    for (unsigned i=0; i<n; i+=2)
        memcpy(buf[(pos+i/2)%capacity].bytes, &msg[i], min(2u,n-i)*32);
    return (n+1)/2;
}

template<class F>
static unsigned decode(const Buffer& buf, uint64_t pos, F consume) {
    uint16_t tag;
    memcpy(&tag, buf[pos%capacity].bytes, 2);
    unsigned n = tag & ~flag;
    if (!(tag & flag)) {
        for (unsigned i=0; i<n; i+=2) {
            Update pair[2];
            memcpy(pair, buf[(pos+i/2)%capacity].bytes, min(2u,n-i)*32);
            consume(pair[0]);
            if (i+1<n) consume(pair[1]);
        }
        return (n+1)/2;
    }
    for (unsigned i=0; i<n; i+=4) {
        Packed block;
        memcpy(&block, buf[(pos+i/4)%capacity].bytes, 64);
        block.slots[0].dt = 0;
        for (unsigned j=0; j<4 && i+j<n; ++j) {
            auto& s = block.slots[j];
            consume(Update{uint16_t(i+j ? 0 : n), s.kind, s.side, s.qty,
                           block.ts+s.dt, block.id+s.di, s.val});
        }
    }
    return (n+3)/4;
}

static Message sample(unsigned n, unsigned seed) {
    Message m{};
    for (unsigned i=0; i<n; ++i)
        m[i] = {uint16_t(i ? 0 : n), uint8_t(1+i%3), uint8_t(i%2),
                1+(seed*37+i)%1000, 1000000+seed, 100000+seed-i, 7700000+seed+i};
    return m;
}
static void check() {
    Buffer buf{};
    auto test = [&](const Message& m, bool pack, unsigned lines) {
        unsigned i=0;
        auto pos = capacity-1;
        assert(encode(buf,pos,m,pack)==lines);
        auto used = decode(buf,pos,[&](const Update& u){ assert(m[i++]==u); });
        assert(used==lines && i==m[0].count);
    };
    for (unsigned n=1; n<=max_updates; ++n) {
        auto m = sample(n,1);
        test(m,false,(n+1)/2);
        test(m,true,(n+3)/4);
    }
    auto m = sample(7,1);
    m[6].id = m[4].id-32768;
    m[5].id = m[4].id+32767;
    m[6].ts += 65535;
    test(m,true,2);
    for (int k=0; k<5; ++k) {
        auto bad=m;
        if (k==0) ++bad[5].id;
        if (k==1) --bad[6].id;
        if (k==2) ++bad[6].ts;
        if (k==3) bad[6].qty=65536;
        if (k==4) bad[6].val=1ULL<<32;
        test(bad,true,4);
    }
}

struct Ring {
    Buffer buf{};
    alignas(128) atomic<uint64_t> head{0};
    alignas(128) atomic<uint64_t> tail{0};
};

struct Result { double rate; uint64_t p50, p99, hash; };
static Result run(unsigned n, bool pack, unsigned work, unsigned gap, int pc, int cc) {
    Ring r;
    constexpr unsigned paced_count=20000;
    const unsigned total = gap ? paced_count : 2000000/n;
    array<Message,64> input;
    for (unsigned i=0; i<input.size(); ++i) input[i]=sample(n,i);
    array<uint64_t,paced_count> lat;
    atomic<bool> ready{false}, go{false};
    auto produce = [&] {
        pin(pc);
        uint64_t w=0, head=0;
        ready.store(true);
        while (!go.load()) relax_cpu();
        uint64_t next=now_ns();
        for (unsigned k=0; k<total; ++k) {
            auto& msg=input[k%64];
            if (gap) {
                uint64_t t;
                while ((t=now_ns())<next) relax_cpu();
                next=t+gap;
                for (unsigned j=0; j<n; ++j) msg[j].ts=t;
            }
            // Reserve enough room for lossless fallback even on the last slot.
            while (w+(n+1)/2 > head+capacity) {
                head=r.head.load(memory_order_acquire);
                if (w+(n+1)/2 > head+capacity) relax_cpu();
            }
            w+=encode(r.buf,w,msg,pack);
            r.tail.store(w,memory_order_release);
        }
    };
#ifdef BENCH_HUGETLB
    auto producer = start_worker(1, produce);
#else
    thread producer(produce);
#endif
    pin(cc);
    while (!ready.load()) relax_cpu();
    uint64_t h=0, tail=0, hash=0, ts=0;
    auto start=now_ns();
    go.store(true);
    for (unsigned k=0; k<total; ++k) {
        while (h==tail) {
            tail=r.tail.load(memory_order_acquire);
            if (h==tail) relax_cpu();
        }
        h+=decode(r.buf,h,[&](const Update& m){
            ts=m.ts;
            hash=((hash<<5)|(hash>>59)) ^ (gap ? 0 : ts) ^ (m.id<<1) ^ (m.val<<7)
                ^ (uint64_t(m.qty)<<40) ^ (uint64_t(m.kind)<<56) ^ (uint64_t(m.side)<<60);
            for (unsigned j=0; j<work; ++j) hash=hash*6364136223846793005ULL+1;
        });
        if (gap) lat[k]=now_ns()-ts;
        r.head.store(h,memory_order_release);
    }
    auto elapsed=now_ns()-start;
#ifdef BENCH_HUGETLB
    pthread_check(pthread_join(producer,nullptr));
#else
    producer.join();
#endif
    Result result{total*n*1000.0/elapsed,0,0,hash};
    if (gap) {
        auto first=lat.begin()+total/10;
        sort(first,lat.end());
        auto kept=lat.end()-first;
        result.p50=first[kept/2];
        result.p99=first[kept*99/100];
    }
    return result;
}

static void benchmark(int pc, int cc);

int main(int argc,char** argv) {
    check();
    if (argc==1) { puts("round trips and overflow fallback passed"); return 0; }
    if (argc!=3) return 1;
    int pc=atoi(argv[1]), cc=atoi(argv[2]);
#ifdef __linux__
    if (pc<0 || cc<0 || pc>=CPU_SETSIZE || cc>=CPU_SETSIZE || pc==cc) return 1;
#endif
#ifdef BENCH_HUGETLB
    setup_stacks();
    auto suite = [&] { benchmark(pc,cc); };
    pthread_check(pthread_join(start_worker(0,suite),nullptr));
#else
    benchmark(pc,cc);
#endif
}

static void benchmark(int pc, int cc) {
    puts("updates,work,gap_ns,rep,raw_Mups,auto_Mups,raw_p50_ns,auto_p50_ns,raw_p99_ns,auto_p99_ns");
    for (unsigned mode : {0,1,2}) {
        unsigned work=mode==1 ? 32 : 0, gap=mode==2 ? 5000 : 0;
        for (int rep=0; rep<6; ++rep) {
            for (unsigned n : {1,2,3,4,5,8,16,32}) {
                Result a[2];
                for (int j : {0,1}) {
                    int p=j^(rep%2);
                    a[p]=run(n,p,work,gap,pc,cc);
                }
                if (a[0].hash!=a[1].hash) abort();
                printf("%u,%u,%u,%d,%.3f,%.3f,%llu,%llu,%llu,%llu\n",n,work,gap,rep,
                    a[0].rate,a[1].rate,(unsigned long long)a[0].p50,(unsigned long long)a[1].p50,
                    (unsigned long long)a[0].p99,(unsigned long long)a[1].p99);
                fflush(stdout);
            }
        }
    }
}
