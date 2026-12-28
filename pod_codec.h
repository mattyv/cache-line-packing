#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>

// Structured binding checks the aggregate's field count at compile time.
#define POD_MEMBERS(...) [](auto& pod_record_) { \
    auto& [__VA_ARGS__]=pod_record_; \
    return std::tie(__VA_ARGS__); \
}

namespace pod {

// A delta is relative to the first record in this cache line.
template<class Wire> struct delta {};

struct message {
    std::span<const unsigned char> bytes;
    std::size_t count;
    bool packed;
    explicit operator bool() const { return count != 0; }
};

namespace detail {
template<class W> struct storage { using type = W; };
template<class W> struct storage<delta<W>> { using type = W; };
template<class W> using wire = typename storage<W>::type;
template<class W> constexpr bool relative = !std::is_same_v<W,wire<W>>;
template<class V> V load(const unsigned char* p) {
    V v;
    std::memcpy(&v,p,sizeof v);
    return v;
}
template<class V> void store(unsigned char* p, V v) {
    std::memcpy(p,&v,sizeof v);
}
}

// Members returns a tuple of references to each field in wire order.
template<class T, auto Members, class... Columns>
struct codec {
    static_assert(std::is_trivial_v<T> && std::is_standard_layout_v<T>);
    using refs = decltype(Members(std::declval<T&>()));
    static_assert(sizeof...(Columns)>0 && std::tuple_size_v<refs> == sizeof...(Columns));
    static constexpr std::size_t line_size=64;
    static constexpr std::size_t stride=(sizeof(detail::wire<Columns>)+...);
private:
    using indices=std::index_sequence_for<Columns...>;
    template<std::size_t I> using field=std::remove_reference_t<std::tuple_element_t<I,refs>>;
    struct offsets {
        std::size_t slot, base;
    };
    // Pack slots from the front, then place all full-width bases at the end.
    static constexpr auto layout=[]<std::size_t... I>(std::index_sequence<I...>) {
        static_assert((std::is_lvalue_reference_v<std::tuple_element_t<I,refs>> && ...));
        constexpr std::size_t bases=((detail::relative<Columns> ? sizeof(field<I>) : 0)+...);
        static_assert(bases+stride<=line_size, "one compressed record must fit in one line");
        std::size_t slot=0, base=line_size-bases;
        auto next=[&](std::size_t width, std::size_t full) {
            offsets result{slot,base};
            slot+=width;
            base+=full;
            return result;
        };
        return std::array{next(sizeof(detail::wire<Columns>),detail::relative<Columns> ? sizeof(field<I>) : 0)...};
    }(indices{});

public:
    static constexpr std::size_t per_line=layout[0].base/stride;

    // Reserve enough space for a complete raw fallback. Buffers must not overlap.
    static message encode(std::span<unsigned char> dst, std::span<const T> src) {
        if (!can_encode(dst,src)) return {};
        if (saves_line(src.size())) {
            if (auto packed=try_pack(dst,src)) return packed;
        }
        return write_raw(dst,src);
    }

    template<class Sink>
    static bool visit(message m, Sink&& sink) {
        if (!valid_size(m)) return false;
        if (m.packed) visit_packed(m,sink);
        else visit_raw(m,sink);
        return true;
    }

    static bool decode(message m, std::span<T> dst) {
        if (dst.size()<m.count) return false;
        return visit(m,write_records(dst));
    }

private:
    static bool can_encode(std::span<unsigned char> dst, std::span<const T> src) {
        return !src.empty() && src.size()<=dst.size()/sizeof(T);
    }

    static constexpr std::size_t packed_lines(std::size_t count) {
        return 1+(count-1)/per_line;
    }

    static constexpr bool saves_line(std::size_t count) {
        return packed_lines(count)<1+(count*sizeof(T)-1)/line_size;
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
    static auto write_records(std::span<T> dst) {
        return [out=dst.begin()](const T& v) mutable { *out++=v; };
    }

    static message write_raw(std::span<unsigned char> dst, std::span<const T> src) {
        std::memcpy(dst.data(),src.data(),src.size_bytes());
        return {dst.first(src.size_bytes()),src.size(),false};
    }

    static message try_pack(std::span<unsigned char> dst, std::span<const T> src) {
        const message packed{dst.first(packed_size(src.size())),src.size(),true};
        while (!src.empty()) {
            auto part=src.first(std::min(per_line,src.size()));
            auto line=dst.first<line_size>();
            if (!pack_line(line,part)) return {};
            const auto end=part.size()*stride;
            std::memset(line.data()+end,0,layout[0].base-end);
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

    template<class Sink>
    static void visit_packed(message m, Sink& sink) {
        while (m.count) {
            const auto count=std::min(per_line,m.count);
            visit_line(m.bytes.first<line_size>(),count,sink);
            m.count-=count;
            m.bytes=m.bytes.subspan(line_size);
        }
    }

    template<std::size_t I, class C>
    static bool put(unsigned char* line, std::size_t j, field<I> value, field<I> base) {
        using F=field<I>;
        using W=detail::wire<C>;
        constexpr auto where=layout[I];
        auto* dst=line+j*stride+where.slot;
        if constexpr (detail::relative<C>) {
            static_assert(std::is_unsigned_v<F> && std::is_integral_v<W> &&
                          !std::is_same_v<W,bool> && sizeof(W)<sizeof(F));
            if (!j) {
                detail::store(line+where.base,value);
                detail::store(dst,W{});
                return true;
            }
            // Unsigned modular subtraction also handles counter wraparound.
            const F diff=F(value-base);
            const W small=W(diff);
            if (F(small)!=diff) return false;
            detail::store(dst,small);
        } else if constexpr (std::is_same_v<W,F>) {
            detail::store(dst,value);
        } else {
            static_assert(std::is_integral_v<W> && std::is_integral_v<F> && sizeof(W)<=sizeof(F));
            if (!std::in_range<W>(value)) return false;
            detail::store(dst,W(value));
        }
        return true;
    }

    template<std::size_t I, class C>
    static field<I> get(const unsigned char* line, std::size_t j) {
        using F=field<I>;
        constexpr auto where=layout[I];
        auto value=detail::load<detail::wire<C>>(line+j*stride+where.slot);
        if constexpr (detail::relative<C>) {
            const F base=detail::load<F>(line+where.base);
            return j ? F(base+F(value)) : base;
        } else return F(value);
    }

public:
    // Low-level operations for transports that already own their framing.
    static bool pack_line(std::span<unsigned char,line_size> line, std::span<const T> records) {
        if (records.empty() || records.size()>per_line) return false;
        auto base=Members(records.front());
        for (std::size_t j=0; j<per_line; ++j) {
            if (j==records.size()) break;
            auto row=Members(records[j]);
            if (![&]<std::size_t... I>(std::index_sequence<I...>) {
                return (put<I,Columns>(line.data(),j,std::get<I>(row),std::get<I>(base)) && ...);
            }(indices{})) return false;
        }
        return true;
    }

private:
    static T unpack_one(std::span<const unsigned char,line_size> line, std::size_t j) {
        T value{};
        auto row=Members(value);
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            ((std::get<I>(row)=get<I,Columns>(line.data(),j)),...);
        }(indices{});
        return value;
    }

public:
    template<class Sink>
    static bool visit_line(std::span<const unsigned char,line_size> line, std::size_t count, Sink&& sink) {
        if (!count || count>per_line) return false;
        for (std::size_t j=0; j<count; ++j) sink(unpack_one(line,j));
        return true;
    }

};

} // namespace pod
