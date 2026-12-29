// Does packing still pay through a real single-producer single-consumer queue, and when that
// queue backs up? The queue is rigtorp::SPSCQueue, unchanged. The records, inputs and formats
// are ping_pong's. See docs/benchmark.md#through-a-queue.
#include "bench_common.h"   // the records and inputs, and direct.h: ping_pong's formats
#include <rigtorp/SPSCQueue.h>
#include <bit>
#include <cerrno>
#include <cmath>
#include <cpuid.h>
#include <ctime>
#include <linux/mman.h>
#include <random>
#include <sys/mman.h>
#include <thread>
#include <vector>
#ifndef __x86_64__
#error queue_bench reads the x86-64 time-stamp counter
#endif

constexpr unsigned inputs=64;            // different messages of each size, as ping_pong
constexpr unsigned lap=256;              // messages before the input schedule shifts, as ping_pong
constexpr uint64_t min_warmup=4096;      // and at least two turns of the queue
constexpr unsigned calibration_runs=5;
constexpr array<unsigned,11> default_percentages={25,50,70,80,90,95,100,105,110,125,150};
constexpr double saturated_below=0.99;   // of the asked rate
constexpr double growth_ns=1000;         // a wait that grew by more than this over a run is falling behind
constexpr uint64_t pause_floor_ns=128;   // ping_pong's pause: 128 to 383 ns
constexpr unsigned order_seed=1;         // of the shuffled order of the formats

// ---- The clock: the only code that reads the time-stamp counter. Times are kept in ticks and
// turned into nanoseconds after a run. ----
static uint64_t ticks_now() { return __rdtsc(); }

// What follows does not start before the clock is read.
static uint64_t ticks_before() {
    const uint64_t ticks=__rdtsc();
    _mm_lfence();
    return ticks;
}

// The clock is not read before the loads ahead of it are done.
static uint64_t ticks_after() {
    _mm_lfence();
    return __rdtsc();
}

static void wait_until(uint64_t ticks) { while (ticks_now()<ticks) {} }

// The counter must run at one rate whatever the core's clock or sleep state.
static bool has_invariant_tsc() {
    unsigned a,b,c,d;
    return __get_cpuid(0x80000007,&a,&b,&c,&d) && (d&(1u<<8));
}

static uint64_t raw_clock_ns() {
    timespec time;
    clock_gettime(CLOCK_MONOTONIC_RAW,&time);   // not adjusted by NTP
    return uint64_t(time.tv_sec)*1'000'000'000+time.tv_nsec;
}

static double measure_ticks_per_ns() {
    const uint64_t ns=raw_clock_ns(), ticks=ticks_before();
    while (raw_clock_ns()-ns<100'000'000) {}
    const uint64_t passed_ns=raw_clock_ns()-ns, passed=ticks_after()-ticks;
    return double(passed)/double(passed_ns);
}

// ---- Memory: the only code that maps and locks it. ----
constexpr size_t huge_page=2*1024*1024;

static size_t whole_huge_pages(size_t bytes) { return (bytes+huge_page-1)/huge_page*huge_page; }

static void* map_memory(size_t bytes, int extra_flags) {
    void* memory=mmap(nullptr,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|extra_flags,-1,0);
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

// What the run may do without, and how much it needs. Set before the first allocation.
static bool normal_memory_allowed=false;
static size_t huge_pages_needed=0;
static size_t huge_pages_mapped=0;   // now, in huge pages or in their place

static void stop_unless_allowed() {
    if (normal_memory_allowed) return;
    fprintf(stderr,"Stopping. Give allow_normal_memory=1 to run anyway.\n");
    exit(1);
}

static void report_no_huge_pages() {
    static bool reported=false;
    if (reported) return;
    reported=true;
    const size_t reserved=huge_pages_reserved();
    fprintf(stderr,"%zu free 2 MB huge pages are needed and are not there. "
        "To add them to the %zu reserved now: sudo sysctl vm.nr_hugepages=%zu\n",
        huge_pages_needed,reserved,reserved+huge_pages_needed);
    stop_unless_allowed();
    fprintf(stderr,"warning: continuing on normal pages; results may be slower and more scattered.\n");
}

static void lock_all_memory() {
    if (!mlockall(MCL_CURRENT|MCL_FUTURE)) return;
    fprintf(stderr,"Cannot lock memory (%s). Raise the limit shown by 'ulimit -l', "
        "in /etc/security/limits.conf or with prlimit.\n",strerror(errno));
    stop_unless_allowed();
    fprintf(stderr,"warning: continuing unlocked.\n");
}

// Every page is touched as soon as it is mapped.
template<class T>
struct HugePages {
    using value_type=T;
    HugePages()=default;
    template<class U> HugePages(const HugePages<U>&) {}
    T* allocate(size_t count) {
        const size_t bytes=whole_huge_pages(count*sizeof(T));
        void* memory=map_memory(bytes,MAP_HUGETLB|MAP_HUGE_2MB);
        if (!memory) {
            report_no_huge_pages();
            memory=map_memory(bytes,0);
        }
        if (!memory) { perror("mmap"); exit(1); }
        memset(memory,0,bytes);
        huge_pages_mapped+=bytes/huge_page;
        return static_cast<T*>(memory);
    }
    void deallocate(T* memory, size_t count) {
        const size_t bytes=whole_huge_pages(count*sizeof(T));
        huge_pages_mapped-=bytes/huge_page;
        munmap(memory,bytes);
    }
    bool operator==(const HugePages&) const { return true; }
};

// ---- The formats: the only code that reads or writes a message's bytes. ----
// These follow ping_pong's mailbox functions, on the same direct.h encoders: all formats are
// reached by the same indirect calls, raw messages take one shared raw path, and "raw" and
// "control" are the pack4 and pack6 paths with packing off.
constexpr unsigned max_lines=max_updates/2;
using Block=array<Line,max_lines>;
enum class Layout { pack4, pack6 };

[[gnu::noinline]] static unsigned write_raw_block(Block& data, const Source& fields, unsigned n) {
    return write_raw_lines(data,0,fields,n);
}

template<Layout layout>
[[gnu::noinline]] static bool pack_block(Block& data, const Source& fields, unsigned n) {
    if constexpr (layout==Layout::pack6) return pack6_lines(data,0,fields,n);
    else return pack4_lines(data,0,fields,n);
}

// Returns the lines written.
template<Layout layout>
static unsigned write_block(Block& data, const Source& fields, unsigned n, bool pack) {
    if (pack && n>=pack6_first_count && pack_block<layout>(data,fields,n))
        return layout==Layout::pack6 ? Pack6::packed_lines(n) : (n+3)/4;
    return write_raw_block(data,fields,n);
}

static uint64_t record_sum(uint64_t ts, uint64_t id, uint64_t val, uint32_t qty, uint8_t kind, uint8_t side) {
    return ts+3*id+5*val+7*uint64_t(qty)+11*uint64_t(kind)+13*uint64_t(side);
}

// Reads every field where it lies, and returns their sum.
[[gnu::noinline]] static uint64_t read_raw_block(const Block& data) {
    uint64_t sum=0;
    auto add=[&](auto... field) { sum+=record_sum(field...); };
    read_raw_lines(data,0,tagged_count(read_tag(data,0)),add);
    return sum;
}

template<Layout layout>
[[gnu::noinline]] static uint64_t read_packed_block(const Block& data) {
    uint64_t sum=0;
    auto add=[&](auto... field) { sum+=record_sum(field...); };
    if constexpr (layout==Layout::pack6) visit_pack6(data,0,add);
    else visit_pack4(data,0,add);
    return sum;
}

template<Layout layout>
static uint64_t read_block(const Block& data) {
    if (!(read_tag(data,0) & flag)) return read_raw_block(data);
    return read_packed_block<layout>(data);
}

// Asserts that the block holds exactly the expected message, in the expected format.
template<Layout layout>
static void verify_block(const Block& data, const Message& expected, bool packed) {
    if constexpr (layout==Layout::pack6) verify_pack6(data,0,expected,packed);
    else verify_pack4(data,0,expected,packed);
}

struct Format {
    const char* name;
    bool pack;
    unsigned per_line;    // records in a line, when a message is worth packing
    unsigned (*write)(Block&, const Source&, unsigned, bool);
    uint64_t (*read)(const Block&);
    void (*verify)(const Block&, const Message&, bool);
};

template<Layout layout>
static constexpr Format format_of(const char* name, bool pack) {
    const unsigned per_line=!pack ? 2 : layout==Layout::pack6 ? Pack6::per_line : Pack4::per_line;
    return {name,pack,per_line,write_block<layout>,read_block<layout>,verify_block<layout>};
}

constexpr array<Format,4> formats={
    format_of<Layout::pack4>("raw",false), format_of<Layout::pack4>("pack4",true),
    format_of<Layout::pack6>("pack6",true), format_of<Layout::pack6>("control",false)};
constexpr unsigned raw_format=0;

// ---- The queue. ----
// One slot holds 32 raw records, whatever the format. The gap line makes the stride 17 lines. An
// odd number of lines walks every cache set, as ping_pong's spacing does: at 16 lines the first
// lines of all slots would share 4 of the 64 sets of a 4 KB cache way. The constructor writes the
// message in place and touches no line the message does not need.
struct alignas(64) Slot {
    Block lines;
    Line gap;
    Slot(const Format& format, const Source& fields, unsigned n) noexcept {
        format.write(lines,fields,n,format.pack);
    }
};
static_assert(sizeof(Slot)==(max_lines+1)*sizeof(Line) && sizeof(Slot)/sizeof(Line)%2==1);
static_assert(sizeof(Update)*max_updates==sizeof(Block));
// The queue asks for one slot more than its capacity, and one more at each end.
constexpr size_t extra_slots=3;

using Queue=rigtorp::SPSCQueue<Slot,HugePages<Slot>>;

// ---- The input messages, the same as ping_pong's. ----
struct Inputs64 {
    array<Source,inputs> fields;
    array<Message,inputs> messages;
    array<uint64_t,inputs> sums;
};

static void make_inputs(Inputs64& input, unsigned n) {
    for (unsigned i=0; i<inputs; ++i) {
        input.messages[i]=make_input(Inputs::one_ts,n,i+1);
        input.fields[i]=parsed(input.messages[i]);
        input.sums[i]=0;
        for (unsigned j=0; j<n; ++j) {
            const auto& f=input.fields[i][j];
            input.sums[i]+=record_sum(f.ts,f.id,f.val,f.qty,f.kind,f.side);
        }
    }
}

// Advances by one more each lap, so a slot does not always get the same message.
static unsigned input_of(uint64_t k) { return (k+k/lap)%inputs; }

// Folds one message's sum into the run's, so that order matters.
static uint64_t fold(uint64_t total, uint64_t message) { return rotl(total,1)+message; }

// ---- One run: one format, size and test. ----
enum class Test { one, rate, flat };
static const char* name_of(Test test) { return test==Test::one ? "one" : test==Test::rate ? "rate" : "flat"; }

struct Plan {
    Test test;
    unsigned format, size;
    uint64_t warmup, messages;       // the warm-up messages are sent first and not measured
    uint64_t stamp_every=1;          // messages whose index this divides are timed
    double interval=0;               // rate test: ticks between scheduled sends, 0 for as fast as possible
    uint64_t reader_work_ns=0;       // per record
    double ticks_per_ns=1;
    bool verify=false;               // --check: compare every field
    uint64_t total() const { return warmup+messages; }
    // The timed messages after the warm-up.
    uint64_t first_sample() const { return (warmup+stamp_every-1)/stamp_every*stamp_every; }
    uint64_t samples() const { return (total()-first_sample()+stamp_every-1)/stamp_every; }
    uint64_t message_of(uint64_t sample) const { return first_sample()+sample*stamp_every; }
};

using Stamps=vector<uint64_t,HugePages<uint64_t>>;
// One entry for each timed message, in ticks. Each thread writes its own arrays, and they are
// read only after both have finished. The flat test keeps just its start and end, in finish.
struct Times {
    Stamps sent;      // the writer's: when it began to send
    Stamps late;      // the writer's: how far behind schedule, unless a full queue had delayed it
    Stamps finish;    // the reader's
    explicit Times(uint64_t count) : sent(count), late(count), finish(count) {}
};

struct Outcome {
    uint64_t origin=0;            // when message 0 of a rate test was scheduled
    uint64_t full=0;              // measured messages that found the queue full
    uint64_t refused=0;           // and all the attempts it refused them
    uint64_t sent_sum=0, read_sum=0;
};

static uint64_t scheduled(uint64_t origin, const Plan& plan, uint64_t k) {
    return origin+uint64_t(double(k)*plan.interval);
}

// Outside the timed interval, so that the two polling loops do not fall into step. Indexed by the
// message's number, so every format sees the same pauses.
static void pause_before(uint64_t k, double ticks_per_ns) {
    const uint64_t ns=pause_floor_ns+((k%4093*0x9e3779b97f4a7c15)>>56);
    wait_until(ticks_now()+uint64_t(double(ns)*ticks_per_ns));
}

static void busy(uint64_t ticks) { if (ticks) wait_until(ticks_now()+ticks); }

// How often the queue was full and refused the message. It is offered until it is taken.
static uint64_t send(Queue& queue, const Format& format, const Source& fields, unsigned n) {
    uint64_t refused=0;
    while (!queue.try_emplace(format,fields,n)) ++refused;
    return refused;
}

static const Slot& receive(Queue& queue) {
    Slot* slot;
    while (!(slot=queue.front())) {}
    return *slot;
}

static void wait_until_read(const Queue& queue) { while (!queue.empty()) {} }

// Each loop takes the plan by value and keeps its counts to itself until it ends, so that neither
// thread reads or writes a line of the other's stack for each message.
template<Test test>
[[gnu::noinline]] static void write_all(Queue& queue, const Plan plan, const Inputs64& input, Times& times,
                                        Outcome& outcome) {
    const Format& format=formats[plan.format];
    const uint64_t origin=ticks_now();
    uint64_t full=0, refused_total=0, sample=0, next_timed=plan.first_sample();
    bool recovering=false;   // behind because the queue was full
    uint64_t now=0;          // the clock when it was last read
    for (uint64_t k=0; k<plan.total(); ++k) {
        const Source& fields=input.fields[input_of(k)];
        const bool timed=k==next_timed;
        uint64_t began=0, late=0;
        if constexpr (test==Test::one) {
            pause_before(k,plan.ticks_per_ns);
            began=ticks_before();
        }
        if constexpr (test==Test::rate) {
            // The clock is read only to wait, and to time one message in N, so that a writer
            // that is behind is not slowed further by reading it.
            const uint64_t due=scheduled(origin,plan,k);
            if (due>now && due>(now=ticks_now())) {
                recovering=false;
                do now=ticks_now(); while (now<due);
            }
            if (timed) {
                began=now=ticks_now();
                late=recovering ? 0 : began-due;
            }
        }
        const uint64_t refused=send(queue,format,fields,plan.size);
        if (refused) recovering=true;
        if (k>=plan.warmup) {
            full+=refused!=0;
            refused_total+=refused;
        }
        if constexpr (test==Test::one) wait_until_read(queue);
        if (timed) {
            next_timed+=plan.stamp_every;
            if constexpr (test!=Test::flat) {
                times.sent[sample]=began;
                times.late[sample]=late;
                ++sample;
            }
        }
    }
    outcome.origin=origin;
    outcome.full=full;
    outcome.refused=refused_total;
}

template<Test test, bool verify>
[[gnu::noinline]] static void read_all(Queue& queue, const Plan plan, const Inputs64& input, Times& times,
                                       Outcome& outcome) {
    const Format& format=formats[plan.format];
    const uint64_t work=uint64_t(double(plan.reader_work_ns*plan.size)*plan.ticks_per_ns);
    uint64_t sum=0, sample=0, next_timed=plan.first_sample();
    for (uint64_t k=0; k<plan.total(); ++k) {
        const Slot& slot=receive(queue);
        if constexpr (verify)
            format.verify(slot.lines,input.messages[input_of(k)],format.pack && plan.size>=pack6_first_count);
        sum=fold(sum,format.read(slot.lines));
        if constexpr (test==Test::flat) {
            // Only where the measured messages start and end.
            if (k+1==plan.warmup) times.finish[0]=ticks_after();
            if (k+1==plan.total()) times.finish[1]=ticks_after();
        } else if (k==next_timed) {
            next_timed+=plan.stamp_every;
            times.finish[sample++]=ticks_after();
        }
        busy(work);
        queue.pop();
    }
    outcome.read_sum=sum;
}

// ---- The thread pair. One writer, one reader and one queue live for a whole size, so that every
// format, rate and repetition of that size runs on the same cores and the same memory. ----
struct Cores { int writer=-1, reader=-1; };   // -1: not pinned

class Pair {
public:
    Pair(size_t capacity, Cores cores, const Inputs64& input, Times& times)
        : queue(capacity), input(input), times(times), reader([this,cores] { serve(cores.reader); }) {
        if (cores.writer>=0) pin(cores.writer);
    }
    ~Pair() {
        stopping=true;
        post();
        reader.join();
    }

    // The calling thread writes.
    Outcome run(const Plan& next) {
        plan=next;
        outcome={};
        const uint64_t job=post();
        if (next.test==Test::one) write_all<Test::one>(queue,next,input,times,outcome);
        else if (next.test==Test::rate) write_all<Test::rate>(queue,next,input,times,outcome);
        else write_all<Test::flat>(queue,next,input,times,outcome);
        while (finished.load(memory_order_acquire)!=job) {}
        for (uint64_t k=0; k<next.total(); ++k) outcome.sent_sum=fold(outcome.sent_sum,input.sums[input_of(k)]);
        return outcome;
    }

    Queue queue;

private:
    uint64_t post() {
        const uint64_t job=posted.load(memory_order_relaxed)+1;
        posted.store(job,memory_order_release);
        return job;
    }

    template<bool verify>
    void read_run(const Plan next) {
        if (next.test==Test::one) read_all<Test::one,verify>(queue,next,input,times,outcome);
        else if (next.test==Test::rate) read_all<Test::rate,verify>(queue,next,input,times,outcome);
        else read_all<Test::flat,verify>(queue,next,input,times,outcome);
    }

    void serve(int cpu) {
        if (cpu>=0) pin(cpu);
        for (uint64_t job=1;; ++job) {
            while (posted.load(memory_order_acquire)<job) {}
            if (stopping) return;
            if (plan.verify) read_run<true>(plan);
            else read_run<false>(plan);
            finished.store(job,memory_order_release);
        }
    }

    const Inputs64& input;
    Times& times;
    // Set by the writer before it posts a job; the reader's sum is read once the job is finished.
    Plan plan{};
    Outcome outcome;
    bool stopping=false;
    alignas(128) atomic<uint64_t> posted{0};
    alignas(128) atomic<uint64_t> finished{0};
    thread reader;   // last, so that everything it uses exists before it starts
};

static Outcome run(Pair& pair, const Plan& plan) {
    const auto outcome=pair.run(plan);
    if (outcome.read_sum!=outcome.sent_sum) {
        fprintf(stderr,"checksum mismatch: %s test, %s, %u records\n",name_of(plan.test),
                formats[plan.format].name,plan.size);
        exit(1);
    }
    return outcome;
}

// ---- What a run measured, all derived from the recorded times afterwards. ----
struct Result {
    Test test;
    unsigned size, format, repetition;
    uint64_t reader_work=0;
    uint64_t samples=0;
    double asked=0, achieved=0;          // messages per second
    double capacity=0;                   // this format's, from the calibration
    double mean=0;
    uint64_t p50=0, p90=0, p99=0, p999=0, p9999=0, max=0;
    uint64_t backlog=0, full=0;
    double full_share=0;                 // of the attempts to send
    double late_mean=0, late_max=0;      // the writer's own
    double growth=0;                     // mean latency, last tenth against first
    bool reader_bound=false, writer_bound=false, saturated=false;
};

static const char* limit_of(const Result& r) {
    return r.reader_bound ? r.writer_bound ? "both" : "reader" : r.writer_bound ? "writer" : "none";
}

static uint64_t elapsed(uint64_t from, uint64_t to) {
    if (to<from) {
        fprintf(stderr,"The clocks of the two cores disagree, so one-way times cannot be measured.\n");
        exit(1);
    }
    return to-from;
}

static double per_second(uint64_t messages, uint64_t ticks, double ticks_per_ns) {
    return double(messages)*1e9*ticks_per_ns/double(std::max<uint64_t>(ticks,1));
}

// Between the first and last timed messages of a rate run.
static double achieved_rate(const Plan& plan, const Times& times) {
    const uint64_t last=plan.samples()-1;
    return per_second(plan.message_of(last)-plan.message_of(0),elapsed(times.finish[0],times.finish[last]),
                      plan.ticks_per_ns);
}

static double mean_of(const vector<double>& values, size_t first, size_t last) {
    double sum=0;
    for (size_t i=first; i<last; ++i) sum+=values[i];
    return sum/double(last-first);
}

// The mean of the last tenth less the mean of the first, of values in the order they happened.
static double growth_of(const vector<double>& values) {
    const size_t tenth=std::max<size_t>(1,values.size()/10);
    return mean_of(values,values.size()-tenth,values.size())-mean_of(values,0,tenth);
}

// Nearest rank, in hundred-thousandths, as Latencies. Sorted, so there is no upper limit.
static uint64_t percentile(const vector<double>& sorted, uint64_t rank) {
    return llround(sorted[(sorted.size()*rank+99999)/100000-1]);
}

static void summarise_latencies(vector<double> latencies, Result& result) {
    result.samples=latencies.size();
    result.mean=mean_of(latencies,0,latencies.size());
    result.growth=growth_of(latencies);
    sort(latencies.begin(),latencies.end());
    result.p50=percentile(latencies,50000);
    result.p90=percentile(latencies,90000);
    result.p99=percentile(latencies,99000);
    result.p999=percentile(latencies,99900);
    result.p9999=percentile(latencies,99990);
    result.max=llround(latencies.back());
}

// The most messages that were due and not yet read, seen as each timed one was finished. Those the
// writer could not yet send, because the queue was full, count too.
static uint64_t largest_backlog(const Plan& plan, uint64_t origin, const Stamps& finish) {
    uint64_t largest=0;
    for (uint64_t s=0; s<plan.samples(); ++s) {
        const uint64_t k=plan.message_of(s);
        const uint64_t due=std::min(plan.total(),uint64_t(double(finish[s]-origin)/plan.interval)+1);
        if (due>k+1) largest=std::max(largest,due-(k+1));
    }
    return largest;
}

// Reader-bound: the queue filled, or the wait in it kept growing. Writer-bound: the writer fell
// further behind its schedule for reasons other than a full queue.
static void find_limit(const vector<double>& in_queue, const vector<double>& late, Result& result) {
    result.reader_bound=result.full || growth_of(in_queue)>growth_ns;
    result.writer_bound=growth_of(late)>growth_ns;
    result.saturated=result.reader_bound || result.writer_bound || result.achieved<saturated_below*result.asked;
}

static void summarise_rate(const Plan& plan, const Outcome& outcome, const Times& times, Result& result) {
    vector<double> latencies, in_queue, late;
    for (uint64_t s=0; s<plan.samples(); ++s) {
        const uint64_t due=scheduled(outcome.origin,plan,plan.message_of(s));
        latencies.push_back(double(elapsed(due,times.finish[s]))/plan.ticks_per_ns);
        in_queue.push_back(double(elapsed(times.sent[s],times.finish[s]))/plan.ticks_per_ns);
        late.push_back(double(times.late[s])/plan.ticks_per_ns);
    }
    summarise_latencies(std::move(latencies),result);
    result.asked=1e9*plan.ticks_per_ns/plan.interval;
    result.achieved=achieved_rate(plan,times);
    result.backlog=largest_backlog(plan,outcome.origin,times.finish);
    result.late_mean=mean_of(late,0,late.size());
    result.late_max=*max_element(late.begin(),late.end());
    find_limit(in_queue,late,result);
}

static void summarise_one(const Plan& plan, const Times& times, Result& result) {
    vector<double> latencies;
    for (uint64_t s=0; s<plan.samples(); ++s)
        latencies.push_back(double(elapsed(times.sent[s],times.finish[s]))/plan.ticks_per_ns);
    summarise_latencies(std::move(latencies),result);
}

static Result measure(Pair& pair, const Times& times, const Plan& plan, unsigned repetition) {
    const auto outcome=run(pair,plan);
    Result result{plan.test,plan.size,plan.format,repetition};
    result.reader_work=plan.reader_work_ns;
    result.full=outcome.full;
    result.full_share=double(outcome.refused)/double(plan.messages+outcome.refused);
    if (plan.test==Test::one) summarise_one(plan,times,result);
    if (plan.test==Test::rate) summarise_rate(plan,outcome,times,result);
    if (plan.test==Test::flat)
        result.achieved=per_second(plan.messages,elapsed(times.finish[0],times.finish[1]),plan.ticks_per_ns);
    return result;
}

// ---- The three tests. ----
struct Options {
    bool check=false;
    Cores cores;
    vector<unsigned> sizes={1,2,4,8,16,32};
    vector<double> rates;                 // empty: percentages of raw's capacity at each size
    unsigned repetitions=8;
    size_t capacity=1024;
    uint64_t one=100000, rate=1000000, flat=1000000;   // measured messages in each run
    uint64_t stamp_every=31;              // rate test; a prime, so it keeps no step with the inputs
    uint64_t reader_work=0, flat_work=10;   // ns per record; flat_work is the second flat case
    bool allow_normal_memory=false;
    string csv;
    double ticks_per_ns=1;                // measured, not an option
};

static uint64_t warmup_for(size_t capacity) { return std::max<uint64_t>(min_warmup,2*capacity); }

static Plan plan_of(const Options& options, Test test, unsigned format, unsigned size) {
    Plan plan{test,format,size,warmup_for(options.capacity),
              test==Test::one ? options.one : test==Test::rate ? options.rate : options.flat};
    if (test==Test::rate) plan.stamp_every=options.stamp_every;
    plan.reader_work_ns=options.reader_work;
    plan.ticks_per_ns=options.ticks_per_ns;
    return plan;
}

// The longest of the three recorded arrays.
static uint64_t most_samples(const Options& options) {
    Plan rate=plan_of(options,Test::rate,raw_format,1);
    return std::max({options.one,rate.samples(),uint64_t(2)});
}

static size_t huge_pages_for(const Options& options) {
    const size_t queue=whole_huge_pages((options.capacity+extra_slots)*sizeof(Slot));
    const size_t stamps=whole_huge_pages(most_samples(options)*sizeof(uint64_t));
    return (queue+3*stamps)/huge_page;
}

static array<unsigned,formats.size()> shuffled_formats(mt19937& random) {
    array<unsigned,formats.size()> order;
    for (unsigned i=0; i<order.size(); ++i) order[i]=i;
    shuffle(order.begin(),order.end(),random);
    return order;
}

using Capacities=array<double,formats.size()>;

// What each format can carry through the rate test's own loops: the median of a few runs, the
// formats taken in turn.
static Capacities calibrate_formats(Pair& pair, const Times& times, const Options& options, unsigned size,
                                    mt19937& random) {
    array<vector<double>,formats.size()> runs;
    for (unsigned i=0; i<calibration_runs; ++i) {
        for (unsigned format : shuffled_formats(random)) {
            const Plan plan=plan_of(options,Test::rate,format,size);
            run(pair,plan);
            runs[format].push_back(achieved_rate(plan,times));
        }
    }
    Capacities capacities;
    for (unsigned format=0; format<formats.size(); ++format) {
        sort(runs[format].begin(),runs[format].end());
        capacities[format]=runs[format][calibration_runs/2];
        fprintf(stderr,"capacity at %u records, %s: %.0f messages/s\n",size,formats[format].name,
                capacities[format]);
    }
    return capacities;
}

// The same absolute rates for every format.
static vector<double> rates_from(const Options& options, double raw_capacity) {
    if (!options.rates.empty()) return options.rates;
    vector<double> rates;
    for (unsigned percentage : default_percentages) rates.push_back(round(raw_capacity*percentage/100));
    return rates;
}

static void run_formats(Pair& pair, const Times& times, Plan plan, unsigned repetition,
                        const Capacities& capacities, mt19937& random, vector<Result>& results) {
    for (unsigned format : shuffled_formats(random)) {
        plan.format=format;
        results.push_back(measure(pair,times,plan,repetition+1));
        if (plan.test==Test::rate) results.back().capacity=capacities[format];
    }
}

static void run_size(const Options& options, Times& times, Inputs64& input, unsigned size, mt19937& random,
                     vector<Result>& results) {
    make_inputs(input,size);
    Pair pair(options.capacity,options.cores,input,times);
    const auto capacities=calibrate_formats(pair,times,options,size,random);
    const auto rates=rates_from(options,capacities[raw_format]);
    for (unsigned repetition=0; repetition<options.repetitions; ++repetition) {
        fprintf(stderr,"%u records, repetition %u of %u\n",size,repetition+1,options.repetitions);
        run_formats(pair,times,plan_of(options,Test::one,0,size),repetition,capacities,random,results);
        for (double rate : rates) {
            Plan plan=plan_of(options,Test::rate,0,size);
            plan.interval=1e9*options.ticks_per_ns/rate;
            run_formats(pair,times,plan,repetition,capacities,random,results);
        }
        Plan flat=plan_of(options,Test::flat,0,size);
        run_formats(pair,times,flat,repetition,capacities,random,results);
        if (options.flat_work==options.reader_work) continue;
        flat.reader_work_ns=options.flat_work;
        run_formats(pair,times,flat,repetition,capacities,random,results);
    }
}

static vector<Result> run_all(const Options& options) {
    static Inputs64 input;
    Times times(most_samples(options));
    mt19937 random(order_seed);
    vector<Result> results;
    for (unsigned size : options.sizes) run_size(options,times,input,size,random,results);
    return results;
}

// ---- Output. ----
static string direction_of(Cores cores) { return to_string(cores.writer)+"to"+to_string(cores.reader); }

static bool same_case(const Result& a, const Result& b) {
    return a.test==b.test && a.size==b.size && a.reader_work==b.reader_work && llround(a.asked)==llround(b.asked);
}

static void print_heading(const Result& r) {
    if (r.test==Test::one)
        printf("\none, %u records: p50/p99 ns, one column for each repetition\n",r.size);
    else if (r.test==Test::rate)
        printf("\nrate, %u records, %.0f messages/s asked: p50/p99 ns/largest backlog; "
               "r reader-bound, w writer-bound, b both\n",r.size,r.asked);
    else printf("\nflat, %u records, reader work %llu ns/record: million messages/s (million records/s) "
                "share of attempts refused\n",r.size,(unsigned long long)r.reader_work);
}

static void print_repetition(const Result& r) {
    if (r.test==Test::one) printf("  %llu/%llu",(unsigned long long)r.p50,(unsigned long long)r.p99);
    else if (r.test==Test::rate) {
        const char* mark=r.reader_bound ? r.writer_bound ? "b" : "r" : r.writer_bound ? "w" : "";
        printf("  %llu/%llu/%llu%s",(unsigned long long)r.p50,(unsigned long long)r.p99,
               (unsigned long long)r.backlog,mark);
    } else printf("  %.2f (%.1f) %.0f%%",r.achieved/1e6,r.achieved*r.size/1e6,100*r.full_share);
}

static void print_case(const vector<Result>& results, const Result& wanted) {
    print_heading(wanted);
    for (unsigned format=0; format<formats.size(); ++format) {
        printf("  %-8s",formats[format].name);
        for (const auto& r : results)
            if (r.format==format && same_case(r,wanted)) print_repetition(r);
        printf("\n");
    }
}

static void print_summary(const vector<Result>& results) {
    for (const auto& r : results)
        if (r.repetition==1 && r.format==raw_format) print_case(results,r);
}

// Columns that a test does not have are left empty.
static void write_row(FILE* file, const Result& r, const string& direction) {
    const bool timed=r.test!=Test::flat, rate=r.test==Test::rate, sending=r.test!=Test::one;
    auto number=[&](bool present, const char* form, auto value) {
        fputc(',',file);
        if (present) fprintf(file,form,value);
    };
    fprintf(file,"%s,%s,%u,%s",name_of(r.test),direction.c_str(),r.size,formats[r.format].name);
    number(rate,"%.0f",r.asked);
    number(sending,"%.0f",r.achieved);
    number(true,"%u",r.repetition);
    number(timed,"%.1f",r.mean);
    for (uint64_t ns : {r.p50,r.p90,r.p99,r.p999,r.p9999,r.max}) number(timed,"%llu",(unsigned long long)ns);
    number(rate,"%llu",(unsigned long long)r.backlog);
    number(sending,"%llu",(unsigned long long)r.full);
    number(rate,"%d",int(r.saturated));
    number(true,"%llu",(unsigned long long)r.reader_work);
    number(timed,"%llu",(unsigned long long)r.samples);
    number(rate,"%.0f",r.capacity);
    number(sending,"%.4f",r.full_share);
    number(rate,"%.1f",r.late_mean);
    number(rate,"%.0f",r.late_max);
    number(rate,"%.1f",r.growth);
    number(rate,"%s",limit_of(r));
    fputc('\n',file);
}

static void write_csv(FILE* file, const vector<Result>& results, const string& direction) {
    fputs("test,direction,size,format,asked_rate,achieved_rate,repetition,mean,p50,p90,p99,p999,p9999,max,"
          "backlog,full_count,saturated,reader_work,samples,capacity,full_share,writer_late_mean,"
          "writer_late_max,growth,limit\n",file);
    for (const auto& r : results) write_row(file,r,direction);
}

// ---- --check: untimed, unpinned. ----
static void require(bool condition, const char* what) {
    if (condition) return;
    fprintf(stderr,"check failed: %s\n",what);
    exit(1);
}

constexpr unsigned char untouched=0xa5;

// A message's constructor writes its lines and leaves the rest of the slot alone.
static void check_lines_touched(const Inputs64& input, const Format& format, unsigned n) {
    alignas(Slot) static unsigned char storage[sizeof(Slot)];
    memset(storage,untouched,sizeof storage);
    // Without this, g++ drops the fill: stores made before an object's lifetime count as dead.
    asm volatile("" : : "r"(storage) : "memory");
    construct_at(reinterpret_cast<Slot*>(storage),format,input.fields[0],n);
    const unsigned per_line=n<pack6_first_count ? 2 : format.per_line;
    const size_t used=(n+per_line-1)/per_line*sizeof(Line);
    require(all_of(storage+used,storage+sizeof storage,[](unsigned char b) { return b==untouched; }),
            "a message touched more lines than it needs");
}

// Fill the queue with no reader, then drain it: order, the full queue and the wrap.
static void check_full_queue(Queue& queue, const Inputs64& input, const Format& format, unsigned n) {
    const size_t capacity=queue.capacity();
    auto offer=[&](uint64_t k) { return queue.try_emplace(format,input.fields[input_of(k)],n); };
    auto take=[&](uint64_t k) {
        const Slot* slot=queue.front();
        require(slot,"a message is missing");
        format.verify(slot->lines,input.messages[input_of(k)],format.pack && n>=pack6_first_count);
        require(format.read(slot->lines)==input.sums[input_of(k)],"a sum changed");
        queue.pop();
    };
    for (uint64_t k=0; k<capacity; ++k) require(offer(k),"the queue was full too soon");
    require(!offer(capacity),"a full queue took a message");
    take(0);
    require(offer(capacity),"a freed slot was refused");
    for (uint64_t k=1; k<=capacity; ++k) take(k);
    require(queue.empty(),"the queue did not drain");
}

static void check_calculations() {
    vector<double> latencies;
    for (unsigned i=0; i<1000; ++i) latencies.push_back(999-i);
    Result result{};
    summarise_latencies(latencies,result);
    require(result.p50==499 && result.p99==989 && result.max==999,"percentiles are wrong");
    require(result.growth==-900,"the growth is wrong");

    // One message due every 10 ticks; the first is read at 35, when three more are due.
    Plan plan{Test::rate,0,1,0,4};
    plan.interval=10;
    require(largest_backlog(plan,100,Stamps{135,141,142,143})==3,"the backlog is wrong");
    plan={Test::rate,0,1,10,100};
    plan.stamp_every=31;
    require(plan.first_sample()==31 && plan.samples()==3 && plan.message_of(2)==93,"the sampling is wrong");

    const vector<double> flat(100,200);
    vector<double> rising;
    for (unsigned i=0; i<100; ++i) rising.push_back(i*100);
    auto limit=[&](const vector<double>& in_queue, const vector<double>& late, uint64_t full) {
        Result r{};
        r.full=full;
        find_limit(in_queue,late,r);
        return string(limit_of(r));
    };
    require(limit(flat,flat,0)=="none" && limit(rising,flat,0)=="reader" && limit(flat,flat,1)=="reader"
            && limit(flat,rising,0)=="writer" && limit(rising,rising,0)=="both","the limit is wrong");
}

// All three tests of one format and size, every field compared.
static void check_runs(Pair& pair, const Times& times, const Options& options, unsigned format, unsigned size) {
    for (Test test : {Test::one,Test::rate,Test::flat}) {
        Plan plan=plan_of(options,test,format,size);
        plan.verify=true;
        if (test==Test::rate) plan.interval=100*options.ticks_per_ns;
        measure(pair,times,plan,1);
    }
}

// A reader much slower than the writer: the queue must fill, and the run must say so.
static void check_saturation(Pair& pair, const Times& times, const Options& options, unsigned format) {
    Plan plan=plan_of(options,Test::rate,format,8);
    plan.verify=true;
    plan.interval=100*options.ticks_per_ns;
    plan.reader_work_ns=1000;
    const auto result=measure(pair,times,plan,1);
    require(result.full && result.full_share>0 && result.backlog && result.reader_bound && result.saturated,
            "a full queue was not reported");
}

static void check() {
    normal_memory_allowed=true;
    static Inputs64 input;
    Options options;
    huge_pages_needed=huge_pages_for(options);
    check_calculations();
    options.one=200;
    options.rate=options.flat=2500;
    options.stamp_every=7;
    options.ticks_per_ns=measure_ticks_per_ns();
    for (size_t capacity : {size_t(3),size_t(1024)}) {
        options.capacity=capacity;
        huge_pages_needed=huge_pages_for(options);
        Times times(most_samples(options));
        for (unsigned size=1; size<=max_updates; ++size) {
            make_inputs(input,size);
            Pair pair(capacity,{},input,times);
            require(huge_pages_mapped==huge_pages_needed,"the count of huge pages is wrong");
            for (unsigned format=0; format<formats.size(); ++format) {
                check_lines_touched(input,formats[format],size);
                check_full_queue(pair.queue,input,formats[format],size);
                check_runs(pair,times,options,format,size);
                if (capacity==3 && size==8) check_saturation(pair,times,options,format);
            }
        }
    }
    puts("every format, size and test: fields, order, wrap-around, full queue and lines touched passed");
}

// ---- Command line. ----
[[noreturn]] static void usage(const char* program, const char* problem) {
    fprintf(stderr,"%s\n"
        "usage: %s writer_cpu reader_cpu [name=value ...]\n"
        "       %s --check\n"
        "  sizes=1,2,8       records in a message, 1 to 32 (default 1,2,4,8,16,32)\n"
        "  rates=1e6,4e6     messages per second, for every size (default: from raw's capacity)\n"
        "  reps=N            repetitions of each case (default 8)\n"
        "  capacity=N        queue slots (default 1024)\n"
        "  one=N rate=N flat=N   measured messages in each run of that test\n"
        "  stamp_every=N     the rate test times one message in N (default 31)\n"
        "  reader_work=NS    busy time the reader adds for each record (default 0)\n"
        "  flat_work=NS      the reader work of the second flat case (default 10)\n"
        "  allow_normal_memory=1   run without huge pages or locked memory\n"
        "  csv=FILE          default queue-<writer>to<reader>.csv\n",problem,program,program);
    exit(2);
}

static bool parse_number(const string& text, double least, double most, double& value) {
    char* end=nullptr;
    value=strtod(text.c_str(),&end);
    return !text.empty() && !*end && value>=least && value<=most;
}

static bool parse_count(const string& text, uint64_t least, uint64_t most, uint64_t& count) {
    const auto parsed=from_chars(text.data(),text.data()+text.size(),count);
    return parsed.ec==errc{} && parsed.ptr==text.data()+text.size() && count>=least && count<=most;
}

static vector<string> split_list(const string& text) {
    vector<string> parts;
    size_t from=0;
    for (size_t at; (at=text.find(',',from))!=string::npos; from=at+1) parts.push_back(text.substr(from,at-from));
    parts.push_back(text.substr(from));
    return parts;
}

static bool parse_sizes(const string& text, vector<unsigned>& sizes) {
    sizes.clear();
    for (const auto& part : split_list(text)) {
        uint64_t size;
        if (!parse_count(part,1,max_updates,size)) return false;
        sizes.push_back(size);
    }
    return true;
}

static bool parse_rates(const string& text, vector<double>& rates) {
    rates.clear();
    for (const auto& part : split_list(text)) {
        double rate;
        if (!parse_number(part,1,1e9,rate)) return false;
        rates.push_back(rate);
    }
    return true;
}

static bool parse_option(Options& options, const string& name, const string& value) {
    constexpr uint64_t most_messages=100'000'000;
    uint64_t count=0;
    if (name=="sizes") return parse_sizes(value,options.sizes);
    if (name=="rates") return parse_rates(value,options.rates);
    if (name=="csv") {
        options.csv=value;
        return !value.empty();
    }
    if (name=="reps") {
        if (!parse_count(value,1,1000,count)) return false;
        options.repetitions=count;
        return true;
    }
    if (name=="capacity") {
        if (!parse_count(value,1,1<<20,count)) return false;
        options.capacity=count;
        return true;
    }
    if (name=="one") return parse_count(value,2,most_messages,options.one);
    if (name=="rate") return parse_count(value,2,most_messages,options.rate);
    if (name=="flat") return parse_count(value,2,most_messages,options.flat);
    if (name=="stamp_every") return parse_count(value,1,10000,options.stamp_every);
    if (name=="reader_work") return parse_count(value,0,1'000'000,options.reader_work);
    if (name=="flat_work") return parse_count(value,0,1'000'000,options.flat_work);
    if (name=="allow_normal_memory") {
        options.allow_normal_memory=value=="1";
        return value=="0" || value=="1";
    }
    return false;
}

static Options parse_options(int argc, char** argv) {
    Options options;
    const char* program=argv[0];
    if (argc>1 && !strcmp(argv[1],"--check")) {
        if (argc>2) usage(program,"--check takes nothing else.");
        options.check=true;
        return options;
    }
    if (argc<3) usage(program,"Give the writer's and the reader's CPU numbers.");
    options.cores={core(argv[1]),core(argv[2])};
    if (options.cores.writer==options.cores.reader) usage(program,"The two CPUs must differ.");
    for (int i=3; i<argc; ++i) {
        const string argument=argv[i];
        const size_t equals=argument.find('=');
        if (equals==string::npos
            || !parse_option(options,argument.substr(0,equals),argument.substr(equals+1)))
            usage(program,("Unknown option or bad value: "+argument).c_str());
    }
    if (options.rate<20*options.stamp_every) usage(program,"rate must be at least 20 times stamp_every.");
    if (options.csv.empty()) options.csv="queue-"+direction_of(options.cores)+".csv";
    return options;
}

static FILE* open_for_writing(const string& path) {
    FILE* file=fopen(path.c_str(),"w");
    if (!file) { perror(path.c_str()); exit(1); }
    return file;
}

int main(int argc, char** argv) {
    auto options=parse_options(argc,argv);
    if (!has_invariant_tsc()) {
        fputs("This processor's time-stamp counter does not run at a fixed rate.\n",stderr);
        return 1;
    }
    if (options.check) {
        check();
        return 0;
    }
    FILE* csv=open_for_writing(options.csv);
    // The writer first, so that the memory is touched from its core.
    pin(options.cores.writer);
    normal_memory_allowed=options.allow_normal_memory;
    huge_pages_needed=huge_pages_for(options);
    lock_all_memory();
    options.ticks_per_ns=measure_ticks_per_ns();
    const auto results=run_all(options);
    print_summary(results);
    write_csv(csv,results,direction_of(options.cores));
    if (fclose(csv)) { perror(options.csv.c_str()); return 1; }
}
