// Column vocabulary, compile-time reports and round trips of three record types.
#include "linepack.h"
#include <cassert>
#include <cstdio>
#include <random>
#include <vector>

// 1. An update record: a timestamp, two counters, a quantity and two flags.
struct Update {
    uint64_t ts, id, val;
    uint32_t qty;
    uint8_t kind, side;
    bool operator==(const Update&) const = default;
};
LINEPACK_MEMBERS(Update,ts,id,val,qty,kind,side)
using UpdateLossless=linepack::codec<Update>;
using UpdateDelta16=linepack::codec<Update,
    linepack::delta<uint16_t>,linepack::delta<int16_t>,uint32_t,uint16_t,uint8_t,uint8_t>;
using UpdateTight=linepack::codec<Update,
    linepack::same<>,linepack::delta<linepack::sbits<24>>,linepack::delta<linepack::sbits<8>,uint32_t>,uint16_t,linepack::bits<7>,linepack::upto<1>>;
// Whether count is the smallest message that packing shortens.
template<class C> constexpr bool saves_from(std::size_t count) { return C::saves_line(count) && !C::saves_line(count-1); }
// A layout that saves no line at any count.
template<class C> constexpr bool never_saves=!C::saves_line(C::per_line);

static_assert(UpdateLossless::per_line==2 && never_saves<UpdateLossless>);
static_assert(UpdateDelta16::per_line==4 && UpdateDelta16::report::stride==12 && saves_from<UpdateDelta16>(3));
static_assert(UpdateTight::per_line==6 && UpdateTight::report::stride==7);
static_assert(UpdateDelta16::report::bits_to_lose(5)==24 && UpdateDelta16::report::bits_to_lose(6)==32);
static_assert(UpdateTight::report::bits_to_lose(5)==0 && UpdateTight::report::bits_to_lose(6)==0 && UpdateTight::report::bits_to_lose(7)==8);
static_assert(UpdateDelta16::zero_slot.width==16 && UpdateDelta16::zero_slot.bit==0);
static_assert(UpdateTight::zero_slot.width==24 && UpdateTight::zero_slot.bit==0);
static_assert(UpdateTight::saves_line(5) && UpdateTight::packed_lines(5)==1 && UpdateTight::packed_lines(6)==1);
static_assert(UpdateDelta16::saves_line(6) && UpdateDelta16::packed_lines(6)==2);

// 2. A telemetry sample with padding, a bool, an enum and a float.
enum class Unit : uint8_t { celsius, kelvin, volts, amps };
struct Reading {
    uint64_t time_us;
    uint32_t sensor;
    float value;
    int16_t trim;
    bool ok;
    Unit unit;
    bool operator==(const Reading&) const = default;
};
LINEPACK_MEMBERS(Reading,time_us,sensor,value,trim,ok,unit)
static_assert(sizeof(Reading)==24);
using ReadingLossless=linepack::codec<Reading>;
using ReadingTight=linepack::codec<Reading,
    linepack::delta<linepack::bits<20>>,linepack::upto<4095>,float,linepack::sbits<12>,linepack::bits<1>,linepack::upto<3>>;
static_assert(ReadingLossless::report::stride==20 && ReadingLossless::per_line==3 && saves_from<ReadingLossless>(3));
static_assert(ReadingTight::report::width_bits==std::array<unsigned,6>{20,12,32,12,1,2});
static_assert(ReadingTight::per_line==5 && saves_from<ReadingTight>(3));

// 3. Nothing to remove: four full-width values, no padding.
struct Pose {
    double x, y, z;
    uint64_t stamp;
    bool operator==(const Pose&) const = default;
};
LINEPACK_MEMBERS(Pose,x,y,z,stamp)
using PoseLossless=linepack::codec<Pose>;
static_assert(PoseLossless::per_line==2 && never_saves<PoseLossless> && PoseLossless::report::bits_to_lose(3)==88);

// 4. Columns that have to start on a byte: a 64-bit value and a double after a single bit.
struct Gapped { uint32_t a; bool ok; uint64_t t; bool operator==(const Gapped&) const = default; };
struct Flagged { bool ok; double v; bool operator==(const Flagged&) const = default; };
LINEPACK_MEMBERS(Gapped,a,ok,t)
using GappedLossless=linepack::codec<Gapped>;
LINEPACK_MEMBERS(Flagged,ok,v)
using FlaggedLossless=linepack::codec<Flagged>;
static_assert(GappedLossless::report::stride==13 && GappedLossless::per_line==4);
static_assert(GappedLossless::report::bits_to_lose(5)==8);
static_assert(FlaggedLossless::report::stride==9 && FlaggedLossless::per_line==7);
static_assert(FlaggedLossless::report::bits_to_lose(8)==8 && saves_from<FlaggedLossless>(5));

// A shared bool is stored once per line.
struct Sample { bool live; uint16_t x; bool operator==(const Sample&) const = default; };
LINEPACK_MEMBERS(Sample,live,x)
using Samples=linepack::codec<Sample,linepack::same<>,uint16_t>;

static void check_byte_aligned_columns() {

    Flagged src[7], out[7];
    for (unsigned i=0; i<7; ++i) src[i]={i%2==0,i*1.5-3};
    alignas(64) unsigned char bytes[sizeof src];
    const auto m=FlaggedLossless::encode(bytes,src);
    assert(m.packed && m.bytes.size()==64 && FlaggedLossless::decode(m,out) && std::equal(src,src+7,out));

    Sample one[1]={{true,7}}, back[1];
    unsigned char line[64]={};
    assert(Samples::pack_line(std::span<unsigned char,64>(line),one));
    line[63]=2;   // the shared bool is the line's last byte
    assert(Samples::visit_line(std::span<const unsigned char,64>(line),1,[&](const Sample& x) { back[0]=x; }));
    assert(back[0]==one[0]);
}

// upto<Max> stops at Max, not at what its bits hold. Where the two agree it is bits<N> itself.
struct Limited { uint16_t n; char c; bool operator==(const Limited&) const = default; };
LINEPACK_MEMBERS(Limited,n,c)
using LimitedUpto=linepack::codec<Limited,linepack::upto<1000>,linepack::upto<100>>;
using LimitedBits=linepack::codec<Limited,linepack::bits<10>,linepack::bits<7>>;
static_assert(std::is_same_v<linepack::upto<1>,linepack::bits<1>>);
static_assert(std::is_same_v<linepack::upto<4095>,linepack::bits<12>>);
static_assert(!std::is_same_v<linepack::upto<1000>,linepack::bits<10>>);
static_assert(LimitedUpto::report::width_bits==LimitedBits::report::width_bits);
static_assert(LimitedUpto::per_line==LimitedBits::per_line);

static void check_upto_limit() {
    alignas(64) unsigned char line[64]={}, plain[64]={}, wire[32*sizeof(Limited)];
    Limited at_the_limit[1]={{1000,100}};
    assert(LimitedUpto::pack_line(line,at_the_limit) && LimitedBits::pack_line(plain,at_the_limit));
    assert(std::memcmp(line,plain,64)==0);
    for (const Limited beyond : {Limited{1001,0},Limited{1023,0},Limited{0,101},Limited{0,127},Limited{0,-1}}) {
        const Limited one[1]={beyond};
        assert(!LimitedUpto::pack_line(line,one) && LimitedUpto::report::first_misfit(one));
    }
    Limited many[32]={}, back[32];
    many[31].n=1001;
    const auto m=LimitedUpto::encode(wire,many);
    assert(!m.packed && LimitedUpto::decode(m,back) && std::equal(many,many+32,back));
}

// The wire bytes of two layouts, field by field: these offsets must not move.
template<class C> std::array<unsigned char,64> packed_line(const Update (&two)[2]) {
    std::array<unsigned char,64> line{};
    assert(C::pack_line(line,two));
    return line;
}

static void put_bytes(std::array<unsigned char,64>& line, std::size_t at, uint64_t value, std::size_t size) {
    std::memcpy(line.data()+at,&value,size);
}

static void check_offsets() {
    const Update two[2]={{0x1111,0x2222'2222,0x3333,0x4444,0x55,1},{0x1111,0x2222'2222+0x0605,0x3333+0x07,0x0908,0x2a,1}};

    std::array<unsigned char,64> today{};
    for (std::size_t j=0; j<2; ++j) {
        const auto at=12*j;
        put_bytes(today,at,two[j].ts-two[0].ts,2);
        put_bytes(today,at+2,two[j].id-two[0].id,2);
        put_bytes(today,at+4,two[j].val,4);
        put_bytes(today,at+8,two[j].qty,2);
        put_bytes(today,at+10,two[j].kind,1);
        put_bytes(today,at+11,two[j].side,1);
    }
    put_bytes(today,48,two[0].ts,8);
    put_bytes(today,56,two[0].id,8);
    assert(packed_line<UpdateDelta16>(two)==today);

    std::array<unsigned char,64> tight{};
    for (std::size_t j=0; j<2; ++j) {
        const auto at=7*j;
        put_bytes(tight,at,two[j].id-two[0].id,3);
        put_bytes(tight,at+3,two[j].val-two[0].val,1);
        put_bytes(tight,at+4,two[j].qty,2);
        put_bytes(tight,at+6,two[j].kind | two[j].side<<7,1);
    }
    put_bytes(tight,44,two[0].ts,8);
    put_bytes(tight,52,two[0].id,8);
    put_bytes(tight,60,two[0].val,4);
    assert(packed_line<UpdateTight>(two)==tight);
}

int main() {
    check_byte_aligned_columns();
    check_upto_limit();
    check_offsets();
    alignas(64) unsigned char bytes[32*sizeof(Update)];
    Pose p[4]{{1,2,3,4},{5,6,7,8},{9,10,11,12},{13,14,15,16}}, q[4];
    auto m=PoseLossless::encode(bytes,p);
    assert(!m.packed && PoseLossless::decode(m,q) && std::equal(p,p+4,q));

}
