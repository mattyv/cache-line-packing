// Does packing pay for your record on your machine? Edit my_record.h, not this file.
// One message at a time, one way, between two cores: memcpy of the array against Codec::encode
// and Codec::visit. See docs/my_record.md.
#include "my_record.h"
#include "timing.h"     // the clock, pinning and percentiles, as in ping_pong
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstring>
#include <linux/mman.h>
#include <new>
#include <random>
#include <string>
#include <sys/mman.h>
#include <thread>
#include <vector>

using my_record::Codec;
using my_record::Record;
using my_record::max_records;

constexpr unsigned locations=256;     // the message moves through this many addresses
constexpr unsigned inputs=64;         // different messages of each size
constexpr unsigned period=locations*inputs;   // exchanges before addresses and messages repeat
// The sizes timed by default, up to max_records, which is always timed. --all-sizes times every one.
constexpr array<unsigned,12> default_sizes={1,2,3,4,5,6,7,8,12,16,24,32};
constexpr unsigned groups=5;                  // blocks of repetitions that must agree on a verdict
constexpr unsigned default_repetitions=45;
constexpr unsigned reliable_repetitions=3*groups;   // fewer leaves too little in each group
constexpr double margin_ns=2;                 // a smaller difference at p99 is not worth a verdict
// As report.py: repetitions this much below the usual speed are fast, and above this share of
// them the upper quartile may be a fast one.
constexpr double fast_gap_ns=25, most_fast=0.7;
static_assert(max_records>=1 && max_records<0x8000);
static_assert(alignof(Record)<=64);
static_assert(my_record::break_every<=inputs,"break_every is 0, or at most the 64 inputs");

// ---- The count and packed flag. ----
// Neither is in the message bytes, so the transport carries them. Here they share the 8-byte word
// that says a message is ready. The receiver must fetch that word's cache line anyway, so they
// cost no extra line and no bytes of the message, and both formats pay the same: a few
// instructions to combine and split the word. A queue that kept them in front of the records
// would spend bytes of the first line on them.
struct Header {
    unsigned count;
    bool packed;
};
constexpr uint64_t packed_bit=0x8000, count_bits=0x7fff;

static uint64_t ready_word(uint64_t seq, Header header) {
    return seq<<16 | (header.packed ? packed_bit : 0) | header.count;
}
static bool announces(uint64_t word, uint64_t seq) { return word>>16==seq; }
static Header header_in(uint64_t word) {
    return {unsigned(word&count_bits),(word&packed_bit)!=0};
}

// ---- The two formats. ----
// Both write to the same 64-byte aligned slot and hand each record to the same kind of sink.
[[gnu::noinline]] static Header write_copy(unsigned char* slot, const Record* records, unsigned count) {
    memcpy(slot,records,count*sizeof(Record));
    return {count,false};
}

[[gnu::noinline]] static Header write_packed(unsigned char* slot, const Record* records, unsigned count) {
    const auto message=Codec::encode({slot,count*sizeof(Record)},{records,count});
    return {unsigned(message.count),message.packed};
}

// The copied records are read where they lie.
template<class Sink>
static void read_copy(const unsigned char* slot, Header header, Sink&& sink) {
    const auto* records=launder(reinterpret_cast<const Record*>(slot));
    for (unsigned i=0; i<header.count; ++i) sink(records[i]);
}

// The receiver rebuilds the message from the header, as docs/message.md does.
static linepack::message message_in(const unsigned char* slot, Header header) {
    const size_t size=header.packed ? Codec::packed_lines(header.count)*Codec::line_size
                                    : header.count*sizeof(Record);
    return {{slot,size},header.count,header.packed};
}

template<class Sink>
static void read_packed(const unsigned char* slot, Header header, Sink&& sink) {
    if (!Codec::visit(message_in(slot,header),sink)) abort();
}

// Makes the compiler produce every member's value in a register, and do nothing with it.
template<class Field>
static void require_value(const Field& field) {
    const auto* bytes=reinterpret_cast<const unsigned char*>(&field);
    for (size_t at=0; at<sizeof(Field); at+=8) {
        uint64_t part=0;
        memcpy(&part,bytes+at,min<size_t>(8,sizeof(Field)-at));
        asm volatile("" : : "r"(part));
    }
}

constexpr auto require_every_field=[](const Record& record) {
    apply([](const auto&... field) { (require_value(field),...); },linepack_members(record));
};

[[gnu::noinline]] static void consume_copy(const unsigned char* slot, Header header) {
    read_copy(slot,header,require_every_field);
}
[[gnu::noinline]] static void consume_packed(const unsigned char* slot, Header header) {
    read_packed(slot,header,require_every_field);
}

// The timed loops reach both formats by the same indirect calls.
struct Format {
    Header (*write)(unsigned char*, const Record*, unsigned);
    void (*consume)(const unsigned char*, Header);
};
constexpr array<Format,2> formats={{{write_copy,consume_copy},{write_packed,consume_packed}}};
constexpr unsigned copy_format=0, packed_format=1;

// ---- The input messages. ----
using Records=array<Record,max_records>;
using MessageSet=array<Records,inputs>;

static bool chosen_to_break(uint64_t number) {
    if constexpr (my_record::break_every==0) return false;
    else return number%my_record::break_every==my_record::break_every-1;
}

static void make_message(Records& records, unsigned count, uint64_t number, bool broken) {
    records={};
    my_record::fill_message({records.data(),count},number);
    if (broken) my_record::break_a_claim({records.data(),count});
}

static void make_inputs(MessageSet& messages, unsigned count) {
    for (unsigned i=0; i<inputs; ++i) make_message(messages[i],count,i,chosen_to_break(i));
}

// ---- Memory shared by the two threads: only this layer lays it out. ----
constexpr size_t body_lines=(max_records*sizeof(Record)+63)/64;
constexpr size_t slot_lines=(body_lines+1)|1;   // a spare line, and an odd stride to walk cache sets
struct alignas(64) Slot { unsigned char bytes[slot_lines*64]; };

struct Mailbox {
    alignas(128) atomic<uint64_t> ready{0};
    alignas(128) atomic<uint64_t> ack{0};
    alignas(128) array<Slot,locations> slots{};
    alignas(128) MessageSet messages{};
    alignas(128) array<uint64_t,period> finish{};
    alignas(128) array<uint64_t,period> start{};
};
static_assert(atomic<uint64_t>::is_always_lock_free);

constexpr size_t huge_page=2*1024*1024;
constexpr size_t mailbox_bytes=(sizeof(Mailbox)+huge_page-1)/huge_page*huge_page;

static void* map_memory(int extra_flags) {
    void* memory=mmap(nullptr,mailbox_bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|extra_flags,-1,0);
    return memory==MAP_FAILED ? nullptr : memory;
}

// The size of the pool now, so that the advice adds to it and never shrinks it.
static size_t huge_pages_reserved() {
    size_t pages=0;
    if (FILE* file=fopen("/proc/sys/vm/nr_hugepages","r")) {
        if (fscanf(file,"%zu",&pages)!=1) pages=0;
        fclose(file);
    }
    return pages;
}

static void warn_no_huge_pages() {
    const size_t needed=mailbox_bytes/huge_page, reserved=huge_pages_reserved();
    fprintf(stderr,"warning: no free 2 MB huge pages (%zu needed). Continuing on normal pages; "
        "results may be slower and more scattered.\n"
        "         To add them to the %zu reserved now: sudo sysctl vm.nr_hugepages=%zu\n",
        needed,reserved,reserved+needed);
}

static void warn_not_locked(int error) {
    fprintf(stderr,"warning: cannot lock %zu KiB of memory (%s). Continuing unlocked.\n"
        "         Raise the limit shown by 'ulimit -l', in /etc/security/limits.conf or with prlimit.\n",
        mailbox_bytes/1024,strerror(error));
}

static Mailbox& reserve_mailbox() {
    void* memory=map_memory(MAP_HUGETLB|MAP_HUGE_2MB);
    if (!memory) {
        warn_no_huge_pages();
        memory=map_memory(0);
    }
    if (!memory) { perror("mmap"); exit(1); }
    auto& box=*::new (memory) Mailbox;   // touches every page before timing
    if (mlock(memory,mailbox_bytes)) warn_not_locked(errno);
    return box;
}

// ---- One repetition. ----
static unsigned slot_of(uint64_t i) { return i%locations; }
// Advances by one more each lap, so an address does not always get the same message.
static unsigned input_of(uint64_t i) { return (i+i/locations)%inputs; }

// Pauses of 128 to 383 ns, as in ping_pong, so that the two polling loops do not fall into step.
// Indexed by the exchange's number, so both formats see the same ones.
static void pause_before(uint64_t i) {
    const auto until=now_ns()+128+(my_record::scramble(i%4093)>>56);
    while (now_ns()<until) {}
}

[[gnu::noinline]] static void receive(Mailbox& box, Format format) {
    for (uint64_t i=0; i<2*period; ++i) {
        const uint64_t seq=i+1;
        uint64_t word;
        while (!announces(word=box.ready.load(memory_order_acquire),seq)) {}
        format.consume(box.slots[slot_of(i)].bytes,header_in(word));
        box.finish[i%period]=stamp();
        box.ack.store(seq,memory_order_release);
    }
}

// The clock starts before the write. The receiver stops it after reading the last field.
[[gnu::noinline]] static void send(Mailbox& box, Format format, unsigned count) {
    for (uint64_t i=0; i<2*period; ++i) {
        const uint64_t seq=i+1;
        pause_before(i);
        const auto before=stamp();
        const auto header=format.write(box.slots[slot_of(i)].bytes,box.messages[input_of(i)].data(),count);
        box.ready.store(ready_word(seq,header),memory_order_release);
        while (box.ack.load(memory_order_acquire)!=seq) {}
        box.start[i%period]=before;
    }
}

struct Percentiles { double p50, p99; };

// The second lap overwrites the first, which is the warm-up.
static Percentiles timed_percentiles(const Mailbox& box) {
    static Latencies latencies;
    latencies={};
    for (unsigned i=0; i<period; ++i) {
        if (box.finish[i]<box.start[i]) {
            fprintf(stderr,"The clocks of the two cores disagree, so one-way times cannot be measured.\n");
            exit(1);
        }
        latencies.record(box.finish[i]-box.start[i]);
    }
    return {double(latencies.percentile(50000)),double(latencies.percentile(99000))};
}

struct Direction { int sender, receiver; };

// A new receiving thread each time, as in ping_pong. It starts with the affinity of the thread
// that creates it, so it never runs on the sender's core.
static Percentiles measure(Mailbox& box, Direction direction, Format format, unsigned count) {
    make_inputs(box.messages,count);
    box.ready.store(0,memory_order_relaxed);
    box.ack.store(0,memory_order_relaxed);
    pin(direction.receiver);
    thread receiver(receive,ref(box),format);
    pin(direction.sender);
    send(box,format,count);
    receiver.join();
    return timed_percentiles(box);
}

// ---- What the messages do, before anything is timed. ----
// Mean bytes encode sends for the input messages of this size.
static size_t mean_packed_bytes(unsigned count) {
    static MessageSet messages;
    static Slot slot;
    make_inputs(messages,count);
    size_t total=0;
    for (const auto& records : messages) {
        const auto header=write_packed(slot.bytes,records.data(),count);
        total+=message_in(slot.bytes,header).bytes.size();
    }
    return total/inputs;
}

// A value of yours that breaks a claim by accident would make packing look useless.
static void warn_of_unfit_values() {
    Records records;
    for (unsigned count=1; count<=max_records; ++count) {
        if (!Codec::saves_line(count)) continue;
        for (unsigned number=0; number<inputs; ++number) {
            make_message(records,count,number,false);
            const auto misfit=Codec::report::first_misfit({records.data(),count});
            if (!misfit) continue;
            fprintf(stderr,"warning: values from fill_message break a claim: member %.*s of record %zu "
                "(counting from 0),\n         message %u of %u records. Such messages are sent raw.\n",
                int(misfit->member.size()),misfit->member.data(),misfit->record,number,count);
            return;
        }
    }
}

// ---- Repetitions and verdicts. ----
struct Case {
    Direction direction;
    unsigned count;
    array<vector<Percentiles>,2> repetitions;   // one list for each format
};

static vector<unsigned> sizes_to_time(bool all) {
    vector<unsigned> sizes;
    if (all)
        for (unsigned count=1; count<=max_records; ++count) sizes.push_back(count);
    else
        for (unsigned count : default_sizes)
            if (count<max_records) sizes.push_back(count);
    if (!all) sizes.push_back(max_records);
    return sizes;
}

static vector<Case> plan_cases(int a, int b, const vector<unsigned>& sizes) {
    vector<Case> cases;
    for (auto direction : {Direction{a,b},Direction{b,a}})
        for (unsigned count : sizes) cases.push_back({direction,count,{}});
    return cases;
}

static void announce_run(const vector<Case>& cases, unsigned repetitions) {
    if constexpr (my_record::break_every!=0)
        fprintf(stderr,"%u of the %u messages of each size break a claim and are sent raw\n",
                inputs/max(my_record::break_every,1u),inputs);
    fprintf(stderr,"%zu cases, %u repetitions of each\n",cases.size(),repetitions);
    if (repetitions<reliable_repetitions)
        fprintf(stderr,"warning: with fewer than %u repetitions, verdicts are less reliable\n",
                reliable_repetitions);
}

// Each round times every case and format once, in a new random order.
static void run_rounds(Mailbox& box, vector<Case>& cases, unsigned rounds) {
    vector<pair<size_t,unsigned>> order;
    for (size_t i=0; i<cases.size(); ++i)
        for (unsigned format : {copy_format,packed_format}) order.push_back({i,format});
    mt19937 random(1);
    for (unsigned round=1; round<=rounds; ++round) {
        shuffle(order.begin(),order.end(),random);
        for (auto [index,format] : order) {
            auto& c=cases[index];
            c.repetitions[format].push_back(measure(box,c.direction,formats[format],c.count));
        }
        fprintf(stderr,"round %u of %u done\n",round,rounds);
    }
}

// q of the way up the sorted values, between the two nearest.
static double quantile(vector<double> values, double q) {
    sort(values.begin(),values.end());
    const double at=q*double(values.size()-1);
    const size_t low=size_t(at), high=min(low+1,values.size()-1);
    return values[low]+(at-double(low))*(values[high]-values[low]);
}

// The upper quartile, as report.py takes it: a repetition settles at one of two speeds, and most
// take the slower one.
static double upper_quartile(const vector<double>& values) { return quantile(values,0.75); }

// The share of repetitions at the faster speed, as report.py's fast_share. The slower speed is the
// upper quartile, or the ninth decile where that sits a whole gap higher. Reads as 0 when fewer
// than about a tenth are slower.
static double fast_share(const vector<double>& values) {
    double slower=upper_quartile(values);
    const double highest=quantile(values,0.9);
    if (highest-slower>fast_gap_ns) slower=highest;
    return double(count_if(values.begin(),values.end(),[&](double v) { return v<slower-fast_gap_ns; }))
           /double(values.size());
}

static vector<double> column(const vector<Percentiles>& repetitions, double Percentiles::*percentile,
                             size_t first, size_t last) {
    vector<double> values;
    for (size_t i=first; i<last; ++i) values.push_back(repetitions[i].*percentile);
    return values;
}

static double usual(const vector<Percentiles>& repetitions, double Percentiles::*percentile,
                    size_t first, size_t last) {
    return upper_quartile(column(repetitions,percentile,first,last));
}

enum class Verdict { pack, copy, unclear };

static const char* name_of(Verdict verdict) {
    return verdict==Verdict::pack ? "pack" : verdict==Verdict::copy ? "copy" : "unclear";
}

struct Row {
    Direction direction;
    unsigned count;
    size_t bytes_copied, bytes_packed;
    Percentiles copy, packed;
    double saving, least_saving, most_saving;   // at p99: overall, and over the groups
    Verdict verdict;
};

// pack or copy only if every block of repetitions says so by more than the margin.
static Verdict judge(double least_saving, double most_saving) {
    if (least_saving>=margin_ns) return Verdict::pack;
    if (most_saving<=-margin_ns) return Verdict::copy;
    return Verdict::unclear;
}

static Row summarise(const Case& c) {
    const auto& copy=c.repetitions[copy_format];
    const auto& packed=c.repetitions[packed_format];
    const size_t n=copy.size();
    auto overall=[n](const vector<Percentiles>& repetitions) {
        return Percentiles{usual(repetitions,&Percentiles::p50,0,n),usual(repetitions,&Percentiles::p99,0,n)};
    };
    Row row{c.direction,c.count,c.count*sizeof(Record),mean_packed_bytes(c.count),
            overall(copy),overall(packed),0,0,0,Verdict::unclear};
    row.saving=row.copy.p99-row.packed.p99;
    row.least_saving=row.most_saving=row.saving;
    for (unsigned group=0; group<groups; ++group) {
        const size_t first=group*n/groups, last=(group+1)*n/groups;
        const double saving=usual(copy,&Percentiles::p99,first,last)-usual(packed,&Percentiles::p99,first,last);
        row.least_saving=min(row.least_saving,saving);
        row.most_saving=max(row.most_saving,saving);
    }
    row.verdict=judge(row.least_saving,row.most_saving);
    return row;
}

// ---- Output. ----
static void print_table(const vector<Row>& rows) {
    Direction shown{-1,-1};
    for (const auto& row : rows) {
        if (row.direction.sender!=shown.sender) {
            shown=row.direction;
            printf("\ncore %d to core %d, one way, ns\n",shown.sender,shown.receiver);
            printf("%7s  %6s %6s  %7s %7s  %7s %7s  %7s  %s\n","","bytes","bytes","copy","copy",
                   "packed","packed","saving","");
            printf("%7s  %6s %6s  %7s %7s  %7s %7s  %7s  %s\n","records","copied","packed","p50","p99",
                   "p50","p99","at p99","verdict");
        }
        printf("%7u  %6zu %6zu  %7.0f %7.0f  %7.0f %7.0f  %7.0f  %s\n",row.count,row.bytes_copied,
               row.bytes_packed,row.copy.p50,row.copy.p99,row.packed.p50,row.packed.p99,
               round(row.saving)+0.0,   // never "-0"
               name_of(row.verdict));
    }
}

static bool mostly_fast(const Case& c) {
    for (const auto& repetitions : c.repetitions)
        for (auto percentile : {&Percentiles::p50,&Percentiles::p99})
            if (fast_share(column(repetitions,percentile,0,repetitions.size()))>most_fast) return true;
    return false;
}

static void warn_if_mostly_fast(const vector<Case>& cases) {
    if (const auto rows=ranges::count_if(cases,mostly_fast))
        fprintf(stderr,"\nwarning: in %zu of %zu rows a few slow repetitions set the numbers. The machine may be "
            "too busy or its clocks may be changing.\n",size_t(rows),cases.size());
}

static void write_csv(FILE* file, const vector<Row>& rows) {
    fputs("sender,receiver,records,bytes_copied,bytes_packed,copy_p50_ns,copy_p99_ns,packed_p50_ns,"
          "packed_p99_ns,saving_p99_ns,saving_p99_min_ns,saving_p99_max_ns,verdict\n",file);
    for (const auto& row : rows)
        fprintf(file,"%d,%d,%u,%zu,%zu,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%s\n",row.direction.sender,
                row.direction.receiver,row.count,row.bytes_copied,row.bytes_packed,row.copy.p50,
                row.copy.p99,row.packed.p50,row.packed.p99,row.saving,row.least_saving,row.most_saving,
                name_of(row.verdict));
}

// ---- --check: every size through both formats and the header word, untimed. ----
static void require(bool condition, const char* what, unsigned count, unsigned number) {
    if (condition) return;
    fprintf(stderr,"check failed: %s (message %u of %u records)\n",what,number,count);
    exit(1);
}

static bool same_fields(const Record& a, const Record& b) {
    return apply([&](const auto&... left) {
        return apply([&](const auto&... right) {
            return (!memcmp(&left,&right,sizeof left) && ...);
        },linepack_members(b));
    },linepack_members(a));
}

static void check_round_trip(const Records& records, unsigned count, unsigned number, unsigned format) {
    static Slot slot;
    memset(slot.bytes,0xa5,sizeof slot.bytes);
    const auto sent=formats[format].write(slot.bytes,records.data(),count);
    const auto word=ready_word(number+1,sent);
    assert(announces(word,number+1) && !announces(word,number+2));
    const auto header=header_in(word);
    require(header.count==count && header.packed==sent.packed,"the header changed",count,number);
    unsigned seen=0;
    auto compare=[&](const Record& record) {
        require(seen<count && same_fields(record,records[seen]),"a record changed",count,number);
        ++seen;
    };
    if (format==copy_format) read_copy(slot.bytes,header,compare);
    else read_packed(slot.bytes,header,compare);
    require(seen==count,"a record is missing",count,number);
    formats[format].consume(slot.bytes,header);
}

static void check() {
    Records records;
    for (unsigned count=1; count<=max_records; ++count) {
        for (unsigned number=0; number<inputs; ++number) {
            for (bool broken : {false,true}) {
                make_message(records,count,number,broken);
                for (unsigned format : {copy_format,packed_format})
                    check_round_trip(records,count,number,format);
                if (!broken || !my_record::break_every || !Codec::saves_line(count)) continue;
                require(Codec::report::first_misfit({records.data(),count}).has_value(),
                        "break_a_claim broke no claim",count,number);
            }
        }
    }
    static Latencies latencies;
    for (unsigned ns=0; ns<1000; ++ns) latencies.record(ns);
    assert(latencies.percentile(50000)==499 && latencies.percentile(99000)==989);
    assert(upper_quartile({4,1,3,2})==3.25);
    assert(fast_share({200,200,200,155})==0.25 && fast_share({155,155,155,155,155,155,155,155,200,200})==0.8);
    assert(judge(2,9)==Verdict::pack && judge(-9,-2)==Verdict::copy && judge(-1,9)==Verdict::unclear);
    warn_of_unfit_values();
    printf("every size from 1 to %u survived both formats, with and without broken claims\n",max_records);
}

// ---- Command line. ----
struct Options {
    bool check=false;
    int a=0, b=0;
    unsigned repetitions=default_repetitions;
    bool all_sizes=false;
    const char* csv=nullptr;
};

[[noreturn]] static void usage(const char* program, const char* problem) {
    fprintf(stderr,"%s\n"
        "usage: %s core_a core_b [--all-sizes] [--csv file] [--repetitions n]\n"
        "       %s --check\n"
        "  core_a core_b    two different CPU numbers (see lscpu -e); both directions are timed\n"
        "  --all-sizes      time every size from 1 to max_records, not only the usual ones\n"
        "  --csv file       also write the results as CSV\n"
        "  --repetitions n  repetitions of each case, %u to 1000 (default %u)\n",
        problem,program,program,groups,default_repetitions);
    exit(2);
}

static bool parse_number(const char* text, int& value) {
    const auto end=text+strlen(text);
    const auto parsed=from_chars(text,end,value);
    return parsed.ec==errc{} && parsed.ptr==end && value>=0;
}

static bool can_run_on(int cpu) {
    cpu_set_t before, wanted;
    if (cpu>=CPU_SETSIZE || sched_getaffinity(0,sizeof before,&before)) return false;
    CPU_ZERO(&wanted);
    CPU_SET(cpu,&wanted);
    if (sched_setaffinity(0,sizeof wanted,&wanted)) return false;
    return !sched_setaffinity(0,sizeof before,&before);
}

static Options parse_options(int argc, char** argv) {
    Options options;
    const char* program=argv[0];
    if (argc>1 && !strcmp(argv[1],"--check")) {
        if (argc>2) usage(program,"--check takes nothing else.");
        options.check=true;
        return options;
    }
    if (argc<3 || !parse_number(argv[1],options.a) || !parse_number(argv[2],options.b))
        usage(program,"Give the two cores to test between, for example: my_record 2 4");
    if (options.a==options.b) usage(program,"The two cores must differ.");
    if (!can_run_on(options.a) || !can_run_on(options.b))
        usage(program,"This process cannot run on one of those cores.");
    for (int i=3; i<argc; ++i) {
        const string option=argv[i];
        if (option=="--all-sizes") {
            options.all_sizes=true;
            continue;
        }
        if (i+1>=argc) usage(program,"An option is unknown or lacks its value.");
        const char* value=argv[++i];
        int repetitions=0;
        if (option=="--csv") options.csv=value;
        else if (option=="--repetitions" && parse_number(value,repetitions)
                 && repetitions>=int(groups) && repetitions<=1000) options.repetitions=repetitions;
        else usage(program,"An option is unknown or has a bad value.");
    }
    return options;
}

static FILE* open_for_writing(const char* path) {
    FILE* file=fopen(path,"w");
    if (!file) { perror(path); exit(1); }
    return file;
}

int main(int argc, char** argv) {
    const auto options=parse_options(argc,argv);
    if (options.check) {
        check();
        return 0;
    }
    FILE* csv=options.csv ? open_for_writing(options.csv) : nullptr;
    warn_of_unfit_values();
    auto& box=reserve_mailbox();
    auto cases=plan_cases(options.a,options.b,sizes_to_time(options.all_sizes));
    announce_run(cases,options.repetitions);
    run_rounds(box,cases,options.repetitions);
    vector<Row> rows;
    for (const auto& c : cases) rows.push_back(summarise(c));
    print_table(rows);
    warn_if_mostly_fast(cases);
    if (csv) {
        write_csv(csv,rows);
        if (fclose(csv)) { perror(options.csv); return 1; }
    }
}
