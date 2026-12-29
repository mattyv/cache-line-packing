// linepack::tuned layouts chosen from the usual message count, and the pack_counts table.
#include "linepack.h"
#include <cassert>
#include <cstdio>
#include <random>

struct Update {
    uint64_t ts, id, val;
    uint32_t qty;
    uint8_t kind, side;
    bool operator==(const Update&) const = default;
};
// The sender's claims: one ts per line, id moves within at least an int16 (more if free), val within an int8.
LINEPACK_MEMBERS(Update,ts,id,val,qty,kind,side)
template<std::size_t Usual> using Updates=linepack::tuned<Usual,Update,
    linepack::same<>,linepack::delta<linepack::rest<int16_t>>,linepack::delta<linepack::sbits<8>,uint32_t>,uint16_t,linepack::bits<7>,linepack::upto<1>>;
static_assert(Updates<7>::per_line==7 && Updates<7>::report::width_bits[1]==16);
static_assert(Updates<6>::per_line==6 && Updates<6>::report::width_bits[1]==24);
static_assert(Updates<5>::per_line==5 && Updates<5>::report::width_bits[1]==32);
static_assert(Updates<4>::per_line==4 && Updates<4>::report::width_bits[1]==56);
static_assert(std::is_same_v<Updates<3>,Updates<4>>);   // the id delta is already as wide as it may be
static_assert(std::is_same_v<Updates<8>,Updates<4>> && std::is_same_v<Updates<12>,Updates<6>>);
static_assert(std::is_same_v<Updates<20>,Updates<7>> && Updates<20>::packed_lines(20)==3);
static_assert(Updates<4>::packed_lines(12)==3 && Updates<6>::packed_lines(12)==2);

// Telemetry: two fields share what is left.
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
template<std::size_t Usual> using Readings=linepack::tuned<Usual,Reading,
    linepack::delta<linepack::rest<linepack::bits<12>>>,linepack::upto<4095>,float,linepack::rest<linepack::sbits<8>>,linepack::bits<1>,linepack::upto<3>>;
static_assert(Readings<6>::per_line==6 && Readings<6>::report::width_bits[0]==12 && Readings<6>::report::width_bits[3]==8);
static_assert(Readings<5>::per_line==5 && Readings<5>::report::width_bits[0]==20 && Readings<5>::report::width_bits[3]==16);
static_assert(Readings<4>::per_line==4 && Readings<4>::report::width_bits[0]==44 && Readings<4>::report::width_bits[3]==16);
static_assert(Readings<10>::per_line==5 && Readings<12>::per_line==6);

// Nothing to tune: no rest column, and no narrowing claim at all.
struct Pose { double x, y, z; uint64_t stamp; };
LINEPACK_MEMBERS(Pose,x,y,z,stamp)
using Poses=linepack::tuned<4,Pose,double,double,double,uint64_t>;
static_assert(Poses::per_line==2 && !Poses::saves_line(Poses::per_line));

// A short usual message never loosens the layout until no count saves a line.
struct Ev { uint64_t t; uint32_t a; uint16_t b, c; };
LINEPACK_MEMBERS(Ev,t,a,b,c)
template<std::size_t Usual> using Evs=linepack::tuned<Usual,Ev,
    linepack::delta<linepack::rest<linepack::bits<12>>>,linepack::rest<linepack::bits<8>>,
    linepack::bits<6>,linepack::bits<6>>;
// Raw fits four to a line, so five is the loosest layout that can save one.
static_assert(sizeof(Ev)==16 && Evs<1>::per_line==5 && Evs<4>::per_line==5);
static_assert(std::is_same_v<Evs<1>,Evs<4>> && std::is_same_v<Evs<4>,Evs<5>>);
static_assert(Evs<4>::saves_line(5) && !Evs<4>::saves_line(4));
static_assert(Evs<14>::per_line==14 && Evs<15>::per_line==8 && Evs<15>::packed_lines(15)==2);

template<class C> void print_layout(const char* name, std::size_t usual, std::size_t raw_size, std::size_t rest) {
    std::printf("%-8s usual %2zu | rest field %2u bits | per line %zu | lines at usual %zu (raw %zu) | lines at 4/6/12/32: %zu/%zu/%zu/%zu\n",
        name,usual,C::report::width_bits[rest],C::per_line,C::packed_lines(usual),(usual*raw_size+63)/64,
        C::packed_lines(4),C::packed_lines(6),C::packed_lines(12),C::packed_lines(32));
}

template<class C, class T, class Make> void round_trip(Make make) {
    alignas(64) unsigned char bytes[32*sizeof(T)];
    std::mt19937_64 rng(11);
    unsigned packed=0;
    for (unsigned trial=0; trial<100000; ++trial) {
        T src[32], dst[32];
        unsigned n=1+rng()%32;
        for (unsigned i=0; i<n; ++i) src[i]=make(rng,i);
        std::memset(bytes,0x5A,sizeof bytes);
        auto m=C::encode(bytes,{src,n});
        assert(m && m.count==n && C::decode(m,dst) && std::equal(src,src+n,dst));
        packed+=m.packed;
    }
    assert(packed>50 && packed<99950);
}

static void check_usual_that_raw_already_fits() {
    alignas(64) unsigned char bytes[5*sizeof(Ev)];
    Ev src[5], out[5];
    for (unsigned i=0; i<5; ++i) src[i]={1000+i,i,uint16_t(i),uint16_t(63-i)};
    for (std::size_t n=1; n<=5; ++n) {
        const auto m=Evs<4>::encode(bytes,{src,n});
        assert(m && m.packed==(n==5) && Evs<4>::decode(m,out));
        for (std::size_t i=0; i<n; ++i)
            assert(out[i].t==src[i].t && out[i].a==src[i].a && out[i].b==src[i].b && out[i].c==src[i].c);
    }
}

int main() {
    check_usual_that_raw_already_fits();
    auto update=[](auto& rng,unsigned i) {
        auto pick=[&](unsigned narrow) { return rng()%40 ? rng()&((1ull<<narrow)-1) : rng()>>(rng()%64); };
        return Update{1000,uint64_t(1ull<<60)+pick(10+rng()%15)-i,7700000+pick(6),uint32_t(pick(15)),uint8_t(pick(6)),uint8_t(pick(1))};
    };
    round_trip<Updates<3>,Update>(update);
    round_trip<Updates<4>,Update>(update);
    round_trip<Updates<5>,Update>(update);
    round_trip<Updates<6>,Update>(update);
    round_trip<Updates<7>,Update>(update);
    auto reading=[](auto& rng,unsigned i) {
        auto pick=[&](unsigned narrow) { return rng()%40 ? rng()&((1ull<<narrow)-1) : rng()>>(rng()%64); };
        return Reading{(1ull<<50)+(i ? pick(6+rng()%14) : 0),uint32_t(pick(12)),float(rng()%1000)/7,int16_t(int64_t(pick(3+rng()%7))-8),bool(rng()&1),Unit(pick(2))};
    };
    round_trip<Readings<4>,Reading>(reading);
    round_trip<Readings<5>,Reading>(reading);
    round_trip<Readings<6>,Reading>(reading);

    // The widened delta accepts exactly its new range.
    alignas(64) unsigned char bytes[8*sizeof(Update)];
    Update u[5]{}, out[5];
    for (unsigned i=0; i<5; ++i) u[i]={7,1000+i,50,1,1,0};
    auto packs=[&] {
        auto m=Updates<5>::encode(bytes,u);
        assert(m && Updates<5>::decode(m,out) && std::equal(u,u+5,out));
        return m.packed;
    };
    u[4].id=u[0].id+INT32_MAX; assert(packs()); ++u[4].id; assert(!packs());
    u[4].id=u[0].id-(1ull<<31); assert(packs()); --u[4].id; assert(!packs());

    // The calibrated table only ever turns packing off, and the receiver needs no copy of it.
    for (unsigned i=0; i<5; ++i) u[i]={7,1000+i,50,1,1,0};
    constexpr linepack::pack_counts not_five{~(1ull<<4)};
    static_assert(not_five[4] && !not_five[5] && not_five[6] && not_five[1000] && linepack::pack_counts{}[5]);
    auto m=Updates<5>::encode(bytes,u,not_five);
    assert(!m.packed && Updates<5>::decode(m,out) && std::equal(u,u+5,out));
    m=Updates<5>::encode(bytes,{u,4},not_five);
    assert(m.packed && Updates<5>::decode(m,{out,4}) && std::equal(u,u+4,out));
    assert(!Updates<5>::encode(bytes,{u,2},linepack::pack_counts{}).packed);   // never packs where no line is saved

    static_assert(!linepack::pack_counts{}[0]);
    assert(Updates<5>::report::first_unfit_column({})==6);

    print_layout<Updates<3>>("Update",3,sizeof(Update),1); print_layout<Updates<4>>("Update",4,sizeof(Update),1); print_layout<Updates<5>>("Update",5,sizeof(Update),1);
    print_layout<Updates<6>>("Update",6,sizeof(Update),1); print_layout<Updates<7>>("Update",7,sizeof(Update),1); print_layout<Updates<8>>("Update",8,sizeof(Update),1);
    print_layout<Updates<12>>("Update",12,sizeof(Update),1); print_layout<Updates<20>>("Update",20,sizeof(Update),1);
    print_layout<Readings<4>>("Reading",4,sizeof(Reading),0); print_layout<Readings<5>>("Reading",5,sizeof(Reading),0); print_layout<Readings<6>>("Reading",6,sizeof(Reading),0);
    print_layout<Readings<10>>("Reading",10,sizeof(Reading),0); print_layout<Readings<12>>("Reading",12,sizeof(Reading),0);
    print_layout<Poses>("Pose",4,sizeof(Pose),3);
}
