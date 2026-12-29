#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <sys/stat.h>

namespace nxsim {
namespace files {
using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;

inline File open_exact(const std::string &path, std::uint64_t size) {
    struct stat info{};
    if (stat(path.c_str(), &info) || !S_ISREG(info.st_mode) || std::uint64_t(info.st_size) != size)
        return File(nullptr, std::fclose);
    return File(std::fopen(path.c_str(), "rb"), std::fclose);
}

// Detect incomplete copies and mismatched builds. This is not an authenticity check.
inline bool matches(std::FILE *file, std::size_t count, std::uint32_t expected) {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> entries{};
        for (std::uint32_t n = 0; n < entries.size(); ++n) {
            std::uint32_t c = n;
            for (int i = 0; i < 8; ++i) c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0u);
            entries[n] = c;
        }
        return entries;
    }();
    std::array<unsigned char, 8192> bytes;
    std::uint32_t crc = 0xffffffffu;
    while (count) {
        const auto n = count < bytes.size() ? count : bytes.size();
        if (std::fread(bytes.data(), 1, n, file) != n) return false;
        for (std::size_t i = 0; i < n; ++i) crc = table[(crc ^ bytes[i]) & 255] ^ (crc >> 8);
        count -= n;
    }
    return ~crc == expected;
}

inline bool sector(std::FILE *file, long index, std::uint32_t crc) {
    return std::fseek(file, index * 2048L, SEEK_SET) == 0 && matches(file, 2048, crc);
}
} // namespace files

inline const char *check_game_files(const std::string &dir) {
    // Sample the volume descriptor, SYSTEM.CNF and the last sector of the local
    // PAL image. Avoid reading two gigabytes from the SD at every launch.
    auto disc = files::open_exact(dir + "/sims.iso", 2140110848);
    if (!disc || !files::sector(disc.get(), 16, 0x6f368c04) ||
        !files::sector(disc.get(), 348, 0x616226ee) || !files::sector(disc.get(), 1044975, 0xa84a87dd))
        return "Controlla sims.iso in /switch/FuoriTutti. Serve la copia PAL SLES_520.47 completa.";
    auto elf = files::open_exact(dir + "/SLES_520.47", 3135696);
    if (!elf || !files::matches(elf.get(), 3135696, 0x0b8d1eb0))
        return "Ricopia il file SLES_520.47 preparato per Switch in /switch/FuoriTutti.";
    auto patches = files::open_exact(dir + "/patches.txt", 79);
    if (!patches || !files::matches(patches.get(), 79, 0x512fee46))
        return "Ricopia patches.txt in /switch/FuoriTutti.";
    return nullptr;
}
} // namespace nxsim
