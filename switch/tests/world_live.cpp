// Standalone synthetic GS capture. No game, fixture file or Switch SDK needed.
#include "../../runtime/src/gs/gs.cpp"
#include "../../runtime/src/gs/raster.cpp"
#include "../world.hpp"
#include <array>
#include <cassert>
#include <map>

namespace ps2::gs {
#include "../scene_texture.inc"
#include "../world_live.inc"
}

int main() {
    using namespace ps2::gs;
    build_tables();
    WorldCapture capture;
    const auto &w=capture.world;
    State st{};
    st.prim=0x1c;
    st.colclamp=st.prmodecont=1;
    auto &c=st.ctx[0];
    c.frame=0xa00a0;
    c.zbuf=0x3a00012c;
    c.test=0x50000;
    c.scissor=0x1bf0000027f0000ull;
    c.xyoffset=0x720800006c08ull;
    constexpr unsigned bp=11843;
    c.tex0=bp|(1ull<<14)|(2ull<<26)|(1ull<<30)|(1ull<<34);
    c.tex1=0x16c;
    c.clamp=5;
    for (unsigned i=0;i<3;++i) {
        auto &v=st.queue[i];
        v.x=0x6c00+(i==1 ? 64 : 0);
        v.y=0x7210+(i==2 ? 64 : 0);
        v.z=60123;
        v.q=float(i+1);
        v.s=.25f*v.q;
        v.t=-.5f*v.q;
        v.r=1; v.g=2; v.b=3; v.a=0x80;
    }
    write_pixel(PSMCT32,bp,1,1,0,0x76543210);
    assert(capture.append(st,3));
    const auto vertex=w.vertices[0];
    assert(vertex.x==-.5f && vertex.y==.5f && vertex.z==60123 && vertex.color==0x80030201);
    assert(w.vertices[2].q==3.f && w.vertices[2].u==.25f && w.vertices[2].v==-.5f);
    const auto material=w.materials[vertex.material];
    assert(material.width==4 && material.height==2 && material.mode==44);
    assert(w.pixels[material.offset+1]==0x76543210 && w.batches[0].flags==1);
    assert(capture.append(st,3));
    assert(w.materials.size()==1 && w.pixels.size()==9 && w.batches[0].count==6);

    st.prim=0x5c;
    c.alpha=0x44;
    c.test=0x500cb;
    c.zbuf|=1ull<<32;
    assert(capture.append(st,3));
    assert(w.materials.back().mode==(44u|(12u<<8)) && w.pixels.size()==9);
    assert(w.batches.size()==2 && w.batches.back().flags==(137u<<1) && w.batches.back().first==6);
    st.prim=0x4c;
    c.test=0x58802;
    c.alpha=0x58;
    assert(capture.append(st,3));
    assert(w.materials.back().offset==0 && w.pixels[0]==0x80808080 && w.batches.back().flags==(177u<<1));

    st.prim=0x25c;
    auto &indexed=st.ctx[1];
    indexed=c;
    indexed.tex0|=(std::uint64_t(PSMT4)<<20)|(3ull<<56);
    indexed.test=0x50000;
    write_pixel(PSMT4,bp,1,0,0,5);
    capture.invalidate();
    st.clut[53]=0x1234;
    assert(capture.append(st,3));
    const auto first=w.materials.back().offset;
    assert(w.pixels[first]==0x1234);
    st.clut[0]=100;
    assert(capture.append(st,3) && w.materials.back().offset==first);
    st.clut[53]=0xabcd;
    assert(capture.append(st,3));
    const auto second=w.materials.back().offset;
    assert(first!=second && w.pixels[first]==0x1234 && w.pixels[second]==0xabcd);
    write_pixel(PSMT4,bp,1,0,0,0);
    st.clut[48]=0x66;
    capture.invalidate();
    assert(capture.append(st,3) && w.pixels[w.materials.back().offset]==0x66);

    st.prim|=0x100;
    st.queue[2].u=32; st.queue[2].v=24; st.queue[2].q=0;
    assert(capture.append(st,3));
    assert(w.vertices.back().u==.5f && w.vertices.back().v==.75f && w.vertices.back().q==1.f);
    const auto counts=[&]{ return std::array{w.vertices.size(),w.pixels.size(),w.materials.size(),w.batches.size()}; };
    const auto before=counts();
    assert(!capture.append(st,2));
    st.prim&=~0x100u;
    assert(!capture.append(st,3));
    st.queue[2].q=1;
    const auto tex0=indexed.tex0;
    indexed.tex0=(tex0&~0x3fffull)|16383;
    assert(!capture.append(st,3));
    indexed.tex0=tex0|(63ull<<20);
    assert(!capture.append(st,3));
    indexed.tex0=(tex0&~0x3fffull)|5120;
    assert(!capture.append(st,3));
    indexed.tex0=tex0;
    indexed.test=0x54000;
    assert(!capture.append(st,3) && counts()==before);
    assert(read_pixel(PSMT4,bp,1,0,0)==0);
    capture.reset();
    assert((counts()==std::array<std::size_t,4>{}));
    indexed.test=0x50000;
    assert(capture.append(st,3) && w.pixels.size()==9 && w.pixels[w.materials[0].offset]==0x66);
    for (unsigned i=1;i<111484;++i) assert(capture.append(st,3));
    assert(w.vertices.size()==3*111484 && w.batches.size()==1 && w.pixels.size()==9);
}
