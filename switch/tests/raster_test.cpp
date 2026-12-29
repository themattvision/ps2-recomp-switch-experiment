// Use the runtime's real swizzle tables without starting the emulator.
#include "../../runtime/src/gs/gs.cpp"
#include <random>

namespace ps2::gs {
#include "../scene_texture.inc"
namespace stq_filter {
#include "../stq_pack.inc"
}
}

namespace ps2::gs::reference {
void draw(const State &, const Vertex *, int);
}

int main() {
    using namespace ps2::gs;
    build_tables();
    constexpr auto tex0=0x7c68620012e40ull;
    for (unsigned bit=0;bit<64;++bit)
        if (stq_filter::packing::direct_texture(tex0^(1ull<<bit))!=(bit>=37)) std::abort();
    {
        State s{};
        s.prim=0x1c; s.prmodecont=1;
        auto &c=s.ctx[0];
        c.test=0x5040b; c.frame=0xa00a0; c.zbuf=0x3a00012c; c.fba=1;
        c.xyoffset=0x720800006c08ull; c.scissor=0x1bf0000027f0000ull;
        c.tex0=tex0^(1ull<<41); c.tex1=0xffffffb500000174ull;
        for (auto &v:s.queue) { v.q=1; v.r=v.g=v.b=v.a=128; }
        stq_filter::packing::Rejections miss;
        auto check=[&](bool want) {
            if (stq_filter::packing::matches(s,3,&miss)!=want) std::abort();
        };
        check(true);
        c.fba=0; check(false); c.fba=1;
        c.tex0^=1; check(false); c.tex0^=1;
        c.clamp=1; check(false); c.clamp=0;
        s.queue[0].q=0; check(false);
        if (miss.state!=1 || miss.texture!=1 || miss.filter!=1 || miss.vertex!=1) std::abort();
    }
    std::mt19937 rng(52047);
    std::vector<std::uint8_t> initial(kMemorySize), expected(kMemorySize);
    for (auto &v : initial) v = static_cast<std::uint8_t>(rng());
    std::memcpy(memory(),initial.data(),kMemorySize);
    std::uint32_t palette[512];
    for (auto &v:palette) v=rng();
    auto verify=[&]<unsigned fmt>() {
        for (unsigned w:{1u,2u,4u,8u,16u,64u,128u,256u}) {
            unsigned h=std::min(w*2,256u);
            unsigned bp=11843, bw=std::max(1u,w/64u), csa=w%13+16;
            std::vector<std::uint32_t> out(w*h);
            scene_texels<fmt>(out.data(),bp,bw,w,h,palette,csa);
            for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
                auto raw=read_pixel(fmt,bp,bw,x,y);
                auto want=fmt==PSMCT32 ? raw : palette[raw+(fmt==PSMT4 ? (csa&15)*16 : 0)];
                if (out[y*w+x]!=want) std::abort();
            }
        }
    };
    verify.operator()<PSMCT32>();
    verify.operator()<PSMT8>();
    verify.operator()<PSMT4>();
    std::puts("OK texture GS a 32, 8 e 4 bit, 24 dimensioni e formati");
    // Chunks straddle both swizzle pages and 2048-pixel wraparound.
    constexpr unsigned uploads[] = {PSMCT32, PSMCT16, PSMCT16S, PSMT8};
    std::vector<std::uint8_t> payload(65536);
    for (auto &v : payload) v = static_cast<std::uint8_t>(rng());
    for (unsigned i = 0; i < 32; ++i) {
        const unsigned psm = uploads[i % 4], bytes = bits_per_pixel(psm) / 8;
        g_state.bitbltbuf = (16376ull << 32) | (std::uint64_t(i / 4) << 48) | (std::uint64_t(psm) << 56);
        g_state.trxpos = ((i & 8 ? 2037ull : 58ull) << 32) | ((i & 16 ? 2045ull : 30ull) << 48);
        g_state.trxreg = 151ull | (77ull << 32);
        g_transfer = {true};
        std::memcpy(memory(), initial.data(), kMemorySize);
        for (unsigned off = 0; off + bytes <= payload.size() && g_transfer.active; off += bytes) {
            std::uint32_t val = 0;
            std::memcpy(&val, payload.data() + off, bytes);
            transfer_pixel(val);
        }
        std::memcpy(expected.data(), memory(), kMemorySize);
        g_transfer = {true};
        std::memcpy(memory(), initial.data(), kMemorySize);
        for (unsigned off = 0; off < payload.size();) {
            const auto n = std::min<std::size_t>(payload.size() - off, (1 + rng() % 256) * 16);
            feed_image(payload.data() + off, n);
            off += n;
        }
        if (g_transfer.active || g_transfer.x || g_transfer.y != 77 || std::memcmp(expected.data(), memory(), kMemorySize)) {
            std::fprintf(stderr, "Divergenza nel trasferimento %u\n", i);
            return 1;
        }
    }
    constexpr unsigned formats[] = {PSMCT32, PSMCT24, PSMCT16, PSMT8, PSMT4};
    constexpr unsigned masks[] = {0, 0xff000000u, 0x12345678, 0xffffffffu};
    for (unsigned i = 0; i < 160; ++i) {
        State state{};
        const bool texture = i >= 80;
        state.prim = 6 | (texture ? 0x10 : 0) | (i & 8 ? 0x100 : 0);
        state.prmodecont = 1;
        state.scanmsk = (i / 10) % 4;
        auto &c = state.ctx[0];
        c.scissor = 3ull | (111ull << 16) | (2ull << 32) | (72ull << 48);
        c.frame = (2ull << 16) | ((i & 1 ? 1ull : 0ull) << 24) | (std::uint64_t(masks[(i / 2) % 4]) << 32);
        c.zbuf = (i % 5 ? 13ull : 0ull) | (std::uint64_t(i % 3) << 24) | (std::uint64_t((i / 8) & 1) << 32);
        c.test = i % 7 ? 0x30000 : 0;
        c.fba = i % 3 == 0;
        c.tex0 = 2048ull | (2ull << 14) | (std::uint64_t(formats[i % 5]) << 20) |
                 (7ull << 26) | (7ull << 30) | (1ull << 34);
        c.tex1 = 32 | (i % 3 == 0 ? 64 : 0);
        for (auto &v : state.clut) v = rng();
        Vertex v[2]{};
        v[0].u = v[0].v = 8;
        v[1].x = 112 * 16;
        v[1].y = 74 * 16;
        v[1].u = v[1].x + 8 + (i % 3 == 1 ? 4 : 0);
        v[1].v = v[1].y + 8 + (i % 3 == 2 ? 4 : 0);
        for (auto &p : v) {
            p.r = rng(); p.g = rng(); p.b = rng(); p.a = rng(); p.z = rng();
            p.q = i & 2 ? 1.f : .5f;
            p.s = p.u * p.q / 2048.f;
            p.t = p.v * p.q / 2048.f;
        }
        if (i & 4) std::swap(v[0], v[1]);
        state.queue[0] = v[0]; state.queue[1] = v[1];
        for (int repeat = 0; repeat < 4; ++repeat) {
            if (repeat == 2) {
                initial[0] ^= 0x7f;
                initial[2048 * 256 + 8] ^= 255;
                state.clut[0] ^= 0xabcdef;
            }
            if (repeat == 3) state.queue[1].g ^= 32;
            std::memcpy(memory(), initial.data(), kMemorySize);
            reference::draw(state, state.queue, 2);
            std::memcpy(expected.data(), memory(), kMemorySize);
            std::memcpy(memory(), initial.data(), kMemorySize);
            memo::draw(state, 2);
            if (std::memcmp(expected.data(), memory(), kMemorySize)) {
                std::fprintf(stderr, "Divergenza grafica al caso %u replica %d\n", i, repeat);
                return 1;
            }
        }
    }
    // RGB-preserving blends from the body editor, including negative
    // controls for conditional blending, alpha rejection and depth.
    for (unsigned i=0; i<64; ++i) {
        State s{};
        s.prim=0x4e;
        s.prmodecont=1;
        s.pabe=(i>>2)&1;
        s.scanmsk=(i>>3)&3;
        auto &c=s.ctx[0];
        c.scissor=(95ull<<16)|(63ull<<48);
        c.frame=(2ull<<16)|((i&1ull)<<24)|(std::uint64_t(masks[(i/2)%4])<<32);
        c.zbuf=(i%3 ? 17ull : 0ull)|(10ull<<24)|((i&1ull)<<32);
        c.test=i%11==10 ? 0x50000 : i%13==12 ? 0x30001 : 0x3140a;
        c.alpha=i%7==6 ? 0x64 : 0x6a;
        c.fba=(i>>4)&1;
        auto &q=s.queue[1];
        q.x=96*16; q.y=64*16; q.z=rng();
        q.r=17; q.g=100; q.b=211; q.a=(i&32) ? 127 : 128;
        std::memcpy(memory(),initial.data(),kMemorySize);
        reference::draw(s,s.queue,2);
        std::memcpy(expected.data(),memory(),kMemorySize);
        std::memcpy(memory(),initial.data(),kMemorySize);
        raster::draw(s,s.queue,2);
        if (std::memcmp(expected.data(),memory(),kMemorySize)) {
            std::fprintf(stderr,"Divergenza passaggio alfa %u\n",i);
            return 1;
        }
    }
    // Opaque RGBA sprites. Include overlapping reads and writes, reversed
    // axes, masked destinations, wrapping, tint, and both UV and STQ.
    for (unsigned i = 0; i < 64; ++i) {
        State s{};
        s.prim = 0x16 | (i & 1 ? 0x100 : 0);
        s.prmodecont = 1;
        auto &c = s.ctx[0];
        c.scissor = 1ull | (120ull << 16) | (3ull << 32) | (74ull << 48);
        c.frame = (2ull << 16) | (std::uint64_t(masks[i % 4]) << 32);
        c.test = 0x30002;
        c.fba = i >> 5;
        c.zbuf = 1ull << 32;
        c.tex0 = (i & 2 ? 4096ull : 0ull) | (2ull << 14) | (7ull << 26) | (7ull << 30)
               | (std::uint64_t((i >> 2) & 3) << 34);
        c.tex1 = i & 16 ? 0x60 : 0;
        c.clamp = (i & 15) | (127ull << 14) | (127ull << 34);
        auto &p = s.queue[0], &q = s.queue[1];
        p.x = 3; p.y = 12; q.x = 1924; q.y = 1241;
        p.s = -.125f; p.t = .375f; q.s = 1.03f; q.t = .887f;
        p.u = 6; p.v = 7; q.u = 2120; q.v = 1543;
        p.q = .3f; q.q = i & 32 ? 0.f : .733f;
        if (i & 4) std::swap(p.x, q.x);
        if (i & 8) std::swap(p.y, q.y);
        q.r = rng(); q.g = rng(); q.b = rng(); q.a = rng();
        std::memcpy(memory(), initial.data(), kMemorySize);
        reference::draw(s, s.queue, 2);
        std::memcpy(expected.data(), memory(), kMemorySize);
        std::memcpy(memory(), initial.data(), kMemorySize);
        memo::draw(s, 2);
        if (std::memcmp(expected.data(), memory(), kMemorySize)) {
            std::fprintf(stderr, "Divergenza sprite RGBA %u\n", i);
            return 1;
        }
    }
    for (unsigned i = 0; i < 12; ++i) {
        State s{};
        s.prim = (i % 3 == 0 ? 4 : 6) | 16 | (i % 2 ? 64 : 0);
        const int n = (s.prim & 7) == 4 ? 3 : 2;
        s.prmodecont = 1;
        auto &c = s.ctx[0];
        c.frame = (10ull << 16) | (std::uint64_t(i % 4 == 2 ? PSMCT16S : PSMCT32) << 24);
        c.scissor = (639ull << 16) | (511ull << 48);
        if (i == 2) c.clamp = 1ull | (1ull << 2);
        if (i == 10) c.clamp = (2ull << 2) | (447ull << 34);
        c.xyoffset = 8 | (8ull << 32);
        c.test = 0x30000;
        c.alpha = 0x44;
        c.zbuf = 300 | (1ull << 32);
        c.tex0 = (i == 9 ? 0ull : 5120ull) | (10ull << 14) | (10ull << 26) | (10ull << 30) | (1ull << 34);
        c.tex1 = 32 | 64;
        for (auto &v : s.queue) {
            v.r = v.g = v.b = v.a = 128;
            v.q = 1;
        }
        s.queue[1].x = 640*16; s.queue[1].y = (i % 4 == 2 ? 512 : 448)*16;
        s.queue[1].s = .625f; s.queue[1].t = .4375f;
        s.queue[2].x = 640*16; s.queue[2].s = .625f;
        for (int pass = 0; pass < 3; ++pass) {
            if (pass == 2) initial[5120*256 + 128] ^= 255;
            std::memcpy(memory(), initial.data(), kMemorySize);
            reference::draw(s, s.queue, n);
            std::memcpy(expected.data(), memory(), kMemorySize);
            std::memcpy(memory(), initial.data(), kMemorySize);
            auto before = memo::hits;
            memo::draw(s, n);
            if ((pass == 1 && memo::hits == before) || std::memcmp(expected.data(), memory(), kMemorySize)) {
                std::fprintf(stderr, "Divergenza a schermo intero %u, prova %d\n", i, pass);
                return 1;
            }
        }
    }
    for (unsigned i = 0; i < 16; ++i) {
        State s{};
        s.prim = 3 | 16 | 8 | (i & 1 ? 64 : 0);
        s.prmodecont = 1;
        auto &c = s.ctx[0];
        c.frame = 10ull << 16;
        c.scissor = (639ull << 16) | (447ull << 48);
        c.test = 0x10000 | ((i % 4) << 17) | (i & 4 ? 0x380d : 0);
        c.alpha = 0x44;
        c.zbuf = 300 | (std::uint64_t(i % 3) << 24);
        c.tex0 = 5120ull | (10ull << 14) | (10ull << 26) | (10ull << 30) | (1ull << 34);
        c.tex1 = 32 | 64;
        for (auto &v : s.queue) {
            v.r = v.g = v.b = v.a = 128;
            v.z = rng(); v.q = .5f;
        }
        s.queue[1].x = 220*16; s.queue[1].s = .25f; s.queue[1].q = 1.f;
        s.queue[2].y = 120*16; s.queue[2].t = .125f;
        for (int pass = 0; pass < 5; ++pass) {
            if (pass == 3) initial[5120*256] ^= 0x7f;
            if (pass == 4) s.queue[1].z ^= 0x40000000;
            std::memcpy(memory(), initial.data(), kMemorySize);
            reference::draw(s, s.queue, 3);
            std::memcpy(expected.data(), memory(), kMemorySize);
            std::memcpy(memory(), initial.data(), kMemorySize);
            memo::draw(s, 3);
            if (std::memcmp(expected.data(), memory(), kMemorySize)) return 2;
        }
    }
    // Opaque strips from the body editor. Exercise the four-wide coverage
    // mask, both windings, clipped tails, depth equality and varying LOD.
    // Some textures overlap the destination or depth buffer, so testing
    // only the final colour image would miss reordered reads and writes.
    for (unsigned i = 0; i < 352; ++i) {
        State s{};
        s.prim = 0x1c;
        s.prmodecont = 1;
        auto &c = s.ctx[0];
        c.frame = 2ull << 16;
        c.scissor = (i % 5) | ((89ull + (i % 4)) << 16) | (3ull << 32) | (66ull << 48);
        c.xyoffset = 273ull | (197ull << 32);
        c.zbuf = 32 | (10ull << 24);
        c.test = i & 1 ? 0x5040b : 0x50000;
        c.fba = (i >> 6) & 1;
        const unsigned bp = i % 5 == 0 ? 0 : i % 5 == 1 ? 1024 : 8192;
        c.tex0 = bp | (2ull << 14) | (7ull << 26) | (7ull << 30) | (1ull << 34);
        c.tex1 = i % 4 == 0 ? 0 : i % 4 == 1 ? 0x60 : 0xffffffb500000174ull;
        c.clamp = i % 7 == 0 ? 5 : 0;
        if (i >= 256) {
            // PAL club. Distinct mip images and fractional bias exercise
            // blending across levels, including the last available level.
            s.prim = i & 1 ? 0x5c : 0x1c;
            s.colclamp = 1;
            c.tex1 = (i & 2 ? 0x168ull : 0x16cull) | ((i % 48ull) << 32);
            c.miptbp1 = 8704ull | (1ull << 14) | (8832ull << 20) |
                        (1ull << 34) | (8864ull << 40) | (1ull << 54);
            c.alpha = i & 4 ? 0x44 : 0x58;
            c.test = i & 1 ? (i & 8 ? 0x500cb : 0x5006b) : 0x50000;
            if (i & 1) c.zbuf |= 1ull << 32;
        }
        auto &v = s.queue;
        const bool direct = i & 2;
        for (auto &p : v) {
            p.r = direct ? 128 : 245; p.g = direct ? 128 : 119;
            p.b = direct ? 128 : 1; p.a = direct ? 128 : 224;
            p.z = i & 4 ? 32768 : rng() % 80000;
            p.q = i & 8 ? .01f + (rng() % 400) / 16000.f : .5f + (rng() % 200) / 200.f;
            p.s = (int(rng() % 2048) - 1024) * p.q / 500.f;
            p.t = (int(rng() % 2048) - 1024) * p.q / 500.f;
        }
        v[0].x = 273 - (rng() % 200); v[0].y = 197 + (rng() % 16);
        v[1].x = 273 + 95 * 16; v[1].y = 197 + (rng() % 256);
        v[2].x = 273 + (rng() % 1450); v[2].y = 197 + 72 * 16;
        if (i & 16) std::swap(v[0], v[1]);
        if (i & 32) {
            // A long diagonal ending at an exact pixel centre.
            v[2].x = 273 + 71 * 16; v[2].y = 197 + 63 * 16;
            v[0].x = 273; v[0].y = 197;
        }
        if (i % 11 == 0) for (auto &p : v) p.q = 0.f;
        if (i % 13 == 0) v[2].b ^= 1;
        if (i >= 128) {
            for (auto &p : v) {
                p.r = rng() & 255; p.g = rng() & 255;
                p.b = rng() & 255; p.a = rng() & 255;
            }
            if (i % 3 == 0) v[0].a = 0, v[1].a = 255, v[2].a = 128;
            if (i % 5 == 0) v[0].r = v[1].r = v[2].r = 255;
        }
        std::memcpy(memory(), initial.data(), kMemorySize);
        if (i & 4)
            for (unsigned x = 0; x < 96; ++x) write_pixel(PSMZ16S, 1024, 2, x, 20, 32768);
        reference::draw(s, v, 3);
        std::memcpy(expected.data(), memory(), kMemorySize);
        std::memcpy(memory(), initial.data(), kMemorySize);
        if (i & 4)
            for (unsigned x = 0; x < 96; ++x) write_pixel(PSMZ16S, 1024, 2, x, 20, 32768);
        raster::draw(s, v, 3);
        if (std::memcmp(expected.data(), memory(), kMemorySize)) {
            std::fprintf(stderr, "Divergenza triangolo RGBA %u\n", i);
            return 5;
        }
    }
    // Two additive passes seen together in the PAL room. Vary destination
    // alpha, texture aliases, clipping, winding, palette and depth equality.
    // Keep near misses on the normal path and compare all colour/Z bytes.
    for (unsigned i = 0; i < 216; ++i) {
        State s{};
        const bool direct = i >= 144;
        const bool textured = direct || i % 3 != 0;
        s.prim = textured ? 0x25c : 0x4c;
        s.prmodecont = 1;
        s.colclamp = i % 17 != 0;
        s.pabe = i % 19 == 0;
        auto &c = s.ctx[textured];
        c.frame = (2ull << 16) | (i % 23 == 0 ? 0xff00000000000000ull : 0);
        c.scissor = (i % 7) | ((87ull + i % 4) << 16) | (3ull << 32) | (63ull << 48);
        c.xyoffset = 273ull | (197ull << 32);
        c.zbuf = 32 | (10ull << 24) | (textured ? 0 : (1ull << 32));
        c.test = textured ? 0x50000 : 0x58802;
        if (i % 29 == 0) c.test |= 0x4000;
        c.alpha = i % 13 ? 0x58 : 0x44;
        c.fba = i & 1;
        const unsigned bp = i % 5 == 0 ? 0 : i % 5 == 1 ? 1024 : 8192;
        const unsigned format = direct ? PSMCT32 : (i % 3 == 1 ? PSMT4 : PSMT8);
        c.tex0 = bp | (2ull << 14) | (std::uint64_t(format) << 20) |
                 (7ull << 26) | (7ull << 30) | (1ull << 34) | (1ull << 35) | ((i % 16ull) << 56);
        if (direct) c.tex0 |= (i % 16ull) << 51;
        c.tex1 = 0x60;
        c.clamp = i & 2 ? 5 : 0;
        for (auto &entry : s.clut) entry = rng();
        auto &v = s.queue;
        for (auto &p : v) {
            p.r = rng(); p.g = rng(); p.b = rng(); p.a = rng();
            p.z = i & 4 ? 32768 : rng() % 80000;
            p.q = i & 8 ? .5f : .03f + (rng() % 150) / 100.f;
            p.s = (int(rng() % 1024) - 512) * p.q / 400.f;
            p.t = (int(rng() % 1024) - 512) * p.q / 400.f;
        }
        v[0].x = 273 - rng() % 200; v[0].y = 197;
        v[1].x = 273 + 95 * 16; v[1].y = 197 + rng() % 256;
        v[2].x = 273 + rng() % 1450; v[2].y = 197 + 72 * 16;
        if (i & 16) std::swap(v[0], v[1]);
        for (unsigned pass = 0; pass < 2; ++pass) {
            std::memcpy(memory(), initial.data(), kMemorySize);
            for (unsigned x = 0; x < 96; ++x) {
                write_pixel(PSMZ16S, 1024, 2, x, 20, 32768);
                write_pixel(PSMCT32, 0, 2, x, 20, ((x % 3 == 0 ? 255u : (x % 3) * 64u) << 24) | 0xfe11ff);
            }
            if (!pass) {
                reference::draw(s, v, 3);
                std::memcpy(expected.data(), memory(), kMemorySize);
            } else raster::draw(s, v, 3);
        }
        if (std::memcmp(expected.data(), memory(), kMemorySize)) {
            std::fprintf(stderr, "Divergenza passaggio additivo %u\n", i);
            return 7;
        }
    }
    // Narrow, paletted keyboard strips. Compare both halves separately so a
    // second write cannot hide a shared-edge or depth error in the first.
    // Random backgrounds and palettes cover negative differences and alpha
    // above 128. Also hit the fallbacks for aliasing, wrap and non-flat Z.
    for (unsigned i = 0; i < 64; ++i) {
        State s{};
        s.prim = 0x54;
        s.prmodecont = 1;
        s.colclamp = i & 1;
        auto &c = s.ctx[0];
        c.frame = 2ull << 16;
        c.scissor = (i % 5) | ((110ull + i % 4) << 16) | (2ull << 32) | (91ull << 48);
        c.zbuf = 32 | (10ull << 24);
        c.test = 0x30000;
        c.alpha = 0x8000000044ull;
        c.clamp = 5;
        c.tex1 = 0x60;
        const unsigned bp = i % 16 == 0 ? 0 : i % 16 == 1 ? 1024 : i % 16 == 2 ? 16380 : 8192;
        c.tex0 = bp | (2ull << 14) | (std::uint64_t(PSMT8) << 20) | (3ull << 26) |
                 ((i & 2 ? 8ull : 6ull) << 30) | (1ull << 34);
        for (auto &entry : s.clut) entry = rng();
        Vertex quad[4]{};
        for (int j = 0; j < 4; ++j) {
            auto &p = quad[j];
            p.x = j < 2 ? 5 : 116 * 16 + 9;
            p.y = j == 0 || j == 3 ? 94 * 16 + 7 : 12;
            p.q = i & 4 ? .5f + float(rng() % 100) / 100.f : 1.f;
            p.s = (j < 2 ? 0.f : 1.f) * p.q;
            p.t = (j == 0 || j == 3 ? .75f : 0.f) * p.q;
            if (i & 8) { p.s = p.s * 1.5f - .25f; p.t = p.t * 2.f - .25f; }
            p.z = i % 16 == 3 ? rng() : 65272;
            p.r = i & 16 ? 245 : 128; p.g = 76; p.b = 89;
            p.a = i & 32 ? 255 : i % 5 ? 127 : 0;
        }
        for (unsigned half = 0; half < 2; ++half) {
            auto &v = s.queue;
            for (unsigned j = 0; j < 3; ++j) v[j] = quad[(half * 2 + j) % 4];
            if (i & 1) std::swap(v[0], v[1]);
            std::memcpy(memory(), initial.data(), kMemorySize);
            reference::draw(s, v, 3);
            std::memcpy(expected.data(), memory(), kMemorySize);
            std::memcpy(memory(), initial.data(), kMemorySize);
            raster::draw(s, v, 3);
            if (std::memcmp(expected.data(), memory(), kMemorySize)) {
                std::fprintf(stderr, "Divergenza striscia PSMT8 %u metà %u\n", i, half);
                return 6;
            }
        }
    }
    // Both axes cross texture boundaries. Exercise repeated and clamped taps
    // at fractional coordinates with a varying perspective denominator.
    for (unsigned modes = 0; modes < 16; ++modes) {
        State s{};
        s.prim = 3 | 16;
        s.prmodecont = 1;
        auto &c = s.ctx[0];
        c.frame = 1ull << 16;
        c.scissor = (31ull << 16) | (31ull << 48);
        c.tex0 = 2048ull | (1ull << 14) | (3ull << 26) | (3ull << 30) | (1ull << 34) | (1ull << 35);
        c.tex1 = 32 | 64;
        c.clamp = modes | (2ull << 4) | (5ull << 14) | (1ull << 24) | (4ull << 34);
        auto &v = s.queue;
        v[0].s = -.75f; v[0].t = -.4f; v[0].q = .71f;
        v[1].x = 32 * 16; v[1].s = 2.1f; v[1].t = .3f; v[1].q = .94f;
        v[2].y = 32 * 16; v[2].s = .18f; v[2].t = 1.8f; v[2].q = .67f;
        std::memcpy(memory(), initial.data(), kMemorySize);
        reference::draw(s, v, 3);
        std::memcpy(expected.data(), memory(), kMemorySize);
        std::memcpy(memory(), initial.data(), kMemorySize);
        raster::draw(s, v, 3);
        if (std::memcmp(expected.data(), memory(), kMemorySize)) {
            std::fprintf(stderr, "Divergenza ai bordi della texture, modi %u\n", modes);
            return 4;
        }
    }
    if (!memo::geom_hits || memo::geom_bytes > 2 * memo::budget) return 3;
    std::printf("OK memoria video identica, %llu riusi di cui %llu in prospettiva\n",
                (unsigned long long)memo::hits, (unsigned long long)memo::geom_hits);
}
