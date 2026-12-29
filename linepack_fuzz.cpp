// Fuzz test for linepack.h. One input picks a schema, a message and a few values that break it;
// the codec's answers are compared with a model written from docs/, not from the header.
//
//   Fixed inputs (every build, g++ or clang):
//     cmake -B build && cmake --build build --target linepack_fuzz_check
//     ctest --test-dir build -R linepack_fuzz
//   libFuzzer with ASan and UBSan (clang):
//     cmake -B fuzz -DCMAKE_CXX_COMPILER=clang++ -DLINEPACK_FUZZ=ON
//     cmake --build fuzz --target linepack_fuzz && fuzz/linepack_fuzz -max_len=2048 corpus
//
// Only bytes the codec wrote are ever decoded: docs/index.md requires trusted data.
#include "linepack.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <random>
#include <vector>

#define CHECK(condition) ((condition) ? void() : fail(#condition,__LINE__))

namespace {

const char* schema_name="";
[[noreturn]] void fail(const char* condition, int line) {
    std::fprintf(stderr,"linepack_fuzz.cpp:%d: schema %s: check failed: %s\n",line,schema_name,condition);
    std::abort();
}

// ---- Model: what docs/ says about each column, in plain 128-bit arithmetic. ----
using num=__int128;
constexpr std::size_t line_bytes=64;

constexpr num power(unsigned bits) { return num(1)<<bits; }

template<class F> struct integer_of { using type=F; };
template<class F> requires std::is_enum_v<F> struct integer_of<F> { using type=std::underlying_type_t<F>; };
template<class F> constexpr bool is_number=std::is_integral_v<F> || std::is_enum_v<F>;

struct range {
    num low, high;
    constexpr bool holds(num v) const { return v>=low && v<=high; }
};
template<class F> constexpr range type_range() {
    using V=typename integer_of<F>::type;
    if constexpr (std::is_same_v<V,bool>) return {0,1};
    else if constexpr (std::is_signed_v<V>) return {-power(8*sizeof(V)-1),power(8*sizeof(V)-1)-1};
    else return {0,power(8*sizeof(V))-1};
}

enum class kind { any, bounded, shared, relative };
struct rule {
    kind how;
    unsigned bits;             // stored per record
    range claim{};             // of the value, or for a delta of its distance from the line's first
    unsigned line_bytes_used=0;   // bytes of the value stored once per line
    range first{};             // what that stored value can hold
    bool byte_copied=false;
};
template<class F> constexpr rule own() {
    return {.how=kind::any,.bits=8*sizeof(F),.byte_copied=!is_number<F>};
}
constexpr rule bits(unsigned n) { return {kind::bounded,n,{0,power(n)-1}}; }
constexpr rule sbits(unsigned n) { return {kind::bounded,n,{-power(n-1),power(n-1)-1}}; }
template<class V> constexpr rule as_type() {   // a narrower integer type named as the column
    return std::is_signed_v<V> ? sbits(8*sizeof(V)) : bits(8*sizeof(V));
}
constexpr rule upto(num max) {
    unsigned n=0;
    while (power(n)<=max) ++n;
    return {kind::bounded,n,{0,max}};
}
template<class Base> constexpr rule same() {
    return {.how=kind::shared,.bits=0,.line_bytes_used=sizeof(Base),.first=type_range<Base>()};
}
template<class Base> constexpr rule delta(rule wire) {
    return {kind::relative,wire.bits,wire.claim,sizeof(Base),type_range<Base>()};
}

// value - first in the member's width, read as signed when the column's range goes below zero.
constexpr num distance(num value, num first, unsigned width, bool is_signed) {
    num d=(value-first)%power(width);
    if (d<0) d+=power(width);
    if (is_signed && d>=power(width-1)) d-=power(width);
    return d;
}
constexpr bool keeps(const rule& r, num value, num first, unsigned width) {
    switch (r.how) {
        case kind::any: return true;
        case kind::bounded: return r.claim.holds(value);
        case kind::shared: return value==first && r.first.holds(first);
        case kind::relative: return r.first.holds(first) && r.claim.holds(distance(value,first,width,r.claim.low<0));
    }
    return false;
}

struct shape {
    std::size_t record_bits, stride, line_value_bytes, per_line;
};
template<std::size_t N> constexpr shape shape_of(const std::array<rule,N>& rules) {
    std::size_t end=0, line_values=0;
    for (const auto& r : rules) {
        if (r.byte_copied || end%8+r.bits>64) end=(end+7)/8*8;
        end+=r.bits;
        line_values+=r.line_bytes_used;
    }
    const std::size_t stride=(end+7)/8;
    return {end,stride,line_values,(line_bytes-line_values)/stride};
}
constexpr std::size_t lines_for(std::size_t bytes_or_records, std::size_t per_line) {
    return (bytes_or_records+per_line-1)/per_line;
}

// ---- Members: the only code that turns a record's fields into numbers or bytes. ----
template<class T> constexpr std::size_t member_count=
    std::tuple_size_v<decltype(linepack_members(std::declval<T&>()))>;

template<class T, class Use> void for_each_member(T& record, Use&& use) {
    auto row=linepack_members(record);
    [&]<std::size_t... I>(std::index_sequence<I...>) { (use(I,std::get<I>(row)),...); }
        (std::make_index_sequence<std::tuple_size_v<decltype(row)>>{});
}
struct member_view {
    num value=0;        // 0 for a member that is not a number
    unsigned width=0;
};
template<class T> using record_view=std::array<member_view,member_count<T>>;
template<class T> record_view<T> view(const T& record) {
    record_view<T> result;
    for_each_member(record,[&](std::size_t i, const auto& m) {
        using F=std::remove_cvref_t<decltype(m)>;
        result[i].width=8*sizeof(F);
        if constexpr (is_number<F>) result[i].value=num(static_cast<typename integer_of<F>::type>(m));
    });
    return result;
}
template<class T> bool same_members(const T& a, const T& b) {
    bool equal=true;
    auto other=linepack_members(b);
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        auto mine=linepack_members(a);
        ((equal=equal && !std::memcmp(&std::get<I>(mine),&std::get<I>(other),sizeof std::get<I>(mine))),...);
    }(std::make_index_sequence<member_count<T>>{});
    return equal;
}

// ---- Input: the only code that reads the fuzzer's bytes. ----
class input {
public:
    input(const std::uint8_t* data, std::size_t size) : at(data), end(data+size) {}
    unsigned byte() { return at==end ? 0 : *at++; }
    std::uint64_t word() {
        std::uint64_t v=0;
        for (int i=0; i<8; ++i) v=v<<8|byte();
        return v;
    }
    std::size_t below(std::size_t n) {
        const std::size_t high=byte(), low=byte();
        return (high<<8|low)%n;
    }
    // A value in r, most often at or beside one of its ends.
    num within(range r) {
        const unsigned how=byte();
        const num step=how>>3;
        num v;
        switch (how&7) {
            case 0: v=r.low+step; break;
            case 1: v=r.high-step; break;
            case 2: v=step; break;
            case 3: v=-step; break;
            case 4: v=r.low+num(word())%(r.high-r.low+1); break;
            case 5: v=r.low; break;
            case 6: v=r.high; break;
            default: v=(r.low+r.high)/2+step; break;
        }
        return v<r.low ? r.low : v>r.high ? r.high : v;
    }
private:
    const std::uint8_t* at;
    const std::uint8_t* end;
};

// Writes a number into a member, truncated to its type, or fills any other member with bytes.
template<class F> void assign(F& member, num value, input& in) {
    if constexpr (std::is_same_v<F,bool>) member=(value&1)!=0;
    else if constexpr (is_number<F>)
        member=static_cast<F>(static_cast<typename integer_of<F>::type>(static_cast<std::uint64_t>(value)));
    else {
        std::array<unsigned char,sizeof(F)> bytes;
        for (auto& b : bytes) b=static_cast<unsigned char>(in.byte()^static_cast<unsigned>(value));
        std::memcpy(&member,bytes.data(),sizeof(F));
    }
}

// ---- Storage: the only code that allocates buffers or looks outside them. ----
// A 64-byte aligned buffer, filled with a known byte, with guard bytes on both sides.
class guarded {
public:
    static constexpr unsigned char fill=0xA5;
    explicit guarded(std::size_t size, std::size_t offset=0) : size_(size), lead(line_bytes+offset),
        total(lead+size+line_bytes),
        all(static_cast<unsigned char*>(::operator new(total,std::align_val_t{line_bytes}))) {
        std::memset(all,fill,total);
    }
    ~guarded() { ::operator delete(all,std::align_val_t{line_bytes}); }
    guarded(const guarded&)=delete;
    std::span<unsigned char> bytes() { return {all+lead,size_}; }
    bool untouched_from(std::size_t from) const { return filled(0,lead) && filled(lead+from,total); }
    bool untouched(std::size_t from, std::size_t to) const { return filled(lead+from,lead+to); }
private:
    bool filled(std::size_t from, std::size_t to) const {
        for (std::size_t i=from; i<to; ++i) if (all[i]!=fill) return false;
        return true;
    }
    std::size_t size_, lead, total;
    unsigned char* all;
};
// An exactly sized heap copy, so that AddressSanitizer sees any read past the end.
class exact_copy {
public:
    exact_copy(std::span<const unsigned char> from, std::size_t offset)
        : data(new unsigned char[offset+from.size()]), bytes(data.get()+offset,from.size()) {
        if (!from.empty()) std::memcpy(data.get()+offset,from.data(),from.size());
    }
    std::unique_ptr<unsigned char[]> data;
    std::span<const unsigned char> bytes;
};
bool all_zero(std::span<const unsigned char> bytes) {
    for (auto b : bytes) if (b) return false;
    return true;
}
bool bit_is_set(std::span<const unsigned char> bytes, std::size_t bit) { return bytes[bit/8]>>(bit%8)&1; }
bool same_bytes(std::span<const unsigned char> a, const void* b) {
    return a.empty() || !std::memcmp(a.data(),b,a.size());
}

// ---- Cases: a message that keeps every claim, then a few values pushed to or past a limit. ----
template<class S> struct bench {
    using T=typename S::record;
    using C=typename S::codec;
    static constexpr auto& rules=S::rules;
    static constexpr std::size_t columns=member_count<T>;
    static_assert(rules.size()==columns);
    static constexpr shape expected=shape_of(rules);
    static constexpr std::size_t per_line=expected.per_line;
    static constexpr std::size_t most_records=std::max<std::size_t>(3*per_line+2,70);
    static inline std::size_t sent_packed=0, sent_unfit=0;   // so a rotten generator is noticed

    template<class F> static num conforming(input& in, const rule& r, num first, bool starts_line) {
        const range type=type_range<F>();
        const auto clip=[&](range c) { return range{std::max(c.low,type.low),std::min(c.high,type.high)}; };
        switch (r.how) {
            case kind::any: return in.within(type);
            case kind::bounded: return in.within(clip(r.claim));
            case kind::shared: return starts_line ? in.within(clip(r.first)) : first;
            case kind::relative: return starts_line ? in.within(clip(r.first)) : first+in.within(r.claim);
        }
        return 0;
    }

    // A value at, just inside or just outside one of the column's limits.
    template<class F> static num edge(input& in, const rule& r, num first) {
        const range type=type_range<F>();
        const num side=num(in.byte()%3)-1;   // -1, 0 or +1
        switch (in.byte()%9) {
            case 0: return r.claim.low+side;
            case 1: return r.claim.high+side;
            case 2: return first+r.claim.low+side;
            case 3: return first+r.claim.high+side;
            case 4: return r.first.low+side;
            case 5: return r.first.high+side;
            case 6: return (side<0 ? type.low : type.high)+side;   // wraps to the other end
            case 7: return first+power(8*sizeof(F)-1)+side;
            default: return num(in.word());
        }
    }

    static void fill_conforming(input& in, std::vector<T>& records) {
        for (std::size_t j=0; j<records.size(); ++j) {
            const bool starts_line=j%per_line==0;
            const auto first=view(records[j-j%per_line]);
            for_each_member(records[j],[&](std::size_t i, auto& member) {
                using F=std::remove_cvref_t<decltype(member)>;
                num v=0;
                if constexpr (is_number<F>) v=conforming<F>(in,rules[i],first[i].value,starts_line);
                assign(member,v,in);
            });
        }
    }

    static void disturb(input& in, std::vector<T>& records) {
        for (unsigned left=in.byte()%4; left && !records.empty(); --left) {
            const std::size_t j=in.below(records.size());
            const std::size_t column=in.byte()%columns;
            const auto first=view(records[j-j%per_line]);
            for_each_member(records[j],[&](std::size_t i, auto& member) {
                using F=std::remove_cvref_t<decltype(member)>;
                if constexpr (is_number<F>)
                    if (i==column) assign(member,edge<F>(in,rules[i],first[i].value),in);
            });
        }
    }

    static std::vector<T> draw_records(input& in) {
        const std::size_t size=in.below(most_records+1);
        std::vector<T> records(size);
        // Padding gets a value too: a raw message must copy it.
        if (size) std::memset(static_cast<void*>(records.data()),0x3C,size*sizeof(T));
        // Members start at zero, because the generator reads a line's first record before writing it.
        for (T& record : records)
            for_each_member(record,[](std::size_t, auto& member) { std::memset(&member,0,sizeof member); });
        fill_conforming(in,records);
        disturb(in,records);
        return records;
    }

    static linepack::pack_counts draw_pack_counts(input& in, std::size_t count) {
        switch (in.byte()%8) {
            case 0: return {0};
            case 1: return {~(std::uint64_t{1}<<((std::max<std::size_t>(count,1)-1)%64))};
            case 2: return {in.word()};
            default: return {};
        }
    }
    static bool model_allows(linepack::pack_counts table, std::size_t count) {
        return count && (table.bits>>(count>64 ? 63 : count-1)&1);
    }

    // ---- Model verdicts on whole lines and messages. ----
    // The column that the first failing record fails in, or columns when the line packs.
    static std::size_t first_unfit(std::span<const T> line) {
        const auto first=view(line.front());
        for (const T& record : line) {
            const auto row=view(record);
            for (std::size_t i=0; i<columns; ++i)
                if (!keeps(rules[i],row[i].value,first[i].value,row[i].width)) return i;
        }
        return columns;
    }
    static std::span<const T> line_of(std::span<const T> records, std::size_t line) {
        const auto rest=records.subspan(line*per_line);
        return rest.first(std::min(per_line,rest.size()));
    }
    static bool every_line_fits(std::span<const T> records) {
        for (std::size_t n=0; n<lines_for(records.size(),per_line); ++n)
            if (first_unfit(line_of(records,n))!=columns) return false;
        return true;
    }
    static bool saves(std::size_t count) {
        return lines_for(count,per_line)<lines_for(count*sizeof(T),line_bytes);
    }

    // ---- Checks. ----
    static void check_layout(std::size_t count) {
        CHECK(C::line_size==line_bytes);
        CHECK(C::report::stride==expected.stride);
        CHECK(C::per_line==per_line);
        for (std::size_t i=0; i<columns; ++i) CHECK(C::report::width_bits[i]==rules[i].bits);
        CHECK(C::packed_lines(count)==lines_for(count,per_line));
        if (count) CHECK(C::saves_line(count)==saves(count));
        const std::size_t share=count && count<=line_bytes-expected.line_value_bytes
            ? 8*((line_bytes-expected.line_value_bytes)/count) : 0;
        CHECK(C::report::bits_to_lose(count)
              ==(count && expected.record_bits>share ? expected.record_bits-share : 0));
    }

    static void check_decode(linepack::message m, std::span<const T> src) {
        std::vector<T> out(src.size()+1);
        std::memset(static_cast<void*>(out.data()),0x5A,out.size()*sizeof(T));
        const std::vector<T> before=out;
        CHECK(!C::decode(m,{out.data(),src.size()-1}));
        CHECK(!std::memcmp(out.data(),before.data(),out.size()*sizeof(T)));
        CHECK(C::decode(m,out));
        CHECK(!std::memcmp(&out.back(),&before.back(),sizeof(T)));
        for (std::size_t i=0; i<src.size(); ++i) CHECK(same_members(out[i],src[i]));
        std::size_t seen=0;
        CHECK(C::visit(m,[&](const T& record) {
            CHECK(seen<src.size() && same_members(record,src[seen]));
            ++seen;
        }));
        CHECK(seen==src.size());
    }

    static void check_refused(linepack::message m) {
        std::vector<T> out(most_records+1);
        CHECK(!C::decode(m,out));
        CHECK(!C::visit(m,[](const T&) { CHECK(!"the sink ran for a refused message"); }));
    }
    static void check_refusals(input& in, linepack::message m) {
        const auto bytes=m.bytes;
        check_refused({bytes.first(bytes.size()-1),m.count,m.packed});
        check_refused({bytes,0,m.packed});
        check_refused({bytes,SIZE_MAX-in.byte(),m.packed});
        check_refused({bytes,SIZE_MAX/sizeof(T)-in.byte(),m.packed});
        // The other form is refused unless its size also matches.
        const bool other_fits=m.packed ? bytes.size()==m.count*sizeof(T)
            : saves(m.count) && bytes.size()==lines_for(m.count,per_line)*line_bytes;
        if (!other_fits) check_refused({bytes,m.count,!m.packed});
        if (m.packed && !saves(1)) check_refused({bytes.first(line_bytes),1,true});
    }

    // Unused bytes are zero, and so is the first delta field of each line's first record.
    static void check_packed_bytes(std::span<const unsigned char> bytes, std::size_t count) {
        const std::size_t values_at=line_bytes-expected.line_value_bytes;
        for (std::size_t n=0; n*per_line<count; ++n) {
            const auto line=bytes.subspan(n*line_bytes,line_bytes);
            const std::size_t used=std::min(per_line,count-n*per_line)*expected.stride;
            CHECK(all_zero(line.subspan(used,values_at-used)));
            for (std::size_t b=0; b<C::zero_slot.width; ++b) CHECK(!bit_is_set(line,C::zero_slot.bit+b));
        }
    }

    static void check_encode(input& in, std::span<const T> src) {
        const auto pays=draw_pack_counts(in,src.size());
        const std::size_t raw=src.size()*sizeof(T);
        const bool too_small=src.empty() || in.byte()%16==0;
        const std::size_t room=too_small ? (raw ? raw-1-in.below(std::min<std::size_t>(raw,200)) : in.byte())
                                         : raw+in.byte()%3*in.byte();
        guarded storage(room);
        const linepack::message m=C::encode(storage.bytes(),src,pays);
        if (too_small) {
            CHECK(!m && !m.count && !m.packed && m.bytes.empty());
            CHECK(storage.untouched_from(0));
            return;
        }
        const bool tried=saves(src.size()) && model_allows(pays,src.size());
        const bool packed=tried && every_line_fits(src);
        sent_packed+=packed;
        sent_unfit+=tried && !packed;
        CHECK(m && m.count==src.size());
        CHECK(m.packed==packed);
        CHECK(m.bytes.data()==storage.bytes().data());
        CHECK(m.bytes.size()==(packed ? lines_for(src.size(),per_line)*line_bytes : raw));
        CHECK(storage.untouched_from(tried && !packed ? raw : m.bytes.size()));
        if (packed) check_packed_bytes(m.bytes,src.size());
        else CHECK(same_bytes(m.bytes,src.data()));

        const exact_copy received(m.bytes,in.byte()%8);
        const linepack::message copy{received.bytes,m.count,m.packed};
        check_decode(copy,src);
        check_refusals(in,copy);
    }

    static void check_line(input& in, std::span<const T> records) {
        const std::size_t offset=in.byte()%4 ? 0 : in.byte()%line_bytes;
        guarded storage(line_bytes,offset);
        const auto line=storage.bytes().template first<line_bytes>();
        const std::size_t unfit=first_unfit(records);
        CHECK(C::pack_line(line,records)==(unfit==columns));
        CHECK(storage.untouched_from(line_bytes));
        if (unfit!=columns) return;
        // Only the records and the per-line values are written.
        CHECK(storage.untouched(records.size()*expected.stride,line_bytes-expected.line_value_bytes));
        const exact_copy received(line,in.byte()%8);
        std::size_t seen=0;
        CHECK(C::visit_line(received.bytes.template first<line_bytes>(),records.size(),[&](const T& record) {
            CHECK(seen<records.size() && same_members(record,records[seen]));
            ++seen;
        }));
        CHECK(seen==records.size());
    }

    static void check_line_refusals(input& in, std::span<const T> records) {
        guarded storage(line_bytes);
        const auto line=storage.bytes().template first<line_bytes>();
        const auto never=[](const T&) { CHECK(!"the sink ran for a refused line"); };
        CHECK(!C::pack_line(line,{}));
        CHECK(!C::report::first_misfit({}));
        if (records.size()>per_line) CHECK(!C::pack_line(line,records));
        CHECK(!C::visit_line(line,0,never));
        CHECK(!C::visit_line(line,per_line+1+in.byte(),never));
        CHECK(storage.untouched_from(0));
    }

    // The first record of the message, line by line, that breaks a claim, and the column it breaks.
    static void check_first_misfit(std::span<const T> records) {
        const auto found=C::report::first_misfit(records);
        for (std::size_t n=0; n<lines_for(records.size(),per_line); ++n) {
            const auto line=line_of(records,n);
            if (first_unfit(line)==columns) continue;
            std::size_t j=0;
            while (first_unfit(line.first(j+1))==columns) ++j;
            CHECK(found && found->record==n*per_line+j && found->column==first_unfit(line));
            CHECK(!found->member.empty());
            return;
        }
        CHECK(!found);
    }

    static void run(input& in) {
        schema_name=S::name;
        const std::vector<T> records=draw_records(in);
        check_layout(records.size());
        check_encode(in,records);
        check_first_misfit(records);
        for (std::size_t n=0; n<lines_for(records.size(),per_line); ++n) check_line(in,line_of(records,n));
        check_line_refusals(in,records);
    }
};

// ---- Schemas. Each rules array is written from docs/, beside the codec it describes. ----
enum class colour : std::uint8_t { red, green, blue };
enum class heading : std::int8_t { west=-1, none, east };
enum class mark : char { none, set='s' };
enum class flag : bool { off, on };
enum class serial : std::uint64_t { zero };
struct pair8 { std::uint8_t x, y; };

#define SCHEMA(Name) \
    struct Name { static constexpr const char* name=#Name; using record=Name##_record;
#define SCHEMA_END };
using std::int8_t, std::int16_t, std::int32_t, std::int64_t;
using std::uint8_t, std::uint16_t, std::uint32_t, std::uint64_t;
namespace lp=linepack;

struct lossless_record { uint8_t a; int16_t b; uint32_t c; int64_t d; bool e; colour f; double g;
    std::array<uint8_t,3> h; char i; };
LINEPACK_MEMBERS(lossless_record,a,b,c,d,e,f,g,h,i)
SCHEMA(lossless)
    using codec=lp::codec<record>;
    static constexpr std::array rules{own<uint8_t>(),own<int16_t>(),own<uint32_t>(),own<int64_t>(),
        bits(1),own<colour>(),own<double>(),own<std::array<uint8_t,3>>(),own<char>()};
SCHEMA_END

struct unsigned_odd_record { bool a; uint32_t b; uint64_t c; uint8_t d; uint64_t e; };
LINEPACK_MEMBERS(unsigned_odd_record,a,b,c,d,e)
SCHEMA(unsigned_odd)
    using codec=lp::codec<record,lp::bits<1>,lp::bits<31>,lp::bits<33>,lp::bits<7>,lp::bits<57>>;
    static constexpr std::array rules{bits(1),bits(31),bits(33),bits(7),bits(57)};
SCHEMA_END

struct unsigned_wide_record { uint64_t a; uint8_t b; uint64_t c; int64_t d; uint16_t e; };
LINEPACK_MEMBERS(unsigned_wide_record,a,b,c,d,e)
SCHEMA(unsigned_wide)
    using codec=lp::codec<record,lp::bits<63>,lp::bits<8>,lp::bits<64>,lp::bits<64>,lp::bits<7>>;
    static constexpr std::array rules{bits(63),bits(8),bits(64),bits(64),bits(7)};
SCHEMA_END

struct signed_odd_record { int8_t a; int32_t b; int64_t c; int8_t d; int64_t e; };
LINEPACK_MEMBERS(signed_odd_record,a,b,c,d,e)
SCHEMA(signed_odd)
    using codec=lp::codec<record,lp::sbits<1>,lp::sbits<31>,lp::sbits<33>,lp::sbits<7>,lp::sbits<57>>;
    static constexpr std::array rules{sbits(1),sbits(31),sbits(33),sbits(7),sbits(57)};
SCHEMA_END

struct signed_wide_record { int64_t a; int16_t b; uint64_t c; int64_t d; uint32_t e; };
LINEPACK_MEMBERS(signed_wide_record,a,b,c,d,e)
SCHEMA(signed_wide)
    using codec=lp::codec<record,lp::sbits<63>,lp::sbits<8>,lp::sbits<64>,lp::sbits<64>,lp::sbits<7>>;
    static constexpr std::array rules{sbits(63),sbits(8),sbits(64),sbits(64),sbits(7)};
SCHEMA_END

struct limits_record { uint16_t a; uint8_t b; colour c; uint32_t d; int32_t e; uint64_t f; int64_t g;
    char h; bool i; };
LINEPACK_MEMBERS(limits_record,a,b,c,d,e,f,g,h,i)
SCHEMA(limits)
    using codec=lp::codec<record,lp::upto<1000>,lp::upto<100>,lp::upto<colour::blue>,lp::upto<15>,
        lp::upto<5>,lp::upto<(uint64_t{1}<<40)>,lp::upto<INT64_MAX>,lp::upto<'z'>,lp::upto<1>>;
    static constexpr std::array rules{upto(1000),upto(100),upto(2),upto(15),upto(5),upto(power(40)),
        upto(INT64_MAX),upto('z'),upto(1)};
SCHEMA_END

struct typed_record { int32_t a; uint32_t b; int64_t c; uint8_t d; int16_t e; uint64_t f; int64_t g; };
LINEPACK_MEMBERS(typed_record,a,b,c,d,e,f,g)
SCHEMA(typed)
    using codec=lp::codec<record,int8_t,uint16_t,uint32_t,int8_t,uint16_t,int64_t,int32_t>;
    static constexpr std::array rules{as_type<int8_t>(),as_type<uint16_t>(),as_type<uint32_t>(),
        as_type<int8_t>(),as_type<uint16_t>(),as_type<int64_t>(),as_type<int32_t>()};
SCHEMA_END

struct delta_narrow_record { uint64_t a, b; int64_t c; int32_t d; uint32_t e; int16_t f; uint8_t g; char h; };
LINEPACK_MEMBERS(delta_narrow_record,a,b,c,d,e,f,g,h)
SCHEMA(delta_narrow)
    using codec=lp::codec<record,lp::delta<uint16_t>,lp::delta<lp::sbits<8>>,lp::delta<uint32_t,uint8_t>,
        lp::delta<int16_t,int16_t>,lp::delta<lp::bits<1>,uint16_t>,lp::delta<lp::sbits<1>>,
        lp::delta<lp::bits<7>>,lp::delta<lp::sbits<4>>>;
    static constexpr std::array rules{delta<uint64_t>(bits(16)),delta<uint64_t>(sbits(8)),
        delta<uint8_t>(bits(32)),delta<int16_t>(sbits(16)),delta<uint16_t>(bits(1)),
        delta<int16_t>(sbits(1)),delta<uint8_t>(bits(7)),delta<char>(sbits(4))};
SCHEMA_END

struct delta_odd_record { int32_t a; int64_t b; uint64_t c; int64_t d; };
LINEPACK_MEMBERS(delta_odd_record,a,b,c,d)
SCHEMA(delta_odd)
    using codec=lp::codec<record,lp::delta<lp::sbits<31>>,lp::delta<lp::sbits<33>,int32_t>,
        lp::delta<lp::bits<57>,uint16_t>,lp::delta<lp::sbits<8>,uint16_t>>;
    static constexpr std::array rules{delta<int32_t>(sbits(31)),delta<int32_t>(sbits(33)),
        delta<uint16_t>(bits(57)),delta<uint16_t>(sbits(8))};
SCHEMA_END

struct delta_wide_record { uint64_t a; uint8_t b; uint64_t c; };
LINEPACK_MEMBERS(delta_wide_record,a,b,c)
SCHEMA(delta_wide)
    using codec=lp::codec<record,lp::delta<lp::bits<63>>,lp::delta<lp::bits<1>>,lp::bits<64>>;
    static constexpr std::array rules{delta<uint64_t>(bits(63)),delta<uint8_t>(bits(1)),bits(64)};
SCHEMA_END

struct shared_record { bool a; colour b; uint32_t c; int64_t d; uint64_t e; int16_t f; uint8_t g; };
LINEPACK_MEMBERS(shared_record,a,b,c,d,e,f,g)
SCHEMA(shared)
    using codec=lp::codec<record,lp::same<>,lp::same<>,lp::same<uint8_t>,lp::same<int16_t>,
        lp::same<int32_t>,lp::same<>,lp::bits<1>>;
    static constexpr std::array rules{same<bool>(),same<colour>(),same<uint8_t>(),same<int16_t>(),
        same<int32_t>(),same<int16_t>(),bits(1)};
SCHEMA_END

struct tiny_record { uint32_t a, b; };
LINEPACK_MEMBERS(tiny_record,a,b)
SCHEMA(tiny)
    using codec=lp::codec<record,lp::delta<lp::bits<4>>,lp::bits<4>>;
    static constexpr std::array rules{delta<uint32_t>(bits(4)),bits(4)};
SCHEMA_END

struct verbatim_record { bool a; double b; std::array<uint8_t,7> c; uint16_t d; pair8 e; float f;
    char32_t g; uint64_t h; };
LINEPACK_MEMBERS(verbatim_record,a,b,c,d,e,f,g,h)
SCHEMA(verbatim)
    using codec=lp::codec<record,lp::bits<1>,double,std::array<uint8_t,7>,uint16_t,pair8,float,
        lp::bits<21>,lp::delta<uint8_t>>;
    static constexpr std::array rules{bits(1),own<double>(),own<std::array<uint8_t,7>>(),own<uint16_t>(),
        own<pair8>(),own<float>(),bits(21),delta<uint64_t>(bits(8))};
SCHEMA_END

struct characters_record { heading a; mark b; flag c; wchar_t d; char16_t e; char8_t f; serial g;
    mark h; char32_t i; };
LINEPACK_MEMBERS(characters_record,a,b,c,d,e,f,g,h,i)
SCHEMA(characters)
    using codec=lp::codec<record,lp::sbits<2>,lp::upto<mark::set>,lp::bits<1>,lp::delta<lp::sbits<8>>,
        lp::delta<uint8_t,char8_t>,lp::bits<7>,lp::bits<33>,lp::same<>,lp::same<char16_t>>;
    static constexpr std::array rules{sbits(2),upto('s'),bits(1),delta<wchar_t>(sbits(8)),
        delta<char8_t>(bits(8)),bits(7),bits(33),same<mark>(),same<char16_t>()};
SCHEMA_END

// tuned: the widths are worked out by hand from the three steps in docs/tuned.md.
struct tuned_update_record { uint64_t ts, id, val; uint32_t qty; uint8_t kind, side; };
LINEPACK_MEMBERS(tuned_update_record,ts,id,val,qty,kind,side)
SCHEMA(tuned_update)
    using codec=lp::tuned<4,record,lp::same<>,lp::delta<lp::rest<int16_t>>,lp::delta<lp::sbits<8>,uint32_t>,
        uint16_t,lp::bits<7>,lp::upto<1>>;
    static constexpr std::array rules{same<uint64_t>(),delta<uint64_t>(sbits(56)),delta<uint32_t>(sbits(8)),
        bits(16),bits(7),bits(1)};
SCHEMA_END

struct tuned_reading_record { uint64_t time; uint32_t sensor; float value; int16_t trim; bool ok; colour unit; };
LINEPACK_MEMBERS(tuned_reading_record,time,sensor,value,trim,ok,unit)
SCHEMA(tuned_reading)
    using codec=lp::tuned<5,record,lp::delta<lp::rest<lp::bits<12>>>,lp::upto<4095>,float,
        lp::rest<lp::sbits<8>>,lp::bits<1>,lp::upto<3>>;
    static constexpr std::array rules{delta<uint64_t>(bits(20)),bits(12),own<float>(),sbits(16),bits(1),upto(3)};
SCHEMA_END

struct tuned_widest_record { uint64_t a; int64_t b; uint32_t c; };
LINEPACK_MEMBERS(tuned_widest_record,a,b,c)
SCHEMA(tuned_widest)
    using codec=lp::tuned<1,record,lp::rest<uint8_t>,lp::rest<int8_t>,lp::rest<lp::bits<7>>>;
    static constexpr std::array rules{bits(56),sbits(56),bits(31)};
SCHEMA_END


// A record that ends exactly at the line's end in a 3-byte value: nothing may be read past the line.
struct line_end_record { uint8_t a; uint64_t b; };
LINEPACK_MEMBERS(line_end_record,a,b)
SCHEMA(line_end)
    using codec=lp::codec<record,lp::bits<8>,lp::bits<24>>;
    static constexpr std::array rules{bits(8),bits(24)};
SCHEMA_END

// 64 bits after one bit must move to a byte; 63 bits after one bit must not.
struct boundary_record { bool a; uint64_t b; uint8_t c; uint64_t d; };
LINEPACK_MEMBERS(boundary_record,a,b,c,d)
SCHEMA(boundary)
    using codec=lp::codec<record,lp::bits<1>,lp::bits<64>,lp::bits<1>,lp::bits<63>>;
    static constexpr std::array rules{bits(1),bits(64),bits(1),bits(63)};
SCHEMA_END

// Records that end in a 3, 5, 6 or 7-byte value: the codec must not write past them.
struct tail_record { uint64_t a; };
LINEPACK_MEMBERS(tail_record,a)
template<unsigned N> struct tail {
    static constexpr const char* name="tail";
    using record=tail_record;
    using codec=lp::codec<record,lp::bits<N>>;
    static constexpr std::array rules{bits(N)};
};

template<class... S> struct schema_list {
    static constexpr std::size_t size=sizeof...(S);
    static void run(std::size_t which, input& in) {
        static constexpr std::array runners{&bench<S>::run...};
        runners[which](in);
    }
    static void require_both_forms() {
        ((schema_name=S::name,CHECK(bench<S>::sent_packed>20),
          // lossless claims nothing a value of the member's type could break.
          CHECK((std::is_same_v<S,lossless>) || bench<S>::sent_unfit>20)),...);
    }
};
using schemas=schema_list<lossless,unsigned_odd,unsigned_wide,signed_odd,signed_wide,limits,typed,
    delta_narrow,delta_odd,delta_wide,shared,tiny,verbatim,characters,tuned_update,tuned_reading,tuned_widest,line_end,boundary,tail<24>,tail<40>,tail<48>,tail<56>>;

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    input in(data,size);
    const std::size_t which=in.byte()%schemas::size;
    schemas::run(which,in);
    return 0;
}

#ifndef LINEPACK_LIBFUZZER
// The same target over a fixed set of inputs. mt19937_64 gives the same numbers everywhere.
int main() {
    constexpr std::size_t inputs_per_schema=500;
    std::mt19937_64 random(1);
    std::vector<std::uint8_t> bytes;
    for (std::size_t n=0; n<inputs_per_schema*schemas::size; ++n) {
        bytes.resize(1+random()%2048);
        for (auto& b : bytes) b=static_cast<std::uint8_t>(random());
        bytes[0]=static_cast<std::uint8_t>(n%schemas::size);
        LLVMFuzzerTestOneInput(bytes.data(),bytes.size());
    }
    schemas::require_both_forms();
    std::printf("%zu inputs passed\n",inputs_per_schema*schemas::size);
}
#endif
