// One fixed mailbox. Only the sender writes ready, only the receiver writes ack.
#include "bench_common.h"
#include <type_traits>

constexpr unsigned max_lines=max_updates/2, slots=16384, trips=1000;
constexpr uint64_t stop=UINT64_MAX;
using Block=array<Line,max_lines>;
enum class Kind { empty, lines, fields };

struct Mailbox {
    alignas(128) atomic<uint64_t> ready{0};
    alignas(128) atomic<uint64_t> ack{0};
    alignas(128) Block data{};
    alignas(128) array<uint64_t,slots> finish{};
};
static_assert(atomic<uint64_t>::is_always_lock_free);

static void check_mailbox() {
    Block data{};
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
        msg[n-1].qty=65536;
        assert(construct(data,0,parsed(msg),n,true)==(n+1)/2);
        verify_direct(data,0,msg,false);
    }
}

constexpr unsigned checks=64;
template<Kind kind, bool one_way>
static void receive(Mailbox& box, int cpu, unsigned n, bool pack) {
    pin(cpu);
    // Verify distinct messages on these cores before the uninstrumented loop.
    for (unsigned i=1; i<=checks; ++i) {
        while (box.ready.load(memory_order_acquire)!=i) {}
        if constexpr (kind==Kind::fields) verify_direct(box.data,0,sample(n,i),pack && n>2);
        if constexpr (kind==Kind::lines) verify_bytes<max_lines>(box.data,0,n,i);
        box.ack.store(i,memory_order_release);
    }
    for (uint64_t seq=checks+1;; ++seq) {
        uint64_t v;
        while ((v=box.ready.load(memory_order_acquire))!=seq) {
            if (v==stop) return;
        }
        if constexpr (kind==Kind::fields) read_in_place(box.data,0);
        if constexpr (kind==Kind::lines) read_bytes(box.data,0,n);
        if constexpr (one_way) box.finish[seq%slots]=stamp();
        box.ack.store(seq,memory_order_release);
    }
}

template<Kind kind, bool one_way>
static void ping(benchmark::State& state, int sender, int receiver, unsigned n, bool pack) {
    pin(sender);
    Mailbox box;
    using Input=conditional_t<kind==Kind::fields,Source,Block>;
    array<Input,checks> input;
    for (unsigned i=1; i<=checks; ++i) {
        if constexpr (kind==Kind::fields) input[i%checks]=parsed(sample(n,i));
        if constexpr (kind==Kind::lines) input[i%checks]=pre_encoded<max_lines>(i);
    }
    auto respond=[&]{receive<kind,one_way>(box,receiver,n,pack);};
    auto thread=start_worker(1,respond);
    uint64_t seq=0;
    auto exchange=[&] {
        ++seq;
        if constexpr (kind==Kind::fields) construct(box.data,0,input[seq%checks],n,pack);
        if constexpr (kind==Kind::lines) publish_bytes(box.data,0,input[seq%checks],n);
        box.ready.store(seq,memory_order_release);
        while (box.ack.load(memory_order_acquire)!=seq) {}
    };
    for (unsigned i=0; i<checks+4096; ++i) exchange();

    if constexpr (one_way) {
        Latencies hist;
        array<uint64_t,slots> start;
        while (state.KeepRunningBatch(slots)) {
            // Rewarm after pairing samples and updating the histogram.
            for (unsigned i=0; i<1024; ++i) exchange();
            for (unsigned i=0; i<slots; ++i) {
                auto before=stamp();
                exchange();
                start[seq%slots]=before;
            }
            uint64_t sum=0;
            for (unsigned i=0; i<slots; ++i) {
                assert(box.finish[i]>=start[i]);
                auto ns=box.finish[i]-start[i];
                hist.record(ns);
                sum+=ns;
            }
            state.SetIterationTime(sum*1e-9);
        }
        report_tails(state,hist);
    } else {
        while (state.KeepRunningBatch(trips)) {
            auto before=stamp();
            for (unsigned i=0; i<trips; ++i) exchange();
            state.SetIterationTime((stamp()-before)*1e-9);
        }
    }
    auto measured=uint64_t(state.iterations());
    auto rewarm=one_way ? measured/slots*1024 : 0;
    assert(seq==checks+4096+measured+rewarm);
    assert(box.ack.load(memory_order_acquire)==seq);
    box.ready.store(stop,memory_order_release);
    pthread_check(pthread_join(thread,nullptr));
}

template<Kind kind>
static void add_case(int sender, int receiver, unsigned n, bool pack=false) {
    string prefix="ping/"+to_string(sender)+"to"+to_string(receiver)+"/";
    string suffix=kind==Kind::empty ? "/empty/" : kind==Kind::lines ? "/lines/" : pack ? "/auto/" : "/raw/";
    suffix+=to_string(n);
    benchmark::RegisterBenchmark(prefix+"rtt"+suffix,[=](benchmark::State& s) {
        ping<kind,false>(s,sender,receiver,n,pack);
    })->UseManualTime();
    benchmark::RegisterBenchmark(prefix+"one_way"+suffix,[=](benchmark::State& s) {
        ping<kind,true>(s,sender,receiver,n,pack);
    })->UseManualTime();
}

static void direction(int sender, int receiver) {
    add_case<Kind::empty>(sender,receiver,0);
    for (unsigned n=1; n<=max_lines; ++n) add_case<Kind::lines>(sender,receiver,n);
    for (unsigned n=1; n<=max_updates; ++n)
        for (bool pack : {false,true}) add_case<Kind::fields>(sender,receiver,n,pack);
}

int main(int argc,char** argv) {
    check_mailbox();
    check_tails();
    if (argc==2 && !strcmp(argv[1],"--check")) {
        puts("fixed mailbox, all sizes, fallback and percentiles passed");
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
    if (benchmark::ReportUnrecognizedArguments(argc,argv)) return 2;
    setup_stacks();
    auto run=[=] {
        direction(a,b);
        direction(b,a);
        if (!benchmark::RunSpecifiedBenchmarks()) exit(1);
    };
    pthread_check(pthread_join(start_worker(0,run),nullptr));
    benchmark::Shutdown();
}
