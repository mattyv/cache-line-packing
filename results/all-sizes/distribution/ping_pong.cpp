// One outstanding message, independent of payload address. Only the sender writes ready, only the receiver writes ack.
#include "bench_common.h"
#include <type_traits>
// Post-run reporting only. The last bin includes the upper tail.
[[gnu::noinline]] static void report_distribution(benchmark::State& state, const Latencies& hist) {
    constexpr unsigned width=5, tail=260;
    uint64_t total=0;
    for (unsigned lo=0; lo<=tail; lo+=width) {
        auto end=lo==tail ? hist.bins.size() : lo+width;
        uint64_t count=0;
        for (unsigned i=lo; i<end; ++i) count+=hist.bins[i];
        state.counters["bin_"+to_string(lo)]=count;
        total+=count;
    }
    assert(total==hist.count);
}

constexpr unsigned max_lines=max_updates/2, slots=16384, rewarm_count=1024, trips=1000;
static_assert(rewarm_count<slots);
constexpr uint64_t stop=UINT64_MAX;
using Block=array<Line,max_lines>;
enum class Kind { empty, lines, fields };

struct Signals {
    alignas(128) atomic<uint64_t> ready{0};
    alignas(128) atomic<uint64_t> ack{0};
};
static_assert(sizeof(Signals)==256);

// An odd stride walks cache sets. No ring indices or read-ahead.
struct Location { Block data; Line gap; };
constexpr unsigned locations=256, placements=8;
constexpr unsigned inputs=64, verify_count=2*locations;
static_assert(locations%inputs==0);

// Advance the source by one extra position per lap, even for the fixed mailbox.
static constexpr unsigned input_index(uint64_t seq) {
    auto index=seq-1;
    return (index+index/locations)%inputs;
}

struct Mailbox {
    alignas(4096) array<Signals,placements> flags{};
    alignas(128) array<Location,locations> payload{};
    Line gap{};
    alignas(128) array<uint64_t,slots> finish{};
};
static_assert(atomic<uint64_t>::is_always_lock_free);

// Change the padding on each lap even when a location is reused every 256 exchanges.
static unsigned char padding_byte(uint64_t seq) {
    return static_cast<unsigned char>(seq ^ (seq>>8));
}

static void pad(Block& data, unsigned used, unsigned width, uint64_t seq) {
    for (unsigned i=used; i<width; ++i)
        memset(data[i].bytes,padding_byte(seq),64);
}

static void check_padding(const Block& data, unsigned used, unsigned width, uint64_t seq) {
    for (unsigned i=used; i<width; ++i)
        for (auto b : data[i].bytes) assert(b==padding_byte(seq));
}

static void check_mailbox() {
    Block data{};
    for (unsigned i=1; i<=locations*inputs; ++i) {
        assert(input_index(i)!=input_index(i+1));
        assert(input_index(i+locations)==(input_index(i)+1)%inputs);
    }
    assert(padding_byte(1)!=padding_byte(1+locations));
    for (unsigned n=1; n<=max_lines; ++n) {
        auto input=pre_encoded<max_lines>(n);
        assert(publish_bytes(data,0,input,n)==n);
        assert(read_bytes(data,0,n)==n);
        verify_bytes<max_lines>(data,0,n,n);
    }
    for (unsigned n=1; n<=max_updates; ++n) {
        auto msg=sample(n,n);
        for (bool pack : {false,true}) {
            unsigned lines=construct(data,0,parsed(msg),n,pack);
            assert(lines==(pack ? (n+3)/4 : (n+1)/2));
            assert(read_in_place(data,0)==lines);
            verify_direct(data,0,msg,pack && n>2);
        }
        auto used=construct(data,0,parsed(msg),n,true);
        auto width=(n+1)/2;
        pad(data,used,width,n);
        verify_direct(data,0,msg,n>2);
        check_padding(data,used,width,n);
        assert(read_bytes(data,used,width-used)==width-used);
        msg[n-1].qty=65536;
        assert(construct(data,0,parsed(msg),n,true)==(n+1)/2);
        verify_direct(data,0,msg,false);
    }
}

struct Settings {
    bool pack=false, padded=false;
    unsigned mask=0, placement=0;
};

template<Kind kind, bool one_way>
[[gnu::noinline]] static void receive(Mailbox& box, int cpu, unsigned n, Settings opt) {
    auto& signal=box.flags[opt.placement];
    pin(cpu);
    // Verify every slot both on first use and after it has been overwritten.
    for (unsigned i=1; i<=verify_count; ++i) {
        while (signal.ready.load(memory_order_acquire)!=i) {}
        auto& data=box.payload[i & opt.mask].data;
        unsigned seed=1+input_index(i);
        if constexpr (kind==Kind::fields) {
            verify_direct(data,0,sample(n,seed),opt.pack && n>2);
            if (opt.padded) check_padding(data,(n+3)/4,(n+1)/2,i);
        }
        if constexpr (kind==Kind::lines) verify_bytes<max_lines>(data,0,n,seed);
        signal.ack.store(i,memory_order_release);
    }
    for (uint64_t seq=verify_count+1;; ++seq) {
        uint64_t v;
        while ((v=signal.ready.load(memory_order_acquire))!=seq) {
            if (v==stop) return;
        }
        auto& data=box.payload[seq & opt.mask].data;
        if constexpr (kind==Kind::fields) {
            auto used=read_in_place(data,0);
            if (opt.padded) read_bytes(data,used,(n+1)/2-used);
        }
        if constexpr (kind==Kind::lines) read_bytes(data,0,n);
        if constexpr (one_way) box.finish[seq%slots]=stamp();
        signal.ack.store(seq,memory_order_release);
    }
}

template<Kind kind, bool one_way>
static void ping(benchmark::State& state, Mailbox& box, int sender, int receiver, unsigned n, Settings opt) {
    pin(sender);
    auto& signal=box.flags[opt.placement];
    signal.ready.store(0,memory_order_relaxed);
    signal.ack.store(0,memory_order_relaxed);
    using Input=conditional_t<kind==Kind::fields,Source,Block>;
    array<Input,inputs> input;
    for (unsigned i=0; i<inputs; ++i) {
        if constexpr (kind==Kind::fields) input[i]=parsed(sample(n,i+1));
        if constexpr (kind==Kind::lines) input[i]=pre_encoded<max_lines>(i+1);
    }
    auto respond=[&]{receive<kind,one_way>(box,receiver,n,opt);};
    auto thread=start_worker(1,respond);
    uint64_t seq=0;
    auto exchange=[&] {
        ++seq;
        auto& data=box.payload[seq & opt.mask].data;
        if constexpr (kind==Kind::fields) {
            auto used=construct(data,0,input[input_index(seq)],n,opt.pack);
            if (opt.padded) pad(data,used,(n+1)/2,seq);
        }
        if constexpr (kind==Kind::lines) publish_bytes(data,0,input[input_index(seq)],n);
        signal.ready.store(seq,memory_order_release);
        while (signal.ack.load(memory_order_acquire)!=seq) {}
    };
    for (unsigned i=0; i<verify_count+4096; ++i) exchange();

    if constexpr (one_way) {
        Latencies hist;
        uint64_t slow=0, slower=0, first64=0;
        array<uint64_t,inputs> phase{};
        array<uint64_t,slots> start;
        while (state.KeepRunningBatch(slots)) {
            // Use the identical clock and store sequence throughout. The last
            // slots exchanges overwrite every rewarm sample in both arrays.
            for (unsigned i=0; i<slots+rewarm_count; ++i) {
                auto before=stamp();
                exchange();
                start[seq%slots]=before;
            }
            uint64_t sum=0;
            for (unsigned i=0; i<slots; ++i) {
                assert(box.finish[i]>=start[i]);
                auto ns=box.finish[i]-start[i];
                hist.record(ns);
                // Count threshold crossings after both clocks have stopped.
                if (ns>=300) {
                    ++slow;
                    slower+=ns>=500;
                    ++phase[i%inputs];
                    // seq is the last exchange, so seq+1 wraps to the first measured slot.
                    first64+=((i-seq-1)%slots)<64;
                }
                sum+=ns;
            }
            state.SetIterationTime(sum*1e-9);
        }
        report_tails(state,hist);
        report_distribution(state,hist);
        state.counters["ge300"]=slow;
        state.counters["ge500"]=slower;
        state.counters["ge300_first64"]=first64;
        auto peak=max_element(phase.begin(),phase.end());
        state.counters["ge300_peak_phase"]=peak-phase.begin();
        state.counters["ge300_peak_count"]=*peak;
        for (unsigned i=0; i<8; ++i) {
            uint64_t count=0;
            for (unsigned j=i; j<inputs; j+=8) count+=phase[j];
            state.counters["ge300_mod8_"+to_string(i)]=count;
        }
    } else {
        while (state.KeepRunningBatch(trips)) {
            auto before=stamp();
            for (unsigned i=0; i<trips; ++i) exchange();
            state.SetIterationTime((stamp()-before)*1e-9);
        }
    }
    auto measured=uint64_t(state.iterations());
    auto rewarm=one_way ? measured/slots*rewarm_count : 0;
    assert(seq==verify_count+4096+measured+rewarm);
    assert(signal.ack.load(memory_order_acquire)==seq);
    signal.ready.store(stop,memory_order_release);
    pthread_check(pthread_join(thread,nullptr));
}

template<Kind kind>
static void add_case(Mailbox& box, int sender, int receiver, unsigned n, Settings opt={}) {
    string prefix="ping/"+to_string(sender)+"to"+to_string(receiver)+"/";
    string policy=kind==Kind::empty ? "empty" : kind==Kind::lines ? "lines" :
                  opt.padded ? "padded" : opt.pack ? "auto" : "raw";
    if (opt.mask) policy="rotating_"+policy;
    string suffix="/"+policy+"/"+to_string(kind==Kind::empty ? opt.placement : n);
    benchmark::RegisterBenchmark(prefix+"rtt"+suffix,[=,&box](benchmark::State& s) {
        ping<kind,false>(s,box,sender,receiver,n,opt);
    })->UseManualTime();
    benchmark::RegisterBenchmark(prefix+"one_way"+suffix,[=,&box](benchmark::State& s) {
        ping<kind,true>(s,box,sender,receiver,n,opt);
    })->UseManualTime();
}

static void direction(Mailbox& box, int sender, int receiver) {
    for (unsigned i=0; i<placements; ++i)
        add_case<Kind::empty>(box,sender,receiver,0,{.placement=i});
    for (unsigned n=1; n<=max_lines; ++n) add_case<Kind::lines>(box,sender,receiver,n);
    for (unsigned mask : {0u,locations-1}) {
        for (unsigned n=1; n<=max_updates; ++n) {
            add_case<Kind::fields>(box,sender,receiver,n,{false,false,mask});
            add_case<Kind::fields>(box,sender,receiver,n,{true,false,mask});
            if (n>2) add_case<Kind::fields>(box,sender,receiver,n,{true,true,mask});
        }
    }
}

int main(int argc,char** argv) {
    check_mailbox();
    check_tails();
    if (argc==2 && !strcmp(argv[1],"--check")) {
        puts("mailbox, input rotation, padding, all sizes, fallback and percentiles passed");
        return 0;
    }
    if (argc<3) {
        fprintf(stderr,"usage: %s cpu_a cpu_b [Google Benchmark flags]\n",argv[0]);
        return 2;
    }
    int a=core(argv[1]), b=core(argv[2]);
    if (a==b) return 2;
    argv[2]=argv[0];
    argv+=2;
    argc-=2;
    benchmark::Initialize(&argc,argv);
    benchmark::AddCustomContext("input_schedule","64 sources, advance one extra every 256 exchanges");
    if (benchmark::ReportUnrecognizedArguments(argc,argv)) return 2;
    setup_stacks();
    auto run=[=] {
        Mailbox box;
        auto offset=reinterpret_cast<uintptr_t>(&box)%stack_bytes;
        assert(offset+sizeof(box)<=stack_bytes);
        fprintf(stderr,"Mailbox offset %zu, signal stride %zu, payload stride %zu bytes\n",
                size_t(offset),sizeof(Signals),sizeof(Location));
        direction(box,a,b);
        direction(box,b,a);
        if (!benchmark::RunSpecifiedBenchmarks()) exit(1);
    };
    pthread_check(pthread_join(start_worker(0,run),nullptr));
    benchmark::Shutdown();
}
