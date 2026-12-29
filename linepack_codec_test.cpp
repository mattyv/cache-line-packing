#include "linepack.h"
#include <array>
#include <cassert>
#include <cstdint>

struct Tick {
    uint64_t time, id, price;
    uint32_t size;
    uint8_t kind, side;
    bool operator==(const Tick&) const = default;
};
LINEPACK_MEMBERS(Tick,time,id,price,size,kind,side)
using Ticks=linepack::codec<Tick,linepack::delta<uint16_t>,linepack::delta<int16_t>,uint32_t,uint16_t,uint8_t,uint8_t>;
static_assert(Ticks::report::stride==12 && Ticks::per_line==4 && sizeof(Tick)==32);

struct Quote {
    int64_t price;
    uint32_t volume;
    uint32_t symbol;
    bool operator==(const Quote&) const = default;
};
LINEPACK_MEMBERS(Quote,price,volume,symbol)
using Quotes=linepack::codec<Quote,int32_t,uint16_t,uint16_t>;
static_assert(Quotes::report::stride==8 && Quotes::per_line==8);

struct Snapshot {
    uint64_t seq, bid, ask, low, high, last, volume, bid_qty, ask_qty;
    bool operator==(const Snapshot&) const = default;
};
LINEPACK_MEMBERS(Snapshot,seq,bid,ask,low,high,last,volume,bid_qty,ask_qty)
using Snapshots=linepack::codec<Snapshot,uint64_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint64_t,uint16_t,uint16_t>;
static_assert(sizeof(Snapshot)==72 && Snapshots::report::stride==40 && Snapshots::per_line==1);

// Records from four unrelated fields, declared as the README shows.
struct SensorSample {
    uint64_t time_us;
    uint16_t channel;
    int16_t temperature;
    float volts;
    bool alarm;
    bool operator==(const SensorSample&) const = default;
};
LINEPACK_MEMBERS(SensorSample,time_us,channel,temperature,volts,alarm)
using Sensors=linepack::codec<SensorSample,
    linepack::delta<uint16_t>,linepack::upto<63>,linepack::delta<linepack::sbits<8>>,float,linepack::bits<1>>;

// Member initialisers, a signed enum and a char.
enum class Team : int8_t { none=-1, red, blue };
struct Entity {
    uint32_t id=0;
    int32_t x=0, y=0;
    uint8_t health=100;
    Team team=Team::none;
    char tag='?';
    bool operator==(const Entity&) const = default;
};
LINEPACK_MEMBERS(Entity,id,x,y,health,team,tag)
using Entities=linepack::codec<Entity,
    linepack::delta<uint16_t>,linepack::delta<int16_t>,linepack::delta<int16_t>,
    linepack::upto<100>,linepack::sbits<2>,linepack::bits<7>>;

// Every other character type, with checked columns and narrowed first values.
struct TraceSpan {
    uint64_t start_ns;
    uint32_t duration_ns, thread;
    char8_t phase;
    char16_t category;
    char32_t code;
    wchar_t mark;
    bool operator==(const TraceSpan&) const = default;
};
LINEPACK_MEMBERS(TraceSpan,start_ns,duration_ns,thread,phase,category,code,mark)
using Traces=linepack::codec<TraceSpan,
    linepack::delta<uint32_t>,linepack::upto<1'000'000>,linepack::same<uint16_t>,linepack::bits<7>,
    linepack::same<char8_t>,linepack::delta<uint8_t,uint16_t>,uint8_t>;

struct Vertex {
    int32_t x, y, z;
    std::array<uint8_t,4> colour;
    uint16_t face;
    bool operator==(const Vertex&) const = default;
};
LINEPACK_MEMBERS(Vertex,x,y,z,colour,face)
using Vertices=linepack::codec<Vertex,
    linepack::delta<int16_t>,linepack::delta<int16_t>,linepack::delta<int16_t>,
    std::array<uint8_t,4>,linepack::same<uint8_t>>;

// A record is declared beside itself: in a namespace, or around the class that holds it. One
// declaration serves every codec for it. A trailing semicolon is allowed.
namespace shop::stock {
struct Entry {
    uint32_t item;
    uint16_t left;
    bool operator==(const Entry&) const = default;
};
LINEPACK_MEMBERS(Entry,item,left);
}
struct Warehouse {
    struct Entry {
        uint32_t item, shelf;
        bool operator==(const Entry&) const = default;
    };
};
LINEPACK_MEMBERS(Warehouse::Entry,item,shelf)
using StockNarrow=linepack::codec<shop::stock::Entry,linepack::delta<uint8_t>,uint8_t>;
using StockWide=linepack::codec<shop::stock::Entry,linepack::delta<uint16_t>,uint16_t>;
using Shelves=linepack::codec<Warehouse::Entry,linepack::delta<uint8_t>,linepack::same<uint8_t>>;

// Encodes, decodes and visits src, expecting the given form.
template<class C, class T, std::size_t N> void round_trips(const T (&src)[N], bool packed) {
    alignas(64) unsigned char bytes[N*sizeof(T)];
    T out[N]{};
    const auto m=C::encode(bytes,src);
    assert(m && m.count==N && m.packed==packed);
    assert(m.bytes.size()==(packed ? C::packed_lines(N)*C::line_size : sizeof src));
    assert(C::decode(m,out) && std::equal(src,src+N,out));
    std::size_t i=0;
    assert(C::visit(m,[&](const T& v) { assert(v==src[i]); ++i; }) && i==N);
}

static void check_records_from_four_fields() {
    SensorSample sensor[8];
    for (unsigned i=0; i<8; ++i) sensor[i]={5'000'000+i*250,uint16_t(i),int16_t(-40+int(i)),3.3f,i==5};
    round_trips<Sensors>(sensor,true);
    sensor[1].temperature=int16_t(sensor[0].temperature-128); round_trips<Sensors>(sensor,true);
    --sensor[1].temperature; round_trips<Sensors>(sensor,false);

    Entity entity[9];
    for (unsigned i=0; i<9; ++i) entity[i]={100+i,-5000+int(i),7000-int(i),uint8_t(90+i),Team(int(i%3)-1),char('a'+i)};
    round_trips<Entities>(entity,true);
    entity[2].tag=char(-1); round_trips<Entities>(entity,false);

    TraceSpan span[6];
    for (unsigned i=0; i<6; ++i) span[i]={1'000'000'000ULL+i*90,500+i,4242,u8'B',u'x',char32_t(65000+i),L'!'};
    round_trips<Traces>(span,true);
    span[3].category=u'y'; round_trips<Traces>(span,false); span[3].category=u'x';
    span[3].category=char16_t(300); round_trips<Traces>(span,false); span[3].category=u'x';
    for (auto& s : span) s.code=U'\U0001F600';   // the line's first code no longer fits 16 bits
    round_trips<Traces>(span,false);

    Vertex vertex[10];
    for (int i=0; i<10; ++i) vertex[i]={100000+i,-100000-i,i*3-9,{1,2,3,uint8_t(i)},200};
    round_trips<Vertices>(vertex,true);
    for (auto& v : vertex) v.face=256;
    round_trips<Vertices>(vertex,false);
}

static void check_declarations_in_scopes() {
    shop::stock::Entry stock[15];
    for (unsigned i=0; i<15; ++i) stock[i]={5000+i,uint16_t(200+i)};
    round_trips<StockNarrow>(stock,true);
    round_trips<StockWide>(stock,true);
    Warehouse::Entry shelf[16];
    for (unsigned i=0; i<16; ++i) shelf[i]={90+i,3};
    round_trips<Shelves>(shelf,true);
}

// Signed fields in delta<> use modular arithmetic: the range is relative to the line's first value.
struct Signed {
    int32_t v;
    int64_t w;
    char letter;
    signed char level;
    bool operator==(const Signed&) const = default;
};
LINEPACK_MEMBERS(Signed,v,w,letter,level)
using Signeds=linepack::codec<Signed,
    linepack::delta<linepack::sbits<8>>,linepack::delta<uint8_t>,linepack::delta<linepack::sbits<4>>,linepack::same<>>;

static void check_signed_deltas() {
    Signed s[8];
    for (auto& x : s) x={1000,-7,'m',-3};
    auto& other=s[1];
    const auto packs=[&](bool expected) { round_trips<Signeds>(s,expected); };
    packs(true);
    other.v=1127; packs(true); other.v=1128; packs(false);
    other.v=872; packs(true); other.v=871; packs(false); other.v=1000;
    other.w=248; packs(true); other.w=249; packs(false); other.w=-8; packs(false); other.w=-7;
    other.letter='m'+7; packs(true); other.letter='m'+8; packs(false); other.letter='m'-8; packs(true); other.letter='m';
    other.level=-2; packs(false); other.level=-3;
    // Across the ends of the types.
    for (auto& x : s) x={INT32_MAX,INT64_MAX,char(127),-3};
    other={INT32_MIN,INT64_MIN,char(-128),-3};
    packs(true);
}

// Enums over character and bool types narrow and share like any other.
enum class Mark : char { none, set='s' };
enum class Flag : bool { off, on };
struct Marked { Mark mark, shared; Flag flag; uint64_t n; bool operator==(const Marked&) const = default; };
LINEPACK_MEMBERS(Marked,mark,shared,flag,n)
using Markeds=linepack::codec<Marked,linepack::upto<Mark::set>,linepack::same<>,linepack::bits<1>,linepack::delta<uint8_t>>;

static void check_enums_over_characters() {
    Marked src[8];
    for (unsigned i=0; i<8; ++i) src[i]={i%2 ? Mark::set : Mark::none,Mark::set,Flag(i%2==0),100+i};
    round_trips<Markeds>(src,true);
    src[3].mark=Mark(-1); round_trips<Markeds>(src,false);
}

// Zero counts and messages that were never encoded.
static void check_refusals() {
    static_assert(Sensors::packed_lines(0)==0 && !Sensors::saves_line(0) && Sensors::report::bits_to_lose(0)==0);
    assert(Sensors::report::first_unfit_column({})==5);
    alignas(64) unsigned char bytes[8*sizeof(SensorSample)]{};
    alignas(64) unsigned char line[64]{};
    SensorSample src[8]{}, out[8];
    const auto ignore=[](const SensorSample&) {};
    assert(!Sensors::encode(bytes,{}));
    assert(!Sensors::pack_line(line,{}));
    assert(!Sensors::visit_line(line,0,ignore));
    assert(!Sensors::visit_line(line,Sensors::per_line+1,ignore));
    const auto good=Sensors::encode(bytes,src);
    assert(good.packed);
    const auto refused=[&](linepack::message m) { return !Sensors::visit(m,ignore) && !Sensors::decode(m,out); };
    assert(refused({good.bytes,0,true}));
    assert(!Sensors::saves_line(2) && refused({good.bytes.first(64),2,true}));   // packed, though nothing is saved
    assert(refused({good.bytes.first(good.bytes.size()-1),8,true}));
    assert(refused({good.bytes,8,false}));
    assert(refused({good.bytes,SIZE_MAX,true}));
    assert(refused({good.bytes,SIZE_MAX,false}));
    assert(!Sensors::decode(good,{out,7}));
}

int main() {
    check_records_from_four_fields();
    check_declarations_in_scopes();
    check_signed_deltas();
    check_enums_over_characters();
    check_refusals();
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
