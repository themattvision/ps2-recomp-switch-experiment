// Host regression test. Compile with the same flags as tests/gs_replay.cpp.
#include "../../runtime/src/gs/gs.cpp"
#include "../../runtime/src/gs/raster.cpp"

namespace {
using namespace ps2::gs;
constexpr unsigned tbp = 5120, width = 32;
std::vector<std::uint8_t> initial(kMemorySize), expected(kMemorySize), previous(kMemorySize);
unsigned checks;

State sprite(unsigned format = PSMCT32) {
    State s{};
    s.prim = 6 | 16;
    s.prmodecont = 1;
    auto &c = s.ctx[0];
    c.frame = 1ull << 16;
    c.scissor = (31ull << 16) | (31ull << 48);
    c.test = 0x30000;
    c.zbuf = 300 | (1ull << 32);
    c.tex0 = tbp | (1ull << 14) | (std::uint64_t(format) << 20) |
             (5ull << 26) | (5ull << 30) | (1ull << 34);
    c.miptbp1 = (tbp + 32ull) | (1ull << 14) | ((tbp + 64ull) << 20) | (1ull << 34);
    for (auto &v : s.queue) {
        v.r = v.g = v.b = v.a = 128;
        v.q = 1.f;
    }
    s.queue[1].x = s.queue[1].y = width * 16;
    s.queue[1].s = s.queue[1].t = 1.f;
    return s;
}

void check(State &s, bool hit, bool changed = false) {
    ++checks;
    std::memcpy(g_memory, initial.data(), kMemorySize);
    raster::draw(s, s.queue, 2);
    std::memcpy(expected.data(), g_memory, kMemorySize);
    if (changed && previous == expected)
        throw std::runtime_error("La modifica di prova non ha cambiato l'immagine");
    std::memcpy(g_memory, initial.data(), kMemorySize);
    const auto before = memo::hits;
    const auto scissor = s.ctx[0].scissor;
    memo::draw(s, 2);
    if ((memo::hits != before) != hit || scissor != s.ctx[0].scissor ||
        std::memcmp(expected.data(), g_memory, kMemorySize))
        throw std::runtime_error("Riuso o memoria video errati");
    previous.swap(expected);
}
}

int main() try {
    build_tables();
    for (unsigned i = 0; i < kMemorySize; ++i)
        initial[i] = std::uint8_t((i * 73u) ^ (i >> 5) ^ (i >> 13));
    auto s = sprite();
    auto &c = s.ctx[0];
    check(s, false);
    s.prim |= 0x1234ull << 32;
    s.colclamp |= 0x80000000ull;
    s.pabe |= 6;
    c.test |= 1ull << 35;
    c.clamp = (127ull << 4) | (111ull << 34);
    c.tex1 = 0x777ull << 32;
    check(s, true);
    initial[tbp * 256] ^= 1;
    check(s, false, true);
    // Keep U regional and V repeating, then invert the two axes.
    for (unsigned axis = 0; axis < 2; ++axis) {
        const unsigned active = axis ? 34 : 14, other = axis ? 14 : 34;
        c.clamp = (2ull << (axis * 2)) | (12ull << active);
        check(s, false, true);
        c.clamp |= 5ull << other;
        check(s, true);
        c.clamp ^= 1ull << active;
        check(s, false, true);
    }
    c.clamp = 0;
    // MXL = 2. Compare the last available level with a fractional LOD.
    for (unsigned filter = 0; filter <= 5; ++filter) {
        const unsigned mag = filter == 1 || filter >= 4;
        c.tex1 = 1 | (2 << 2) | (mag << 5) | (filter << 6) | (20ull << 32);
        check(s, false);
        c.tex1 += 32ull << 32;
        check(s, filter < 2, filter >= 2);
    }
    // MMIN and MMAG differ, so K can switch between two filters at level 0.
    c.tex1 = 1 | (1 << 5);
    check(s, false);
    c.tex1 |= 16ull << 32;
    check(s, false, true);
    for (unsigned format : {PSMT4, PSMT4HL, PSMT4HH, PSMT8, PSMT8H}) {
        s = sprite(format);
        c.tex0 |= 7ull << 56;
        const unsigned first = format == PSMT8 || format == PSMT8H ? 0 : 7 * 16;
        std::memset(initial.data() + tbp * 256, 0, 8192);
        check(s, false);
        s.clut[first ? first - 1 : 256] ^= 1;
        check(s, true);
        s.clut[first] ^= 1;
        check(s, false, true);
    }
    std::printf("OK %u confronti della cache su %u byte ciascuno\n", checks, kMemorySize);
    return 0;
} catch (const std::exception &e) {
    std::fprintf(stderr, "Prova %u, %s\n", checks, e.what());
    return 1;
}
