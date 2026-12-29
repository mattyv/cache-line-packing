#include "linepack.h"

// Pre-parsed fields, deliberately ordered differently from the raw and packed layouts.
// The unnamed namespace gives the record, and so both codecs, internal linkage, like every function
// here. Clang inlines the codec differently without it, which would change what is timed.
namespace {
struct Fields {
    uint64_t ts, id, val;
    uint32_t qty;
    uint8_t kind, side;
};
LINEPACK_MEMBERS(Fields,ts,id,val,qty,kind,side)
}
using Source = array<Fields,max_updates>;
struct RawLine { Update pair[2]; };
static_assert(sizeof(RawLine)==sizeof(Line));
// Four updates to a line.
using Pack4 = linepack::codec<Fields,
    linepack::delta<uint16_t>,linepack::delta<int16_t>,uint32_t,uint16_t,uint8_t,uint8_t>;
static_assert(Pack4::per_line==4);

// Six to a line, an example of a tight schema for the same record: one timestamp per line, an id near the
// line's first (16 bits, widened to what fits at the usual 6 updates), a value within a signed
// byte of the first, and narrow quantity, kind and side.
using Pack6 = linepack::tuned<6,Fields,
    linepack::same<>,linepack::delta<linepack::rest<int16_t>>,linepack::delta<linepack::sbits<8>,uint32_t>,uint16_t,linepack::bits<7>,linepack::upto<1>>;
constexpr unsigned id_column=1;
static_assert(Pack6::per_line==6 && Pack6::report::width_bits[id_column]==24);
// The in-band tag sits where a raw message keeps its count, in a slot each codec leaves zero.
static_assert(Pack4::zero_slot.bit==0 && Pack4::zero_slot.width>=16);
static_assert(Pack6::zero_slot.bit==0 && Pack6::zero_slot.width>=16);
// The smallest message Pack6 packs into fewer lines than raw.
constexpr unsigned pack6_first_count=[] {
    unsigned n=1;
    while (n<=max_updates && !Pack6::saves_line(n)) ++n;
    return n;
}();
static_assert([] {
    for (unsigned n=1; n<=max_updates; ++n)
        if (Pack6::saves_line(n)!=(n>=pack6_first_count)) return false;
    return true;
}());

static Source parsed(const Message& msg) {
    Source fields{};
    for (unsigned i=0; i<msg[0].count; ++i) {
        const auto& m=msg[i];
        fields[i]={m.ts,m.id,m.val,m.qty,m.kind,m.side};
    }
    return fields;
}

// What a benchmark case feeds the sender. stamped is sample() as it is, one timestamp per update.
// The others hold one timestamp per message, as the Pack6 schema claims. The failing ones also
// make one update too big for either packed format: fail_first the second, the earliest where a
// delta can fail, fail_last the last, and fail_some the second in 8 of every 64 seeds only.
enum class Inputs { stamped, one_ts, fail_first, fail_last, fail_some };
constexpr uint64_t id_jump=1<<24;
constexpr uint32_t wide_qty=1<<16;
static_assert(id_jump>=1ULL<<(Pack6::report::width_bits[id_column]-1) && id_jump>INT16_MAX);
static_assert(wide_qty>UINT16_MAX);

// The first update of a line is its base, so no id of its own can be too far away.
static bool starts_a_line(unsigned i) {
    return i%Pack4::per_line==0 || i%Pack6::per_line==0;
}

// Irregularly spaced, so that a failure is occasional and hard to predict. Seeds count from 1.
constexpr unsigned failure_period=64;
constexpr array<unsigned,8> occasional_failures={2,11,17,28,39,42,53,62};

static bool fails_occasionally(unsigned seed) {
    return find(occasional_failures.begin(),occasional_failures.end(),(seed-1)%failure_period)
        !=occasional_failures.end();
}

static bool spoils_second(Inputs inputs, unsigned seed) {
    return inputs==Inputs::fail_first || (inputs==Inputs::fail_some && fails_occasionally(seed));
}

static Message make_input(Inputs inputs, unsigned n, unsigned seed) {
    auto m=sample(n,seed);
    if (inputs==Inputs::stamped) return m;
    for (unsigned i=1; i<n; ++i) m[i].ts=m[0].ts;
    if (n>1 && spoils_second(inputs,seed)) m[1].id+=id_jump;
    if (n>1 && inputs==Inputs::fail_last) {
        // Where the last update is a base in either format, its quantity overflows instead.
        if (starts_a_line(n-1)) m[n-1].qty=wide_qty;
        else m[n-1].id+=id_jump;
    }
    return m;
}

// Whether a packing sender should end up with a packed message.
static bool packs(Inputs inputs, unsigned n, unsigned seed) {
    return n>2 && !spoils_second(inputs,seed) && inputs!=Inputs::fail_last;
}

// Fixed mailboxes always start at zero. Only the ring can wrap.
static auto& line_at(auto& buf, uint64_t index) {
    return buf[buf.size()==capacity ? index%capacity : index];
}

// Mailbox and ring framing. Only this layer reads and writes the in-band tag.
static uint16_t read_tag(const auto& buf, uint64_t pos) {
    uint16_t tag;
    memcpy(&tag,line_at(buf,pos).bytes,sizeof tag);
    return tag;
}

static void write_tag(unsigned char* line, unsigned n) {
    const uint16_t tag=flag|n;
    memcpy(line,&tag,sizeof tag);
}

static unsigned tagged_count(uint16_t tag) {
    const unsigned n=tag & ~flag;
    if (!n || n>max_updates) abort();
    return n;
}

// Start the destination object's lifetime in the reserved storage.
// Nothing is published until either the packed write or the full fallback finishes.
[[gnu::always_inline]] static inline unsigned write_raw_lines(auto& buf, uint64_t pos, const Source& fields,
                                                             unsigned n) {
    for (unsigned i=0; i<n; i+=2) {
        auto* block=::new (line_at(buf,pos+i/2).bytes) RawLine;
        for (unsigned j=0; j<2 && i+j<n; ++j) {
            const auto& m=fields[i+j];
            block->pair[j]={uint16_t(i+j ? 0 : n),m.kind,m.side,m.qty,m.ts,m.id,m.val};
        }
    }
    return (n+1)/2;
}

[[gnu::always_inline]] static inline void read_raw_lines(const auto& buf, uint64_t pos, unsigned n,
                                                        auto& consume) {
    for (unsigned i=0; i<n; i+=2) {
        const auto* block=launder(reinterpret_cast<const RawLine*>(line_at(buf,pos+i/2).bytes));
        for (unsigned j=0; j<2 && i+j<n; ++j) {
            const auto& m=block->pair[j];
            consume(m.ts,m.id,m.val,m.qty,m.kind,m.side);
        }
    }
}

// Four to a line: the codec's lines, the tag and the raw fallback. False means an update does not
// fit, and the caller rewrites the whole message raw.
[[gnu::always_inline]] static inline bool pack4_lines(auto& buf, uint64_t pos, const Source& fields, unsigned n) {
    for (unsigned i=0; i<n; i+=4) {
        auto& line=line_at(buf,pos+i/4);
        const auto count=min<size_t>(n-i,Pack4::per_line);
        if (!Pack4::pack_line(line.bytes,{fields.data()+i,count})) return false;
        // The first timestamp delta is implicitly zero. Reuse it for the tag.
        if (!i) write_tag(line.bytes,n);
    }
    return true;
}

[[gnu::noinline]] static unsigned construct_pack4(auto& buf, uint64_t pos, const Source& fields,
                                                  unsigned n, bool pack) {
    if (pack && n>2 && pack4_lines(buf,pos,fields,n)) return (n+3)/4;
    return write_raw_lines(buf,pos,fields,n);
}

template<class Sink>
static unsigned visit_pack4(const auto& buf, uint64_t pos, Sink consume) {
    const auto tag=read_tag(buf,pos);
    const unsigned n=tagged_count(tag);
    if (!(tag & flag)) {
        read_raw_lines(buf,pos,n,consume);
        return (n+1)/2;
    }
    for (unsigned i=0; i<n; i+=4) {
        const auto& line=line_at(buf,pos+i/4);
        const auto count=min<size_t>(n-i,Pack4::per_line);
        // Cannot be refused: i<n, so count is from 1 to per_line. Testing it would change the timed code.
        (void)Pack4::visit_line(line.bytes,count,[&](const Fields& f) {
            consume(f.ts,f.id,f.val,f.qty,f.kind,f.side);
        });
    }
    return (n+3)/4;
}

// Require actual register values without adding a checksum or stores.
constexpr auto require_registers=[](uint64_t ts,uint64_t id,uint64_t val,uint32_t qty,uint8_t kind,uint8_t side) {
    asm volatile("" : : "r"(ts),"r"(id),"r"(val),"r"(qty),"r"(kind),"r"(side));
};

[[gnu::noinline]] static unsigned read_pack4(const auto& buf, uint64_t pos) {
    return visit_pack4(buf,pos,require_registers);
}

// Six to a line: the same tag and the same raw fallback.
static bool pack6_lines(auto& buf, uint64_t pos, const Source& fields, unsigned n) {
    for (unsigned i=0; i<n; i+=Pack6::per_line, ++pos) {
        auto& line=line_at(buf,pos);
        const auto count=min<size_t>(n-i,Pack6::per_line);
        if (!Pack6::pack_line(line.bytes,{fields.data()+i,count})) return false;
        if (!i) write_tag(line.bytes,n);
    }
    return true;
}

[[gnu::noinline]] static unsigned construct_pack6(auto& buf, uint64_t pos, const Source& fields, unsigned n) {
    if (n>=pack6_first_count && pack6_lines(buf,pos,fields,n)) return Pack6::packed_lines(n);
    return write_raw_lines(buf,pos,fields,n);
}

template<class Sink>
static unsigned visit_pack6(const auto& buf, uint64_t pos, Sink consume) {
    const auto tag=read_tag(buf,pos);
    const unsigned n=tagged_count(tag);
    if (!(tag & flag)) {
        read_raw_lines(buf,pos,n,consume);
        return (n+1)/2;
    }
    for (unsigned i=0; i<n; i+=Pack6::per_line, ++pos) {
        const auto count=min<size_t>(n-i,Pack6::per_line);
        // Cannot be refused, as in visit_pack4.
        (void)Pack6::visit_line(line_at(buf,pos).bytes,count,[&](const Fields& f) {
            consume(f.ts,f.id,f.val,f.qty,f.kind,f.side);
        });
    }
    return Pack6::packed_lines(n);
}

[[gnu::noinline]] static unsigned read_pack6(const auto& buf, uint64_t pos) {
    return visit_pack6(buf,pos,require_registers);
}

// visit hands every field of the message at pos to the sink it is given.
static void verify_fields(const auto& buf, uint64_t pos, const Message& expected, bool packed, auto visit) {
    unsigned i=0;
    assert(read_tag(buf,pos)==(expected[0].count | (packed ? flag : 0)));
    visit([&](uint64_t ts,uint64_t id,uint64_t val,uint32_t qty,uint8_t kind,uint8_t side) {
        assert(i<expected[0].count);
        Update actual{uint16_t(i ? 0 : expected[0].count),kind,side,qty,ts,id,val};
        assert(actual==expected[i]);
        ++i;
    });
    assert(i==expected[0].count);
}

static void verify_pack4(const auto& buf, uint64_t pos, const Message& expected, bool packed) {
    verify_fields(buf,pos,expected,packed,[&](auto sink) { visit_pack4(buf,pos,sink); });
}

static void verify_pack6(const auto& buf, uint64_t pos, const Message& expected, bool packed) {
    verify_fields(buf,pos,expected,packed,[&](auto sink) { visit_pack6(buf,pos,sink); });
}

constexpr unsigned transport_sizes[]={3,4,6,7};
template<size_t N=7>
static array<Line,N> pre_encoded(unsigned seed) {
    array<Line,N> p;
    for (unsigned i=0; i<p.size(); ++i)
        for (unsigned j=0; j<64; ++j)
            p[i].bytes[j]=uint8_t((seed>>(8*(j%4)))+i*97+j);
    return p;
}

[[gnu::noinline]] static unsigned publish_bytes(auto& buf, uint64_t pos, const auto& p, unsigned lines) {
    for (unsigned i=0; i<lines; ++i) line_at(buf,pos+i)=p[i];
    return lines;
}

[[gnu::noinline]] static unsigned read_bytes(const auto& buf, uint64_t pos, unsigned lines) {
    for (unsigned i=0; i<lines; ++i) {
        const auto* b=reinterpret_cast<const __m128i*>(line_at(buf,pos+i).bytes);
        asm volatile("" : : "x"(_mm_load_si128(b)), "x"(_mm_load_si128(b+1)),
                            "x"(_mm_load_si128(b+2)), "x"(_mm_load_si128(b+3)));
    }
    return lines;
}

template<size_t N=7>
static void verify_bytes(const auto& buf, uint64_t pos, unsigned lines, unsigned seed) {
    auto p=pre_encoded<N>(seed);
    for (unsigned i=0; i<lines; ++i)
        assert(memcmp(line_at(buf,pos+i).bytes,p[i].bytes,64)==0);
}
