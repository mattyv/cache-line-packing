#include "linepack.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <random>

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

// Every other kind of record the declaration has to check: final, not an aggregate, one member,
// an alias for a templated type, and many members.
struct Lone final { uint32_t only; };
LINEPACK_MEMBERS(Lone,only)
class Built {
public:
    Built()=default;
    explicit Built(uint32_t start) : first(start) {}
    uint32_t first=0;
    uint16_t second=0;
};
LINEPACK_MEMBERS(Built,first,second)
template<class A, class B> struct Two { A left; B right; };
using Mixed=Two<uint32_t,uint16_t>;
LINEPACK_MEMBERS(Mixed,left,right)
struct Flags {
    bool f0,f1,f2,f3,f4,f5,f6,f7,f8,f9,f10,f11,f12,f13,f14,f15,
         f16,f17,f18,f19,f20,f21,f22,f23,f24,f25,f26,f27,f28,f29,f30,f31;
};
LINEPACK_MEMBERS(Flags,f0,f1,f2,f3,f4,f5,f6,f7,f8,f9,f10,f11,f12,f13,f14,f15,
                 f16,f17,f18,f19,f20,f21,f22,f23,f24,f25,f26,f27,f28,f29,f30,f31)
// The most members that LINEPACK_MEMBERS takes.
struct Longest { bool m0,m1,m2,m3,m4,m5,m6,m7,m8,m9,m10,m11,m12,m13,m14,
    m15,m16,m17,m18,m19,m20,m21,m22,m23,m24,m25,m26,m27,m28,m29,
    m30,m31,m32,m33,m34,m35,m36,m37,m38,m39,m40,m41,m42,m43,m44,
    m45,m46,m47,m48,m49,m50,m51,m52,m53,m54,m55,m56,m57,m58,m59,
    m60,m61,m62,m63,m64,m65,m66,m67,m68,m69,m70,m71,m72,m73,m74,
    m75,m76,m77,m78,m79,m80,m81,m82,m83,m84,m85; };
LINEPACK_MEMBERS(Longest,m0,m1,m2,m3,m4,m5,m6,m7,m8,m9,m10,m11,m12,m13,m14,
    m15,m16,m17,m18,m19,m20,m21,m22,m23,m24,m25,m26,m27,m28,m29,
    m30,m31,m32,m33,m34,m35,m36,m37,m38,m39,m40,m41,m42,m43,m44,
    m45,m46,m47,m48,m49,m50,m51,m52,m53,m54,m55,m56,m57,m58,m59,
    m60,m61,m62,m63,m64,m65,m66,m67,m68,m69,m70,m71,m72,m73,m74,
    m75,m76,m77,m78,m79,m80,m81,m82,m83,m84,m85)
static_assert(std::tuple_size_v<decltype(linepack_members(std::declval<Longest&>()))> == 86);
static_assert(linepack::codec<Lone>::per_line==16 && linepack::codec<Built>::per_line==10);
static_assert(linepack::codec<Mixed>::per_line==10 && linepack::codec<Flags>::per_line==16);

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

// An enum's own operator== plays no part: same<> shares a value only where the integers agree.
enum class Status : uint8_t { ok, bad, worse };
constexpr bool operator==(Status a, Status b) { return (int(a)==0)==(int(b)==0); }
void operator&(Status)=delete;   // nor its own &: the codec takes a member's address itself
struct Checked { Status status; uint32_t id; };
LINEPACK_MEMBERS(Checked,status,id)
using Checkeds=linepack::codec<Checked,linepack::same<>,linepack::delta<uint8_t>>;

static void check_same_compares_values() {
    Checked src[16], out[16];
    for (unsigned i=0; i<16; ++i) src[i]={Status::bad,100+i};
    alignas(64) unsigned char bytes[sizeof src];
    assert(Checkeds::encode(bytes,src).packed);
    src[1].status=Status::worse;
    const auto m=Checkeds::encode(bytes,src);
    assert(!m.packed && Checkeds::decode(m,out));
    for (unsigned i=0; i<16; ++i) assert(int(out[i].status)==int(src[i].status) && out[i].id==src[i].id);
}

// Integers wider than 64 bits are copied as bytes.
#ifdef __SIZEOF_INT128__
enum class Huge : unsigned __int128 {};
struct Wide {
    unsigned __int128 count;
    __int128 balance;
    Huge key;
    uint8_t flag;
    bool operator==(const Wide&) const = default;
};
LINEPACK_MEMBERS(Wide,count,balance,key,flag)
using Wides=linepack::codec<Wide,unsigned __int128,__int128,Huge,linepack::bits<1>>;

static void check_wide_integers() {
    const auto high=static_cast<unsigned __int128>(1)<<100;
    Wide src[6];
    for (unsigned i=0; i<6; ++i) src[i]={high+3+i,-static_cast<__int128>(high)-i,Huge(high+i),uint8_t(i%2)};
    static_assert(Wides::report::width_bits==std::array<unsigned,4>{128,128,128,1});
    static_assert(Wides::per_line==1);
    round_trips<Wides>(src,false);
    alignas(64) unsigned char line[64]{};
    Wide back{};
    assert(Wides::pack_line(line,{src,1}));
    assert(Wides::visit_line(line,1,[&](const Wide& w) { back=w; }) && back==src[0]);
}
#endif

// A member needs no default constructor: the record's own initialiser is enough.
struct Ticket {
    int value;
    Ticket()=delete;
    explicit constexpr Ticket(int v) : value(v) {}
    void operator&() const=delete;
    bool operator==(const Ticket&) const = default;
};
struct Held {
    Ticket ticket{1};
    std::array<Ticket,2> pair{Ticket{2},Ticket{3}};
    uint64_t count=0;
    bool operator==(const Held&) const = default;
};
LINEPACK_MEMBERS(Held,ticket,pair,count)
using Helds=linepack::codec<Held,Ticket,std::array<Ticket,2>,uint8_t>;

static void check_members_without_default_constructors() {
    Held src[8];
    for (int i=0; i<8; ++i) src[i]={Ticket{10+i},{Ticket{-i},Ticket{i*7}},uint64_t(i)};
    round_trips<Helds>(src,true);
    src[5].count=256;
    round_trips<Helds>(src,false);
}

// first_misfit groups a message into lines as encode does and names the first broken claim.
struct Trade { uint32_t time, price, venue; };
// Spaces on both sides of a comma are kept in the stringized list, and must not be in a name.
LINEPACK_MEMBERS(Trade,time   ,
                 price   ,   venue)
using Trades=linepack::codec<Trade,linepack::delta<uint8_t>,uint16_t,linepack::same<>>;
static_assert(Trades::per_line==18);

static bool misfit_is(std::span<const Trade> trades, std::size_t record, std::size_t column,
                      std::string_view member) {
    const auto found=Trades::report::first_misfit(trades);
    return found && found->record==record && found->column==column && found->member==member;
}

static void check_first_misfit() {
    Trade src[40];   // three lines: 18, 18 and 4 records
    const auto reset=[&] {
        for (unsigned i=0; i<40; ++i) src[i]={1000*(i/18)+i%18,7,i/18};   // each line has its own base and venue
    };
    reset();
    assert(!Trades::report::first_misfit(src) && !Trades::report::first_misfit({}));
    src[3].price=65536; src[20].venue=9; assert(misfit_is(src,3,1,"price"));
    reset(); src[20].venue=9; assert(misfit_is(src,20,2,"venue"));
    reset(); src[39].time=src[36].time+255; assert(!Trades::report::first_misfit(src));
    ++src[39].time; assert(misfit_is(src,39,0,"time"));
    reset(); src[18].time=5000; assert(misfit_is(src,19,0,"time"));   // the line's base moved, not record 19
}

// An empty message is refused, whatever its flag says.
static void check_empty_messages() {
    static_assert(!Sensors::saves_line(0) && Sensors::packed_lines(0)==0);
    SensorSample out[1];
    alignas(64) unsigned char bytes[64]{};
    const auto ignore=[](const SensorSample&) {};
    for (const linepack::message empty : {linepack::message{},linepack::message{{bytes,0},0,false}})
        assert(!Sensors::visit(empty,ignore) && !Sensors::decode(empty,out));
}

int main() {
    check_empty_messages();
    check_records_from_four_fields();
    check_declarations_in_scopes();
    check_same_compares_values();
#ifdef __SIZEOF_INT128__
    check_wide_integers();
#endif
    check_members_without_default_constructors();
    check_first_misfit();
    alignas(64) unsigned char bytes[1024];
    Snapshot snapshot{UINT64_MAX,100,101,90,110,100,1ULL<<40,20,21}, result{};
    auto one=Snapshots::encode(bytes,{&snapshot,1});
    assert(one.packed && one.bytes.size()==64);
    assert(Snapshots::decode(one,{&result,1}) && result==snapshot);
    snapshot.ask_qty=65536;
    one=Snapshots::encode(bytes,{&snapshot,1});
    assert(!one.packed && one.bytes.size()==72);
    assert(Snapshots::decode(one,{&result,1}) && result==snapshot);

}
