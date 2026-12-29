// One outstanding message, independent of payload address. Only the sender writes ready, only the receiver writes ack.
#include "bench_common.h"
#include <type_traits>

constexpr unsigned max_lines=max_updates/2, slots=16384, rewarm_count=1024, trips=1000;
static_assert(rewarm_count<slots);
constexpr uint64_t stop=UINT64_MAX;
using Block=array<Line,max_lines>;
enum class Kind { empty, lines, fields, generic, tight };
// What a mailbox exchange carries. All the field formats are one payload, so they share one
// compiled sender loop and one compiled receiver loop.
enum class Payload { empty, lines, fields };
constexpr Payload payload_of(Kind kind) {
    return kind==Kind::empty ? Payload::empty : kind==Kind::lines ? Payload::lines : Payload::fields;
}

// A raw message has one writer and one reader, whichever format sends it.
[[gnu::noinline]] static unsigned write_raw_mailbox(Block& data, const Source& fields, unsigned n) {
    return write_raw_lines(data,0,fields,n);
}

[[gnu::noinline]] static unsigned read_raw_mailbox(const Block& data) {
    const unsigned n=tagged_count(read_tag(data,0));
    auto consume=require_registers;
    read_raw_lines(data,0,n,consume);
    return (n+1)/2;
}

// Each field format's packer, reader and check. The mailbox message starts at line zero.
// Raw messages take the shared raw path in every format: those that are not worth packing, and
// those that turn out not to fit.
static_assert(tight_first_count==3);   // four to a line starts to save at the same count

template<Kind kind>
[[gnu::noinline]] static bool pack_mailbox(Block& data, const Source& fields, unsigned n) {
    if constexpr (kind==Kind::tight) return pack_tight_lines(data,0,fields,n);
    else return pack_lines<kind==Kind::generic>(data,0,fields,n);
}

template<Kind kind>
static unsigned write_fields(Block& data, const Source& fields, unsigned n, bool pack) {
    if (pack && n>=tight_first_count && pack_mailbox<kind>(data,fields,n))
        return kind==Kind::tight ? TightCodec::packed_lines(n) : (n+3)/4;
    return write_raw_mailbox(data,fields,n);
}

template<Kind kind>
static unsigned read_fields(const Block& data) {
    if (!(read_tag(data,0) & flag)) return read_raw_mailbox(data);
    if constexpr (kind==Kind::tight) return read_tight(data,0);
    else return read_in_place<kind==Kind::generic>(data,0);
}

template<Kind kind>
static void verify_mailbox_fields(const Block& data, const Message& expected, bool packed) {
    if constexpr (kind==Kind::tight) verify_tight(data,0,expected,packed);
    else verify_direct<kind==Kind::generic>(data,0,expected,packed);
}

// How the shared loops reach a format: by the same indirect calls for every one.
struct Format {
    Kind kind=Kind::empty;
    unsigned (*write)(Block&, const Source&, unsigned, bool)=nullptr;
    unsigned (*read)(const Block&)=nullptr;
    void (*verify)(const Block&, const Message&, bool)=nullptr;
};

template<Kind kind>
static constexpr Format format_of() {
    if constexpr (payload_of(kind)!=Payload::fields) return {kind};
    else return {kind,write_fields<kind>,read_fields<kind>,verify_mailbox_fields<kind>};
}
constexpr Format auto_format=format_of<Kind::fields>(), generic_format=format_of<Kind::generic>(),
    tight_format=format_of<Kind::tight>();

// Pauses of a floor plus a pseudo-random 0-255 ns, to break lock-step between the two polling
// loops: the floor keeps every exchange away from it. The table is fixed and indexed by sequence
// number, so every format sees the same pauses. Its prime length keeps them out of step with the
// payload locations and the sources.
constexpr auto pauses=[] {
    array<uint8_t,4093> table{};
    uint64_t state=0;
    for (auto& pause : table) {
        // splitmix64
        uint64_t z=(state+=0x9e3779b97f4a7c15);
        z=(z^(z>>30))*0xbf58476d1ce4e5b9;
        z=(z^(z>>27))*0x94d049bb133111eb;
        pause=(z^(z>>31))>>56;
    }
    return table;
}();

constexpr uint64_t pause_floor_ns=128;

static void pause_before(uint64_t seq) {
    const auto until=now_ns()+pause_floor_ns+pauses[seq%pauses.size()];
    while (now_ns()<until) {}
}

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
static_assert(inputs==failure_period);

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

// The formats on inputs that fit, and both packed formats on inputs that must go raw.
static void check_tight_and_failing(Block& data, unsigned n) {
    const unsigned raw_lines=(n+1)/2;
    const auto fitting=make_input(Inputs::one_ts,n,n);
    const unsigned tight_lines=n>2 ? (n+5)/6 : raw_lines;
    assert(tight_format.write(data,parsed(fitting),n,true)==tight_lines);
    assert(tight_format.read(data)==tight_lines);
    tight_format.verify(data,fitting,packs(Inputs::one_ts,n,n));
    // The control: the tight format with packing off.
    assert(tight_format.write(data,parsed(fitting),n,false)==raw_lines);
    assert(tight_format.read(data)==raw_lines);
    tight_format.verify(data,fitting,false);
    assert(generic_format.write(data,parsed(fitting),n,true)==(n>2 ? (n+3)/4 : raw_lines));
    generic_format.verify(data,fitting,packs(Inputs::one_ts,n,n));
    for (auto inputs : {Inputs::fail_first,Inputs::fail_last}) {
        const auto msg=make_input(inputs,n,n);
        const auto fields=parsed(msg);
        assert(!packs(inputs,n,n));
        assert(auto_format.write(data,fields,n,true)==raw_lines);
        assert(auto_format.read(data)==raw_lines);
        auto_format.verify(data,msg,false);
        assert(tight_format.write(data,fields,n,true)==raw_lines);
        assert(tight_format.read(data)==raw_lines);
        tight_format.verify(data,msg,false);
    }
}

// Among the sources of a fail_some case, exactly the chosen ones arrive raw.
static void check_failing_some(Block& data, unsigned n) {
    unsigned raw=0;
    for (unsigned seed=1; seed<=inputs; ++seed) {
        const auto msg=make_input(Inputs::fail_some,n,seed);
        const auto fields=parsed(msg);
        const bool packed=packs(Inputs::fail_some,n,seed);
        const unsigned raw_lines=(n+1)/2;
        assert(auto_format.write(data,fields,n,false)==raw_lines);
        auto_format.verify(data,msg,false);
        assert(auto_format.write(data,fields,n,true)==(packed ? (n+3)/4 : raw_lines));
        auto_format.verify(data,msg,packed);
        assert(tight_format.write(data,fields,n,true)==(packed ? (n+5)/6 : raw_lines));
        tight_format.verify(data,msg,packed);
        raw+=!packed;
    }
    assert(n<3 || raw==occasional_failures.size());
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
    for (unsigned n=1; n<=max_updates; ++n) {
        check_tight_and_failing(data,n);
        check_failing_some(data,n);
    }
}

struct Settings {
    bool pack=false, padded=false;
    unsigned mask=0, placement=0;
    Inputs inputs=Inputs::stamped;
};

template<Payload payload, bool one_way>
[[gnu::noinline]] static void receive(Mailbox& box, int cpu, unsigned n, Settings opt, Format format) {
    auto& signal=box.flags[opt.placement];
    pin(cpu);
    // Verify every slot both on first use and after it has been overwritten.
    for (unsigned i=1; i<=verify_count; ++i) {
        while (signal.ready.load(memory_order_acquire)!=i) {}
        auto& data=box.payload[i & opt.mask].data;
        unsigned seed=1+input_index(i);
        if constexpr (payload==Payload::fields) {
            format.verify(data,make_input(opt.inputs,n,seed),opt.pack && packs(opt.inputs,n,seed));
            if (opt.padded) check_padding(data,(n+3)/4,(n+1)/2,i);
        }
        if constexpr (payload==Payload::lines) verify_bytes<max_lines>(data,0,n,seed);
        signal.ack.store(i,memory_order_release);
    }
    for (uint64_t seq=verify_count+1;; ++seq) {
        uint64_t v;
        while ((v=signal.ready.load(memory_order_acquire))!=seq) {
            if (v==stop) return;
        }
        auto& data=box.payload[seq & opt.mask].data;
        if constexpr (payload==Payload::fields) {
            auto used=format.read(data);
            if (opt.padded) read_bytes(data,used,(n+1)/2-used);
        }
        if constexpr (payload==Payload::lines) read_bytes(data,0,n);
        if constexpr (one_way) box.finish[seq%slots]=stamp();
        signal.ack.store(seq,memory_order_release);
    }
}

// spaced pauses the sender before each one-way exchange, outside the timed interval.
template<Payload payload, bool one_way, bool spaced=false>
[[gnu::noinline]] static void ping(benchmark::State& state, Mailbox& box, int sender, int receiver, unsigned n,
                                   Settings opt, Format format) {
    pin(sender);
    auto& signal=box.flags[opt.placement];
    signal.ready.store(0,memory_order_relaxed);
    signal.ack.store(0,memory_order_relaxed);
    using Input=conditional_t<payload==Payload::fields,Source,Block>;
    array<Input,inputs> input;
    for (unsigned i=0; i<inputs; ++i) {
        if constexpr (payload==Payload::fields) input[i]=parsed(make_input(opt.inputs,n,i+1));
        if constexpr (payload==Payload::lines) input[i]=pre_encoded<max_lines>(i+1);
    }
    auto respond=[&]{receive<payload,one_way>(box,receiver,n,opt,format);};
    auto thread=start_worker(1,respond);
    uint64_t seq=0;
    auto exchange=[&] {
        ++seq;
        auto& data=box.payload[seq & opt.mask].data;
        if constexpr (payload==Payload::fields) {
            auto used=format.write(data,input[input_index(seq)],n,opt.pack);
            if (opt.padded) pad(data,used,(n+1)/2,seq);
        }
        if constexpr (payload==Payload::lines) publish_bytes(data,0,input[input_index(seq)],n);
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
                if constexpr (spaced) pause_before(seq+1);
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

static string case_prefix(int sender, int receiver) {
    return "ping/"+to_string(sender)+"to"+to_string(receiver)+"/";
}

static string policy_name(Kind kind, Settings opt, bool spaced) {
    string policy=kind==Kind::empty ? "empty" : kind==Kind::lines ? "lines" :
                  kind==Kind::generic ? "generic" : kind==Kind::tight ? (opt.pack ? "tight" : "tightraw") :
                  opt.padded ? "padded" : opt.pack ? "auto" : "raw";
    if (opt.inputs==Inputs::fail_first) policy="failfirst_"+policy;
    if (opt.inputs==Inputs::fail_last) policy="faillast_"+policy;
    if (opt.inputs==Inputs::fail_some) policy="failsome_"+policy;
    if (spaced) policy="spaced_"+policy;
    if (opt.mask) policy="rotating_"+policy;
    return policy;
}

// The format reaches the loops as a value, so one benchmark body serves every format of a payload.
template<Payload payload>
static void add_case(Mailbox& box, int sender, int receiver, unsigned n, Format format, Settings opt={}) {
    string prefix=case_prefix(sender,receiver);
    string suffix="/"+policy_name(format.kind,opt,false)+"/"+to_string(format.kind==Kind::empty ? opt.placement : n);
    benchmark::RegisterBenchmark(prefix+"rtt"+suffix,[=,&box](benchmark::State& s) {
        ping<payload,false>(s,box,sender,receiver,n,opt,format);
    })->UseManualTime();
    benchmark::RegisterBenchmark(prefix+"one_way"+suffix,[=,&box](benchmark::State& s) {
        ping<payload,true>(s,box,sender,receiver,n,opt,format);
    })->UseManualTime();
}

template<bool spaced>
static void add_one_way(Mailbox& box, int sender, int receiver, unsigned n, Format format, Settings opt) {
    string name=case_prefix(sender,receiver)+"one_way/"+policy_name(format.kind,opt,spaced)+"/"+to_string(n);
    benchmark::RegisterBenchmark(name,[=,&box](benchmark::State& s) {
        ping<Payload::fields,true,spaced>(s,box,sender,receiver,n,opt,format);
    })->UseManualTime();
}

// Raw, today's packing by hand and through the codec, and tight, on the same one-timestamp messages
// with pauses, tight without them, and tightraw: the tight format with packing off. Then messages that a packed format has to rewrite raw: every
// one, or 8 in 64. Those start at the first count that packs.
static void add_tight_families(Mailbox& box, int sender, int receiver) {
    for (unsigned mask : {0u,locations-1}) {
        for (unsigned n=1; n<=max_updates; ++n) {
            const Settings raw{false,false,mask,0,Inputs::one_ts}, packed{true,false,mask,0,Inputs::one_ts};
            add_one_way<false>(box,sender,receiver,n,tight_format,packed);
            add_one_way<true>(box,sender,receiver,n,auto_format,raw);
            add_one_way<true>(box,sender,receiver,n,auto_format,packed);
            add_one_way<true>(box,sender,receiver,n,generic_format,packed);
            add_one_way<true>(box,sender,receiver,n,tight_format,packed);
            add_one_way<true>(box,sender,receiver,n,tight_format,raw);   // the control, tightraw
        }
    }
    for (auto inputs : {Inputs::fail_first,Inputs::fail_last,Inputs::fail_some}) {
        for (unsigned n=tight_first_count; n<=max_updates; ++n) {
            const Settings raw{false,false,0,0,inputs}, packed{true,false,0,0,inputs};
            if (inputs==Inputs::fail_some) add_one_way<true>(box,sender,receiver,n,auto_format,raw);
            add_one_way<true>(box,sender,receiver,n,auto_format,packed);
            add_one_way<true>(box,sender,receiver,n,tight_format,packed);
        }
    }
}

static void direction(Mailbox& box, int sender, int receiver) {
    for (unsigned i=0; i<placements; ++i)
        add_case<Payload::empty>(box,sender,receiver,0,format_of<Kind::empty>(),{.placement=i});
    for (unsigned n=1; n<=max_lines; ++n) add_case<Payload::lines>(box,sender,receiver,n,format_of<Kind::lines>());
    for (unsigned mask : {0u,locations-1}) {
        for (unsigned n=1; n<=max_updates; ++n) {
            add_case<Payload::fields>(box,sender,receiver,n,auto_format,{false,false,mask});
            add_case<Payload::fields>(box,sender,receiver,n,auto_format,{true,false,mask});
            add_case<Payload::fields>(box,sender,receiver,n,generic_format,{true,false,mask});
            if (n>2) add_case<Payload::fields>(box,sender,receiver,n,auto_format,{true,true,mask});
        }
    }
    add_tight_families(box,sender,receiver);
}

int main(int argc,char** argv) {
    check_mailbox();
    check_tails();
    if (argc==2 && !strcmp(argv[1],"--check")) {
        puts("mailbox, input rotation, padding, all sizes, tight, fallback and percentiles passed");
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
