// Built with NDEBUG: the 64-byte alignment check is only a check, so a misaligned buffer still
// carries a correct message.
#include "linepack.h"
#include <cstdint>
#include <cstdio>

struct Point { uint32_t x, y; };
LINEPACK_MEMBERS(Point,x,y)
using Points=linepack::codec<Point,linepack::delta<uint8_t>,linepack::delta<uint8_t>>;

int main() {
    alignas(64) unsigned char storage[1+32*sizeof(Point)];
    Point src[32], out[32];
    for (uint32_t i=0; i<32; ++i) src[i]={1000+i,2000+i};
    const auto m=Points::encode({storage+1,32*sizeof(Point)},src);
    bool same=m.packed && Points::decode(m,out);
    for (unsigned i=0; same && i<32; ++i) same=out[i].x==src[i].x && out[i].y==src[i].y;
    if (!same) std::puts("a misaligned buffer lost data");
    return same ? 0 : 1;
}
