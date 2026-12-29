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
#elif defined(FAIL_member_count)
struct Pair { uint32_t a, b; };
LINEPACK_MEMBERS(Pair,a)
using Schema=linepack::codec<Pair,uint32_t>;
#else
using Schema=ITEM(uint32_t,uint16_t);
#endif

static_assert(Schema::per_line>0);
