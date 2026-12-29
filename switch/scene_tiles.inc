#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

// Compact lists for 8x8 workgroups. Count first, then scatter in submission
// order. Empty groups can be skipped. No allocation proportional to overdraw
// beyond the two caps, even if a triangle covers the entire screen.
namespace nxsim {
// The probe can select the first pass, the first two or all three.
// The live path applies the same filter before the stricter material checks.
template<class State> bool scene_pass(const State &st,unsigned kind,unsigned passes=3) {
    if (kind!=3) return false;
    const unsigned attr=((st.prmodecont&1) ? st.prim : (st.prim&7)|(st.prmode&~7ull))&2047;
    const auto &c=st.ctx[(attr>>9)&1];
    const unsigned fmt=(c.tex0>>20)&63;
    if (c.frame!=0xa00a0 || (c.zbuf&0xffffffffull)!=0x3a00012c || c.fba) return false;
    return (attr==0x1c && fmt==0 && c.test==0x50000 && (c.tex1&0x1ff)==0x174 && c.clamp==5)
        || (passes>=2 && attr==0x25c && (fmt==0x13 || fmt==0x14) && c.test==0x50000 && (c.tex1&0x1ff)==0x60)
        || (passes>=3 && attr==0x4c && c.test==0x58802 && (c.zbuf>>32&1));
}

struct SceneTiles {
    static constexpr unsigned cols=80, rows=56, count=cols*rows;
    static constexpr unsigned max_draws=8192, max_refs=131072;
    struct Box { unsigned left,top,right,bottom; };
    // The device buffer is CPU-uncached. Move a whole 64-byte row before
    // scattering its colour and depth to the two independent GS layouts.
    template<bool store>
    static void transfer(unsigned char *device, unsigned char *gs,
                         const std::uint32_t *bins,
                         const std::uint32_t (&color)[32][64],
                         const std::uint32_t (&depth)[64][64]) {
        for (unsigned tile=0;tile<count;++tile) {
            if (bins[tile]==bins[tile+1]) continue;
            const unsigned x=tile%cols*8, top=tile/cols*8;
            auto *c=gs+((top/32)*10+x/64)*8192;
            auto *z=gs+640*448*4+((top/64)*10+x/64)*8192;
            for (unsigned y=top;y<top+8;++y) {
                alignas(16) std::uint32_t line[16];
                auto *p=device+(y*640+x)*8;
                if constexpr (store) std::memcpy(line,p,sizeof line);
                for (unsigned j=0;j<8;++j) {
                    unsigned ci=color[y&31][(x&63)+j], zi=depth[y&63][(x&63)+j];
                    if constexpr (store) {
                        std::memcpy(c+ci,line+2*j,4);
                        std::memcpy(z+zi,line+2*j+1,2);
                    } else {
                        std::memcpy(line+2*j,c+ci,4);
                        line[2*j+1]=0;
                        std::memcpy(line+2*j+1,z+zi,2);
                    }
                }
                if constexpr (!store) std::memcpy(p,line,sizeof line);
            }
        }
    }
    std::array<unsigned,count+1> offsets{};
    std::array<unsigned,count> cursor{};
    std::vector<Box> boxes;
    std::vector<std::uint16_t> ids;
    unsigned refs=0;

    static unsigned area(Box b) {
        return (b.right-b.left+1)*(b.bottom-b.top+1);
    }
    bool fits(Box b) const {
        return b.left<=b.right && b.top<=b.bottom && b.right<cols && b.bottom<rows &&
               boxes.size()<max_draws && area(b)<=max_refs-refs;
    }
    template<class F> static void each(Box b,F visit) {
        for (unsigned y=b.top;y<=b.bottom;++y)
            for (unsigned x=b.left;x<=b.right;++x) visit(y*cols+x);
    }
    bool append(Box b) {
        if (!fits(b)) return false;
        boxes.push_back(b);
        refs+=area(b);
        each(b,[&](unsigned i){ ++cursor[i]; });
        return true;
    }
    // Seal once, consume offsets[tile] .. offsets[tile+1], then clear.
    void seal() {
        ids.resize(refs);
        for (unsigned i=0;i<count;++i) {
            offsets[i+1]=offsets[i]+cursor[i];
            cursor[i]=offsets[i];
        }
        for (unsigned j=0;j<boxes.size();++j)
            each(boxes[j],[&](unsigned i){ ids[cursor[i]++]=std::uint16_t(j); });
    }
    void clear() {
        boxes.clear();
        ids.clear();
        refs=0;
        cursor.fill(0);
    }
};
}
