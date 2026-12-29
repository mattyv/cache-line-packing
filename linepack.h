// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Matt Varendorff

#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

// The only supported way to name a record's members: once, after the record, in the record's own
// namespace (for a nested record, the namespace around the outermost class).
//     struct Quote { std::int64_t price; std::uint32_t volume, symbol; };
//     LINEPACK_MEMBERS(Quote, price, volume, symbol)
// List every member, in the order the record declares them: anything else does not compile. The
// structured binding rejects any count but the record's own, and the offsets of the named members
// must rise, so the list is exactly the members in order.
// The codec finds the function it declares by argument-dependent lookup. It is a template held to
// that exact type, so a derived record is never taken for its base.
#define LINEPACK_MEMBERS(Type, ...) \
    static_assert(::linepack::detail::strictly_rising(LINEPACK_OFFSETS(Type,__VA_ARGS__)), \
        "LINEPACK_MEMBERS: list the members in the order the record declares them; then check " \
        "that the codec's columns follow the same order"); \
    template<class linepack_record_type> \
        requires ::std::is_same_v<::std::remove_const_t<linepack_record_type>,Type> \
    constexpr auto linepack_members(linepack_record_type& linepack_record) { \
        auto& [__VA_ARGS__]=linepack_record; \
        return ::std::tie(__VA_ARGS__); \
    } \
    template<class linepack_record_type> \
        requires ::std::is_same_v<::std::remove_const_t<linepack_record_type>,Type> \
    constexpr const char* linepack_member_names(const linepack_record_type*) { return #__VA_ARGS__; } \
    static_assert(sizeof(linepack_members(::std::declval<Type&>()))>0);   // the count, checked here

// How LINEPACK_MEMBERS checks the order. For the Quote above,
//     LINEPACK_OFFSETS(Quote, price, volume, symbol)
// becomes
//     offsetof(Quote,price), offsetof(Quote,volume), offsetof(Quote,symbol)
// which is 0, 8, 12: how far each member is from the start of the record, in bytes. In the right
// order these always rise. With volume and symbol swapped they are 0, 12, 8, and the static_assert
// fails. This happens only while compiling.
//
// The other macros below repeat offsetof for each name. A macro cannot loop, and the preprocessor
// will not expand a macro's own name inside its own result, so LINEPACK_NEXT_OFFSET cannot call
// itself. It writes one offsetof, then LINEPACK_OFFSET_AGAIN () and the names that remain.
// LINEPACK_PARENS supplies that () late, so nothing more is expanded on this pass. On the next pass
// LINEPACK_OFFSET_AGAIN () turns into LINEPACK_NEXT_OFFSET, which takes the remaining names and
// does the same again: one name a pass. LINEPACK_RESCAN and its three helpers nest to make 85 more
// passes, so a record can have 86 members. They are internal: use only LINEPACK_MEMBERS.
#define LINEPACK_OFFSETS(Type, ...) LINEPACK_RESCAN(LINEPACK_NEXT_OFFSET(Type,__VA_ARGS__))
#define LINEPACK_NEXT_OFFSET(Type, name, ...) \
    offsetof(Type,name) __VA_OPT__(, LINEPACK_OFFSET_AGAIN LINEPACK_PARENS (Type,__VA_ARGS__))
#define LINEPACK_OFFSET_AGAIN() LINEPACK_NEXT_OFFSET
#define LINEPACK_PARENS ()
#define LINEPACK_RESCAN(...) LINEPACK_RESCAN3(LINEPACK_RESCAN3(LINEPACK_RESCAN3(LINEPACK_RESCAN3(__VA_ARGS__))))
#define LINEPACK_RESCAN3(...) LINEPACK_RESCAN2(LINEPACK_RESCAN2(LINEPACK_RESCAN2(LINEPACK_RESCAN2(__VA_ARGS__))))
#define LINEPACK_RESCAN2(...) LINEPACK_RESCAN1(LINEPACK_RESCAN1(LINEPACK_RESCAN1(LINEPACK_RESCAN1(__VA_ARGS__))))
#define LINEPACK_RESCAN1(...) __VA_ARGS__

namespace linepack {

// Column vocabulary: one column per field, each a claim about values, checked on every encode.
// An integer type or bits<N>/sbits<N> stores the value itself in that width. The field's own
// type copies it unchanged.
template<unsigned N> struct bits {};    // unsigned, N bits
template<unsigned N> struct sbits {};   // two's complement, N bits
// A delta is relative to the first record in this cache line. Base narrows the stored first value.
template<class Wire, class Base=void> struct delta {};
// Every record in a cache line holds the same value, stored once.
template<class Base=void> struct same {};
// At least Wire, and wider in whole bytes when linepack::tuned finds room. Use as rest<W> or delta<rest<W>>.
template<class Wire> struct rest {};
namespace detail {
// LINEPACK_MEMBERS's order check: members declared later sit at higher offsets.
template<class... Offsets> constexpr bool strictly_rising(Offsets... offsets) {
    const std::array<std::size_t,sizeof...(Offsets)> listed{offsets...};
    return std::adjacent_find(listed.begin(),listed.end(),
        [](std::size_t before, std::size_t after) { return before>=after; })==listed.end();
}
// Integer view of bool, enum, character and integer fields: a standard signed or unsigned type.
template<class F> struct integer { using type=F; };
template<class F> requires std::is_enum_v<F> struct integer<F> {   // the underlying type may be char or bool
    using type=typename integer<std::underlying_type_t<F>>::type;
};
template<class F> requires (std::is_integral_v<F> && !std::is_same_v<F,bool>) struct integer<F> {
    using type=std::conditional_t<std::is_signed_v<F>,std::make_signed<F>,std::make_unsigned<F>>::type;
};
template<> struct integer<bool> { using type=unsigned char; };
template<class F> using int_of=typename integer<F>::type;

// The n-th of a comma-separated list, which is how LINEPACK_MEMBERS stringizes its names.
constexpr std::string_view nth_name(std::string_view list, std::size_t n) {
    for (; n; --n) list.remove_prefix(list.find(',')+1);
    list=list.substr(0,list.find(','));
    list.remove_prefix(std::min(list.find_first_not_of(' '),list.size()));
    return list.substr(0,list.find_last_not_of(' ')+1);
}

// N bits holding 0..Max, where Max is less than N bits allow.
template<unsigned N, std::uint64_t Max> struct at_most {};
template<auto Max> consteval auto upto_column() {
    using V=int_of<decltype(Max)>;
    static_assert(sizeof(V)<=sizeof(std::uint64_t), "upto<Max> checks in 64 bits, so Max is at most 64 bits");
    static_assert(!std::is_floating_point_v<V>, "upto<Max> needs an integer, bool or enum Max");
    if constexpr (std::is_signed_v<V>)
        static_assert(static_cast<V>(Max)>=0, "upto<Max> holds 0..Max, so Max cannot be negative: use sbits<N>");
    static_assert(static_cast<V>(Max)!=0,
        "upto<0> stores nothing: use same<> for a value every record in a line shares");
    constexpr auto max=std::uint64_t(Max);
    constexpr unsigned width=std::bit_width(max);
    if constexpr ((max&(max+1))==0) return std::type_identity<bits<width>>{};
    else return std::type_identity<at_most<width,max>>{};
}
}
// A value from 0 to Max, in the smallest unsigned width that holds Max. Anything above Max does
// not fit. Where Max is 2^N-1 this is bits<N> itself.
template<auto Max> using upto = typename decltype(detail::upto_column<Max>())::type;

// Sender-side only: bit n-1 says whether to pack a message of n records. The answer depends on
// the machine and the pair of cores, so it comes from a calibration run, never from the schema.
// Counts above 64 follow bit 63. The default packs whenever a line is saved, which is correct
// but not claimed to be fastest.
struct pack_counts {
    std::uint64_t bits=~std::uint64_t{};
    constexpr bool operator[](std::size_t count) const {
        return count && (bits>>(std::min<std::size_t>(count,64)-1)&1);
    }
};

struct message {
    std::span<const unsigned char> bytes;
    std::size_t count;
    bool packed;
    explicit operator bool() const { return count != 0; }
};

namespace detail {
static_assert(std::endian::native==std::endian::little);
enum class mode { plain, relative, shared };
struct spec {
    mode how;
    unsigned nbits;      // per record
    bool is_signed;
    bool verbatim;       // copied as bytes, any trivially copyable type
    std::size_t base;    // bytes stored once per line
    bool checked;        // can reject a value
    std::uint64_t limit=0;   // the largest value accepted, when below what nbits holds
};
struct width { unsigned nbits; bool is_signed; };
template<class W> constexpr width width_of{unsigned(8*sizeof(W)),std::is_signed_v<W>};
template<unsigned N> constexpr width width_of<bits<N>>{N,false};
template<unsigned N> constexpr width width_of<sbits<N>>{N,true};
template<unsigned N, std::uint64_t Max> constexpr width width_of<at_most<N,Max>>{N,false};

// Values the codec can compare and narrow. It works in 64 bits, so a wider integer is only bytes.
template<class F> constexpr bool countable=
    (std::is_integral_v<F> || std::is_enum_v<F>) && sizeof(F)<=sizeof(std::uint64_t);

template<class B, class F> constexpr std::size_t base_size=sizeof(B);
template<class F> constexpr std::size_t base_size<void,F> =sizeof(F);

template<class C, class F> constexpr spec spec_of=[] {
    const auto w=width_of<C>;
    const auto full=width_of<int_of<F>>;
    const bool same_type=std::is_same_v<C,F>;
    return spec{mode::plain,w.nbits,w.is_signed,same_type && !countable<F>,0,
                !same_type && !std::is_same_v<F,bool> && (w.nbits<full.nbits || w.is_signed!=full.is_signed)};
}();
template<unsigned N, std::uint64_t Max, class F> constexpr spec spec_of<at_most<N,Max>,F>{
    mode::plain,N,false,false,0,!std::is_same_v<F,bool>,Max};
template<class W, class B, class F> constexpr spec spec_of<delta<W,B>,F>{
    mode::relative,width_of<W>.nbits,width_of<W>.is_signed,false,base_size<B,F>,true};
template<class B, class F> constexpr spec spec_of<same<B>,F>{
    mode::shared,0,false,false,base_size<B,F>,true};

// Where each column starts in a record, and the bit where the record ends. A column copied as
// bytes, or too wide to load as 64 bits from where it would start, is moved up to a byte.
template<std::size_t N> struct placement {
    std::array<std::size_t,N> at;
    std::size_t end;
};
template<std::size_t N> constexpr placement<N> place(const std::array<spec,N>& specs) {
    placement<N> result{};
    for (std::size_t i=0; i<N; ++i) {
        if (specs[i].verbatim || result.end%8+specs[i].nbits>64) result.end=(result.end+7)/8*8;
        result.at[i]=result.end;
        result.end+=specs[i].nbits;
    }
    return result;
}

// Columns that name a floating-point width.
template<class C> constexpr bool floating=std::is_floating_point_v<C>;
template<class W, class B> constexpr bool floating<delta<W,B>> =floating<W> || floating<B>;
template<class B> constexpr bool floating<same<B>> =floating<B>;
template<class W> constexpr bool floating<rest<W>> =floating<W>;

// What each column may claim of its field. Everything a schema can get wrong for one field is
// reported here, when the codec is named.
template<class C> constexpr bool bit_column=false;
template<unsigned N> constexpr bool bit_column<bits<N>> =true;
template<unsigned N> constexpr bool bit_column<sbits<N>> =true;
template<unsigned N, std::uint64_t Max> constexpr bool bit_column<at_most<N,Max>> =true;
// An upto<> limit bounds a field's own value. Neither a difference nor a widened column has one.
template<class C> constexpr bool limited=false;
template<unsigned N, std::uint64_t Max> constexpr bool limited<at_most<N,Max>> =true;
template<class C> constexpr bool limit_lost=false;
template<class W> constexpr bool limit_lost<rest<W>> =limited<W> || limit_lost<W>;
template<class W, class B> constexpr bool limit_lost<delta<W,B>> =limited<W> || limit_lost<W>;
#define LINEPACK_LIMIT_LOST "upto<Max> limits a field's own value: inside delta<> or rest<>, " \
    "where the limit would not be kept, use bits<N>"
template<class C> constexpr bool names_width=bit_column<C> || (std::is_integral_v<C> && !std::is_same_v<C,bool>);
template<class F> constexpr bool number=std::is_integral_v<F> && !std::is_same_v<F,bool> && countable<F>;

template<class Base, class F> consteval void check_base() {
    if constexpr (!std::is_void_v<Base>)
        static_assert(number<F> && number<Base> && sizeof(Base)<sizeof(F),
            "a narrowed first value needs an integer field and a narrower integer Base");
}
template<class C, class F> struct column_check {
    static consteval bool run() {
        if constexpr (!std::is_same_v<C,F>) {
            static_assert(names_width<C>, "a column must be an integer type, bits<>, sbits<>, upto<>, "
                "delta<>, same<>, rest<> or the field's own type");
            static_assert(countable<F>, "narrowing needs an integer, bool or enum field of at most 64 bits: "
                "give any other field its own type as the column");
            static_assert(width_of<C>.nbits>0, "a column of zero bits stores nothing: use same<>");
            static_assert(width_of<C>.nbits<=8*sizeof(F), "a column cannot be wider than its field");
            static_assert(!std::is_same_v<F,bool> || !width_of<C>.is_signed || width_of<C>.nbits>1,
                "a bool field needs bits<1> or wider: sbits<1> holds only -1 and 0");
        }
        return true;
    }
};
template<class W, class B, class F> struct column_check<delta<W,B>,F> {
    static consteval bool run() {
        static_assert(number<F>, "delta<> needs an integer field other than bool, of at most 64 bits");
        static_assert(!limited<W>, LINEPACK_LIMIT_LOST);
        static_assert(names_width<W>, "delta<> takes an integer type, bits<> or sbits<>");
        static_assert(width_of<W>.nbits>0, "a delta of zero bits stores nothing: use same<>");
        static_assert(width_of<W>.nbits<8*sizeof(F), "delta<> must be narrower than its field: "
            "give the field's own type as the column instead");
        check_base<B,F>();
        return true;
    }
};
template<class B, class F> struct column_check<same<B>,F> {
    static consteval bool run() {
        static_assert(countable<F>,
            "same<> compares values, so it needs an integer, bool or enum field of at most 64 bits");
        check_base<B,F>();
        return true;
    }
};

// Whether v is from 0 to limit. std::cmp_* would reject character and bool fields.
template<class V> constexpr bool within(V v, std::uint64_t limit) {
    if constexpr (std::is_signed_v<V>) if (v<0) return false;
    return static_cast<std::uint64_t>(v)<=limit;
}
// A member type need not be default constructible: without that, its bytes are cast to it.
template<class V> V load(const unsigned char* p) {
    if constexpr (std::is_default_constructible_v<V>) {
        V v;
        std::memcpy(__builtin_addressof(v),p,sizeof v);
        return v;
    } else {
        std::array<unsigned char,sizeof(V)> bytes;
        std::memcpy(bytes.data(),p,sizeof bytes);
        return std::bit_cast<V>(bytes);
    }
}
template<class V> void store(unsigned char* p, V v) {
    std::memcpy(p,__builtin_addressof(v),sizeof v);
}
constexpr std::uint64_t mask(unsigned n) { return n==64 ? ~std::uint64_t{} : (std::uint64_t{1}<<n)-1; }
constexpr std::uint64_t extend(std::uint64_t low, unsigned n, bool is_signed) {
    return is_signed ? std::uint64_t(std::int64_t(low<<(64-n))>>(64-n)) : low;
}
template<class V> constexpr bool fits(V v, unsigned n, bool is_signed) {
    if (is_signed) {
        const auto high=std::int64_t(mask(n-1));
        return std::cmp_greater_equal(v,-high-1) && std::cmp_less_equal(v,high);
    }
    return std::cmp_greater_equal(v,0) && std::cmp_less_equal(v,mask(n));
}
// A 3, 5, 6 or 7-byte value moves as one 4 or 8-byte piece when the record has Room for it from
// where the value starts: the bytes beyond the value belong to later fields of the same record,
// which a writer stores afterwards and a reader masks off. Without the room it moves in whole
// power-of-two pieces.
template<std::size_t Bytes> constexpr std::size_t piece=std::bit_ceil(Bytes);
template<std::size_t Bytes, std::size_t Room> std::uint64_t load_bytes(const unsigned char* p) {
    if constexpr (piece<Bytes> <=Room) {
        if constexpr (piece<Bytes> ==8) return load<std::uint64_t>(p);
        else if constexpr (piece<Bytes> ==4) return load<std::uint32_t>(p);
        else if constexpr (piece<Bytes> ==2) return load<std::uint16_t>(p);
        else return *p;
    } else {
        std::uint64_t v=0;
        std::size_t at=0;
        if constexpr (Bytes&4) { v=load<std::uint32_t>(p); at=4; }
        if constexpr (Bytes&2) { v|=std::uint64_t(load<std::uint16_t>(p+at))<<(8*at); at+=2; }
        if constexpr (Bytes&1) v|=std::uint64_t(p[at])<<(8*at);
        return v;
    }
}
template<std::size_t Bytes, std::size_t Room> void store_bytes(unsigned char* p, std::uint64_t v) {
    if constexpr (Bytes==0) return;
    else if constexpr (piece<Bytes> <=Room) {
        if constexpr (piece<Bytes> ==8) store(p,v);
        else if constexpr (piece<Bytes> ==4) store(p,std::uint32_t(v));
        else if constexpr (piece<Bytes> ==2) store(p,std::uint16_t(v));
        else *p=static_cast<unsigned char>(v);
    } else {
        std::size_t at=0;
        if constexpr (Bytes&4) { store(p,std::uint32_t(v)); at=4; }
        if constexpr (Bytes&2) { store(p+at,std::uint16_t(v>>(8*at))); at+=2; }
        if constexpr (Bytes&1) p[at]=static_cast<unsigned char>(v>>(8*at));
    }
}
// Fields of one record are written in increasing bit order. Room is the bytes from the field's
// first byte to the end of its record.
template<std::size_t Bit, unsigned N, std::size_t Room> std::uint64_t load_bits(const unsigned char* record) {
    constexpr std::size_t shift=Bit%8, bytes=(shift+N+7)/8;
    return (load_bytes<bytes,Room>(record+Bit/8)>>shift)&mask(N);
}
// A field that ends inside a byte which the next field continues (Joins) stores its whole bytes
// and leaves the rest in carry. The next field stores them with its own, so no byte is read back
// or stored twice.
template<std::size_t Bit, unsigned N, bool Joins, std::size_t Room>
void store_bits(unsigned char* record, std::uint64_t low, std::uint64_t& carry) {
    constexpr std::size_t shift=Bit%8, whole=Joins ? (shift+N)/8 : (shift+N+7)/8;
    std::uint64_t v=low;
    if constexpr (shift) v=carry|low<<shift;
    store_bytes<whole,Room>(record+Bit/8,v);
    if constexpr (Joins) carry=v>>(8*whole);
}
template<class C> constexpr bool grows=false;
template<class W> constexpr bool grows<rest<W>> =true;
template<class W, class B> constexpr bool grows<delta<rest<W>,B>> =true;
}

namespace detail {
template<class T> concept declared=requires(T& record) { linepack_members(record); };
// A tuple of references to every member in declaration order, or of nothing for a record that
// was never declared, which the codec then reports.
template<class T> struct members { using type=std::tuple<>; };
template<declared T> struct members<T> { using type=decltype(linepack_members(std::declval<T&>())); };
template<class T> using members_t=typename members<T>::type;
}
namespace detail {
template<class T, class... Columns> concept miscounted=
    declared<T> && sizeof...(Columns)!=std::tuple_size_v<members_t<T>>;
}
#define LINEPACK_MISCOUNTED "wrong number of columns: give one column for each member named in " \
    "LINEPACK_MEMBERS"
#define LINEPACK_UNDECLARED "declare the record's members with LINEPACK_MEMBERS(Type, field, ...) " \
    "after the record, in the record's own namespace"

// With no Columns, every field keeps its own width and only padding is removed.
template<class T, class... Columns>
struct codec {
    static_assert(detail::declared<T>, LINEPACK_UNDECLARED);
    static_assert(std::is_trivially_copyable_v<T> && std::is_default_constructible_v<T>
        && std::is_standard_layout_v<T>,
        "the record must be trivially copyable, default constructible and standard layout");
    static constexpr std::size_t line_size=64;
private:
    using refs=detail::members_t<T>;
    static_assert(!(detail::grows<Columns> || ...), "rest<> needs linepack::tuned<N,...> to choose its width");
    using indices=std::index_sequence_for<Columns...>;
    template<std::size_t I> using field=std::remove_reference_t<std::tuple_element_t<I,refs>>;
    template<std::size_t I> using column=std::tuple_element_t<I,std::tuple<Columns...>>;
    static constexpr auto specs=[]<std::size_t... I>(std::index_sequence<I...>) {
        static_assert((std::is_lvalue_reference_v<std::tuple_element_t<I,refs>> && ...));
        static_assert((!std::is_array_v<field<I>> && ...), "C array members are not supported: use std::array");
        static_assert(((!detail::floating<Columns> || !detail::countable<field<I>>) && ...),
            "a floating-point column cannot hold an integer, bool or enum field");
        static_assert((detail::column_check<Columns,field<I>>::run() && ...));
        return std::array{detail::spec_of<Columns,field<I>>...};
    }(indices{});
    static constexpr auto placed=detail::place(specs);
    static constexpr std::size_t stride=(placed.end+7)/8;       // bytes per record in a line
    static constexpr std::size_t base_bytes=[] { std::size_t n=0; for (auto s : specs) n+=s.base; return n; }();
    static_assert(stride>0, "this schema stores zero bits per record: every column is same<>, "
        "so give at least one column a per-record width");
    static_assert(base_bytes+stride<=line_size,
        "one record with these columns does not fit in a 64-byte line, so packing could never save one: "
        "narrow the columns, split the record, or send it raw without a codec");
    static constexpr std::size_t raw_lines(std::size_t count) { return count ? 1+(count*sizeof(T)-1)/line_size : 0; }
public:
    // Records in one packed line.
    static constexpr std::size_t per_line=(line_size-base_bytes)/std::max<std::size_t>(stride,1);
    // Lines a message of count records takes once packed.
    static constexpr std::size_t packed_lines(std::size_t count) { return count ? 1+(count-1)/per_line : 0; }
    // Whether packing a message of count records takes fewer lines than sending it raw. If
    // saves_line(per_line) is false, no count does.
    static constexpr bool saves_line(std::size_t count) { return packed_lines(count)<raw_lines(count); }

private:
    struct offsets {
        std::size_t bit, base;
    };
    // Pack fields from the front of each record, then place all bases at the end of the line.
    static constexpr auto layout=[] {
        std::array<offsets,sizeof...(Columns)> result{};
        std::size_t base=line_size-base_bytes;
        for (std::size_t i=0; i<result.size(); ++i) {
            result[i]={placed.at[i],base};
            base+=specs[i].base;
        }
        return result;
    }();
    static constexpr std::size_t bases_at=line_size-base_bytes;
    // Whether the next column that stores anything continues the byte this column ends in.
    static constexpr auto joins=[] {
        std::array<bool,sizeof...(Columns)> result{};
        for (std::size_t i=0; i<result.size(); ++i) {
            const std::size_t end=placed.at[i]+specs[i].nbits;
            for (std::size_t next=i+1; next<result.size(); ++next) {
                if (!specs[next].nbits) continue;
                result[i]=specs[i].nbits && end%8 && placed.at[next]==end;
                break;
            }
        }
        return result;
    }();
    struct slot {
        std::size_t bit, width;   // bit offset in the line, width in bits
    };
public:
    // Record 0 of every line stores an implicit zero in its first delta column, so a transport
    // that owns the line may keep a tag there. The width is 0 when there is no delta column.
    static constexpr slot zero_slot=[] {
        for (std::size_t i=0; i<specs.size(); ++i)
            if (specs[i].how==detail::mode::relative) return slot{layout[i].bit,specs[i].nbits};
        return slot{0,0};
    }();

    // Reserve enough space for a complete raw fallback. Buffers must not overlap. Start dst on a
    // 64-byte boundary so each packed line is one cache line; debug builds assert it.
    [[nodiscard]] static message encode(std::span<unsigned char> dst, std::span<const T> src, pack_counts pays={}) {
        if (!can_encode(dst,src)) return {};
        assert(starts_a_cache_line(dst));
        if (saves_line(src.size()) && pays[src.size()]) {
            if (auto packed=try_pack(dst,src)) return packed;
        }
        return write_raw(dst,src);
    }

    template<class Sink>
    [[nodiscard]] static bool visit(message m, Sink&& sink) {
        if (!valid_size(m)) return false;
        if (m.packed) visit_packed(m,sink);
        else visit_raw(m,sink);
        return true;
    }

    // Writes each field straight into dst. Padding bytes in dst are unspecified afterwards.
    [[nodiscard]] static bool decode(message m, std::span<T> dst) {
        if (dst.size()<m.count || !valid_size(m)) return false;
        if (m.packed) decode_packed(m,dst);
        else copy_raw(m,dst);
        return true;
    }

private:
    static bool can_encode(std::span<unsigned char> dst, std::span<const T> src) {
        return !src.empty() && src.size()<=dst.size()/sizeof(T);
    }

    static constexpr std::size_t packed_size(std::size_t count) {
        return packed_lines(count)*line_size;
    }

    static bool valid_size(message m) {
        if (!m || m.count>SIZE_MAX/sizeof(T)) return false;
        if (!m.packed) return m.bytes.size()==m.count*sizeof(T);
        return saves_line(m.count) && m.bytes.size()==packed_size(m.count);
    }

    // Storage layer. Only this layer walks spans and accesses the wire layout.
    static bool starts_a_cache_line(std::span<unsigned char> dst) {
        return reinterpret_cast<std::uintptr_t>(dst.data())%line_size==0;
    }

    static void copy_raw(message m, std::span<T> dst) {
        std::memcpy(dst.data(),m.bytes.data(),m.bytes.size());
    }

    static message write_raw(std::span<unsigned char> dst, std::span<const T> src) {
        std::memcpy(dst.data(),src.data(),src.size_bytes());
        return {dst.first(src.size_bytes()),src.size(),false};
    }

    // The records of src that go into its first line: how a message is split into lines.
    static std::span<const T> first_line(std::span<const T> src) {
        return src.first(std::min(per_line,src.size()));
    }

    static message try_pack(std::span<unsigned char> dst, std::span<const T> src) {
        const message packed{dst.first(packed_size(src.size())),src.size(),true};
        while (!src.empty()) {
            auto part=first_line(src);
            auto line=dst.first<line_size>();
            if (!pack_line(line,part)) return {};
            const auto end=part.size()*stride;
            std::memset(line.data()+end,0,bases_at-end);
            src=src.subspan(part.size());
            dst=dst.subspan(line_size);
        }
        return packed;
    }

    template<class Sink>
    static void visit_raw(message m, Sink& sink) {
        for (std::size_t i=0;i<m.count;++i)
            sink(detail::load<T>(m.bytes.data()+i*sizeof(T)));
    }

    // Hands each line of a packed message, and the number of records it holds, to use.
    template<class Use>
    static void for_each_line(message m, Use&& use) {
        while (m.count) {
            const auto count=std::min(per_line,m.count);
            use(m.bytes.first<line_size>(),count);
            m.count-=count;
            m.bytes=m.bytes.subspan(line_size);
        }
    }

    template<class Sink>
    static void visit_packed(message m, Sink& sink) {
        for_each_line(m,[&](std::span<const unsigned char,line_size> line, std::size_t count) {
            (void)visit_line(line,count,sink);   // for_each_line never passes a bad count
        });
    }

    static void decode_packed(message m, std::span<T> dst) {
        for_each_line(m,[&](std::span<const unsigned char,line_size> line, std::size_t count) {
            for (std::size_t j=0; j<count; ++j) unpack_into(line,j,dst[j]);
            dst=dst.subspan(count);
        });
    }

    template<std::size_t I, class B>
    static bool put_base(unsigned char* line, const field<I>& value, same<B>*) {
        using F=field<I>;
        if constexpr (std::is_void_v<B>) detail::store(line+layout[I].base,value);
        else {
            if (!std::in_range<detail::int_of<B>>(static_cast<detail::int_of<F>>(value))) return false;
            detail::store(line+layout[I].base,B(value));
        }
        return true;
    }
    template<std::size_t I, class W, class B>
    static bool put_base(unsigned char* line, const field<I>& value, delta<W,B>*) {
        return put_base<I>(line,value,static_cast<same<B>*>(nullptr));
    }
    template<std::size_t I, class B>
    static field<I> get_base(const unsigned char* line, same<B>*) {
        // A bool is read as a byte: any other value than 0 or 1 in a bool object is undefined.
        if constexpr (std::is_same_v<field<I>,bool>) return detail::load<unsigned char>(line+layout[I].base)!=0;
        else if constexpr (std::is_void_v<B>) return detail::load<field<I>>(line+layout[I].base);
        else return field<I>(detail::load<B>(line+layout[I].base));
    }
    template<std::size_t I, class W, class B>
    static field<I> get_base(const unsigned char* line, delta<W,B>*) {
        return get_base<I>(line,static_cast<same<B>*>(nullptr));
    }

    template<std::size_t I>
    static bool put(unsigned char* line, std::size_t j, const field<I>& value, const field<I>& base,
                    std::uint64_t& carry) {
        using F=field<I>;
        using detail::mode;
        constexpr auto s=specs[I];
        constexpr auto bit=layout[I].bit;
        constexpr bool join=joins[I];
        constexpr std::size_t room=stride-bit/8;
        (void)carry;
        auto* record=line+j*stride;
        constexpr column<I>* col=nullptr;
        if constexpr (s.how==mode::shared) {
            // As integers: an enum may define its own ==.
            using V=detail::int_of<F>;
            return j ? static_cast<V>(value)==static_cast<V>(base) : put_base<I>(line,value,col);
        } else if constexpr (s.how==mode::relative) {
            if (!j) {
                detail::store_bits<bit,s.nbits,join,room>(record,0,carry);
                return put_base<I>(line,value,col);
            }
            // Unsigned modular subtraction also handles wraparound, of signed fields too.
            using U=std::make_unsigned_t<F>;
            const U diff=U(U(value)-U(base));
            const auto low=std::uint64_t(diff)&detail::mask(s.nbits);
            // Moving a signed range up to start at zero makes it one unsigned comparison.
            constexpr U bias=s.is_signed ? U(U(1)<<(s.nbits-1)) : U(0);
            if (U(diff+bias)>U(detail::mask(s.nbits))) return false;
            detail::store_bits<bit,s.nbits,join,room>(record,low,carry);
            return true;
        } else if constexpr (s.verbatim) {
            detail::store(record+bit/8,value);
            return true;
        } else {
            const auto v=static_cast<detail::int_of<F>>(value);
            if constexpr (s.limit) {
                if (!detail::within(v,s.limit)) return false;
            } else if constexpr (s.checked) {
                if (!detail::fits(v,s.nbits,s.is_signed)) return false;
            }
            detail::store_bits<bit,s.nbits,join,room>(record,std::uint64_t(v)&detail::mask(s.nbits),carry);
            return true;
        }
    }

    template<std::size_t I>
    static field<I> get(const unsigned char* line, std::size_t j) {
        using F=field<I>;
        using detail::mode;
        constexpr auto s=specs[I];
        constexpr auto bit=layout[I].bit;
        constexpr std::size_t room=stride-bit/8;
        const auto* record=line+j*stride;
        constexpr column<I>* col=nullptr;
        if constexpr (s.how==mode::shared) {
            return get_base<I>(line,col);
        } else if constexpr (s.how==mode::relative) {
            const F base=get_base<I>(line,col);
            const auto low=detail::load_bits<bit,s.nbits,room>(record);
            using U=std::make_unsigned_t<F>;
            return j ? F(U(U(base)+U(detail::extend(low,s.nbits,s.is_signed)))) : base;
        } else if constexpr (s.verbatim) {
            return detail::load<F>(record+bit/8);
        } else {
            const auto low=detail::load_bits<bit,s.nbits,room>(record);
            return static_cast<F>(static_cast<detail::int_of<F>>(detail::extend(low,s.nbits,s.is_signed)));
        }
    }

    template<class Fail>
    static bool pack_records(unsigned char* line, std::span<const T> records, Fail&& fail) {
        auto base=linepack_members(records.front());
        for (std::size_t j=0; j<per_line; ++j) {
            if (j==records.size()) break;
            auto row=linepack_members(records[j]);
            std::uint64_t carry=0;
            if (![&]<std::size_t... I>(std::index_sequence<I...>) {
                return ((put<I>(line,j,std::get<I>(row),std::get<I>(base),carry) || (fail(j,I),false)) && ...);
            }(indices{})) return false;
        }
        return true;
    }

public:
    // Low-level operations for transports that already own their framing.
    // Unlike encode, pack_line does not assert that the line is aligned: a span cannot carry the
    // alignment, so the check would run on the hot path of every build that keeps assert.
    [[nodiscard]] static bool pack_line(std::span<unsigned char,line_size> line, std::span<const T> records) {
        if (records.empty() || records.size()>per_line) return false;
        return pack_records(line.data(),records,[](std::size_t,std::size_t) {});
    }

private:
    static void unpack_into(std::span<const unsigned char,line_size> line, std::size_t j, T& record) {
        auto row=linepack_members(record);
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            ((std::get<I>(row)=get<I>(line.data(),j)),...);
        }(indices{});
    }

    // Does not call unpack_into: one more level of inlining changes what g++ makes of visit_line's callers.
    static T unpack_one(std::span<const unsigned char,line_size> line, std::size_t j) {
        T value{};
        auto row=linepack_members(value);
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            ((std::get<I>(row)=get<I>(line.data(),j)),...);
        }(indices{});
        return value;
    }

public:
    template<class Sink>
    [[nodiscard]] static bool visit_line(std::span<const unsigned char,line_size> line, std::size_t count, Sink&& sink) {
        if (!count || count>per_line) return false;
        for (std::size_t j=0; j<count; ++j) sink(unpack_one(line,j));
        return true;
    }

    // For choosing columns. A transport needs none of it.
    struct report {
        static constexpr std::size_t stride=codec::stride;     // bytes each record takes in a line
        // Bits each column stores per record.
        static constexpr auto width_bits=[] {
            std::array<unsigned,sizeof...(Columns)> result{};
            for (std::size_t i=0; i<result.size(); ++i) result[i]=specs[i].nbits;
            return result;
        }();
        // Bits each record must lose to hold this many per line, counting the gaps that byte-aligned
        // columns leave inside a record. 0 when they already fit.
        static constexpr std::size_t bits_to_lose(std::size_t records) {
            if (!records) return 0;
            const std::size_t available=8*((line_size-base_bytes)/records);
            return placed.end>available ? placed.end-available : 0;
        }
        // Where a message first breaks a claim.
        struct misfit {
            std::size_t record;        // its index in the message
            std::size_t column;        // columns count from 0
            std::string_view member;   // its name in LINEPACK_MEMBERS
        };
        // Packs the message's lines into scratch storage, as encode would. Empty when every
        // record keeps every claim, whether or not encode would choose to pack.
        static std::optional<misfit> first_misfit(std::span<const T> records) {
            unsigned char scratch[line_size];
            std::optional<misfit> found;
            for (auto rest=records; !found && !rest.empty(); rest=rest.subspan(first_line(rest).size())) {
                pack_records(scratch,first_line(rest),[&](std::size_t j, std::size_t column) {
                    const auto names=linepack_member_names(static_cast<const T*>(nullptr));
                    found=misfit{records.size()-rest.size()+j,column,detail::nth_name(names,column)};
                });
            }
            return found;
        }
    };
};

namespace detail {
template<class F> struct lossless_column { using type=F; };
template<> struct lossless_column<bool> { using type=bits<1>; };
template<class T, class Refs> struct lossless;
template<class T, class... F> struct lossless<T,std::tuple<F&...>> {
    using type=codec<T,typename lossless_column<F>::type...>;
};
template<class T> struct lossless<T,std::tuple<>> {
    static_assert(declared<T>, LINEPACK_UNDECLARED);
    struct type {};
};
}
template<class T>
struct codec<T> : detail::lossless<T,detail::members_t<T>>::type {};
// A wrong count is reported once. Standing in the lossless codec keeps every later use of the
// name from adding errors of its own.
template<class T, class... Columns> requires (sizeof...(Columns)>0 && detail::miscounted<T,Columns...>)
struct codec<T,Columns...> : codec<T> {
    static_assert(!detail::miscounted<T,Columns...>, LINEPACK_MISCOUNTED);
};
#undef LINEPACK_UNDECLARED

// tuned<Usual,...>: Usual is the record count the sender mostly sends in one message. It keeps
// Usual records in as few lines as the minimum widths allow, then shares the bytes left over
// among the rest<> columns, a byte each in turn. It never widens so far that no count could save
// a line, if the minimum widths could save one. The result is a plain codec chosen at compile
// time: both sides name the same alias and nothing is decided at run time.
namespace detail {
template<class C> struct floor_of { using type=C; };
template<class W> struct floor_of<rest<W>> { using type=W; };
template<class W, class B> struct floor_of<delta<rest<W>,B>> { using type=delta<W,B>; };
template<bool is_signed, unsigned N> using sized=std::conditional_t<is_signed,sbits<N>,bits<N>>;
template<class C, unsigned N> struct widened { using type=C; };
template<class W, unsigned N> struct widened<rest<W>,N> { using type=sized<width_of<W>.is_signed,N>; };
template<class W, class B, unsigned N> struct widened<delta<rest<W>,B>,N> {
    using type=delta<sized<width_of<W>.is_signed,N>,B>;
};
constexpr unsigned widest_rest=56;   // a field may start inside a byte and must load as 64 bits

template<std::size_t Usual, class T, class Indices, class... Columns> struct tune;
template<std::size_t Usual, class T, std::size_t... I, class... Columns>
struct tune<Usual,T,std::index_sequence<I...>,Columns...> {
    static_assert(Usual>0, "the usual message holds at least one record");
    using refs=members_t<T>;
    template<std::size_t J> using field=std::remove_reference_t<std::tuple_element_t<J,refs>>;
    static constexpr std::size_t line_size=64;
    static constexpr auto widths=[] {
        std::array specs{spec_of<typename floor_of<Columns>::type,field<I>>...};
        constexpr std::array grow{grows<Columns>...};
        constexpr std::array<unsigned,sizeof...(Columns)> full{unsigned(8*sizeof(field<I>))...};
        std::array<unsigned,sizeof...(Columns)> result{};
        std::size_t bases=0;
        for (std::size_t i=0; i<result.size(); ++i) {
            result[i]=specs[i].nbits;
            bases+=specs[i].base;
        }
        const std::size_t record=place(specs).end;
        if (!record) return result;                                 // codec<> reports the empty record
        const std::size_t room=line_size-bases;
        const std::size_t most=room/((record+7)/8);                 // records per line at the minimum widths
        if (!most) return result;                                   // codec<> reports the oversized record
        const std::size_t lines=1+(Usual-1)/most;                   // fewest lines for the usual message
        // A line saves over raw only if it holds more records than raw fits in 64 bytes, so
        // a short usual message must not loosen the layout down to that.
        const std::size_t beats_raw=line_size/sizeof(T)+1;
        std::size_t per_line=1+(Usual-1)/lines;                     // the loosest layout that keeps them
        if (beats_raw<=most) per_line=std::max(per_line,beats_raw);
        const std::size_t available=8*(room/per_line);
        for (bool gave=true; gave;) {
            gave=false;
            for (std::size_t i=0; i<result.size(); ++i) {
                const unsigned limit=std::min(widest_rest,specs[i].how==mode::relative ? full[i]-1 : full[i]);
                if (!grow[i] || result[i]+8>limit) continue;
                auto wider=specs;
                wider[i].nbits+=8;
                if (place(wider).end>available) continue;
                specs=wider;
                result[i]+=8;
                gave=true;
            }
        }
        return result;
    }();
    using type=codec<T,typename widened<Columns,widths[I]>::type...>;
    using narrowest=codec<T,typename floor_of<Columns>::type...>;
    static_assert(Usual*sizeof(T)<=line_size || type::saves_line(Usual)
                  || !narrowest::saves_line(narrowest::per_line),
        "packing the usual message never saves a line with these columns, though it would at other "
        "counts: narrow a column or choose another usual count");
};
// Columns that cannot be tuned at all are reported from a function body, so that clang too goes on
// with a usable type and adds no errors of its own.
template<class T, class... Columns> consteval auto refuse_to_tune() {
    static_assert(!miscounted<T,Columns...>, LINEPACK_MISCOUNTED);
    static_assert((!limit_lost<Columns> && ...), LINEPACK_LIMIT_LOST);
    return std::type_identity<codec<T>>{};
}
template<bool Refused, std::size_t Usual, class T, class... Columns>
struct tune_unless : tune<Usual,T,std::index_sequence_for<Columns...>,Columns...> {};
template<std::size_t Usual, class T, class... Columns>
struct tune_unless<true,Usual,T,Columns...> {
    using type=typename decltype(refuse_to_tune<T,Columns...>())::type;
};
}
template<std::size_t Usual, class T, class... Columns>
using tuned=typename detail::tune_unless<
    detail::miscounted<T,Columns...> || (detail::limit_lost<Columns> || ...),Usual,T,Columns...>::type;

#undef LINEPACK_MISCOUNTED
#undef LINEPACK_LIMIT_LOST
} // namespace linepack
