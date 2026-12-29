#include "../scene_tiles.inc"
#include "gs_pages.inc"
#include <cassert>

static void check_transfer() {
    using nxsim::SceneTiles;
    std::uint32_t color[32][64],depth[64][64],bins[SceneTiles::count+1]{};
    for (unsigned i=0;i<4096;++i) {
        if (i<2048) color[i/64][i%64]=((i*37)&2047)*4;
        depth[i/64][i%64]=((i*19)&4095)*2;
    }
    std::vector<unsigned char> gs(640*448*6),gpu(640*448*8,0xbd);
    for (unsigned i=0;i<gs.size();++i) gs[i]=(i*43+i/4093)&255;
    for (unsigned i=0;i<SceneTiles::count;++i) bins[i+1]=bins[i]+(i%5!=1);
    auto expected=gs,expectedGpu=gpu;
    for (unsigned y=0;y<448;++y) for (unsigned x=0;x<640;++x) {
        unsigned tile=y/8*80+x/8;
        if (bins[tile]==bins[tile+1]) continue;
        unsigned ci=((y/32)*10+x/64)*8192+color[y%32][x%64];
        unsigned zi=640*448*4+((y/64)*10+x/64)*8192+depth[y%64][x%64];
        unsigned i=(640*y+x)*8;
        for (unsigned k=0;k<8;++k)
            expectedGpu[i+k]=k<4 ? gs[ci+k] : k<6 ? gs[zi+k-4] : 0;
        for (unsigned k=0;k<4;++k) expected[ci+k]^=0x5a;
        for (unsigned k=0;k<2;++k) expected[zi+k]^=0x5a;
    }
    SceneTiles::transfer<false>(gpu.data(),gs.data(),bins,color,depth);
    assert(gpu==expectedGpu);
    for (auto &v:gpu) v^=0x5a;
    SceneTiles::transfer<true>(gpu.data(),gs.data(),bins,color,depth);
    assert(gs==expected);
}

int main() {
    check_transfer();
    using nxsim::SceneTiles;
    SceneTiles bins;
    assert(!bins.append({0,0,80,55}) && !bins.append({1,3,1,2}));
    assert(bins.append({0,0,79,55}));
    assert(bins.append({0,0,0,0}));
    assert(bins.append({4,4,79,55}));
    assert(bins.append({0,0,79,55}));
    bins.seal();
    for (unsigned i=0;i<bins.count;++i) {
        const auto start=bins.offsets[i], end=bins.offsets[i+1];
        const bool third=i%80>=4 && i/80>=4;
        assert(end-start==2+(i==0)+third);
        assert(bins.ids[start]==0 && bins.ids[end-1]==3);
        if (!i || third) assert(bins.ids[start+1]==(third?2:1));
    }
    assert(bins.offsets.back()==bins.ids.size());
    bins.clear();
    for (unsigned i=0;i<bins.max_draws;++i) assert(bins.append({79,55,79,55}));
    assert(!bins.append({0,0,0,0}));
    bins.seal();
    assert(bins.offsets[bins.count-1]==0 && bins.ids.back()==bins.max_draws-1);
    bins.clear();
    for (unsigned i=0;i<bins.max_refs/bins.count;++i) assert(bins.append({0,0,79,55}));
    assert(!bins.append({0,0,79,55}));
    bins.clear();
    bins.seal();
    assert(bins.ids.empty() && bins.offsets.back()==0);

    using namespace page_probe;
    static std::uint8_t cpu[size]{};
    reset(1);
    cpu[7]=19;
    s.device=true;
    *access(cpu,0,true)=42;
    s.device=false;
    assert(cpu[0]==0 && *access(cpu,page,false)==0 && s.runs.empty());
    assert(*access(cpu,0,false)==42 && cpu[7]==19 && s.barriers[Read]==1);
    s.device=true; s.touched=false;
    assert(*access(cpu,0,false)==42);
    s.device=false;
    *access(cpu,0,true)=17;
    assert(s.barriers[OverwriteInput]==1);
    s.device=true; s.touched=false;
    assert(*access(cpu,0,false)==17);
    *access(cpu,7,true)=6;
    s.device=false;
    *access(cpu,0,true)=10;
    assert(cpu[7]==6 && cpu[0]==10 && s.barriers[Write]==1);
    std::puts("OK riquadri ordinati, limiti e conflitti tra le due memorie");
}
