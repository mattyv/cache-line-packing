#include "pod_codec.h"
#include <cassert>
#include <cstdint>

struct Tick {
    uint64_t time, id, price;
    uint32_t size;
    uint8_t kind, side;
    bool operator==(const Tick&) const = default;
};
using Ticks=pod::codec<Tick,POD_MEMBERS(time,id,price,size,kind,side),
    pod::delta<uint16_t>,pod::delta<int16_t>,uint32_t,uint16_t,uint8_t,uint8_t>;
static_assert(Ticks::stride==12 && Ticks::per_line==4 && sizeof(Tick)==32);

struct Quote {
    int64_t price;
    uint32_t volume;
    uint32_t symbol;
    bool operator==(const Quote&) const = default;
};
using Quotes=pod::codec<Quote,POD_MEMBERS(price,volume,symbol),int32_t,uint16_t,uint16_t>;
static_assert(Quotes::stride==8 && Quotes::per_line==8);

struct Snapshot {
    uint64_t seq, bid, ask, low, high, last, volume, bid_qty, ask_qty;
    bool operator==(const Snapshot&) const = default;
};
using Snapshots=pod::codec<Snapshot,POD_MEMBERS(seq,bid,ask,low,high,last,volume,bid_qty,ask_qty),
    uint64_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint64_t,uint16_t,uint16_t>;
static_assert(sizeof(Snapshot)==72 && Snapshots::stride==40 && Snapshots::per_line==1);

int main() {
    alignas(64) unsigned char bytes[1024];
    Snapshot snapshot{UINT64_MAX,100,101,90,110,100,1ULL<<40,20,21}, result{};
    auto one=Snapshots::encode(bytes,{&snapshot,1});
    assert(one.packed && one.bytes.size()==64);
    assert(Snapshots::decode(one,{&result,1}) && result==snapshot);
    snapshot.ask_qty=65536;
    one=Snapshots::encode(bytes,{&snapshot,1});
    assert(!one.packed && one.bytes.size()==72);
    assert(Snapshots::decode(one,{&result,1}) && result==snapshot);

    Tick src[32]{}, dst[32]{};
    for (unsigned i=0;i<32;++i)
        src[i]={100000+i,70000-i,UINT32_MAX-i,UINT16_MAX-i,uint8_t(i),uint8_t(i%2)};
    src[1].id=src[0].id-32768;
    src[2].id=src[0].id+32767;
    src[3].time=src[0].time+65535;
    auto check=[&](unsigned n,bool packed) {
        auto m=Ticks::encode(bytes,{src,n});
        assert(m && m.count==n && m.packed==packed);
        assert(m.bytes.size()==(packed ? (n+3)/4*64 : n*sizeof(Tick)));
        assert(Ticks::decode(m,dst) && std::equal(src,src+n,dst));
        unsigned i=0;
        assert(Ticks::visit(m,[&](Tick t){assert(i<n && src[i++]==t);}));
        assert(i==n);
        assert(!Ticks::decode(m,{dst,n-1}));
        m.bytes=m.bytes.first(m.bytes.size()-1);
        assert(!Ticks::decode(m,dst));
    };
    assert(!Ticks::encode(bytes,{}));
    assert(!Ticks::encode({bytes,1023},src));
    for (unsigned n=1;n<=32;++n) check(n,n>2);
    --src[1].id; check(32,false); ++src[1].id;
    ++src[2].id; check(32,false); --src[2].id;
    ++src[3].time; check(32,false); --src[3].time;
    src[31].size=65536; check(32,false); src[31].size=50;
    src[31].price=UINT64_MAX; check(32,false); src[31].price=100;
    src[0].time=UINT64_MAX; src[1].time=0; src[2].time=1; src[3].time=2;
    check(4,true);
    Quote quotes[9]{}, copy[9]{};
    quotes[0]={INT32_MIN,65535,11};
    quotes[8]={INT32_MAX,0,12};
    for (unsigned n : {4u,5u,8u,9u}) {
        auto m=Quotes::encode(bytes,{quotes,n});
        assert(m && m.packed==(n>4));
        assert(Quotes::decode(m,copy) && std::equal(quotes,quotes+n,copy));
    }
    --quotes[0].price;
    assert(!Quotes::encode(bytes,quotes).packed);
}
