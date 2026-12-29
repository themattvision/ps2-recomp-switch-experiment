// Native test of the Switch CPU display path, without starting the emulator.
#include "../../runtime/src/gs/gs.cpp"
#include <random>

namespace ps2 { Options g_options{}; }
namespace ps2::hw { std::uint32_t crt_mode() { return 0x50; } }

namespace {
using namespace ps2::gs;

struct Surface {
    std::uint64_t page, stride, format, x, y;
    std::uint64_t reg() const {
        return page | (stride << 9) | (format << 15) | (x << 32) | (y << 43);
    }
    std::uint32_t color(unsigned col, unsigned row) const {
        auto c = read_pixel(format, page * 32, stride, x + col, y + row);
        if (format == PSMCT16 || format == PSMCT16S)
            c = ((c & 31u) << 3) | ((c & 0x3e0u) << 6) | ((c & 0x7c00u) << 9);
        return c | 0xff000000u;
    }
};

std::uint64_t rectangle(unsigned x, unsigned y, unsigned width, unsigned height) {
    return x | (std::uint64_t(y) << 12) | (std::uint64_t(width - 1) << 32) | (std::uint64_t(height - 1) << 44);
}
}

int main() {
    using namespace ps2::gs;
    build_tables();
    std::mt19937 rng(12345);
    for (auto &byte : g_memory) byte = static_cast<std::uint8_t>(rng());
    constexpr unsigned formats[] = {PSMCT32, PSMCT24, PSMCT16, PSMCT16S, PSMT8, PSMT4};
    constexpr int shift[] = {-37, 0, 27, 149};
    for (unsigned i = 0; i < 192; ++i) {
        const unsigned width = 131, height = 41;
        const Surface base{511, (i / 2) % 4, formats[i % 6], i % 2 ? 63u : 2047u, i % 3 ? 31u : 2047u};
        const Surface overlay{509, 3, formats[(i / 2) % 6], 59, 29};
        const int ox = shift[(i / 6) % 4], oy = shift[(i / 24) % 4];
        const bool doubled = (i / 96) != 0;
        DisplayRegs regs{};
        regs.pmode = 0xff23;
        regs.smode2 = doubled ? 3 : 0;
        regs.dispfb[0] = overlay.reg();
        regs.dispfb[1] = base.reg();
        regs.display[0] = rectangle(100 + ox, 100 + oy, 92, 48);
        regs.display[1] = rectangle(100, 100, width, height);
        std::uint32_t w, h;
        std::vector<std::uint32_t> result;
        if (!display(regs, result, w, h) || w != width || h != height) return 1;
        for (int y = 0; y < int(h); ++y) {
            for (int x = 0; x < int(w); ++x) {
                const bool on = x >= ox && x < ox + 92 && y >= oy && y < oy + 48;
                const auto expected = on ? overlay.color(x - ox, (y - oy) / (doubled ? 2 : 1))
                                         : base.color(x, y / (doubled ? 2 : 1));
                if (result[y * w + x] != expected) {
                    std::fprintf(stderr, "Scanout case %u differs at (%d,%d)\n", i, x, y);
                    return 1;
                }
            }
        }
    }
    std::puts("OK 192 scanout comparisons");
}
