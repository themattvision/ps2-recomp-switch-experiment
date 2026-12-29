// Col dito non si parla di tasti: le scritte del gioco che nominano il controller cambiano in memoria (tabelle dei testi, UTF-16) e
// tornano quelle vere quando si gioca col controller. Ogni scritta nuova e' piu' corta di quella che sostituisce. Italiano e
// inglese.
#include "ps2/largo.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace ps2 {
namespace {
constexpr std::uint32_t kDa = 0x01400000u, kA = 0x01FF0000u, kFetta = 0x00040000u;
// Le frasi del gioco non stanno nel codice, solo le prime quattro lettere, la lunghezza e un'impronta. parole.py le ricava.
struct Cambio { std::uint64_t capo; std::size_t lunga; std::uint64_t firma; std::u16string dopo; bool intera; };
const std::vector<Cambio> kCambi = {
#include "parole_gioco.inc"
};
std::uint64_t impronta(const std::uint8_t *p, std::size_t n) {  // FNV-1a
    std::uint64_t h = 14695981039346656037ull;
    for (std::size_t i = 0; i < n * 2; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
std::u16string leggi(std::uint32_t a, std::size_t massimo = 600) {
    std::u16string s;
    while (s.size() < massimo && ld16(a)) s += char16_t(ld16(a)), a += 2;
    return s;
}
void scrivi(std::uint32_t a, const std::u16string &s, std::size_t spazio) {
    for (std::size_t i = 0; i < spazio; ++i) st16(a + std::uint32_t(i) * 2, i < s.size() ? s[i] : 0);
}
struct Cambiata { std::u16string prima, dopo; };
std::map<std::uint32_t, Cambiata> g_cambiate;
std::uint32_t g_dove = kDa;

void prova(std::uint32_t a) {
    for (const Cambio &k : kCambi) {
        if (std::memcmp(g_ram + a, &k.capo, 8) != 0 || impronta(g_ram + a, k.lunga) != k.firma) continue;
        std::uint32_t inizio = a;
        for (int i = 0; i < 600 && ld16(inizio - 2); ++i) inizio -= 2;
        const std::u16string tutta = leggi(inizio);
        if (tutta.size() >= 600 || (k.intera && tutta.size() != k.lunga)) continue;
        std::u16string nuova = tutta;
        nuova.replace((a - inizio) / 2, k.lunga, k.dopo);
        auto &c = g_cambiate[inizio];
        if (c.dopo != tutta) c.prima = tutta;  // due cambi nella stessa scritta: l'originale resta il primo
        c.dopo = nuova;
        scrivi(inizio, nuova, tutta.size());
        return;
    }
}
}  // namespace

// Una fetta di memoria per fotogramma (il giro intero dura un secondo): trova anche i testi caricati dopo, cambiando luogo.
void parole_col_dito() {
    static const auto inizi = [] {  // le prime due lettere di ogni frase, per scartare in fretta il resto
        std::vector<bool> v(1u << 16);
        for (const Cambio &k : kCambi) v[(k.capo & 0xff) << 8 | (k.capo >> 16 & 0xff)] = true;
        return v;
    }();
    const std::uint32_t fine = std::min(g_dove + kFetta, kA);
    for (std::uint32_t a = g_dove; a < fine; a += 2) {
        const std::uint8_t *p = g_ram + a;
        if (p[1] == 0 && p[3] == 0 && inizi[p[0] << 8 | p[2]]) prova(a);
    }
    g_dove = fine >= kA ? kDa : fine;
}
void parole_col_controller() {
    for (const auto &[a, c] : g_cambiate)
        if (leggi(a) == c.dopo) scrivi(a, c.prima, c.prima.size());
    g_cambiate.clear();
    g_dove = kDa;
}
}  // namespace ps2
