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

template<class C, class T, class Make> void line_round_trip(Make make) {
    alignas(64) unsigned char line[64];
    std::mt19937_64 rng(3);
    for (unsigned trial=0; trial<20000; ++trial) {
        T src[C::per_line];
        for (auto& x : src) x=make(rng);
        std::memset(line,0xA5,sizeof line);
        assert(C::pack_line(line,src));
        unsigned i=0;
        assert(C::visit_line(line,C::per_line,[&](const T& x) { assert(x==src[i]); ++i; }));
        assert(i==C::per_line);
    }
}

static void check_byte_aligned_columns() {
    line_round_trip<GappedLossless,Gapped>([](auto& rng) { return Gapped{uint32_t(rng()),bool(rng()&1),rng()}; });
    line_round_trip<FlaggedLossless,Flagged>([](auto& rng) { return Flagged{bool(rng()&1),double(rng()%100000)/7}; });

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
        assert(!LimitedUpto::pack_line(line,one) && LimitedUpto::report::first_unfit_column(one)<2);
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

template<class C> void print_layout(const char* name, std::size_t raw_size) {
    std::printf("%-16s raw %2zu B | record %2zu B | per line %zu | lose %zu bits for %zu/line | lines raw->packed:",
                name,raw_size,C::report::stride,C::per_line,C::report::bits_to_lose(C::per_line+1),C::per_line+1);
    for (std::size_t n : {1,2,3,4,5,6,8,12,16,32}) {
        const std::size_t raw=(n*raw_size+63)/64;
        std::printf(" %zu:%zu->%zu",n,raw,C::saves_line(n) ? C::packed_lines(n) : raw);
    }
    std::puts("");
}

template<class C, class T, bool every_value_fits=false, class Make> void round_trip(Make make, unsigned& packed, unsigned& total) {
    alignas(64) unsigned char bytes[32*sizeof(T)];
    std::mt19937_64 rng(7);
    for (unsigned trial=0; trial<200000; ++trial) {
        T src[32], dst[32];
        unsigned n=1+rng()%32;
        for (unsigned i=0; i<n; ++i) src[i]=make(rng,i,trial);
        std::memset(bytes,0xA5,sizeof bytes);
        auto m=C::encode(bytes,{src,n});
        assert(m && m.count==n);
        assert(C::decode(m,dst) && std::equal(src,src+n,dst));
        if (every_value_fits) assert(m.packed==C::saves_line(n));
        packed+=m.packed; ++total;
    }
}

int main() {
    check_byte_aligned_columns();
    check_upto_limit();
    check_offsets();
    alignas(64) unsigned char bytes[32*sizeof(Update)];
    Update u[6], out[6];
    for (unsigned i=0; i<6; ++i) u[i]={1000,500000+i,7700000-i,1+i,uint8_t(1+i%3),uint8_t(i%2)};
    auto fits=[&](unsigned n=6) {
        auto m=UpdateTight::encode(bytes,{u,n});
        assert(m && UpdateTight::decode(m,{out,n}) && std::equal(u,u+n,out));
        return m.packed;
    };
    const auto none=std::size_t{6};
    assert(fits() && UpdateTight::encode(bytes,{u,6}).bytes.size()==64 && UpdateTight::report::first_unfit_column(u)==none);
    u[1].id=u[0].id+(1<<23)-1; assert(fits());
    u[1].id=u[0].id+(1<<23); assert(!fits() && UpdateTight::report::first_unfit_column(u)==1);
    u[1].id=u[0].id-(1<<23); assert(fits());
    u[1].id=u[0].id-(1<<23)-1; assert(!fits());
    u[1].id=u[0].id+1;
    u[0].id=UINT64_MAX; u[1].id=5; assert(fits());                 // wraps
    u[0].id=3; u[1].id=UINT64_MAX-2; assert(fits());               // wraps backwards
    u[0].id=500000; u[1].id=500001;
    u[2].ts=1001; assert(!fits() && UpdateTight::report::first_unfit_column(u)==0); u[2].ts=1000;
    u[3].val=u[0].val+127; assert(fits()); u[3].val=u[0].val+128; assert(!fits()); u[3].val=u[0].val-128; assert(fits());
    for (auto& x : u) x.val=7700000;
    u[0].val=1ull<<32; assert(!fits() && UpdateTight::report::first_unfit_column(u)==2);   // base does not fit 4 bytes
    for (auto& x : u) x.val=UINT32_MAX;
    u[3].val=u[0].val+1; assert(fits());                           // delta fits though the value passes 2^32
    for (auto& x : u) x.val=7700000;
    u[4].qty=65536; assert(!fits()); u[4].qty=65535; assert(fits());
    u[5].kind=128; assert(!fits() && UpdateTight::report::first_unfit_column(u)==4); u[5].kind=127; assert(fits());
    u[5].side=2; assert(!fits() && UpdateTight::report::first_unfit_column(u)==5); u[5].side=1; assert(fits());

    Reading r[5], back[5];
    for (unsigned i=0; i<5; ++i) r[i]={uint64_t(1'000'000'000'000+i*1000),4095-i,1.5f*i,int16_t(i-2048+2046*(i%2)*2),i%2==0,Unit(i%4)};
    r[1].trim=-2048; r[2].trim=2047;
    auto reads=[&] {
        auto m=ReadingTight::encode(bytes,{r,5});
        assert(m && ReadingTight::decode(m,{back,5}) && std::equal(r,r+5,back));
        return m.packed;
    };
    assert(reads() && ReadingTight::encode(bytes,{r,5}).bytes.size()==64);
    r[2].trim=2048; assert(!reads()); r[2].trim=-2049; assert(!reads()); r[2].trim=0;
    r[4].time_us=r[0].time_us+(1<<20)-1; assert(reads()); ++r[4].time_us; assert(!reads()); r[4].time_us=r[0].time_us-1; assert(!reads());
    r[4].time_us=r[0].time_us;
    r[3].sensor=4096; assert(!reads()); r[3].sensor=1;
    auto m=ReadingLossless::encode(bytes,{r,3});
    assert(m.packed && m.bytes.size()==64 && ReadingLossless::decode(m,{back,3}) && std::equal(r,r+3,back));

    Pose p[4]{{1,2,3,4},{5,6,7,8},{9,10,11,12},{13,14,15,16}}, q[4];
    m=PoseLossless::encode(bytes,p);
    assert(!m.packed && PoseLossless::decode(m,q) && std::equal(p,p+4,q));

    // Whatever the declarations claim, every message must round-trip.
    unsigned packed=0,total=0;
    auto wild=[](auto& rng,unsigned i,unsigned trial) {
        auto pick=[&](unsigned narrow_bits) { return trial%4 && rng()%64 ? rng()&((1ull<<narrow_bits)-1) : rng()>>(rng()%64); };
        return Update{uint64_t(1000+(rng()%512==0)),uint64_t(1ull<<40)+pick(22)-i,7700000+pick(6),uint32_t(pick(15)),uint8_t(pick(6)),uint8_t(pick(1))};
    };
    round_trip<UpdateTight,Update>(wild,packed,total);
    std::printf("UpdateTight random: %u of %u packed, all round-tripped\n",packed,total);
    packed=total=0; round_trip<UpdateDelta16,Update>(wild,packed,total);
    std::printf("UpdateDelta16 random: %u of %u packed, all round-tripped\n",packed,total);
    packed=total=0; round_trip<UpdateLossless,Update>(wild,packed,total);
    assert(packed==0);
    packed=total=0;
    round_trip<ReadingTight,Reading>([](auto& rng,unsigned i,unsigned) {
        auto pick=[&](unsigned narrow_bits) { return rng()%64 ? rng()&((1ull<<narrow_bits)-1) : rng()>>(rng()%64); };
        return Reading{(1ull<<50)+pick(19)+i,uint32_t(pick(12)),float(rng()%1000)/7,int16_t(int64_t(pick(11))-1000),bool(rng()&1),Unit(pick(2))};
    },packed,total);
    std::printf("ReadingTight random: %u of %u packed, all round-tripped\n",packed,total);
    packed=total=0;
    round_trip<ReadingLossless,Reading,true>([](auto& rng,unsigned,unsigned) {
        return Reading{rng(),uint32_t(rng()),float(rng()%1000)/7,int16_t(rng()),bool(rng()&1),Unit(rng())};
    },packed,total);
    std::printf("ReadingLossless random (full range): %u of %u packed\n",packed,total);

    print_layout<UpdateLossless>("Update lossless",sizeof(Update));
    print_layout<UpdateDelta16>("Update delta16",sizeof(Update));
    print_layout<UpdateTight>("Update tight",sizeof(Update));
    print_layout<ReadingLossless>("Reading lossless",sizeof(Reading));
    print_layout<ReadingTight>("Reading tight",sizeof(Reading));
    print_layout<PoseLossless>("Pose lossless",sizeof(Pose));
}
