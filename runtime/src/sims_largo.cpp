// Schermo largo vero per The Sims Bustin' Out (SLES-52047). Il codice tradotto chiama queste funzioni all'ingresso di cinque
// funzioni del gioco (le chiamate le mette scripts/ganci_largo.py in generated/sims):
//   prospettiva 0024C4E0 e 002B1598: chi chiede 4:3 riceve il rapporto vero dello schermo, quindi la camera vede di piu' ai lati;
//   sprite 00296E38, 00297320 e 002970C8: coordinate 0..1 dell'interfaccia, strette verso il centro per restare in 4:3;
//   riquadro 0024C700: i riquadri 3D dentro l'interfaccia seguono la stessa stretta.
#include "ps2/generated.hpp"
#include "ps2/largo.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <tuple>

namespace ps2 {

// PS2_ASPECT serve alle prove senza finestra: 2.174 = iPhone 17 in orizzontale.
static float initial_aspect() { const char *v = std::getenv("PS2_ASPECT"); return v ? std::strtof(v, nullptr) : 0.0f; }
std::atomic<float> g_display_aspect{initial_aspect()};

float display_aspect() {
    const float a = g_display_aspect.load(std::memory_order_relaxed);
    return a > 0.0f ? a : 4.0f / 3.0f;
}

namespace {
constexpr float kOld = 4.0f / 3.0f;
// Memoria del kernel PS2 che questo runtime non usa: la funzione del gioco ricopia subito i dati, qui restano per una chiamata.
constexpr std::uint32_t kScratch = 0x000A0000u, kScratchEnd = 0x000C0000u;

float bits(std::uint32_t v) { float f; std::memcpy(&f, &v, 4); return f; }
std::uint32_t raw(float f) { std::uint32_t v; std::memcpy(&v, &f, 4); return v; }
float ldf(std::uint32_t a) { return bits(ld32(a)); }
void stf(std::uint32_t a, float f) { st32(a, raw(f)); }
float squeeze() { return kOld / display_aspect(); }
float near_center(float x, float s) { return 0.5f + (x - 0.5f) * s; }
bool full(float a, float b) { const float lo = a < b ? a : b, hi = a < b ? b : a; return lo <= 0.004f && hi >= 0.996f; }

const bool g_log = std::getenv("SIMS_LOG_2D") != nullptr;
void note(const char *what, std::uint32_t tex, float x0, float y0, float x1, float y1, std::uint32_t ra) {
    if (!g_log) return;
    static std::set<std::tuple<std::uint32_t, std::uint32_t, int, int, int, int>> seen;
    const unsigned tw = tex ? ld32(tex + 16) & 0xFFFF : 0, th = tex ? ld32(tex + 16) >> 16 : 0;
    if (seen.size() < 4000 && seen.emplace(ra, tex, int(x0 * 100), int(y0 * 100), int(x1 * 100), int(y1 * 100)).second)
        std::fprintf(stderr, "2d %s ra=%08X tex=%08X %ux%u  %.3f,%.3f  %.3f,%.3f\n", what, ra, tex, tw, th, x0, y0, x1, y1);
}
}  // namespace

void largo_perspective(Cpu &c) {
    const float a = bits(c.f[13]);
    if (a > 1.3330f && a < 1.3337f) c.f[13] = raw(display_aspect());
    // Oltre alla camera logica, il gioco ricostruisce la proiezione per disegnare il lotto.
    const auto ritorno = c.r[31].w[0];
    if (ritorno == 0x00103BB4u || ritorno == 0x00185C64u) {
        const float fov = tocco_fov();
        if (fov > 0) {
            constexpr float radianti = 0.01745329252f;
            c.f[12] = raw(2 * std::atan(std::tan(fov * radianti * 0.5f) / bits(c.f[13])) / radianti);
            c.f[14] = raw(0.05f);
        }
    }
}

void largo_viewport(Cpu &c) {
    const std::uint32_t r = c.r[5].w[0];
    const float x0 = ldf(r), x1 = ldf(r + 8);
    note("riquadro", 0, x0, ldf(r + 4), x1, ldf(r + 12), c.r[31].w[0]);
    const float s = squeeze();
    if (full(x0, x1) || s > 0.999f) return;
    stf(kScratch, near_center(x0, s));
    st32(kScratch + 4, ld32(r + 4));
    stf(kScratch + 8, near_center(x1, s));
    st32(kScratch + 12, ld32(r + 12));
    c.r[5].d[0] = kScratch;
}

// 0024C598(sinistra, destra, basso, alto, ...): la pellicola dell'interfaccia animata (00224AC0, 640x448 punti) si allarga, cosi' i suoi
// pezzi restano in 4:3 al centro. Le altre proiezioni piatte coprono tutto lo schermo e restano come sono.
void largo_ortho(Cpu &c) {
    const std::uint32_t ra = c.r[31].w[0];
    if (ra < 0x00224AC0u || ra >= 0x00224C08u) return;
    const float l = bits(c.f[12]), r = bits(c.f[13]), mid = (l + r) * 0.5f, half = (r - l) * 0.5f / squeeze();
    c.f[12] = raw(mid - half);
    c.f[13] = raw(mid + half);
}

// 00298EF8 e 00299228(contesto, matrice): proiezione e modello-vista caricate nel VU1
namespace { float g_proj[16]; }
void largo_matrix(Cpu &c) {
    if (!g_log) return;
    const std::uint32_t m = c.r[5].w[0];
    for (int i = 0; i < 16; ++i) g_proj[i] = ldf(m + i * 4);
    static std::set<std::tuple<std::uint32_t, int, int, int>> seen;
    if (seen.size() < 3000 && g_proj[11] == 0.0f && seen.emplace(c.r[31].w[0], int(g_proj[0] * 1000), int(g_proj[5] * 1000), int(g_proj[12] * 100)).second)
        std::fprintf(stderr, "2d matrice ra=%08X  sx=%.5f sy=%.5f tx=%.3f ty=%.3f w=%.2f\n", c.r[31].w[0], g_proj[0], g_proj[5], g_proj[12], g_proj[13], g_proj[15]);
}
void largo_strip(Cpu &c) {  // 00296198(contesto, vertici da 0x50, quanti), 002963F0(contesto, quanti, posizioni...)
    if (!g_log) return;
    const bool packed = c.r[6].w[0] < 4096 && c.r[5].w[0] > 4096;
    const std::uint32_t v = packed ? c.r[5].w[0] : c.r[6].w[0], n = packed ? c.r[6].w[0] : c.r[5].w[0], step = packed ? 0x50 : 16;
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (std::uint32_t i = 0; i < n && i < 400; ++i) {
        const float x = ldf(v + i * step), y = ldf(v + i * step + 4);
        x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
    }
    note(packed ? "striscia" : "strisciaB", ld32(c.r[4].w[0] + 0x8C), x0, y0, x1, y1, c.r[31].w[0]);
}

// 00296E38(z, contesto, angolo0, angolo1, uv0, uv1, colore)
void largo_quad(Cpu &c) {
    const std::uint32_t a = c.r[5].w[0], b = c.r[6].w[0];
    const float x0 = ldf(a), x1 = ldf(b);
    note("quadro", ld32(c.r[4].w[0] + 0x8C), x0, ldf(a + 4), x1, ldf(b + 4), c.r[31].w[0]);
    const float tutto[4] = {x0, ldf(a + 4), x1, ldf(b + 4)};
    mappa_quadri(ld32(c.r[4].w[0] + 0x8C), tutto, c.r[31].w[0]);
    float dx = 0, dy = 0;
    const bool menu = menu_sposta(c.r[31].w[0], dx, dy);
    const float s = squeeze();
    // Il logo Maxis e' un'immagine 256x256 a tutto schermo disegnata da 001FEC88 (che disegna anche la sfumatura 8x256 dei menu, quella resta
    // larga). 0029576C invece e' la ricomposizione dell'intero fotogramma: stringerla stringe tutto due volte.
    const std::uint32_t tx = ld32(c.r[4].w[0] + 0x8C);
    const bool immagine = c.r[31].w[0] == 0x001FEC88u && tx && ld32(tx + 16) == 0x01000100u;
    if (immagine && g_tocco_attivo.load(std::memory_order_relaxed)) tocco_logo_visibile();
    if (!menu && ((full(x0, x1) && !immagine) || s > 0.999f)) return;
    stf(kScratch, near_center(x0 + dx, s));
    stf(kScratch + 4, ldf(a + 4) + dy);
    stf(kScratch + 16, near_center(x1 + dx, s));
    stf(kScratch + 20, ldf(b + 4) + dy);
    c.r[5].d[0] = kScratch;
    c.r[6].d[0] = kScratch + 16;
}

// 00297320(z, contesto, quanti, rettangoli[quanti] = x0 y0 x1 y1 u0 v0 u1 v1, colore)
void largo_quads(Cpu &c) {
    const std::uint32_t n = c.r[5].w[0], from = c.r[6].w[0];
    if (n == 0 || n > (kScratchEnd - kScratch) / 32) return;
    note("gruppo", ld32(c.r[4].w[0] + 0x8C), ldf(from), ldf(from + 4), ldf(from + 8), ldf(from + 12), c.r[31].w[0]);
    float sposta = 0;
    if (rileva_comandi()) {
        float tutto[4] = {1e9f, 1e9f, -1e9f, -1e9f};
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t q = from + i * 32;
            tutto[0] = std::min({tutto[0], ldf(q), ldf(q + 8)}), tutto[2] = std::max({tutto[2], ldf(q), ldf(q + 8)});
            tutto[1] = std::min({tutto[1], ldf(q + 4), ldf(q + 12)}), tutto[3] = std::max({tutto[3], ldf(q + 4), ldf(q + 12)});
        }
        sposta = mappa_quadri(ld32(c.r[4].w[0] + 0x8C), tutto, c.r[31].w[0]);
    }
    float dy = 0;
    const bool menu = menu_sposta(c.r[31].w[0], sposta, dy);
    const float s = squeeze();
    if (s > 0.999f && sposta == 0 && !menu) return;
    for (std::uint32_t i = 0; i < n; ++i) {
        const std::uint32_t src = from + i * 32, dst = kScratch + i * 32;
        for (std::uint32_t k = 0; k < 32; k += 4) st32(dst + k, ld32(src + k));
        const float x0 = ldf(src) + sposta, x1 = ldf(src + 8) + sposta;
        if (dy != 0) stf(dst + 4, ldf(src + 4) + dy), stf(dst + 12, ldf(src + 12) + dy);
        if (full(x0, x1)) continue;
        stf(dst, near_center(x0, s));
        stf(dst + 8, near_center(x1, s));
    }
    c.r[6].d[0] = kScratch;
}

// 002970C8(z, contesto, posizione, scala della texture, colore)
void largo_tile(Cpu &c) {
    const std::uint32_t p = c.r[5].w[0], k = c.r[6].w[0];
    note("timbro", ld32(c.r[4].w[0] + 0x8C), ldf(p), ldf(p + 4), ldf(k), ldf(k + 4), c.r[31].w[0]);
    const float s = squeeze();
    float dx = 0, dy = 0;
    const bool menu = menu_sposta(c.r[31].w[0], dx, dy);
    const bool tasto = !menu && tasto_timbro(ld32(c.r[4].w[0] + 0x8C), ldf(p), ldf(p + 4), ldf(k), ldf(k + 4), c.r[31].w[0]);
    if (s > 0.999f && !menu && !tasto) return;
    if (tasto) dx = -20;
    if (c.r[31].w[0] == 0x00148928u && menu) dx = -20;  // l'icona di Croce accanto alla voce: col dito non serve
    stf(kScratch, near_center(ldf(p) + dx, s));
    stf(kScratch + 4, ldf(p + 4) + dy);
    stf(kScratch + 16, ldf(k) * s);
    st32(kScratch + 20, ld32(k + 4));
    c.r[5].d[0] = kScratch;
    c.r[6].d[0] = kScratch + 16;
}

// Lingua. Il gioco traduce il numero della console (1 en, 2 fr, 3 es, 4 de, 5 it, 6 nl) nel suo (2, 3, 6, 4, 5, 7) in 00100438, ma
// quando carica un salvataggio usa la lingua scritta li' dentro: qui la si riscrive con quella scelta nell'app appena prima.
static unsigned lingua_del_gioco() {
    constexpr unsigned kGioco[8] = {0, 2, 3, 6, 4, 5, 7, 0};
    return kGioco[g_options.language & 7u];
}
void largo_lingua_profilo(Cpu &) {
    const std::uint32_t p = ld32(0x003F8B28u);
    if (const unsigned l = lingua_del_gioco(); l && p) st8(p + 0x38u, static_cast<std::uint8_t>(l));
}
void largo_lingua_partita(Cpu &) {
    if (const unsigned l = lingua_del_gioco()) st8(0x003F8BBCu, static_cast<std::uint8_t>(l));
}

}  // namespace ps2
