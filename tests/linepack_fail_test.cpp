// Schemas that must not compile. CTest builds one case at a time and looks for its message.
#include "linepack.h"
#include <array>
#include <cstdint>

struct Item { uint32_t a; uint16_t b; };
LINEPACK_MEMBERS(Item,a,b)
#define ITEM(first,second) linepack::codec<Item,first,second>

#if defined(FAIL_c_array)
struct Raw { uint32_t id; uint8_t bytes[4]; };
LINEPACK_MEMBERS(Raw,id,bytes)
using Schema=linepack::codec<Raw>;
#elif defined(FAIL_wide_delta)
using Schema=ITEM(linepack::delta<uint32_t>,uint16_t);
#elif defined(FAIL_delta_non_integer)
struct Flag { float f; uint32_t id; };
LINEPACK_MEMBERS(Flag,f,id)
using Schema=linepack::codec<Flag,linepack::delta<uint8_t>,uint32_t>;
#elif defined(FAIL_same_unsupported)
struct Blob { std::array<uint8_t,4> bytes; uint32_t id; };
LINEPACK_MEMBERS(Blob,bytes,id)
using Schema=linepack::codec<Blob,linepack::same<>,uint32_t>;
#elif defined(FAIL_int128_narrow)
struct Wide { __int128 v; uint32_t id; };
LINEPACK_MEMBERS(Wide,v,id)
using Schema=linepack::codec<Wide,int64_t,uint32_t>;
#elif defined(FAIL_int128_delta)
struct Wide { __int128 v; uint32_t id; };
LINEPACK_MEMBERS(Wide,v,id)
using Schema=linepack::codec<Wide,linepack::delta<int16_t>,uint32_t>;
#elif defined(FAIL_int128_upto)
struct Wide { __int128 v; uint32_t id; };
LINEPACK_MEMBERS(Wide,v,id)
using Schema=linepack::codec<Wide,linepack::upto<1000>,uint32_t>;
#elif defined(FAIL_int128_same)
struct Wide { __int128 v; uint32_t id; };
LINEPACK_MEMBERS(Wide,v,id)
using Schema=linepack::codec<Wide,linepack::same<>,uint32_t>;
#elif defined(FAIL_wide_upto)
using Schema=ITEM(linepack::upto<static_cast<unsigned __int128>(1)<<64>,uint16_t);
#elif defined(FAIL_bool_signed_bit)
struct Flag { bool on; uint32_t id; };
LINEPACK_MEMBERS(Flag,on,id)
using Schema=linepack::codec<Flag,linepack::sbits<1>,uint32_t>;
#elif defined(FAIL_upto_floating)
using Schema=ITEM(linepack::upto<3.7>,uint16_t);
#elif defined(FAIL_upto_negative)
using Schema=ITEM(linepack::upto<-1>,uint16_t);
#elif defined(FAIL_upto_zero)
using Schema=ITEM(linepack::upto<0>,uint16_t);
#elif defined(FAIL_upto_in_delta)
using Schema=ITEM(linepack::delta<linepack::upto<1000>>,uint16_t);
#elif defined(FAIL_upto_in_rest)
using Schema=linepack::tuned<6,Item,linepack::rest<linepack::upto<1000>>,uint16_t>;
#elif defined(FAIL_too_few_columns)
using Schema=linepack::codec<Item,uint32_t>;
#elif defined(FAIL_too_many_columns)
using Schema=linepack::codec<Item,uint32_t,uint16_t,uint16_t>;
#elif defined(FAIL_tuned_too_few_columns)
using Schema=linepack::tuned<6,Item,linepack::rest<uint16_t>>;
#elif defined(FAIL_tuned_too_many_columns)
using Schema=linepack::tuned<6,Item,uint32_t,uint16_t,uint16_t>;
#elif defined(FAIL_tuned_no_columns)
using Schema=linepack::tuned<6,Item>;
#elif defined(FAIL_bad_column)
using Schema=ITEM(Item,uint16_t);
#elif defined(FAIL_undeclared)
struct Loose { uint32_t a; };
using Schema=linepack::codec<Loose,uint32_t>;
#elif defined(FAIL_undeclared_lossless)
struct Loose { uint32_t a; };
using Schema=linepack::codec<Loose>;
#elif defined(FAIL_derived)
// A record must be declared itself: its base's declaration does not stand in for it.
struct Derived : Item {};
using Schema=linepack::codec<Derived,uint32_t,uint16_t>;
// The member list is checked where it is written, so the next cases have no codec that names the record.
#elif defined(FAIL_member_count)
struct Pair { uint32_t a, b; };
LINEPACK_MEMBERS(Pair,a)
using Schema=ITEM(uint32_t,uint16_t);
#elif defined(FAIL_repeated_name)
struct Quote { uint32_t price, volume; };
LINEPACK_MEMBERS(Quote,price,price)
using Schema=ITEM(uint32_t,uint16_t);
#elif defined(FAIL_swapped_same_type)
struct Quote { uint32_t price, volume; };
LINEPACK_MEMBERS(Quote,volume,price)
using Schema=ITEM(uint32_t,uint16_t);
#elif defined(FAIL_swapped_types)
struct Quote { uint32_t price; uint16_t venue; };
LINEPACK_MEMBERS(Quote,venue,price)
using Schema=ITEM(uint32_t,uint16_t);
#elif defined(FAIL_misspelt_name)
struct Quote { uint32_t price, volume; };
LINEPACK_MEMBERS(Quote,price,volme)
using Schema=ITEM(uint32_t,uint16_t);
#elif defined(FAIL_too_many_members)
struct Long { bool m0,m1,m2,m3,m4,m5,m6,m7,m8,m9,m10,m11,m12,m13,m14,
    m15,m16,m17,m18,m19,m20,m21,m22,m23,m24,m25,m26,m27,m28,m29,
    m30,m31,m32,m33,m34,m35,m36,m37,m38,m39,m40,m41,m42,m43,m44,
    m45,m46,m47,m48,m49,m50,m51,m52,m53,m54,m55,m56,m57,m58,m59,
    m60,m61,m62,m63,m64,m65,m66,m67,m68,m69,m70,m71,m72,m73,m74,
    m75,m76,m77,m78,m79,m80,m81,m82,m83,m84,m85,m86; };
LINEPACK_MEMBERS(Long,m0,m1,m2,m3,m4,m5,m6,m7,m8,m9,m10,m11,m12,m13,m14,
    m15,m16,m17,m18,m19,m20,m21,m22,m23,m24,m25,m26,m27,m28,m29,
    m30,m31,m32,m33,m34,m35,m36,m37,m38,m39,m40,m41,m42,m43,m44,
    m45,m46,m47,m48,m49,m50,m51,m52,m53,m54,m55,m56,m57,m58,m59,
    m60,m61,m62,m63,m64,m65,m66,m67,m68,m69,m70,m71,m72,m73,m74,
    m75,m76,m77,m78,m79,m80,m81,m82,m83,m84,m85,m86)
using Schema=ITEM(uint32_t,uint16_t);
#elif defined(FAIL_wide_base)
using Narrow=linepack::delta<uint8_t,uint64_t>;
using Schema=ITEM(Narrow,uint16_t);
#elif defined(FAIL_zero_bits)
using Schema=ITEM(linepack::bits<0>,uint16_t);
#elif defined(FAIL_wide_column)
using Schema=ITEM(linepack::bits<40>,uint16_t);
#elif defined(FAIL_bad_delta)
using Schema=ITEM(linepack::delta<linepack::same<>>,uint16_t);
#elif defined(FAIL_zero_delta)
using Schema=ITEM(linepack::delta<linepack::bits<0>>,uint16_t);
#elif defined(FAIL_float_column)
using Schema=ITEM(float,uint16_t);
#elif defined(FAIL_not_trivially_copyable)
struct Owner { uint32_t id; uint32_t count; ~Owner() {} };
LINEPACK_MEMBERS(Owner,id,count)
using Schema=linepack::codec<Owner,uint32_t,uint32_t>;
#elif defined(FAIL_rest_untuned)
using Schema=ITEM(linepack::rest<uint8_t>,uint16_t);
#elif defined(FAIL_all_same)
using Schema=ITEM(linepack::same<>,linepack::same<>);
#elif defined(FAIL_oversized)
struct Big { std::array<uint8_t,65> bytes; uint8_t id; };
LINEPACK_MEMBERS(Big,bytes,id)
using Schema=linepack::codec<Big,std::array<uint8_t,65>,uint8_t>;
#elif defined(FAIL_tuned_zero)
using Schema=linepack::tuned<0,Item,uint32_t,uint16_t>;
#elif defined(FAIL_tuned_never_saves)
using Schema=linepack::tuned<12,Item,uint32_t,uint16_t>;   // 10 packed or 8 raw to a line: 2 lines both ways
#else
using Schema=ITEM(uint32_t,uint16_t);
#endif

static_assert(Schema::per_line>0);
