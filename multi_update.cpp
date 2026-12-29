// Whole-message SPSC comparison. Each message is committed exactly once.
#include "bench_common.h"

static void relax_cpu() {
#ifdef __x86_64__
    _mm_pause();
#else
    asm volatile("yield");
#endif
}
[[gnu::noinline]] static unsigned encode(Buffer& buf, uint64_t pos, const Message& msg, bool pack) {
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

[[gnu::noinline]] static unsigned decode(const Buffer& buf, uint64_t pos, Message& out) {
    uint16_t tag;
    memcpy(&tag, buf[pos%capacity].bytes, 2);
    unsigned n = tag & ~flag;
    if (n==0 || n>max_updates) abort();
    if (!(tag & flag)) {
        for (unsigned i=0; i<n; i+=2)
            memcpy(&out[i], buf[(pos+i/2)%capacity].bytes, min(2u,n-i)*32);
        return (n+1)/2;
    }
    for (unsigned i=0; i<n; i+=4) {
        Packed block;
        memcpy(&block, buf[(pos+i/4)%capacity].bytes, 64);
        block.slots[0].dt = 0;
        for (unsigned j=0; j<4 && i+j<n; ++j) {
            auto& s = block.slots[j];
            out[i+j] = Update{uint16_t(i+j ? 0 : n), s.kind, s.side, s.qty,
                           block.ts+s.dt, block.id+s.di, s.val};
        }
    }
    return (n+3)/4;
}

// The tight format on messages that fit and on messages that must go raw, wrapping the ring.
static void check_tight(Buffer& buf) {
    const uint64_t pos=capacity-1;
    for (unsigned n=1; n<=max_updates; ++n) {
        for (auto inputs : {Inputs::stamped,Inputs::one_ts,Inputs::fail_first,Inputs::fail_last,Inputs::fail_some}) {
            // fail_some spoils seed 3 and leaves seed 1.
            for (unsigned seed : {1u,3u}) {
                const auto m=make_input(inputs,n,seed);
                // sample() timestamps each update, so a packed message of several never fits.
                const bool packed=packs(inputs,n,seed) && inputs!=Inputs::stamped;
                const unsigned lines=packed ? (n+5)/6 : (n+1)/2;
                assert(construct_tight(buf,pos,parsed(m),n)==lines);
                verify_tight(buf,pos,m,packed);
                assert(read_tight(buf,pos)==lines);
            }
        }
    }
}

static void check() {
    Buffer buf{};
    Message out{};
    auto test = [&](const Message& m, bool pack, unsigned lines) {
        auto pos = capacity-1;
        assert(encode(buf,pos,m,pack)==lines);
        assert(decode(buf,pos,out)==lines);
        assert(equal(m.begin(),m.begin()+m[0].count,out.begin()));
        assert(construct(buf,pos,parsed(m),m[0].count,pack)==lines);
        verify_direct(buf,pos,m,lines<(m[0].count+1u)/2);
        assert(read_in_place(buf,pos)==lines);
        // Cross-decode both ways, including fallback and a wrapped last line.
        verify_direct<true>(buf,pos,m,lines<(m[0].count+1u)/2);
        assert(construct<true>(buf,pos,parsed(m),m[0].count,pack)==lines);
        verify_direct(buf,pos,m,lines<(m[0].count+1u)/2);
        assert(read_in_place<true>(buf,pos)==lines);
    };
    check_tight(buf);
    for (unsigned n=1; n<=max_updates; ++n) {
        auto m = sample(n,1);
        test(m,false,(n+1)/2);
        test(m,true,(n+3)/4);
    }
    for (unsigned lines : transport_sizes) {
        assert(publish_bytes(buf,capacity-1,pre_encoded(12345),lines)==lines);
        verify_bytes(buf,capacity-1,lines,12345);
        assert(read_bytes(buf,capacity-1,lines)==lines);
    }
    auto m = sample(7,1);
    m[6].id = m[4].id-32768;
    m[5].id = m[4].id+32767;
    m[6].ts = m[4].ts + 65535;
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

constexpr unsigned warmup=4096, samples=24000, stride=67;
enum class Mode { idle, verify, latency, stream, diagnostics, stop };

enum class Path { copy, direct, transport };
struct Ring {
    Path path=Path::copy;
    Buffer buf{};
    alignas(128) atomic<Mode> job{Mode::idle};
    unsigned count=0, total=0;
    bool pack=false;
    alignas(128) atomic<uint64_t> head{0};
    alignas(128) atomic<uint64_t> tail{0};
    alignas(128) atomic<bool> ready{false};
    alignas(128) atomic<bool> go{false};
    // Each thread writes its own timestamps. Pair them only after both finish.
    alignas(128) array<uint64_t,samples> start{};
    alignas(128) array<uint64_t,samples> finish{};
    alignas(128) uint64_t head_reads=0, full=0, published=0;
};

// Pass loop parameters by value across a real call boundary. The producer
// must never reload its configuration from the consumer's stack in the loop.
template<Mode mode, Path path>
[[gnu::noinline]] static void send_messages(Ring& r, unsigned n, bool pack, unsigned total) {
    auto prepare=[n](unsigned seed) {
        if constexpr (path==Path::transport) return pre_encoded(seed);
        else if constexpr (path==Path::direct) return parsed(sample(n,seed));
        else return sample(n,seed);
    };
    array<decltype(prepare(0)),64> input;
    for (unsigned i=0; i<input.size(); ++i) input[i]=prepare(i);
    uint64_t w=0, head=0, reads=0, full=0;
    const unsigned reserve=path==Path::transport ? n : (n+1)/2;
    for (unsigned k=0; k<warmup+total; ++k) {
        if (k==warmup) {
            while (r.head.load(memory_order_acquire)!=w) relax_cpu();
            head=w;
            reads=full=0;
            r.ready.store(true,memory_order_release);
            while (!r.go.load(memory_order_acquire)) relax_cpu();
        }
        if constexpr (mode==Mode::latency) {
            while (r.head.load(memory_order_acquire)!=w) relax_cpu();
        } else if (w+reserve>head+capacity) {
            bool waited=false;
            do {
                head=r.head.load(memory_order_acquire);
                if constexpr (mode==Mode::diagnostics) ++reads;
                if (w+reserve<=head+capacity) break;
                waited=true;
                relax_cpu();
            } while (true);
            if constexpr (mode==Mode::diagnostics) full+=waited;
        }
        auto& msg=input[k%input.size()];
        if constexpr (mode==Mode::verify) msg=prepare(k);
        uint64_t start=0;
        if constexpr (mode==Mode::latency) start=stamp();
        if constexpr (path==Path::direct) w+=construct(r.buf,w,msg,n,pack);
        else if constexpr (path==Path::transport) w+=publish_bytes(r.buf,w,msg,n);
        else w+=encode(r.buf,w,msg,pack);
        r.tail.store(w,memory_order_release);
        if constexpr (mode==Mode::latency) {
            if (k>=warmup) r.start[k-warmup]=start;
        }
    }
    r.head_reads=reads;
    r.full=full;
    r.published=w;
}

template<Mode mode>
static void send_job(Ring& r) {
    if (r.path==Path::direct) send_messages<mode,Path::direct>(r,r.count,r.pack,r.total);
    else if (r.path==Path::transport) send_messages<mode,Path::transport>(r,r.count,r.pack,r.total);
    else send_messages<mode,Path::copy>(r,r.count,r.pack,r.total);
}

// One producer serves the whole Google Benchmark run, including calibration.
static void producer_loop(Ring& r, int pc) {
    pin(pc);
    for (;;) {
        r.job.wait(Mode::idle, memory_order_acquire);
        switch (r.job.load(memory_order_acquire)) {
        case Mode::verify: send_job<Mode::verify>(r); break;
        case Mode::latency: send_job<Mode::latency>(r); break;
        case Mode::stream: send_job<Mode::stream>(r); break;
        case Mode::diagnostics: send_job<Mode::diagnostics>(r); break;
        case Mode::stop: return;
        default: abort();
        }
        r.job.store(Mode::idle,memory_order_release);
    }
}

template<Mode mode, Path path>
static void transfer(Ring& r, unsigned n, bool pack, unsigned total, benchmark::State* state=nullptr) {
    Message out{};
    r.head.store(0,memory_order_relaxed);
    r.tail.store(0,memory_order_relaxed);
    r.ready.store(false,memory_order_relaxed);
    r.go.store(false,memory_order_relaxed);
    r.path=path;
    r.count=n;
    r.pack=pack;
    r.total=total;
    r.job.store(mode,memory_order_release);
    r.job.notify_one();
    uint64_t h=0, tail=0, reads=0, empty=0, queued=0, observations=0;
    for (unsigned k=0; k<warmup+total; ++k) {
        if (k==warmup) {
            while (!r.ready.load(memory_order_acquire)) relax_cpu();
            reads=empty=queued=0;
            if constexpr (mode==Mode::stream) {
                if (!state->KeepRunningBatch(total)) abort();
            }
            r.go.store(true,memory_order_release);
        }
        if (h==tail) {
            bool waited=false;
            do {
                tail=r.tail.load(memory_order_acquire);
                if constexpr (mode==Mode::diagnostics) ++reads;
                if (h!=tail) break;
                waited=true;
                relax_cpu();
            } while (true);
            if constexpr (mode==Mode::diagnostics) empty+=waited;
        }
        if constexpr (mode==Mode::diagnostics) {
            if (k>=warmup && (k-warmup)%stride==0) {
                queued+=r.tail.load(memory_order_acquire)-h;
                ++observations;
            }
        }
        if constexpr (path==Path::direct) {
            if constexpr (mode==Mode::verify) verify_direct(r.buf,h,sample(n,k),pack && n>2);
            h+=read_in_place(r.buf,h);
        } else if constexpr (path==Path::transport) {
            if constexpr (mode==Mode::verify) verify_bytes(r.buf,h,n,k);
            h+=read_bytes(r.buf,h,n);
        } else {
            h+=decode(r.buf,h,out);
            benchmark::DoNotOptimize(out);
        }
        if constexpr (mode==Mode::latency) {
            auto end=stamp();
            if (k>=warmup) r.finish[k-warmup]=end;
        }
        if constexpr (mode==Mode::verify && path==Path::copy) {
            auto expected=sample(n,k);
            assert(equal(expected.begin(),expected.begin()+n,out.begin()));
        }
        r.head.store(h,memory_order_release);
    }
    if constexpr (mode==Mode::stream) {
        if (state->KeepRunningBatch(total)) abort();
    }
    while (r.job.load(memory_order_acquire)!=Mode::idle) relax_cpu();
    const unsigned lines=path==Path::transport ? n : pack ? (n+3)/4 : (n+1)/2;
    assert(h==r.published && h==uint64_t(lines)*(warmup+total));
    if constexpr (mode==Mode::diagnostics) {
        assert(observations==(total+stride-1)/stride);
        double mean=double(queued)/observations;
        assert(mean>=lines && mean<=capacity);
        state->counters["queued_lines"]=mean;
        state->counters["full_waits"]=r.full;
        state->counters["empty_waits"]=empty;
        state->counters["head_reads"]=r.head_reads;
        state->counters["tail_reads"]=reads;
    }
}

template<Path path>
static void latency(benchmark::State& state, Ring& r, unsigned n, bool pack) {
    Latencies hist;
    while (state.KeepRunningBatch(samples)) {
        transfer<Mode::latency,path>(r,n,pack,samples);
        uint64_t sum=0;
        for (unsigned i=0; i<samples; ++i) {
            assert(r.finish[i]>=r.start[i]);
            auto ns=r.finish[i]-r.start[i];
            sum+=ns;
            hist.record(ns);
        }
        state.SetIterationTime(sum*1e-9);
    }
    report_tails(state,hist);
}

template<Path path>
static void stream(benchmark::State& state, Ring& r, unsigned n, bool pack) {
    // One uninterrupted stream for the entire iteration budget.
    transfer<Mode::stream,path>(r,n,pack,state.max_iterations,&state);
    state.SetItemsProcessed(state.iterations()*n);
    transfer<Mode::diagnostics,path>(r,n,pack,100000,&state);
}

// One side alone against hot storage: the writer on the producer's core, the reader on the consumer's.
static void time_alone(benchmark::State& state, bool writing, int pc, int cc, auto write, auto read) {
    write();
    if (writing) {
        pin(pc);
        for (auto _ : state) {
            write();
            benchmark::ClobberMemory();
        }
        pin(cc);
    } else {
        for (auto _ : state) read();
    }
}

template<Path path>
static void solo(benchmark::State& state, bool writing, unsigned n, bool pack, int pc, int cc) {
    Buffer buf{};
    auto msg=sample(n,7);
    Message out{};
    auto fields=parsed(msg);
    auto write=[&] {
        if constexpr (path==Path::direct) construct(buf,0,fields,n,pack);
        else encode(buf,0,msg,pack);
    };
    auto read=[&] {
        if constexpr (path==Path::direct) read_in_place(buf,0);
        else {
            decode(buf,0,out);
            benchmark::DoNotOptimize(out);
        }
    };
    time_alone(state,writing,pc,cc,write,read);
}

static void solo_tight(benchmark::State& state, bool writing, unsigned n, Inputs inputs, int pc, int cc) {
    Buffer buf{};
    auto fields=parsed(make_input(inputs,n,7));
    time_alone(state,writing,pc,cc,[&] { construct_tight(buf,0,fields,n); },[&] { read_tight(buf,0); });
}

// Today's layout through the general codec, on the same inputs as the handwritten auto.
static void solo_generic(benchmark::State& state, bool writing, unsigned n, int pc, int cc) {
    Buffer buf{};
    auto fields=parsed(sample(n,7));
    time_alone(state,writing,pc,cc,[&] { construct<true>(buf,0,fields,n,true); },[&] { read_in_place<true>(buf,0); });
}

// Today's packing on a message it has to rewrite raw.
static void solo_failing(benchmark::State& state, unsigned n, Inputs inputs, int pc, int cc) {
    Buffer buf{};
    auto fields=parsed(make_input(inputs,n,7));
    time_alone(state,true,pc,cc,[&] { construct(buf,0,fields,n,true); },[] {});
}

template<Path path>
static void register_updates(Ring& ring, int pc, int cc) {
    const string prefix=path==Path::direct ? "direct_" : "";
    for (unsigned n=1; n<=max_updates; ++n) {
        for (bool pack : {false,true}) {
            transfer<Mode::verify,path>(ring,n,pack,8192);
            string suffix=string(pack ? "/auto/" : "/raw/")+to_string(n);
            benchmark::RegisterBenchmark(prefix+"latency"+suffix,[&ring,n,pack](benchmark::State& s) {
                latency<path>(s,ring,n,pack);
            })->UseManualTime();
            benchmark::RegisterBenchmark(prefix+"stream"+suffix,[&ring,n,pack](benchmark::State& s) {
                stream<path>(s,ring,n,pack);
            })->UseRealTime();
            for (bool writing : {true,false}) {
                benchmark::RegisterBenchmark(prefix+(writing ? "encode" : "decode")+suffix,
                    [=](benchmark::State& s) { solo<path>(s,writing,n,pack,pc,cc); })->UseRealTime();
            }
        }
    }
}

// Standalone timings of the tight format, and of failed packing in both packed formats.
static void register_tight(int pc, int cc) {
    for (unsigned n=1; n<=max_updates; ++n) {
        const string suffix="/"+to_string(n);
        for (bool writing : {true,false}) {
            benchmark::RegisterBenchmark(string("direct_")+(writing ? "encode" : "decode")+"/tight"+suffix,
                [=](benchmark::State& s) { solo_tight(s,writing,n,Inputs::one_ts,pc,cc); })->UseRealTime();
            benchmark::RegisterBenchmark(string("direct_")+(writing ? "encode" : "decode")+"/generic"+suffix,
                [=](benchmark::State& s) { solo_generic(s,writing,n,pc,cc); })->UseRealTime();
        }
        for (auto [name,inputs] : {pair{"failfirst",Inputs::fail_first},pair{"faillast",Inputs::fail_last}}) {
            if (n<tight_first_count) continue;   // nothing tries to pack
            const string prefix=string("direct_encode/")+name;
            benchmark::RegisterBenchmark(prefix+"_auto"+suffix,
                [=](benchmark::State& s) { solo_failing(s,n,inputs,pc,cc); })->UseRealTime();
            benchmark::RegisterBenchmark(prefix+"_tight"+suffix,
                [=](benchmark::State& s) { solo_tight(s,true,n,inputs,pc,cc); })->UseRealTime();
        }
    }
}

static void suite(int pc, int cc) {
    pin(cc);
    Ring ring;
    auto produce=[&ring,pc] { producer_loop(ring,pc); };
    auto producer=start_worker(1,produce);
    register_updates<Path::copy>(ring,pc,cc);
    register_updates<Path::direct>(ring,pc,cc);
    register_tight(pc,cc);
    for (unsigned lines : transport_sizes) {
        transfer<Mode::verify,Path::transport>(ring,lines,false,8192);
        benchmark::RegisterBenchmark("transport/"+to_string(lines),[&ring,lines](benchmark::State& s) {
            latency<Path::transport>(s,ring,lines,false);
        })->UseManualTime();
    }
    fprintf(stderr,"Per-update cross-core verification passed for all sizes and policies\n");
    auto matches=benchmark::RunSpecifiedBenchmarks();
    ring.job.store(Mode::stop,memory_order_release);
    ring.job.notify_one();
    pthread_check(pthread_join(producer,nullptr));
    if (!matches) exit(1);
}

int main(int argc,char** argv) {
    check();
    check_tails();
    if (argc==2 && !strcmp(argv[1],"--check")) {
        puts("round trips and overflow fallback passed");
        return 0;
    }
    if (argc<3) {
        fprintf(stderr,"usage: %s producer_cpu consumer_cpu [Google Benchmark flags]\n",argv[0]);
        return 2;
    }
    int pc=core(argv[1]), cc=core(argv[2]);
    if (pc==cc) return 2;
    argv[2]=argv[0];
    argv+=2;
    argc-=2;
    benchmark::Initialize(&argc,argv);
    if (benchmark::ReportUnrecognizedArguments(argc,argv)) return 2;
    setup_stacks();
    auto run=[=] { suite(pc,cc); };
    pthread_check(pthread_join(start_worker(0,run),nullptr));
    benchmark::Shutdown();
}
