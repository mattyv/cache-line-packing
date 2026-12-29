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
    // The widened delta accepts exactly its new range.
    alignas(64) unsigned char bytes[8*sizeof(Update)];
    Update u[5]{}, out[5];
    for (unsigned i=0; i<5; ++i) u[i]={7,1000+i,50,1,1,0};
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
    assert(!Updates<5>::report::first_misfit({}));

}
