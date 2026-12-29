// Run the actual integer shader functions on the host. This tests the math
// and address swizzle, not the driver, timing or the GPU compiler.
#include "../../runtime/src/gs/gs.cpp"
#include "../../runtime/src/gs/raster.cpp"
#include <cassert>
#include <random>

int main() {
    using namespace ps2::gs;
    namespace pal = memo::pal;
    build_tables();
    State s{};
    s.prim = 0x1e;
    s.prmodecont = 1;
    auto &c = s.ctx[0];
    c.frame = 0x0a0a0000;
    c.scissor = 0x1ff0000027f0000ull;
    c.xyoffset = 0x700800006c08ull;
    c.tex0 = 0x6a8029400ull;
    c.tex1 = 0x80000000060ull;
    c.clamp = 5;
    c.zbuf = 0x13a00012cull;
    c.test = 0x3880a;
    auto &a = s.queue[0], &b = s.queue[1];
    a.x = 27648; a.y = 28672;
    b.x = 37888; b.y = 36864;
    b.s = .625f; b.t = .4375f; b.q = 1;
    b.r = b.g = b.b = b.a = 128;
    std::vector<unsigned char> original(kMemorySize), expected(kMemorySize);
    std::mt19937 rnd(713);
    for (unsigned i=0;i<8;i++) {
        c.frame = 0x0a0a0000 | (i&1 ? 80 : 0);
        for (auto &v: original) v = i<2 ? (i ? 255 : 0) : rnd() & 255;
        std::memcpy(g_memory,original.data(),kMemorySize);
        raster::draw(s,s.queue,2);
        std::memcpy(expected.data(),g_memory,kMemorySize);
        std::memcpy(g_memory,original.data(),kMemorySize);
        memo::draw(s,2);
        assert(pal::calls==i+1 && std::memcmp(g_memory,expected.data(),kMemorySize)==0);
    }
    for (auto *reg : {&c.frame,&c.scissor,&c.xyoffset,&c.tex0,&c.tex1,&c.clamp,&c.zbuf,
                      &c.test,&c.fba,&s.scanmsk,&s.prim}) {
        *reg ^= 1;
        assert(!pal::matches(s));
        *reg ^= 1;
    }
    c.frame = 0x0a0a00a0; // framebuffer would overwrite the source
    assert(!pal::matches(s));
    c.frame = 0x0a0a0000;
    b.q = .9f;
    assert(!pal::matches(s));
    b.q = 1;
    b.g = 127;
    assert(!pal::matches(s));
    s.prim = 0x4e;
    c.frame = 0xa00a0;
    c.scissor = 0x1bf0000027f0000ull;
    c.xyoffset = 0x720800006c08ull;
    c.zbuf = 0x3a00012c;
    c.test = 0x3140a;
    c.alpha = 0x6a;
    a.y = 29184;
    b.y = 36352;
    for (unsigned z : {0, 65535}) {
        b.z = z;
        c.fba = !z;
        std::memcpy(g_memory,original.data(),kMemorySize);
        raster::draw(s,s.queue,2);
        std::memcpy(expected.data(),g_memory,kMemorySize);
        std::memcpy(g_memory,original.data(),kMemorySize);
        assert(memo::full_pages(s));
        assert(std::memcmp(g_memory,expected.data(),kMemorySize)==0);
    }
    for (auto *reg : {&c.frame,&c.scissor,&c.xyoffset,&c.zbuf,&c.test,&c.alpha,&s.scanmsk,&s.prim}) {
        *reg ^= 1;
        assert(!memo::full_pages(s));
        *reg ^= 1;
    }
    std::puts("OK pagine complete, profondità e trasparenza");
    std::puts("OK conversione PAL, 8 confronti completi e 14 casi esclusi");
}
