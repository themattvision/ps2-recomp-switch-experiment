// Banco di prova da riga di comando (solo Mac, spento se manca SIMS_BANCO=<cartella>): il gioco sta fermo alla fine di un fotogramma e
// aspetta comandi dal fifo <cartella>/in, una riga ciascuno; risponde in <cartella>/out. Lo usa strumenti/b.py.
// Dopo 30 minuti senza comandi si chiude da solo.
#include "ps2/generated.hpp"
#include "ps2/largo.hpp"
#include "ps2/system.hpp"

#ifdef __APPLE__
#include <TargetConditionals.h>
#include <poll.h>
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace ps2 {
bool request_state_operation(bool loading, const char *path, void (*complete)(bool, bool));
#if TARGET_OS_OSX || TARGET_OS_SIMULATOR
namespace {
long g_go = 0;
int g_in = -1;
std::FILE *g_out = nullptr;
std::string g_pending;
std::uint16_t g_hold = 0, g_tap = 0;
int g_tap_left = 0;

// Una riga dal fifo, con scadenza.
bool next_line(std::string &line) {
    for (;;) {
        if (const std::size_t end = g_pending.find('\n'); end != std::string::npos) {
            line = g_pending.substr(0, end);
            g_pending.erase(0, end + 1);
            return true;
        }
        pollfd p{g_in, POLLIN, 0};
        if (poll(&p, 1, 30 * 60 * 1000) <= 0) return false;
        char buffer[4096];
        const ssize_t n = read(g_in, buffer, sizeof buffer);
        if (n <= 0) return false;
        g_pending.append(buffer, std::size_t(n));
    }
}

void photo(const std::string &path) {
    std::vector<std::uint32_t> px;
    std::uint32_t w = 0, h = 0;
    if (!display_frame(px, w, h)) {
        std::fprintf(g_out, "niente immagine\n");
        return;
    }
    std::FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    std::vector<std::uint8_t> row(std::size_t(w) * h * 3);
    for (std::size_t i = 0; i < std::size_t(w) * h; ++i) {
        row[i * 3] = std::uint8_t(px[i]);
        row[i * 3 + 1] = std::uint8_t(px[i] >> 8);
        row[i * 3 + 2] = std::uint8_t(px[i] >> 16);
    }
    std::fwrite(row.data(), 1, row.size(), f);
    std::fclose(f);
}
}  // namespace

void sims_banco() {
    static const char *dir = std::getenv("SIMS_BANCO");
    if (!dir) return;
    if (g_in < 0) {
        g_out = std::fopen((std::string(dir) + "/out").c_str(), "w");
        g_in = open((std::string(dir) + "/in").c_str(), O_RDWR);
        if (g_in < 0 || !g_out) std::_Exit(3);
    }
    if (g_tap_left > 0 && --g_tap_left == 0) g_tap = 0, set_pad_buttons(g_hold);
    if (g_go > 0 && --g_go > 0) return;
    std::string line;
    for (;;) {
        if (!next_line(line)) std::_Exit(0);
        std::istringstream s(line);
        std::string op, rest;
        s >> op;
        if (op == "vai") {
            s >> g_go;
            if (g_go > 0) return;
        } else if (op == "tasti") {
            unsigned m = 0;
            s >> std::hex >> m;
            g_hold = std::uint16_t(m);
            set_pad_buttons(g_hold | g_tap);
        } else if (op == "colpo") {
            unsigned m = 0;
            int n = 4;
            s >> std::hex >> m >> std::dec >> n;
            g_tap = std::uint16_t(m);
            g_tap_left = (n > 0 ? n : 4) + 1;
            set_pad_buttons(g_hold | g_tap);
        } else if (op == "asse") {
            int a = 0, v = 128;
            s >> a >> v;
            set_pad_axis(a, std::uint8_t(v));
        } else if (op == "foto") {
            std::getline(s >> std::ws, rest);
            photo(rest);
        } else if (op == "leggi") {
            std::uint32_t a = 0, n = 4;
            s >> std::hex >> a >> std::dec >> n;
            for (std::uint32_t i = 0; i < n; ++i) std::fprintf(g_out, "%08X%c", ld32(a + i * 4), i % 8 == 7 || i + 1 == n ? '\n' : ' ');
        } else if (op == "scrivi") {
            std::uint32_t a = 0, v = 0;
            s >> std::hex >> a >> v;
            st32(a, v);
        } else if (op == "dump") {
            std::getline(s >> std::ws, rest);
            if (std::FILE *f = std::fopen(rest.c_str(), "wb")) {
                std::fwrite(g_ram, 1, 0x2000000, f);
                std::fclose(f);
            }
        } else if (op == "carica" || op == "salva") {
            std::getline(s >> std::ws, rest);
            request_state_operation(op == "carica", rest.c_str(), nullptr);
            g_go = 1;
            return;
        } else if (op == "dove") {
            std::fprintf(g_out, "fotogramma %llu\n", static_cast<unsigned long long>(frames_run()));
        } else if (op == "eco") {
            std::getline(s, rest);
            std::fprintf(g_out, "%s\n", rest.c_str());
        } else if (op == "traccia") {
            std::getline(s >> std::ws, rest);
            sims_traccia(rest, g_out);
        } else if (op == "dito") {
            std::getline(s >> std::ws, rest);
            sims_tocco_prova(rest, g_out);
        } else if (op == "fine") {
            std::_Exit(0);
        }
        std::fflush(g_out);
    }
}
#else
void sims_banco() {}
#endif
}  // namespace ps2
