#include "../game_files.hpp"
#include "ps2/disc.hpp"
#include <cassert>
#include <cstring>

int main(int argc, char **argv) {
    assert(argc == 2);
    const std::string dir = argv[1];
    if (const char *problem = nxsim::check_game_files(dir)) {
        std::fprintf(stderr, "%s\n", problem);
        return 1;
    }
    assert(nxsim::check_game_files(dir + "/missing"));
    auto tiny = nxsim::files::open_exact(dir + "/patches.txt", 79);
    assert(tiny && !nxsim::files::matches(tiny.get(), 79, 0));
    std::rewind(tiny.get());
    assert(!nxsim::files::matches(tiny.get(), 80, 0x512fee46));
    assert(!nxsim::files::open_exact(dir + "/patches.txt", 80));
    assert(ps2::disc::open(dir + "/sims.iso"));
    std::vector<std::uint8_t> original;
    std::string program, why;
    assert(ps2::disc::read_boot_elf(program, original, why));
    assert(program.find("SLES_520.47") != std::string::npos);
    auto patched = nxsim::files::open_exact(dir + "/SLES_520.47", original.size());
    assert(patched);
    std::vector<std::uint8_t> local(original.size());
    assert(std::fread(local.data(), 1, local.size(), patched.get()) == local.size());
    unsigned differences = 0;
    for (std::size_t i = 0; i < original.size(); ++i) {
        if (original[i] == local[i]) continue;
        assert((i >= 0x17eb50 && i < 0x17eb58) || (i >= 0x17eb80 && i < 0x17eb88));
        ++differences;
    }
    assert(differences == 13);
    std::puts("OK disco PAL, avvio SLES_520.47, programma locale e correzioni");
}
