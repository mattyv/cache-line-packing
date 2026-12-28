#include "pod_codec.h"

// Pre-parsed fields, deliberately ordered differently from either ring layout.
struct Fields {
    uint64_t ts, id, val;
    uint32_t qty;
    uint8_t kind, side;
};
using Source = array<Fields,max_updates>;
struct RawLine { Update pair[2]; };
static_assert(sizeof(RawLine)==sizeof(Line));
using FieldCodec = pod::codec<Fields,POD_MEMBERS(ts,id,val,qty,kind,side),
    pod::delta<uint16_t>,pod::delta<int16_t>,uint32_t,uint16_t,uint8_t,uint8_t>;
static_assert(FieldCodec::per_line==4 && FieldCodec::stride==sizeof(Slot));

static Source parsed(const Message& msg) {
    Source fields{};
    for (unsigned i=0; i<msg[0].count; ++i) {
        const auto& m=msg[i];
        fields[i]={m.ts,m.id,m.val,m.qty,m.kind,m.side};
    }
    return fields;
}

// Fixed mailboxes always start at zero. Only the ring can wrap.
static auto& line_at(auto& buf, uint64_t index) {
    return buf[buf.size()==capacity ? index%capacity : index];
}

// Mailbox and ring framing. Only this layer reads and writes the in-band tag.
// Start the destination object's lifetime in the reserved storage.
// Nothing is published until either the packed write or the full fallback finishes.
template<bool generic=false>
[[gnu::noinline]] static unsigned construct(auto& buf, uint64_t pos, const Source& fields,
                                            unsigned n, bool pack) {
    if (pack && n>2) {
        for (unsigned i=0; i<n; i+=4) {
            auto& line=line_at(buf,pos+i/4);
            auto* block=::new (line.bytes) Packed;
            if constexpr (generic) {
                const auto count=min<size_t>(n-i,FieldCodec::per_line);
                if (!FieldCodec::pack_line(line.bytes,{fields.data()+i,count})) goto raw;
                // The first timestamp delta is implicitly zero. Reuse it for the existing tag.
                if (!i) block->slots[0].dt=flag|n;
                continue;
            }
            const auto ts=fields[i].ts, id=fields[i].id;
            block->ts=ts;
            block->id=id;
            for (unsigned j=0; j<4 && i+j<n; ++j) {
                const auto& m=fields[i+j];
                auto dt=m.ts-ts, di=m.id-id;
                if (dt>UINT16_MAX || di+32768>UINT16_MAX ||
                    m.val>UINT32_MAX || m.qty>UINT16_MAX) goto raw;
                block->slots[j]={uint16_t(i+j ? dt : flag|n),int16_t(di),uint32_t(m.val),
                                 uint16_t(m.qty),m.kind,m.side};
            }
        }
        return (n+3)/4;
    }
raw:
    for (unsigned i=0; i<n; i+=2) {
        auto* block=::new (line_at(buf,pos+i/2).bytes) RawLine;
        for (unsigned j=0; j<2 && i+j<n; ++j) {
            const auto& m=fields[i+j];
            block->pair[j]={uint16_t(i+j ? 0 : n),m.kind,m.side,m.qty,m.ts,m.id,m.val};
        }
    }
    return (n+1)/2;
}

template<bool generic=false, class Sink>
static unsigned visit_fields(const auto& buf, uint64_t pos, Sink consume) {
    uint16_t tag;
    memcpy(&tag,line_at(buf,pos).bytes,sizeof tag);
    const unsigned n=tag & ~flag;
    if (!n || n>max_updates) abort();
    if (!(tag & flag)) {
        for (unsigned i=0; i<n; i+=2) {
            const auto* block=launder(reinterpret_cast<const RawLine*>(line_at(buf,pos+i/2).bytes));
            for (unsigned j=0; j<2 && i+j<n; ++j) {
                const auto& m=block->pair[j];
                consume(m.ts,m.id,m.val,m.qty,m.kind,m.side);
            }
        }
        return (n+1)/2;
    }
    for (unsigned i=0; i<n; i+=4) {
        const auto& line=line_at(buf,pos+i/4);
        if constexpr (generic) {
            const auto count=min<size_t>(n-i,FieldCodec::per_line);
            FieldCodec::visit_line(line.bytes,count,[&](const Fields& f) {
                consume(f.ts,f.id,f.val,f.qty,f.kind,f.side);
            });
            continue;
        }
        const auto* block=launder(reinterpret_cast<const Packed*>(line.bytes));
        for (unsigned j=0; j<4 && i+j<n; ++j) {
            const auto& s=block->slots[j];
            consume(block->ts+(j ? s.dt : 0),block->id+s.di,uint64_t(s.val),
                    uint32_t(s.qty),s.kind,s.side);
        }
    }
    return (n+3)/4;
}

template<bool generic=false>
[[gnu::noinline]] static unsigned read_in_place(const auto& buf, uint64_t pos) {
    return visit_fields<generic>(buf,pos,[](uint64_t ts,uint64_t id,uint64_t val,
                                   uint32_t qty,uint8_t kind,uint8_t side) {
        // Require actual register values without adding a checksum or stores.
        asm volatile("" : : "r"(ts),"r"(id),"r"(val),"r"(qty),"r"(kind),"r"(side));
    });
}

template<bool generic=false>
static void verify_direct(const auto& buf, uint64_t pos, const Message& expected, bool packed) {
    unsigned i=0;
    uint16_t tag;
    memcpy(&tag,line_at(buf,pos).bytes,sizeof tag);
    assert(tag==(expected[0].count | (packed ? flag : 0)));
    visit_fields<generic>(buf,pos,[&](uint64_t ts,uint64_t id,uint64_t val,uint32_t qty,uint8_t kind,uint8_t side) {
        assert(i<expected[0].count);
        Update actual{uint16_t(i ? 0 : expected[0].count),kind,side,qty,ts,id,val};
        assert(actual==expected[i]);
        ++i;
    });
    assert(i==expected[0].count);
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
