// AArch64 host test. Build with -O2 -ffp-contract=off -Iruntime/include.
#include "../vu_arm.inc"

#include <array>
#include <cstdint>
#include <cstdio>
#include <random>

namespace {
using ps2::vuops::v4u;
using Word = std::uint64_t;
constexpr Word towardZero = 3ull << 22, flush = 1ull << 24, defaultNaN = 1ull << 25;

Word fpcr() {
    Word value;
    asm volatile("mrs %0, fpcr" : "=r"(value) :: "memory");
    return value;
}
void setFpcr(Word value) {
    asm volatile("msr fpcr, %0" :: "r"(value) : "memory");
}
Word kickControl;
int kickUnit;
std::uint32_t kickAddress;
} // namespace

void ps2::vu::kick(int unit, std::uint32_t address) {
    kickControl = fpcr();
    kickUnit = unit;
    kickAddress = address;
}

namespace {
bool check(const char *where, Word expected) {
    const Word actual = fpcr();
    if (actual == expected) return true;
    std::fprintf(stderr, "%s FPCR expected %llx got %llx\n", where,
                 static_cast<unsigned long long>(expected), static_cast<unsigned long long>(actual));
    return false;
}

struct Input { v4u acc, a, b; };
using Output = std::array<v4u, 5>;
constexpr unsigned count = 256;
using Inputs = std::array<Input, count>;
using Outputs = std::array<Output, count>;

// Keep the arithmetic inside each guard even with default compiler assumptions about FPCR.
[[gnu::noinline]] void reference(const Inputs &inputs, Outputs &results) {
    using namespace ps2::vuops;
    for (unsigned i = 0; i < count; ++i) {
        const auto &[acc, a, b] = inputs[i];
        results[i] = {vaddd(a, b), vsubd(a, b), vmuld(a, b), vmaddd(acc, a, b), vmsubd(acc, a, b)};
    }
}
[[gnu::noinline]] void candidate(const Inputs &inputs, Outputs &results) {
    using namespace ps2::vuarm;
    for (unsigned i = 0; i < count; ++i) {
        const auto &[acc, a, b] = inputs[i];
        results[i] = {vaddd(a, b), vsubd(a, b), vmuld(a, b), vmaddd(acc, a, b), vmsubd(acc, a, b)};
    }
}

bool compare(const Inputs &inputs, Word base, Word caller) {
    Outputs expected, actual;
    setFpcr(base);
    {
        ps2::vuops::VuDaz guard;
        if (!check("reference body", base | towardZero)) return false;
        reference(inputs, expected);
    }
    if (!check("reference return", base)) return false;
    setFpcr(caller);
    {
        ps2::vuarm::VuDaz guard;
        if (!check("ARM body", caller | towardZero | flush)) return false;
        candidate(inputs, actual);
        ps2::vuarm::vkick(guard.csr, 1, 0x1230);
        if (kickControl != caller || kickUnit != 1 || kickAddress != 0x1230) {
            std::fprintf(stderr, "vkick did not pass the caller state and arguments\n");
            return false;
        }
        if (!check("after vkick", caller | towardZero | flush)) return false;
    }
    if (!check("ARM return", caller)) return false;
    {
        ps2::vuarm::VuDaz guard;
        ps2::vuarm::vkick_last(guard, 1, 0x3210);
        if (kickControl != caller || kickUnit != 1 || kickAddress != 0x3210 || guard.on) {
            std::fprintf(stderr, "vkick_last did not finish in the caller state\n");
            return false;
        }
        if (!check("after vkick_last", caller)) return false;
    }
    if (!check("ARM return after vkick_last", caller)) return false;
    constexpr const char *names[] = {"add", "sub", "mul", "madd", "msub"};
    for (unsigned i = 0; i < count; ++i)
        for (unsigned op = 0; op < expected[i].size(); ++op)
            for (unsigned lane = 0; lane < 4; ++lane) {
                if (expected[i][op][lane] == actual[i][op][lane]) continue;
                const auto &[acc, a, b] = inputs[i];
                std::fprintf(stderr, "%s lane %u acc %08x a %08x b %08x expected %08x got %08x\n",
                             names[op], lane, acc[lane], a[lane], b[lane],
                             expected[i][op][lane], actual[i][op][lane]);
                return false;
            }
    return true;
}
} // namespace

int main() {
    const Word original = fpcr();
    struct Restore { Word value; ~Restore() { setFpcr(value); } } restore{original};
    const Word base = original & ~(towardZero | flush | defaultNaN);
    constexpr std::uint32_t edge[] = {
        0, 1, 0x007fffff, 0x00800000, 0x00800001, 0x01000000, 0x3f000000, 0x3f7fffff,
        0x3f800000, 0x3f800001, 0x40000000, 0x7f7ffffe, 0x7f7fffff, 0x7f800000, 0x7f800001, 0x7fc00000
    };
    auto special = [](unsigned i) { return edge[i & 15] | ((i & 16u) << 27); };
    std::mt19937 random(0xbadc0de);
    setFpcr(base);
    static ps2::Vu0Regs ref{}, arm{};
    for (unsigned i=0;i<65536;i++) {
        for (auto &x:ref.vf[7].w) {
            unsigned bits=random();
            if (i%3==0) x=special(bits);
            else if (i%3==1) x=(bits&0x807fffffu)|((120u+(bits>>23)%14u)<<23);
            else x=bits;
        }
        arm.vf[7]=ref.vf[7];
        for (unsigned op:{0x73u,0x78u,0x7cu}) {
            ps2::vuops::efu(ref,op,7,i%4);
            {
                ps2::vuarm::VuDaz guard;
                ps2::vuarm::vefu(guard.csr,arm,op,7,i%4);
                if (!check("after EFU",base|towardZero|flush)) return 1;
            }
            if (!check("EFU return",base) || arm.p!=ref.p) {
                std::fprintf(stderr,"EFU %x sample %u expected %08x got %08x\n",op,i,ref.p,arm.p);
                return 1;
            }
        }
    }
    std::puts("VU ARM EFU matched 65536 vectors across three operations");
    random.seed(0xbadc0de); // Keep the original arithmetic regression corpus.
    constexpr unsigned edgeCases = 32 * 32 * 32, randomCases = 1u << 22;
    constexpr unsigned total = edgeCases + randomCases;
    static_assert(total % (4 * count) == 0);
    Inputs inputs;
    for (unsigned n = 0; n < total;) {
        setFpcr(base);
        for (auto &[acc, a, b] : inputs) {
            for (unsigned lane = 0; lane < 4; ++lane, ++n) {
                acc[lane] = n < edgeCases ? special(n >> 10) : random();
                a[lane] = n < edgeCases ? special(n >> 5) : random();
                b[lane] = n < edgeCases ? special(n) : random();
            }
            acc = ps2::vuops::vfix(acc);
            a = ps2::vuops::vfix(a);
            b = ps2::vuops::vfix(b);
        }
        // Cycle through all caller rounding modes, FZ and DN combinations.
        const Word caller = base | (Word((n / (4 * count)) & 15) << 22);
        if (!compare(inputs, base, caller)) return 1;
    }
    std::printf("VU ARM matched %u lane triples across five operations\n", total);
}
