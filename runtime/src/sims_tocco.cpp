// Si gioca col dito. L'app manda qui i tocchi grezzi (tocco_dito, coordinate 0..1 sull'immagine intera); una volta per fotogramma
// (sims_fotogramma) diventano gesti e, dentro due funzioni del gioco agganciate da ganci_largo.py, azioni vere:
//   00124CE0 cursore in modalita' vita: tocco sul pavimento = «Vai qui», tocco su oggetto o Sim = il suo menu, tocco su una voce = la esegue;
//   00102F90 camera: trascina = sposta, pizzico = zoom, due dita che girano = ruota.
// Fuori dalla modalita' vita (menu, dialoghi, filmati) il tocco diventa tasti, vedi interfaccia().
#include "ps2/generated.hpp"
#include "ps2/largo.hpp"
#include "ps2/system.hpp"
#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#ifdef __SWITCH__
#include "../../switch/map.hpp"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ps2 {
namespace kernel { std::uint32_t guest_call(Cpu &c, std::uint32_t address, const std::uint32_t *args, int n); }
std::atomic<bool> g_dito_voluto{std::getenv("SIMS_TOCCO") != nullptr};
std::atomic<bool> g_tocco_attivo{false}, g_veloce{false};
std::atomic<int> g_schermata{0};
std::atomic<bool> g_soffitto_vicino{true};
std::atomic<float> g_sensibilita_camera{1.0f};
std::atomic<bool> g_prima_persona{false};
std::atomic<float> g_fov_prima_persona{85};
static std::atomic<int> g_cambia_visuale{0};
static std::atomic<bool> g_cambia_muri{false};
static bool g_forza_visuale = false, g_visuale_app = false;
bool tocco_forza_visuale() { return g_forza_visuale; }
float tocco_fov() { return g_visuale_app ? g_fov_prima_persona.load(std::memory_order_relaxed) : 0; }
void tocco_prima_persona(bool solo_uscita) { g_cambia_visuale = solo_uscita ? 2 : 1; }
void tocco_muri() {
    if (g_prima_persona.load(std::memory_order_relaxed)) g_cambia_muri = true;
    else tocco_pulsante(0x2000);
}

namespace {
constexpr float kOld = 4.0f / 3.0f;
constexpr std::uint32_t kAppunti = 0x000BFF00u;  // memoria del kernel PS2 che il runtime non usa (vedi sims_largo.cpp)
// Indirizzi del gioco (SLES-52047)
constexpr std::uint32_t kSimDelGiocatore = 0x003F8AACu, kCursore = 0x003F8AB8u, kLotto = 0x003F8AC0u, kSuoni = 0x003F773Cu;
constexpr std::uint32_t kClasseSim = 0x003B3A78u;
enum Tasto : std::uint16_t { SELECT = 1, START = 8, SU = 0x10, DESTRA = 0x20, GIU = 0x40, SINISTRA = 0x80, L1 = 0x400, R1 = 0x800,
                             TRIANGOLO = 0x1000, CERCHIO = 0x2000, CROCE = 0x4000, QUADRATO = 0x8000 };

float bits(std::uint32_t v) { float f; std::memcpy(&f, &v, 4); return f; }
std::uint32_t raw(float f) { std::uint32_t v; std::memcpy(&v, &f, 4); return v; }
float ldf(std::uint32_t a) { return bits(ld32(a)); }
void stf(std::uint32_t a, float f) { st32(a, raw(f)); }
bool buono(std::uint32_t a) { return a >= 0x00100000u && a < 0x02000000u && (a & 3u) == 0; }
struct P2 { float x, y; };
struct P3 { float x, y, z; };
struct Sguardo {
    float yaw = 0, pitch = 0;
    std::uint64_t rilasciato = 0;
} g_intorno;
P2 g_angoli_dito{};
P3 leggi3(std::uint32_t a) { return {ldf(a), ldf(a + 4), ldf(a + 8)}; }

std::uint32_t chiama(Cpu &c, std::uint32_t f, std::initializer_list<std::uint32_t> a) {
    std::uint32_t v[4] = {};
    std::copy(a.begin(), a.end(), v);
    return kernel::guest_call(c, f, v, 4);
}
// Metodo virtuale: la tabella sta in oggetto+dove, ogni voce e' (spostamento a 16 bit, funzione)
std::uint32_t metodo(Cpu &c, std::uint32_t o, std::uint32_t dove, std::uint32_t voce, std::initializer_list<std::uint32_t> a = {}) {
    const std::uint32_t t = ld32(o + dove);
    std::uint32_t v[4] = {o + std::uint32_t(std::int32_t(std::int16_t(ld16(t + voce - 4)))), 0, 0, 0};
    std::copy(a.begin(), a.end(), v + 1);
    return kernel::guest_call(c, ld32(t + voce), v, 4);
}
// ---------------------------------------------------------------- tocchi e gesti
struct Evento { int id, fase; float x, y; };
std::mutex g_mutex;
std::deque<Evento> g_eventi;
struct Dito { P2 via, ora; std::uint64_t t; };
std::map<int, Dito> g_dita;
bool g_mosso = false, g_due = false;
P2 g_vel{0, 0};
std::uint64_t g_ultimo_movimento = 0;

struct Tocco { P2 p; std::uint64_t t; };
std::deque<Tocco> g_tocchi;        // tocchi brevi da servire
std::uint64_t g_vita = 0;          // ultimo fotogramma in cui il cursore del gioco era libero
std::uint64_t g_logo = 0;
bool g_salta_logo = false;
float g_velocita_logo = 0;
struct Camera { bool segue = false; P2 da{0, 0}, a{0, 0}; float zoom = 1.0f, giro = 0.0f; bool centra = false; } g_cam;
P2 g_inerzia{0, 0};
std::string g_detto;               // per il banco

bool in_vita() { return frames_run() - g_vita <= 6; }
// dallo schermo intero al 4:3 centrale dell'interfaccia
P2 dentro(P2 p) { return {0.5f + (p.x - 0.5f) * display_aspect() / kOld, p.y}; }

// ---------------------------------------------------------------- tasti
struct Colpo { std::uint16_t tasti; int giu, su; };
std::deque<Colpo> g_colpi;
std::uint16_t g_tenuti = 0;        // pannello del Sim aperto: il gioco vuole la freccia tenuta
bool g_tasti_miei = false;
std::atomic<std::uint16_t> g_pulsante{0};
void premi(std::uint16_t t, int giu = 5, int su = 5) { g_colpi.push_back({t, giu, su}); }
static int conta_colpo = 0;
static std::uint16_t ultimo_colpo = 0;
void servi_tasti() {
    auto &conta = conta_colpo;
    auto &prima = ultimo_colpo;
    std::uint16_t m = g_tenuti;
    if (g_veloce.load(std::memory_order_relaxed) && in_vita()) m |= R1;
    if (!g_colpi.empty()) {
        Colpo &k = g_colpi.front();
        if (conta < k.giu) m = k.tasti;
        else m = 0;
        if (++conta >= k.giu + k.su) g_colpi.pop_front(), conta = 0;
        g_tasti_miei = true;
    }
    if (m != prima) set_pad_buttons(m), prima = m;
}

// ---------------------------------------------------------------- camera del gioco
struct Vista { P3 occhio, destra, alto, avanti; float sx, sy; };
std::mutex g_cielo_mutex;
CieloVista g_cielo{};
std::uint64_t g_cielo_fotogramma = 0;
int g_minuto_quadrante = -1;
std::uint64_t g_quadrante_frame = 0;
// Legge solo il quadrante in alto a destra, anche nel formato inglese a 12 ore.
void orologio_hud(const std::string &testo) {
    const auto p = testo.find(':');
    if ((p != 1 && p != 2) || testo.size() < p + 3) return;
    auto cifra = [](char c) { return c >= '0' && c <= '9'; };
    if (!cifra(testo[0]) || !cifra(testo[p - 1]) || !cifra(testo[p + 1]) || !cifra(testo[p + 2])) return;
    int h = (p == 2 ? 10 * (testo[0] - '0') : 0) + (testo[p - 1] - '0');
    const int m = 10 * (testo[p + 1] - '0') + testo[p + 2] - '0';
    const auto suffisso = testo.substr(p + 3);
    if (suffisso == " PM" || suffisso == " AM") {
        if (h < 1 || h > 12) return;
        h = h % 12 + (suffisso == " PM" ? 12 : 0);
    } else if (!suffisso.empty()) return;
    if (h >= 24 || m >= 60) return;
    g_minuto_quadrante = h * 60 + m;
    g_quadrante_frame = frames_run();
}
// Punto di osservazione ripetibile del banco, senza spostare il Sim.
bool g_prova_vista = false;
P3 g_prova_occhio{}, g_prova_mira{};

void cielo_camera(const Vista &v) {
    if (!std::isfinite(v.sx + v.sy) || v.sx < 0.01f || v.sy < 0.01f) return;
    // Orologio del lotto, lo stesso che aggiorna ora, minuti e secondi della simulazione.
    const auto sim = ld32(0x003F7750u);
    if (!buono(sim) || sim > 0x01FFF000u) return;
    const int h = ld16(sim + 0x47c), m = ld16(sim + 0x486), s = ld16(sim + 0x488);
    if (h >= 24 || m >= 60 || s >= 60) return;
    int minuti = h * 60 + m;
    if (g_minuto_quadrante >= 0 && frames_run() - g_quadrante_frame <= 6) {
        const int scarto = std::abs(minuti - g_minuto_quadrante);
        // Evita un passo indietro al cambio di minuto tra simulazione e disegno.
        if (scarto > 1 && scarto < 1439) minuti = g_minuto_quadrante;
    }
    const float ora = minuti / 60.f + s / 3600.f;
    const float fase = (ora - 6.f) * 0.261799388f;
    const float arco = std::sin(fase);
    std::lock_guard<std::mutex> guard(g_cielo_mutex);
    g_cielo_fotogramma = frames_run();
    g_cielo = {true, {
        v.avanti.x, v.avanti.y, v.avanti.z,
        v.destra.x / v.sx, v.destra.y / v.sx, v.destra.z / v.sx,
        v.alto.x / v.sy, v.alto.y / v.sy, v.alto.z / v.sy,
    }, ora, {std::cos(fase), -0.6f * arco, 0.8f * arco}};
}
Vista vista(std::uint32_t cam) {
    const std::uint32_t m = cam + 0xC0u;
    Vista v;
    v.occhio = leggi3(cam + 0x390u);
    v.destra = {ldf(m), ldf(m + 16), ldf(m + 32)};
    v.alto = {ldf(m + 4), ldf(m + 20), ldf(m + 36)};
    v.avanti = {-ldf(m + 8), -ldf(m + 24), -ldf(m + 40)};
    v.sx = ldf(cam + 0x180u);
    v.sy = ldf(cam + 0x194u);
    return v;
}
P3 raggio(const Vista &v, P2 p) {
    const float a = (p.x * 2 - 1) / v.sx, b = (1 - p.y * 2) / v.sy;
    return {v.avanti.x + v.destra.x * a + v.alto.x * b, v.avanti.y + v.destra.y * a + v.alto.y * b, v.avanti.z + v.destra.z * a + v.alto.z * b};
}
bool schermo(const Vista &v, P3 q, P2 &p) {
    const P3 d{q.x - v.occhio.x, q.y - v.occhio.y, q.z - v.occhio.z};
    const float z = d.x * v.avanti.x + d.y * v.avanti.y + d.z * v.avanti.z;
    if (z < 0.2f) return false;
    p.x = 0.5f + 0.5f * v.sx * (d.x * v.destra.x + d.y * v.destra.y + d.z * v.destra.z) / z;
    p.y = 0.5f - 0.5f * v.sy * (d.x * v.alto.x + d.y * v.alto.y + d.z * v.alto.z) / z;
    return true;
}
bool pavimento(const Vista &v, P2 p, P3 &q, float &t) {
    const P3 r = raggio(v, p);
    if (r.z > -0.03f) return false;
    t = -v.occhio.z / r.z;
    q = {v.occhio.x + r.x * t, v.occhio.y + r.y * t, 0.0f};
    return true;
}

// ---------------------------------------------------------------- che cosa c'e' sotto il dito
struct Preso { std::uint32_t modello = 0; float t = 1e9f, volume = 1e9f; bool sim = false; };
P3 g_accanto{0, 0, -1};  // toccato un Sim che adesso non ha niente da dire: si va da lui

bool si_usa(Cpu &c, std::uint32_t modello) {  // come fa il gioco quando illumina un oggetto: ha almeno un'azione per questo Sim?
    const std::uint32_t o = chiama(c, 0x0017D9B8u, {modello});
    if (!buono(o)) return false;
    if (ld32(modello) != kClasseSim && metodo(c, o, 0x1C, 0x2C4, {0x22u}) != 0) return false;
    chiama(c, 0x0031EEE8u, {kAppunti});
    chiama(c, 0x00165AE0u, {o, kAppunti, 0});
    const bool si = chiama(c, 0x0031EF40u, {kAppunti}) != 0;
    chiama(c, 0x0031EEF8u, {kAppunti, 2});
    return si;
}

// Il pannello ordina gli indicatori diversamente dalle tabelle dei bisogni degli oggetti.
enum class Bisogno { fame, igiene, energia, socialita, comfort, vescica, divertimento, ambiente };
int g_bisogno = -1;
std::uint64_t g_bisogno_t = 0;

std::string nome_azione(Cpu &c, std::uint32_t azione) {
    const std::uint32_t nome = chiama(c, 0x002D35C0u, {azione});
    const std::uint32_t dati = buono(nome) ? ld32(nome) : 0;
    if (!buono(dati)) return {};
    const std::uint32_t testo = ld32(dati);
    if (testo < 0x00100000u || testo >= 0x01FFFF00u) return {};
    std::string risultato;
    for (unsigned i = 0; i < 80; ++i) {
        const auto lettera = ld16(testo + i * 2);
        if (!lettera) break;
        risultato += lettera < 0x80 ? char(lettera) : '?';
    }
    return risultato;
}

void azione_bisogno(Cpu &c, int bisogno) {
    const std::uint32_t sim = ld32(kSimDelGiocatore), lotto = ld32(kLotto);
    if (!buono(sim) || !buono(lotto)) return;
    const std::uint32_t gestore = ld32(lotto + 4), selezionato = ld32(sim);
    if (!buono(gestore) || !buono(selezionato)) return;
    struct Bersaglio { std::uint32_t oggetto; P3 posto; };
    std::vector<Bersaglio> bersagli;
    P3 posizione{32, 32, 0};
    for (std::uint32_t n = ld32(gestore + 4), i = 0; buono(n) && i < 600; n = ld32(n + 0x10), ++i) {
        const std::uint32_t m = ld32(n + 0x1C);
        if (!buono(m) || (ld32(m + 0x344) & 4u)) continue;
        const std::uint32_t oggetto = chiama(c, 0x0017D9B8u, {m});
        if (!buono(oggetto)) continue;
        const P3 a = leggi3(m + 0x50), b = leggi3(m + 0x5C);
        const P3 p{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f};
        if (oggetto == selezionato) posizione = p;
        else if (std::none_of(bersagli.begin(), bersagli.end(), [&](const Bersaglio &altro) { return oggetto == altro.oggetto; }))
            bersagli.push_back({oggetto, p});
    }
    constexpr std::uint32_t annunci = kAppunti - 0xA0u;
    constexpr std::uint32_t scelta = kAppunti - 0x100u;
    constexpr int indici[] = {7, 8, 5, 14, 6, 9, 15, 13};
    struct Candidato { std::uint32_t oggetto, id; float punteggio; std::string nome; };
    std::vector<Candidato> candidati;
    for (const Bersaglio &b : bersagli) {
        chiama(c, 0x0031EEE8u, {kAppunti});
        chiama(c, 0x00165AE0u, {b.oggetto, kAppunti, 0});
        for (std::uint32_t a = ld32(kAppunti), i = 0; buono(a) && i < 64; a = ld32(a), ++i) {
            const std::uint32_t voce = chiama(c, 0x002D3550u, {a});
            if (!buono(voce)) continue;
            chiama(c, 0x003463A8u, {annunci, voce});
            if (bisogno == 8) {
                std::fprintf(stderr, "bisogno azione %s @ %.2f %.2f %.2f", nome_azione(c, a).c_str(), b.posto.x, b.posto.y, b.posto.z);
                for (int j = 0; j < 16; ++j) {
                    const int base = std::int16_t(ld16(annunci + 6 + j * 8)), extra = std::int16_t(ld16(annunci + 8 + j * 8));
                    if (base || extra) std::fprintf(stderr, " %d=%d/%d", j, base, extra);
                }
                std::fprintf(stderr, "\n");
                continue;
            }
            const std::uint32_t ad = annunci + 4 + indici[bisogno] * 8;
            const float annunciato = std::int16_t(ld16(ad + 2)) + std::int16_t(ld16(ad + 4)) * 0.5f;
            std::string etichetta = nome_azione(c, a);
            std::string minuscolo = etichetta;
            std::transform(minuscolo.begin(), minuscolo.end(), minuscolo.begin(), [](unsigned char ch) { return std::tolower(ch); });
            auto inizia = [&](std::initializer_list<std::string_view> inizi) {
                return std::any_of(inizi.begin(), inizi.end(), [&](std::string_view prefisso) { return minuscolo.starts_with(prefisso); });
            };
            float beneficio = 0;
            switch (static_cast<Bisogno>(bisogno)) {
            case Bisogno::fame:
                if (inizia({"pranza", "fai uno spuntino", "mangia", "fai colazione", "cena", "eat ", "have lunch", "have dinner", "have breakfast", "have a snack"}))
                    beneficio = 45;
                else if (inizia({"prendi un piatto", "grab a plate"})) beneficio = 25;
                break;
            case Bisogno::igiene:
                if (inizia({"fai la doccia", "fai una doccia", "take a shower", "shower"})) beneficio = 100;
                else if (inizia({"fai il bagno", "take a bath", "bathe"})) beneficio = 65;
                else if (inizia({"lavati", "wash"})) beneficio = 12;
                break;
            case Bisogno::energia:
                if (inizia({"dormi", "sleep"})) beneficio = 65;
                else if (inizia({"fai un pisolino", "nap"})) beneficio = 35;
                break;
            case Bisogno::socialita:
                if (inizia({"parla", "convers", "talk", "chat"})) beneficio = 75;
                else if (inizia({"saluta", "abbraccia", "bacia sulla guancia", "greet", "hug", "kiss cheek"}) && annunciato > 0) beneficio = 20;
                break;
            case Bisogno::comfort:
                if (inizia({"siediti", "rilassati", "sit", "relax"})) beneficio = 40;
                break;
            case Bisogno::vescica:
                // «Usa» da solo è generico. Serve che l'oggetto dichiari un beneficio per la vescica.
                if (annunciato > 0) beneficio = 55;
                break;
            case Bisogno::divertimento:
                if (inizia({"balla", "guarda la tv", "gioca", "dance", "watch tv", "play "})) beneficio = 45;
                else if (inizia({"leggi ", "dipingi", "guarda i pesci", "read ", "paint", "watch fish"})) beneficio = 25;
                break;
            case Bisogno::ambiente:
                if (inizia({"pulisci", "metti in ordine", "raccogli", "butta", "ripulisci", "clean", "tidy", "pick up", "dispose"})) beneficio = 60;
                else if (inizia({"ricicla", "recycle"})) beneficio = 30;
                break;
            }
            if (beneficio <= 0) continue;
            const float valore = beneficio + std::clamp(annunciato, 0.0f, 35.0f);
            const float punteggio = valore / (1.0f + 0.025f * std::hypot(b.posto.x - posizione.x, b.posto.y - posizione.y));
            candidati.push_back({b.oggetto, ld32(a + 20), punteggio, std::move(etichetta)});
        }
        chiama(c, 0x0031EEF8u, {kAppunti, 2});
    }
    std::stable_sort(candidati.begin(), candidati.end(), [](const Candidato &a, const Candidato &b) { return a.punteggio > b.punteggio; });
    for (const Candidato &k : candidati) {
        chiama(c, 0x0031EEE8u, {kAppunti});
        chiama(c, 0x00165AE0u, {k.oggetto, kAppunti, 0});
        bool accettata = false;
        for (std::uint32_t a = ld32(kAppunti), i = 0; buono(a) && i < 64; a = ld32(a), ++i) {
            if (ld32(a + 20) != k.id || nome_azione(c, a) != k.nome) continue;
            chiama(c, 0x002D2FB8u, {scelta, a});
            accettata = metodo(c, sim, 4, 0x94, {scelta}) != 0;
            chiama(c, 0x002D3420u, {scelta, 2});
            break;
        }
        chiama(c, 0x0031EEF8u, {kAppunti, 2});
        if (accettata) {
            g_detto += "bisogno: " + k.nome + " in coda\n";
            return;
        }
    }
    g_detto += "bisogno: nessuna azione\n";
}

bool scatola(P3 o, P3 r, P3 a, P3 b, float &t) {
    float t0 = 0.0f, t1 = 1e9f;
    const float O[3] = {o.x, o.y, o.z}, R[3] = {r.x, r.y, r.z}, A[3] = {a.x, a.y, a.z}, B[3] = {b.x, b.y, b.z};
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(R[i]) < 1e-6f) {
            if (O[i] < A[i] || O[i] > B[i]) return false;
            continue;
        }
        float u = (A[i] - O[i]) / R[i], w = (B[i] - O[i]) / R[i];
        if (u > w) std::swap(u, w);
        t0 = std::max(t0, u);
        t1 = std::min(t1, w);
    }
    t = t0;
    return t0 <= t1;
}

Preso sotto(Cpu &c, const Vista &v, P2 p) {
    const std::uint32_t lotto = ld32(kLotto);
    const std::uint32_t gestore = buono(lotto) ? ld32(lotto + 4) : 0;
    if (!buono(gestore)) return {};
    const P3 r = raggio(v, p);
    const float aspetto = display_aspect();
    P3 q;
    float tp = 1e9f;
    if (!pavimento(v, p, q, tp)) tp = 1e9f;
    std::vector<Preso> presi;
    std::uint32_t nodo = ld32(gestore + 4);
    for (int i = 0; buono(nodo) && i < 600; ++i, nodo = ld32(nodo + 0x10)) {
        const std::uint32_t m = ld32(nodo + 0x1C);
        if (!buono(m)) continue;
        P3 a = leggi3(m + 0x50), b = leggi3(m + 0x5C);
        if (ld32(m) == kClasseSim) {
            // la scatola dei Sim e' larga 5 metri e centrata su di loro: si guarda la distanza a schermo dal corpo
            const float x = (a.x + b.x) * 0.5f, y = (a.y + b.y) * 0.5f;
            P2 piedi, testa;
            if (!schermo(v, {x, y, 0.0f}, piedi) || !schermo(v, {x, y, 1.75f}, testa)) continue;
            const float alto = std::fabs(piedi.y - testa.y);
            const float dy = std::max({testa.y - p.y, p.y - piedi.y, 0.0f}), dx = std::fabs(p.x - (piedi.x + testa.x) * 0.5f) * aspetto;
            const float larghezza = std::max(alto * 0.22f, 0.035f);
            if (dx > larghezza || dy > 0.03f) continue;
            const P3 d{x - v.occhio.x, y - v.occhio.y, 0.9f - v.occhio.z};
            presi.push_back({m, d.x * v.avanti.x + d.y * v.avanti.y + d.z * v.avanti.z - 0.5f, 0.3f, true});
        } else {
            if (ld32(m + 0x344) & 4u) continue;
            if (!(b.x > a.x - 0.01f) || b.x - a.x > 8.0f || b.y - a.y > 8.0f) continue;
            const float g = 0.08f;
            float t;
            if (!scatola(v.occhio, r, {a.x - g, a.y - g, a.z - g}, {b.x + g, b.y + g, b.z + g}, t)) continue;
            presi.push_back({m, t, (b.x - a.x + 0.1f) * (b.y - a.y + 0.1f) * (b.z - a.z + 0.1f), false});
        }
    }
    std::sort(presi.begin(), presi.end(), [](const Preso &a, const Preso &b) { return a.t < b.t; });
    // Il piu' vicino fra quelli che si possono usare; se dietro di lui (entro un metro e mezzo) ce n'e' uno piu' piccolo, vince il piccolo:
    // e' il caso delle cose appoggiate su un mobile.
    Preso scelto;
    g_accanto.z = -1;
    for (const Preso &k : presi) {
        if (k.t > tp + 0.6f) break;
        if (scelto.modello && (k.t > scelto.t + 1.5f || k.volume > scelto.volume * 0.5f)) continue;
        const bool si = si_usa(c, k.modello);
        char b[120];
        std::snprintf(b, sizeof b, "  %08X sim=%d t=%.2f vol=%.2f usa=%d\n", k.modello, k.sim, k.t, k.volume, si);
        g_detto += b;
        if (si) {
            if (scelto.modello && scelto.sim) continue;
            const float t = scelto.modello ? scelto.t : k.t;
            scelto = k;
            scelto.t = t;
        } else if (k.sim && !scelto.modello && g_accanto.z < 0) {
            const P3 a = leggi3(k.modello + 0x50), b = leggi3(k.modello + 0x5C);
            g_accanto = {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, 0};
        }
    }
    return scelto;
}

// ---------------------------------------------------------------- menu delle azioni
struct Riga { std::uint32_t voce; float x0, y0, x1, y1; };
std::vector<Riga> g_righe;  // coordinate nel 4:3 dell'interfaccia
std::uint64_t g_righe_t = 0;

void leggi_righe(Cpu &c, std::uint32_t s) {  // s = elenco delle voci
    g_righe.clear();
    if (!buono(s)) return;
    std::uint32_t nodo = ld32(s);
    for (int i = 0; buono(nodo) && i < 64; ++i, nodo = ld32(nodo + 8)) {
        const std::uint32_t v = ld32(nodo);
        if (!buono(v)) continue;
        const std::uint32_t q = metodo(c, v, 0x44, 0x6C);
        const P3 p = leggi3(q);
        g_righe.push_back({v, p.x, p.z, p.x + ldf(v + 0xB8) + 0.1f, p.z + 0.04f});
    }
    g_righe_t = frames_run();
}

// Aprire, confermare e chiudere lo fa il gioco stesso: qui gli si dice solo «Croce (o Cerchio) e' appena stata premuta» nel punto
// giusto (tocco_premuto), e prima si prepara cio' che leggera'. Chiamare noi quelle funzioni non si puo': aspettano semafori.
P2 g_menu_da{0.5f, 0.5f};        // dove si e' toccato, nel 4:3: li' accanto si apre il menu
P3 g_segno{0, 0, 0};             // ultimo punto toccato sul pavimento
std::uint32_t g_segno_n = 0;
enum class Ordine { nessuno, apri, conferma, chiudi, annulla };
Ordine g_ordine = Ordine::nessuno;
std::uint64_t g_ordine_t = 0;
std::uint32_t g_bersaglio = 0;   // modello da mettere nella lista del menu; 0 = pavimento
bool g_vai_da_solo = false;      // pavimento: la prima voce («Vai qui») parte senza mostrare il menu
std::uint64_t g_vai_t = 0;         // quando; per mezzo secondo il menu non si disegna
void ordina(Ordine o) { g_ordine = o; g_ordine_t = frames_run(); }

void scegli(std::uint32_t menu, std::uint32_t voce) {
    const std::uint32_t s = ld32(menu + 0x48), prima = ld32(s + 0x48);
    if (prima != voce) {
        if (buono(prima)) stf(prima + 0xA8, 0.5f);
        st32(voce + 0xA8, 0);
        st32(s + 0x48, voce);
    }
    ordina(Ordine::conferma);
}

void tocca_mondo(Cpu &c, std::uint32_t cur, P2 p) {
    const Vista v = vista(ld32(cur + 0xBC));
    P3 q;
    float t = 0;
    const Preso k = sotto(c, v, p);
    char b[160];
    g_bersaglio = k.modello;
    g_vai_da_solo = false;
    g_vai_t = 0;
    g_menu_da = dentro(p);
    if (k.modello) {
        const P3 a = leggi3(k.modello + 0x50), z = leggi3(k.modello + 0x5C);
        stf(cur + 0xA0, (a.x + z.x) * 0.5f);
        stf(cur + 0xA4, (a.y + z.y) * 0.5f);
        ordina(Ordine::apri);
        std::snprintf(b, sizeof b, "oggetto %08X sim=%d t=%.2f vol=%.2f", k.modello, k.sim, k.t, k.volume);
    } else if (pavimento(v, p, q, t) && t < 80.0f) {
        if (g_accanto.z >= 0) q = g_accanto;
        stf(cur + 0xA0, std::clamp(q.x, 1.0f, 63.0f));
        stf(cur + 0xA4, std::clamp(q.y, 1.0f, 63.0f));
        g_segno = {ldf(cur + 0xA0), ldf(cur + 0xA4), 0}, ++g_segno_n;
        g_vai_da_solo = true;
        g_vai_t = frames_run();
        ordina(Ordine::apri);
        std::snprintf(b, sizeof b, "pavimento %.2f %.2f", q.x, q.y);
    } else std::snprintf(b, sizeof b, "niente");
    g_detto += std::string(b) + "\n";
}

// Il gioco disegna il menu sempre in alto a sinistra; col dito si apre accanto al punto toccato. Si sposta solo il disegno.
P2 posto_menu() {
    if (g_righe.empty()) return {0, 0};
    float x1 = 0, y0 = 1, y1 = 0;
    for (const Riga &r : g_righe) x1 = std::max(x1, r.x1 - r.x0), y0 = std::min(y0, r.y0), y1 = std::max(y1, r.y1);
    const float largo = x1 + 0.03f, bordo = (display_aspect() / kOld - 1) * 0.5f - 0.09f;  // fin dove si puo' uscire dal 4:3, isola esclusa
    float x = g_menu_da.x + 0.07f;
    if (x + largo > 1 + bordo) x = g_menu_da.x - 0.07f - largo;
    x = std::max(x, -bordo);
    const float alto = y1 - y0;
    const float y = alto > 0.72f ? y0 : std::clamp(g_menu_da.y - alto * 0.5f, 0.2f, 0.93f - alto);
    return {x - 0.035f, y - y0};
}

void tocca_menu(std::uint32_t menu, P2 p) {
    const P2 d = dentro(p), m = posto_menu();
    const Riga *vicina = nullptr;
    float meglio = 0.045f;
    for (const Riga &r : g_righe) {
        const float x0 = r.x0 + m.x, x1 = r.x1 + m.x;
        if (d.x < x0 - 0.05f || d.x > x1 + 0.05f) continue;
        if (const float k = std::fabs(d.y - (r.y0 + r.y1) * 0.5f - m.y); k < meglio) meglio = k, vicina = &r;
    }
    if (vicina) {
        g_detto += "voce\n";
        return scegli(menu, vicina->voce);
    }
    g_detto += "menu: fuori\n";
    ordina(Ordine::chiudi);
}

// ---------------------------------------------------------------- mappa di cio' che l'interfaccia disegna
// Ogni forma (00223FF0, filmati APT su una tela 640x448), scritta (00138C08) e quadretto con texture finisce qui con il posto a schermo
// (0..1 nel 4:3): cosi' i pulsanti disegnati dal gioco si toccano dove si vedono, in qualunque menu.
enum class Cosa { forma, testo, quadro };
struct Pezzo { Cosa cosa; std::uint32_t chi; float x0, y0, x1, y1, alfa; std::string scritta; std::uint64_t t; };
std::vector<Pezzo> g_mappa;
int g_scritta = -1;                // indice della scritta che il gioco sta disegnando
void segna(Pezzo k) {
    k.t = frames_run();
    if (g_mappa.size() > 900) g_mappa.clear(), g_scritta = -1;
    for (Pezzo &m : g_mappa)
        if (m.cosa == k.cosa && m.chi == k.chi && std::fabs(m.x0 - k.x0) + std::fabs(m.y0 - k.y0) < 0.004f && m.scritta == k.scritta) {
            m = std::move(k);
            g_scritta = int(&m - g_mappa.data());
            return;
        }
    for (Pezzo &m : g_mappa)
        if (m.t + 5 < k.t || m.t > k.t) {
            m = std::move(k);
            g_scritta = int(&m - g_mappa.data());
            return;
        }
    g_mappa.push_back(std::move(k));
    g_scritta = int(g_mappa.size()) - 1;
}
bool vivo(const Pezzo &k) { return k.t + 5 >= frames_run() && k.t <= frames_run() && k.x1 > 0 && k.y1 > 0 && k.x0 < 1.2f && k.y0 < 1.0f; }
std::string g_testo;               // da 00138C08, in attesa dei suoi rettangoli

// ---------------------------------------------------------------- interfaccia del gioco, fuori dalla vita
struct Comando {
    std::uint16_t tasto;
    float x0, y0, x1, y1;
    std::string scritta;
    float icona_dx, alfa;
    std::uint64_t frame;
};
float cx(const Pezzo &k) { return (k.x0 + k.x1) * 0.5f; }
float cy(const Pezzo &k) { return (k.y0 + k.y1) * 0.5f; }

enum class Avvio { altro, principale, ingresso };
Avvio schermata_avvio() {
    for (const Pezzo &k : g_mappa) {
        if (k.cosa != Cosa::testo || !vivo(k)) continue;
        if (k.scritta == "Seleziona un ingresso MEMORY CARD") return Avvio::ingresso;
    }
    for (const Pezzo &k : g_mappa)
        if (k.cosa == Cosa::testo && vivo(k) && k.scritta == "Fuori Tutti!" && cy(k) > 0.33f && cy(k) < 0.43f)
            return Avvio::principale;
    return Avvio::altro;
}

constexpr float kIndietroASinistra = -0.307f;

// I suggerimenti a schermo («✕ OK», «△ INDIETRO», croce di frecce). Il filmato con i tasti si carica per primo, quindi le sue texture
// hanno sempre gli stessi numeri: da 2 a 9 la croce di frecce, 17 18 19 1A = croce cerchio quadrato triangolo.
std::vector<Comando> comandi() {
    std::vector<Comando> v;
    for (const Pezzo &k : g_mappa) {
        if (k.cosa != Cosa::forma || !vivo(k) || k.alfa < 0.2f) continue;
        const float l = k.x1 - k.x0, h = k.y1 - k.y0;
        std::uint16_t t = 0;
        switch (k.chi) {
        case 0x17: t = CROCE; break;
        case 0x18: t = CERCHIO; break;
        case 0x19: t = QUADRATO; break;
        case 0x1A: t = TRIANGOLO; break;
        }
        if (!t || l < 0.03f || l > 0.08f || h < 0.045f || h > 0.11f) continue;
        Comando c{t, k.x0, k.y0, k.x1, k.y1, {}, k.x1, k.alfa, k.t};
#ifdef __SWITCH__
        // Una scritta della schermata precedente non descrive un'icona appena comparsa.
        std::uint64_t ultima = k.t;
#else
        std::uint64_t ultima = 0;
#endif
        if (k.chi >= 0x17)
            for (const Pezzo &s : g_mappa)
                if (s.cosa == Cosa::testo && vivo(s) && s.t >= ultima && s.x0 > k.x1 - 0.02f && s.x0 < k.x1 + 0.09f && std::fabs(cy(s) - cy(k)) < 0.03f) {
                    ultima = s.t;
                    c.x1 = std::max(k.x1, s.x1 + 0.03f);
                    c.scritta = s.scritta;
                }
        v.push_back(c);
    }
#ifdef __SWITCH__
    // Pad e touch devono usare lo stesso gruppo anche nei menu a 25 Hz.
    // Un comando appena disegnato sostituisce quelli del pannello precedente.
    std::uint64_t latest = 0;
    for (const auto &c : v) latest = std::max(latest, c.frame);
    std::erase_if(v, [latest](const auto &c) { return c.frame != latest; });
#endif
    return v;
}
// I dialoghi APT hanno larghezze e altezze diverse. Usiamo la coppia di
// comandi sulla stessa riga, anche per il tocco sulle due pastiglie.
struct Conferma {
    float x_no, x_si, y;
    std::uint16_t no, si;
};
Conferma conferma_visibile(const std::vector<Comando> &pulsanti = comandi()) {
    for (const Comando &si : pulsanti) {
        if (si.scritta != "S?" && si.scritta != "SI" && si.scritta != "YES" && si.scritta != "Yes") continue;
        for (const Comando &no : pulsanti) {
            if (no.scritta != "NO" && no.scritta != "No") continue;
            if (si.tasto == no.tasto || std::fabs(si.y0 - no.y0) > 0.02f) continue;
            const float a = (si.x0 + si.x1) * 0.5f, b = (no.x0 + no.x1) * 0.5f;
            const float y = (si.y0 + si.y1) * 0.5f;
#ifdef __SWITCH__
            // Il dito può già essere appoggiato sul No mostrato col pad.
            // Non invertire le risposte durante il passaggio al tocco.
            if (std::fabs(no.x0 - si.x0) < 0.1f) continue;
            return {b, a, y, no.tasto, si.tasto};
#else
            if (no.x0 - si.x0 < 0.1f) continue;
            return {a, b, y, no.tasto, si.tasto};
#endif
        }
    }
    return {};
}
// Le scritte a schermo, senza le ombre e senza quelle dei suggerimenti e dell'orologio
std::vector<Pezzo> scritte(const std::vector<Comando> &com) {
    std::vector<Pezzo> v;
    for (const Pezzo &k : g_mappa) {
        if (k.cosa != Cosa::testo || !vivo(k) || (k.x0 > 0.8f && k.y0 < 0.15f)) continue;
        bool via = false;
        for (const Comando &c : com) via |= cx(k) > c.x0 && cx(k) < c.x1 && cy(k) > c.y0 && cy(k) < c.y1;
        for (const Pezzo &s : v) via |= s.scritta == k.scritta && std::fabs(cx(s) - cx(k)) + std::fabs(cy(s) - cy(k)) < 0.015f;
        if (!via) v.push_back(k);
    }
    return v;
}
bool riga_uguale(const Pezzo &a, const Pezzo &b) { return std::fabs(cy(a) - cy(b)) < 0.02f; }
// La riga scelta in un elenco e' quella con la scritta piu' grande nella sua colonna
const Pezzo *scelta(const std::vector<Pezzo> &v, const Pezzo &k) {
    const Pezzo *grande = nullptr;
    float basso = 1;
    for (const Pezzo &s : v) {
        if (std::fabs(cx(s) - cx(k)) > 0.03f) continue;
        const float h = s.y1 - s.y0;
        basso = std::min(basso, h);
        if (!grande || h > grande->y1 - grande->y0) grande = &s;
    }
    return grande && grande->y1 - grande->y0 > basso * 1.07f ? grande : nullptr;
}

// Toccata una voce lontana: si preme la freccia finche' il gioco non la mostra scelta, poi il tasto finale
struct Cammino { bool attivo = false; std::string scritta; P2 dove{0, 0}; int passi = 0; std::uint64_t quando = 0; std::uint16_t dopo = 0; int vuoti = 0; } g_cammino;
void cammina() {
    if (!g_cammino.attivo || frames_run() < g_cammino.quando || !g_colpi.empty()) return;
    const std::vector<Pezzo> v = scritte(comandi());
    const Pezzo *k = nullptr;
    for (const Pezzo &s : v)
        if (s.scritta == g_cammino.scritta && std::fabs(cx(s) - g_cammino.dove.x) < 0.05f && (!k || std::fabs(cy(s) - g_cammino.dove.y) < std::fabs(cy(*k) - g_cammino.dove.y))) k = &s;
    const Pezzo *ora = k ? scelta(v, *k) : nullptr;
    if (!ora && ++g_cammino.vuoti < 25) {  // a meta' animazione nessuna voce e' piu' grande delle altre: si aspetta
        g_cammino.quando = frames_run() + 2;
        return;
    }
    if (!ora || g_cammino.passi-- <= 0) {
        g_cammino.attivo = false;
        g_detto += "cammino: perso\n";
        return;
    }
    if (ora == k) {
        g_cammino.attivo = false;
        if (g_cammino.dopo) premi(g_cammino.dopo);
        g_detto += "cammino: arrivato\n";
        return;
    }
    g_cammino.vuoti = 0;
    g_cammino.dove = {cx(*k), cy(*k)};
    premi(cy(*k) > cy(*ora) ? GIU : SU, 4, 4);
    g_cammino.quando = frames_run() + 18;
}

// La tastiera dei nomi: tasti su una griglia, quello scelto e' scritto piu' grande. Torna falso se non e' a schermo.
struct Casella { std::string scritta; float x, y, h; };
std::vector<Casella> tastiera() {
    std::vector<Casella> v;
    int lettere = 0;
    for (const Pezzo &k : g_mappa) {
        if (k.cosa != Cosa::testo || !vivo(k) || cy(k) < 0.33f || cy(k) > 0.78f || cx(k) < 0.2f || cx(k) > 0.82f) continue;
        bool c = false;
        for (Casella &q : v)
            if (q.scritta == k.scritta && std::fabs(q.x - cx(k)) + std::fabs(q.y - cy(k)) < 0.03f) c = true, q.h = std::max(q.h, k.y1 - k.y0);
        if (c) continue;
        v.push_back({k.scritta, cx(k), cy(k), k.y1 - k.y0});
        lettere += k.scritta.size() == 1;
    }
    if (lettere < 20) v.clear();
    return v;
}
struct Battuta { bool attiva = false; std::string scritta; int prove = 0; std::uint64_t quando = 0; int fermo = 0; } g_battuta;
bool batti(P2 p) {
    const P2 d = dentro(p);
    const Casella *k = nullptr;
    const std::vector<Casella> v = tastiera();
    float meglio = 0.06f;
    for (const Casella &q : v)
        if (const float l = std::hypot(std::max(std::fabs(q.x - d.x) - (q.scritta.size() > 1 ? 0.06f : 0.0f), 0.0f) * kOld, q.y - d.y); l < meglio) meglio = l, k = &q;
    if (!v.empty()) g_cammino.attivo = false;
    if (k) g_battuta = {true, k->scritta, 40, 0}, g_detto += "tasto " + k->scritta + "\n";
    return k != nullptr;
}
// In orizzontale e in verticale fino al tasto toccato: si contano le caselle in mezzo, si premono le frecce e si ricontrolla
void batti_avanti() {
    if (!g_battuta.attiva || frames_run() < g_battuta.quando || !g_colpi.empty()) return;
    const std::vector<Casella> v = tastiera();
    const Casella *ora = nullptr, *k = nullptr;
    for (const Casella &q : v) {
        if (q.scritta == g_battuta.scritta) k = &q;
        if (q.h > 0.055f && (!ora || q.h > ora->h)) ora = &q;
    }
    g_battuta.quando = frames_run() + 8;
    if (!k || !ora || g_battuta.prove-- <= 0) {
        if (g_battuta.prove <= 0 || v.empty()) g_battuta.attiva = false;
        else --g_battuta.prove;
        return;
    }
    if (k == ora) {
        if (++g_battuta.fermo < 2) return;  // la scelta si sta ancora spostando: si conferma solo se resta li'
        g_battuta.attiva = false;
        return premi(CROCE, 4, 4);
    }
    g_battuta.fermo = 0;
    // un passo alla volta: i tasti larghi in basso coprono piu' colonne e contare le caselle non basta
    const float dx = k->x - ora->x, dy = k->y - ora->y;
    premi(std::fabs(dy) > 0.03f ? (dy > 0 ? GIU : SU) : dx > 0 ? DESTRA : SINISTRA, 3, 3);
}

void interfaccia(P2 p) {
    const P2 d = dentro(p);
    const Avvio avvio = schermata_avvio();
    if (avvio == Avvio::altro) {
        for (const Pezzo &k : g_mappa)
            if (k.cosa == Cosa::testo && vivo(k) && (k.scritta == "Tocca per iniziare" || k.scritta == "Premi A"
                || (cy(k) > 0.88f && k.scritta.starts_with("? 2003 Electronic Arts Inc."))))
                return g_detto += "start\n", premi(START);
    }
    if (const Conferma dialogo = conferma_visibile(); dialogo.si) {
        if (std::fabs(d.y - dialogo.y) < 0.07f) {
            const float no = std::fabs(d.x - dialogo.x_no), si = std::fabs(d.x - dialogo.x_si);
            if (std::min(no, si) < 0.1f) premi(no <= si ? dialogo.no : dialogo.si);
        }
        return;
    }
    if (avvio == Avvio::ingresso && d.y > 0.66f) {
        if (d.x > 0.23f && d.x < 0.50f && d.y < 0.81f) premi(TRIANGOLO);
        return;
    }
    if (batti(p)) return;
    const std::vector<Comando> com = comandi();
    const Comando *vicino = nullptr, *croce = nullptr;
    float meglio = 0.035f;
    int quanti = 0;
    for (const Comando &c : com) {
        if (c.tasto == CROCE && (avvio == Avvio::principale || avvio == Avvio::ingresso)) continue;
        if (c.tasto >= TRIANGOLO) ++quanti;
        if (c.tasto == CROCE) croce = &c;
        const float dx = std::max({c.x0 - d.x, d.x - c.x1, 0.0f}) * kOld, dy = std::max({c.y0 - d.y, d.y - c.y1, 0.0f});
        if (const float k = std::hypot(dx, dy); k < meglio) meglio = k, vicino = &c;
    }
    if (vicino) {
        char b[60];
        std::snprintf(b, sizeof b, "comando %04X ", vicino->tasto);
        g_detto += b + vicino->scritta + "\n";
        g_cammino.attivo = false;
        return premi(vicino->tasto);
    }
    if (!tastiera().empty()) return;  // vicino ai tasti ma non sopra: niente
    const std::string cosa = croce ? croce->scritta : std::string();
    const std::uint16_t conferma = cosa.find("ACCETT") != std::string::npos || cosa.find("ACCEPT") != std::string::npos || cosa.find("Accept") != std::string::npos ? 0 : CROCE;
    // voce di un elenco
    const std::vector<Pezzo> v = scritte(com);
    const Pezzo *k = nullptr;
    meglio = 1;
    for (const Pezzo &s : v) {
        const float dx = std::max({s.x0 - d.x, d.x - s.x1, 0.0f}), dy = std::max({s.y0 - d.y, d.y - s.y1, 0.0f});
        if (dx > 0.14f || dy > 0.022f || !scelta(v, s)) continue;
        if (const float q = dx + dy * 4; q < meglio) meglio = q, k = &s;
    }
    if (k) {
        std::uint16_t dopo = conferma;
        const Pezzo *etichetta = nullptr;
        for (const Pezzo &s : v)
            if (&s != k && riga_uguale(s, *k) && s.x1 < k->x0) etichetta = &s;
        if (etichetta) dopo = d.x < k->x0 - 0.005f ? SINISTRA : DESTRA;  // un valore: il tocco lo cambia
        g_cammino = {true, k->scritta, {cx(*k), cy(*k)}, 24, 0, dopo};
        g_detto += "voce " + k->scritta + "\n";
        return;
    }
    if (avvio != Avvio::altro) return;
    // fila di icone: quella scelta e' la piu' grande
    struct Icona { float x, y, h; };
    std::vector<Icona> file;
    for (const Pezzo &s : g_mappa) {
        if (s.cosa != Cosa::forma || !vivo(s) || s.alfa < 0.2f || s.chi < 0x1E) continue;
        const float l = (s.x1 - s.x0) * 640, h = (s.y1 - s.y0) * 448;
        if (h < 24 || h > 120 || l / h < 0.7f || l / h > 1.4f) continue;
        bool c = false;
        for (Icona &i : file)
            if (std::hypot((i.x - cx(s)) * kOld, i.y - cy(s)) < 0.045f) c = true, i.h = std::max(i.h, h / 448);
        if (!c) file.push_back({cx(s), cy(s), h / 448});
    }
    const Icona *tocca = nullptr;
    for (const Icona &i : file)
        if (std::hypot((i.x - d.x) * kOld, i.y - d.y) < std::max(i.h * 0.5f, 0.06f) && (!tocca || std::fabs(i.x - d.x) < std::fabs(tocca->x - d.x))) tocca = &i;
    if (tocca && !com.empty()) {
        const Icona *ora = tocca;
        for (const Icona &i : file)
            if (std::fabs(i.y - tocca->y) < 0.03f && i.h > ora->h * 1.1f) ora = &i;
        int passi = 0;
        for (const Icona &i : file)
            if (std::fabs(i.y - tocca->y) < 0.03f && (i.x - tocca->x) * (i.x - ora->x) < 0) ++passi;
        if (ora != tocca)
            for (int i = 0; i <= passi; ++i) premi(tocca->x > ora->x ? DESTRA : SINISTRA, 4, 12);
        if (conferma) premi(CROCE);
        g_detto += "icona\n";
        return;
    }
    if (com.empty() || (quanti == 1 && croce)) premi(CROCE), g_detto += "ovunque: croce\n";  // filmati, scritte «premi», un solo pulsante
    else g_detto += "niente\n";
}
// Fuori dalla vita trascinare fa scorrere: il contenuto segue il dito, quindi dito in su = voce sotto
void trascina(P2 da, P2 a) {
    static P2 resto{0, 0};
    static std::uint64_t t = 0;
    if (frames_run() - t > 30) resto = {0, 0};
    t = frames_run();
    resto.x += (a.x - da.x) * display_aspect();
    resto.y += a.y - da.y;
    constexpr float kPasso = 0.085f;
    if (g_colpi.size() > 3) return;
    if (std::fabs(resto.y) >= kPasso && std::fabs(resto.y) > std::fabs(resto.x)) premi(resto.y < 0 ? GIU : SU, 3, 4), resto = {0, resto.y - std::copysign(kPasso, resto.y)};
    else if (std::fabs(resto.x) >= kPasso * 1.4f) premi(resto.x < 0 ? DESTRA : SINISTRA, 3, 4), resto = {resto.x - std::copysign(kPasso * 1.4f, resto.x), 0};
}

// Il quadrante del Sim in basso a sinistra (4:3): quattro pannelli, al centro il ritratto
bool quadrante(P2 p) {
    const P2 d = dentro(p);
    struct Zona { float x, y; std::uint16_t t; };
    static constexpr Zona zone[] = {{0.1155f, 0.745f, SU}, {0.180f, 0.830f, DESTRA}, {0.1165f, 0.915f, GIU}, {0.058f, 0.830f, SINISTRA}, {0.119f, 0.830f, 0}};
    const Zona *vicina = nullptr;
    float meglio = 0.065f;
    for (const Zona &z : zone)
        if (const float k = std::hypot((d.x - z.x) * kOld, d.y - z.y); k < meglio) meglio = k, vicina = &z;
    if (!vicina) return false;
    if (g_tenuti) premi(0, 0, 14);  // fra un pannello e l'altro il gioco vuole la freccia rilasciata
    if (vicina->t) g_tenuti = g_tenuti == vicina->t ? 0 : vicina->t;
    else g_tenuti = 0, g_cam.centra = true;
    return true;
}

static std::chrono::steady_clock::time_point g_invio_gesto, g_lettura_gesto;
static bool g_cronometra = false;
void gesti() {
    std::deque<Evento> e;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        if (g_eventi.empty()) return;
        e.swap(g_eventi);
    }
    const std::uint64_t ora = frames_run();
    static P2 medio{0, 0};
    static float apertura = 0, angolo = 0, girato = 0;
    const float aspetto = display_aspect();
    P2 tratto{};
    auto velocita = [&] {
        if (tratto.x == 0 && tratto.y == 0) return;
        const auto dt = ora - g_ultimo_movimento;
        const float tempo = float(std::clamp<std::uint64_t>(dt, 1, 3));
        const float peso = dt > 3 ? 1.f : 0.65f;
        g_vel = {std::lerp(g_vel.x, tratto.x / tempo, peso), std::lerp(g_vel.y, tratto.y / tempo, peso)};
        g_ultimo_movimento = ora;
        tratto = {};
    };
    auto misura = [&](P2 &m, float &ap, float &an) {
        const Dito &a = g_dita.begin()->second, &b = std::next(g_dita.begin())->second;
        m = {(a.ora.x + b.ora.x) * 0.5f, (a.ora.y + b.ora.y) * 0.5f};
        const float dx = (b.ora.x - a.ora.x) * aspetto, dy = b.ora.y - a.ora.y;
        ap = std::max(std::hypot(dx, dy), 0.02f);
        an = std::atan2(dy, dx) * 57.29578f;
    };
    for (const Evento &k : e) {
        if (k.id == 8101 && k.fase == 1 && std::getenv("SIMS_LOG_RITARDO")) {
            g_lettura_gesto = std::chrono::steady_clock::now();
            g_cronometra = true;
        }
        if (k.fase == 0) {
            if (g_logo && ora >= g_logo && ora - g_logo <= 4) {
                g_salta_logo = true;
                continue;
            }
            g_dita[k.id] = {{k.x, k.y}, {k.x, k.y}, ora};
            g_ultimo_movimento = ora;
            tratto = {};
            g_inerzia = {0, 0};
            g_vel = {0, 0};
            if (g_dita.size() == 1) g_mosso = g_due = false, g_cam.segue = false, g_vel = {0, 0}, g_inerzia = {0, 0};
            if (g_dita.size() == 2) {
                g_due = g_mosso = true;
                girato = 0;
                misura(medio, apertura, angolo);
            }
        } else if (auto it = g_dita.find(k.id); it != g_dita.end()) {
            Dito &d = it->second;
            const P2 prima = d.ora;
            d.ora = {k.x, k.y};
            if (k.fase == 1 || (k.fase == 2 && !g_due && (prima.x != k.x || prima.y != k.y))) {
                if (g_visuale_app) {
                    if (g_dita.size() == 2) {
                        P2 centro;
                        float ap, an;
                        misura(centro, ap, an);
                        constexpr float mezzoRadiante = 0.00872664626f;
                        const float focale = std::tan(g_fov_prima_persona.load() * mezzoRadiante) * apertura / ap;
                        g_fov_prima_persona = std::clamp(std::atan(focale) / mezzoRadiante, 65.0f, 110.0f);
                        apertura = ap;
                    } else if (!g_due && g_dita.size() == 1 && (g_mosso || std::hypot((k.x - d.via.x) * aspetto, k.y - d.via.y) > 0.008f)) {
                        const P2 da = g_mosso ? prima : d.via;
                        if (g_intorno.rilasciato) {
                            // Un nuovo gesto interrompe il ritorno dove lo si vede in questo momento.
                            g_intorno.yaw = g_angoli_dito.x;
                            g_intorno.pitch = g_angoli_dito.y;
                        }
                        g_mosso = true;
                        g_intorno.yaw = std::clamp(g_intorno.yaw + (da.x - d.ora.x) * 4.0f, -3.0f, 3.0f);
                        g_intorno.pitch = std::clamp(g_intorno.pitch + (da.y - d.ora.y) * 2.4f, -0.95f, 0.95f);
                        g_intorno.rilasciato = 0;
                    }
                } else if (g_dita.size() == 1) {
                    const float soglia = in_vita() ? 0.012f : 0.03f;
                    if (g_mosso || std::hypot((k.x - d.via.x) * aspetto, k.y - d.via.y) > soglia) {
                        const P2 inizio = g_mosso ? prima : d.via;
                        g_mosso = true;
                        if (!g_cam.segue) g_cam.segue = true, g_cam.da = inizio;
                        g_cam.a = d.ora;
                        tratto.x += d.ora.x - inizio.x;
                        tratto.y += d.ora.y - inizio.y;
                    }
                } else if (g_dita.size() == 2) {
                    P2 m;
                    float ap, an;
                    misura(m, ap, an);
                    g_cam.zoom *= std::pow(apertura / ap, g_sensibilita_camera.load(std::memory_order_relaxed));
                    float giro = an - angolo;
                    while (giro > 180) giro -= 360;
                    while (giro < -180) giro += 360;
                    girato += giro;
                    if (std::fabs(girato) > 7.0f) g_cam.giro += giro;  // il pizzico non e' mai dritto: si gira solo quando e' voluto
                    if (!g_cam.segue) g_cam.segue = true, g_cam.da = medio;
                    g_cam.a = m;
                    medio = m;
                    apertura = ap;
                    angolo = an;
                }
            }
            if (k.fase == 2 || k.fase == 3) {
                velocita();
                const bool ultimo = g_dita.size() == 1;
                const Dito chi = d;
                g_dita.erase(it);
                // il gioco legge la camera 25 volte al secondo: l'ultimo tratto di un gesto rapido si consuma dopo il rilascio
                if (!ultimo || (g_cam.da.x == g_cam.a.x && g_cam.da.y == g_cam.a.y)) g_cam.segue = false;
                if (ultimo && k.fase == 2) {
                    if (!g_mosso) g_tocchi.push_back({chi.via, ora});
                    else if (!g_due && !g_visuale_app && ora - g_ultimo_movimento <= 3) {
                        const float peso = 0.82f * std::exp(-float(ora - g_ultimo_movimento) / 2.f);
                        g_inerzia = {g_vel.x * peso, g_vel.y * peso};
                    }
                }
                if (ultimo && g_visuale_app && g_mosso) g_intorno.rilasciato = ora;
                if (g_dita.size() == 1) g_vel = {0, 0};
            }
        }
    }
    velocita();
}
}  // namespace

CieloVista cielo_vista() {
    std::lock_guard<std::mutex> guard(g_cielo_mutex);
    return g_cielo;
}

// Dall'app: fase 0 giu', 1 muove, 2 su, 3 annullato. Si puo' chiamare da qualunque thread.
void tocco_dito(int id, int fase, float x, float y) {
    std::lock_guard<std::mutex> l(g_mutex);
    if (id == 8101 && fase == 1 && std::getenv("SIMS_LOG_RITARDO")) g_invio_gesto = std::chrono::steady_clock::now();
    if (g_eventi.size() < 512) g_eventi.push_back({id, fase, x, y});
}

void tocco_pulsante(std::uint16_t tasti) { g_pulsante.store(tasti); }

void tocco_logo_visibile() { g_logo = frames_run(); }

// Anticipa la dissolvenza originale del logo partendo dall'opacità corrente.
void tocco_logo(Cpu &c) {
    if (!g_salta_logo) return;
    const std::uint32_t intro = c.r[4].w[0], quadro = ld32(intro + 24);
    if (!buono(quadro)) return;
    if (g_velocita_logo == 0) {
        const float opacita = std::clamp(ldf(quadro + 48), 0.001f, 1.0f);
        stf(intro + 32, 1);
        stf(intro + 36, opacita);
        st32(intro + 40, 1);
        st32(intro + 44, 1);
        g_velocita_logo = opacita / 0.16f;
    }
    const float passo = bits(c.f[12]) * g_velocita_logo;
    c.f[12] = raw(passo);
    if (passo > ldf(intro + 36)) {
        g_salta_logo = false;
        g_velocita_logo = 0;
        g_logo = 0;
    }
}

extern int g_coda;
int icona_coda(P2 p);
bool in_costruzione();
void azzera_tocco() {
#ifdef __SWITCH__
    if (g_visuale_app && g_mosso && !g_dita.empty()) g_intorno.rilasciato = frames_run();
#endif
    conta_colpo = ultimo_colpo = 0;
    g_colpi.clear();
    g_tocchi.clear();
    g_dita.clear();
    g_cammino.attivo = false;
    g_battuta.attiva = false;
    g_tenuti = 0;
    g_bisogno = -1;
    g_cam = {};
    g_inerzia = {0, 0};
    g_ordine = Ordine::nessuno;
#ifdef __SWITCH__
    // Il pad è già stato letto prima di questo cambio di modalità.
    if (g_dito_voluto && !in_costruzione()) set_pad_buttons(0);
    else {
        g_pulsante = 0;
        std::lock_guard<std::mutex> guard(g_mutex);
        g_eventi.clear();
    }
#else
    g_pulsante = 0;
    set_pad_buttons(0);
#endif
}
void sims_fotogramma() {
    sims_banco();
    // La camera del lotto è aggiornata anche in Compra e durante le transizioni in partita.
    // All'uscita dal lotto la sua ultima posa scade dopo pochi fotogrammi.
    if (frames_run() - g_cielo_fotogramma > 6) {
        std::lock_guard<std::mutex> guard(g_cielo_mutex);
        g_cielo.visibile = false;
    }
    if (g_detto.size() > 8000) g_detto.clear();
    const bool costruisce = in_costruzione(), voluto = g_dito_voluto.load(std::memory_order_relaxed), dito = voluto && !costruisce;
    if (dito != g_tocco_attivo.load(std::memory_order_relaxed)) azzera_tocco(), g_tocco_attivo = dito;
    static bool parole = false;
    if (voluto) parole_col_dito(), parole = true;
    else if (parole) parole_col_controller(), parole = false;
    g_schermata = costruisce ? 2 : dito && in_vita() ? 1 : 0;
    if (!dito) return;
    // Prova ripetibile sulla copia della casa, abilitata da --prova --banco-casa --vetri.
    static const bool prova_vetri = std::getenv("SIMS_BANCO_VETRI") != nullptr;
    if (prova_vetri && in_vita()) {
        static int fotogrammi = 0;
        if (++fotogrammi == 10) {
            g_prova_occhio = {21.5f, 17.5f, 1.58f};
            g_prova_mira = {25.f, 14.f, 2.4f};
            g_prova_vista = true;
            tocco_prima_persona();
        }
        if (fotogrammi == 480) tocco_muri();
    }
    if (const std::uint16_t b = g_pulsante.exchange(0)) {
        g_tenuti = 0;
        premi(b);
    }
    gesti();
    if (!in_vita()) {
        if (g_cam.segue) trascina(g_cam.da, g_cam.a), g_cam.da = g_cam.a;
        g_cam.zoom = 1, g_cam.giro = 0, g_inerzia = {0, 0};
    }
    cammina();
    batti_avanti();
    if (!g_tocchi.empty() && !(g_battuta.attiva || (!in_vita() && !g_colpi.empty()))) {
        const Tocco k = g_tocchi.front();
        if (g_tenuti) {  // un pannello e' aperto: il tocco lo chiude o ne apre un altro
            g_tocchi.pop_front();
            if (!quadrante(k.p)) {
                const P2 d = dentro(k.p);
                if (g_tenuti == SU && d.y > 0.70f && d.y < 0.94f && d.x > 0.214f && d.x < 0.854f) {
                    g_bisogno = int((d.x - 0.214f) / 0.08f);
                    g_bisogno_t = frames_run();
                }
                g_tenuti = 0;
            }
        } else if (in_vita()) {
            if (const int i = icona_coda(k.p); i >= 0) g_coda = i, g_tocchi.pop_front();
            else if (g_righe_t + 6 < frames_run() && quadrante(k.p)) g_tocchi.pop_front();
        } else {
            g_tocchi.pop_front();
            interfaccia(k.p);
        }
    }
    servi_tasti();
}

// Le icone dei tasti, riconosciute dai pixel: ogni filmato APT ha le sue copie, con numeri di texture diversi. Torna 17 18 19 1A per
// croce cerchio quadrato triangolo, kDisco per il fondo scuro disegnato sotto, kFrecce per la croce di frecce.
constexpr std::uint32_t kDisco = 1, kFrecce = 2;
std::uint32_t icona_tasto(std::uint32_t tex, std::uint32_t s = 0) {
    if (!s) s = ld32(0x0042FEB0u + tex * 4);
    if (!buono(s)) return 0;
    const std::uint32_t misura = ld32(s + 0x1C), p = ld32(s + 0x20);
    if (tex >= 2 && tex <= 9 && ld32(0x0042FEB0u + 0x17 * 4) && ld32(ld32(0x0042FEB0u + 0x17 * 4) + 0x1C) == 0x00208020u) return kFrecce;
    if ((misura != 0x00208020u && misura != 0x00510040u) || !buono(p)) return 0;
    std::uint32_t h = 2166136261u;
    for (std::uint32_t i = 0; i < 128; ++i) h = (h ^ ld32(p + 0x80 + i * 4)) * 16777619u;
    switch (h) {
    case 0x21C53D30u: case 0xAD4107DBu: return 0x17;
    case 0x72456436u: return 0x18;
    case 0x71A30ADEu: case 0x7974CF52u: return 0x19;
    case 0x79A3F3BEu: case 0x08333B88u: return 0x1A;
    case 0xEE235DADu: return kDisco;
    }
    return 0;
}
// Le stesse icone disegnate dal C++ come timbri (002970C8): torna vero se il timbro e' un tasto, e il pulsante resta nella mappa.
// I nomi accanto («Seleziona», «Cancella», «Annulla») restano a schermo e si toccano.
bool tasto_timbro(std::uint32_t superficie, float x, float y, float kx, float ky, std::uint32_t ra) {
    if (!rileva_comandi()) return false;
    std::uint32_t t = 0;
    switch (ra) {
    case 0x001C7674u: t = 0x17; break;
    case 0x001C76ECu: t = 0x19; break;
    case 0x001C7764u: t = 0x1A; break;
    default: t = icona_tasto(0, superficie);
    }
    if (t == kDisco) return g_tocco_attivo.load();
    if (t < 0x17) return false;
    segna({Cosa::forma, t, x, y, x + 32.0f / 640 * kx, y + 32.0f / 448 * ky, 1, {}, 0});
    return g_tocco_attivo.load();
}

// 00223FF0(forma, ?): triangoli con texture di un filmato APT; la trasformazione corrente e' in 0040ED80
// Col dito i tasti del controller non si vedono: la funzione salta icone e croce di frecce (ma la mappa le ricorda: il pulsante resta).
bool mappa_forma(Cpu &c) {
    if (!rileva_comandi()) return false;
    const std::uint32_t f = c.r[4].w[0], n = ld32(f + 4), v = ld32(f + 8), tex = ld32(f + 0x54);
    if (!buono(v) || n == 0 || n > 64 || tex >= 350) return false;
    float m[16];
    for (int i = 0; i < 16; ++i) m[i] = ldf(0x0040ED80u + i * 4);
    Pezzo k{Cosa::forma, tex, 1e9f, 1e9f, -1e9f, -1e9f, float(ld32(f + 0xC) & 0xFF) / 255.0f * ldf(0x0040F8F4u) + ldf(0x0040F904u), {}, 0};
    for (std::uint32_t i = 0; i < n * 3; ++i) {
        const float a = ldf(v + i * 8), b = ldf(v + i * 8 + 4);
        const float x = (a * m[0] + b * m[4] + m[12]) / 640.0f, y = (a * m[1] + b * m[5] + m[13]) / 448.0f;
        k.x0 = std::min(k.x0, x), k.x1 = std::max(k.x1, x), k.y0 = std::min(k.y0, y), k.y1 = std::max(k.y1, y);
    }
    const std::uint32_t tasto = icona_tasto(tex);
    if (tasto == kFrecce || tasto == kDisco) return g_tocco_attivo.load();
    if (tasto) k.chi = tasto;
    if (!g_tocco_attivo.load()) {
        if (tasto || (tex >= 0x17 && tex <= 0x1A)) segna(k);
        return false; // L'icona Nintendo copre quella originale solo quando è riconosciuta.
    }
    segna(k);
    if (tex >= 0x0A && tex <= 0x0C && !tasto) {
        const Avvio avvio = schermata_avvio();
        const float x = cx(k), y = cy(k);
        if ((avvio == Avvio::principale && y > 0.84f)
            || (avvio == Avvio::ingresso && y > 0.68f && x < 0.50f)) return true;
        float sposta = 0;
        if (avvio == Avvio::ingresso && y > 0.68f && x > 0.54f) sposta = kIndietroASinistra;
        if (sposta && std::fabs(m[0]) > 0.01f) {
            // Copia temporanea per il disegno APT. Sposta in unità della forma, prima della sua trasformazione.
            constexpr std::uint32_t forma = 0x0009E000u, vertici = forma + 0x80u;
            for (std::uint32_t i = 0; i < 0x58; i += 4) st32(forma + i, ld32(f + i));
            const float dx = sposta * 640.0f / m[0];
            for (std::uint32_t i = 0; i < n * 3; ++i) {
                stf(vertici + i * 8, ldf(v + i * 8) + dx);
                st32(vertici + i * 8 + 4, ld32(v + i * 8 + 4));
            }
            st32(forma + 8, vertici);
            c.r[4].d[0] = forma;
        }
    }
    return tasto != 0;
}
// 00138C08(font, testo, a 16 bit?, ?, ?, posizione, contesto o 0 per misurare, ...)
void mappa_testo(Cpu &c) {
    g_testo.clear();
    if (!rileva_comandi() || c.r[10].w[0] == 0) return;
    const std::uint32_t t = c.r[5].w[0];
    const bool largo = c.r[6].w[0] != 0;
    if (t < 0x00080000u || t >= 0x02000000u) return;
    for (std::uint32_t i = 0; i < 120; ++i) {
        const std::uint32_t a = largo ? t + i * 2 : t + i;
        const std::uint32_t u = largo ? ld16(a) : (ld32(a & ~3u) >> ((a & 3u) * 8)) & 0xFFu;
        if (!u) break;
        g_testo += u < 128 ? char(u) : '?';
    }
    if (largo && (g_testo == "Tocca qui" || g_testo == "Tap here" || g_testo == "Premi START"
                  || g_testo == "Press START" || g_testo == "Press START " || g_testo == "Press START button")) {
        const bool dito = g_tocco_attivo.load();
        const std::u16string_view titolo = dito ? u"Tocca per iniziare" : u"Premi A";
        constexpr std::uint32_t testo = 0x0009E700u;
        for (std::uint32_t i = 0; i <= titolo.size(); ++i) st16(testo + i * 2, titolo.data()[i]);
        c.r[5].d[0] = testo;
        g_testo = dito ? "Tocca per iniziare" : "Premi A";
    }
}
// da largo_quads e largo_quad: rettangoli nel 4:3
// Pezzi del menu delle azioni (disegnati fra 00148800 e 00149BE0): dove spostarli
bool del_menu(std::uint32_t ra) { return ra >= 0x00148800u && ra < 0x00149D10u; }
bool menu_sposta(std::uint32_t ra, float &dx, float &dy) {
    if (!g_tocco_attivo.load(std::memory_order_relaxed)) return false;
    const bool lettere = ra > 0x00138C08u && ra < 0x001394A4u;
    static bool pastiglia = false;  // la scritta di una voce si disegna subito dopo la sua pastiglia
    if (!lettere) pastiglia = del_menu(ra);
    if (!pastiglia || g_righe.empty()) return false;
    const P2 m = posto_menu();
    dx = m.x - (g_righe.front().x0 - 0.035f) * 0.85f - (lettere ? 0.028f : 0);  // entra scivolando da vicino, non da fuori schermo
    dy = m.y;
    return true;
}
// Torna di quanto spostare in orizzontale: senza l'icona del tasto la scritta di un pulsante va al centro della sua pastiglia.
float mappa_quadri(std::uint32_t tex, const float *r, std::uint32_t ra) {
    if (!rileva_comandi()) return 0;
    const bool lettere = ra > 0x00138C08u && ra < 0x001394A4u;
    if (!lettere && !g_tocco_attivo.load()) return 0;
    if (lettere && g_testo.empty()) return 0;
    if (!lettere && (r[2] - r[0] > 0.5f || r[3] - r[1] > 0.5f)) return 0;
    segna({lettere ? Cosa::testo : Cosa::quadro, lettere ? 0 : tex, std::min(r[0], r[2]), std::min(r[1], r[3]), std::max(r[0], r[2]), std::max(r[1], r[3]), 1, lettere ? g_testo : std::string(), 0});
    if (!lettere || !g_tocco_attivo.load()) return 0;
    if (r[0] > 0.65f && r[1] < 0.10f && g_testo.size() <= 8) orologio_hud(g_testo);
    if (g_testo == "Tocca per iniziare") return 0.5f - (r[0] + r[2]) * 0.5f;
    const float y = (r[1] + r[3]) * 0.5f;
    const Avvio avvio = schermata_avvio();
    if (avvio == Avvio::principale && y > 0.84f && g_testo == "SELEZIONA") return -2.0f;
    if (avvio == Avvio::ingresso && y > 0.68f) {
        if (g_testo == "Seleziona") return -2.0f;
        if (g_testo == "Indietro") return kIndietroASinistra - 0.018f;
    }
    if (g_testo.size() <= 3) {
        const Conferma dialogo = conferma_visibile();
        if (dialogo.si && std::fabs(y - dialogo.y) < 0.03f) {
            const float x = (r[0] + r[2]) * 0.5f;
            if (g_testo == "NO" || g_testo == "No") return dialogo.x_no - x;
            if (g_testo == "S?" || g_testo == "SI" || g_testo == "YES" || g_testo == "Yes") return dialogo.x_si - x;
        }
    }
    for (const Pezzo &k : g_mappa)
        if (k.cosa == Cosa::forma && k.chi >= 0x17 && k.chi <= 0x1A && vivo(k) && k.x1 - k.x0 < 0.08f && std::fabs(cy(k) - y) < 0.03f && r[0] > k.x1 - 0.02f && r[0] < k.x1 + 0.09f) return -0.018f;
    return 0;
}

// 00124CE0(cursore): una volta per fotogramma del gioco, solo in modalita' vita
void tocco_cursore(Cpu &c) {
    const std::uint32_t cur = c.r[4].w[0];
    if (!rileva_comandi() || ld32(cur + 0x38) != 0) return;
    const std::uint32_t gioco = ld32(0x003F8ACCu);
    if (!buono(gioco) || ld32(gioco + 0x2958) != 0) return;
    g_vita = frames_run();
    if (!g_tocco_attivo.load()) return;
    if (g_bisogno >= 0 && ld32(cur + 0x84) == 0) {
        const int bisogno = std::exchange(g_bisogno, -1);
        if (frames_run() - g_bisogno_t <= 90) azione_bisogno(c, bisogno);
    }
    const std::uint32_t menu = ld32(cur + 0xC8);
    const bool aperto = ld32(cur + 0x84) == 1 && buono(menu) && (ld32(menu + 0x18) & 4u);
    if (aperto) {
        leggi_righe(c, ld32(menu + 0x48));
        if (g_vai_da_solo) {
            g_vai_da_solo = false;
            if (!g_righe.empty() && g_vai_t) scegli(menu, g_righe.front().voce);
        }
    }
    if (g_tocchi.empty()) return;
    const Tocco k = g_tocchi.front();
    g_tocchi.pop_front();
    if (aperto) tocca_menu(menu, k.p);
    else if (ld32(cur + 0x84) == 0) tocca_mondo(c, cur, k.p);
}

// 002567B8(pad, azione) -> appena premuta? Vero = la risposta l'ha data il dito e la funzione non serve.
bool tocco_premuto(Cpu &c) {
    if (g_ordine == Ordine::nessuno) return false;
    const std::uint32_t ra = c.r[31].w[0], azione = c.r[5].w[0];
    const bool mio = (g_ordine == Ordine::apri && ra > 0x00124378u && ra < 0x001244BCu) ||
                     (g_ordine == Ordine::conferma && ra > 0x001490F8u && ra < 0x00149190u) ||
                     (g_ordine == Ordine::chiudi && ra > 0x001497F0u && ra < 0x001498B8u && azione == 7u) ||
                     (g_ordine == Ordine::annulla && ra > 0x00142380u && ra < 0x00142A00u && azione == 7u);
    if (!mio) {
        if (frames_run() - g_ordine_t > 12) g_ordine = Ordine::nessuno;
        return false;
    }
    g_ordine = Ordine::nessuno;
    c.r[2].d[0] = 1;
    return true;
}

// 0017CBB8(gestore, giocatore, lista): riempie la lista con i modelli illuminati. Se l'ha chiesto il dito, e' illuminato solo il suo.
void tocco_lista(Cpu &c) {
    if (c.r[31].w[0] < 0x00126608u || c.r[31].w[0] > 0x00126654u || c.r[5].w[0] != 0 || frames_run() - g_ordine_t > 2) return;
    if (!g_tocco_attivo.load(std::memory_order_relaxed)) return;
    std::uint32_t nodo = ld32(c.r[4].w[0] + 4);
    for (int i = 0; buono(nodo) && i < 600; ++i, nodo = ld32(nodo + 0x10))
        if (const std::uint32_t m = ld32(nodo + 0x1C); buono(m)) st32(m + 0x344, (ld32(m + 0x344) & ~1u) | (m == g_bersaglio ? 1u : 0u));
}

// 00142380(coda): le azioni in coda, in alto a sinistra. Toccarne una la annulla.
int g_coda = -1;
int icona_coda(P2 p) {  // quale quadretto della coda c'e' sotto il dito
    const P2 d = dentro(p);
    if (d.y > 0.17f) return -1;
    std::vector<float> x;
    for (const Pezzo &k : g_mappa)
        if (k.cosa == Cosa::quadro && vivo(k) && k.y0 < 0.06f && std::fabs(k.x1 - k.x0 - 0.082f) < 0.01f && std::fabs(k.y1 - k.y0 - 0.111f) < 0.015f) x.push_back(k.x0);
    std::sort(x.begin(), x.end());
    for (std::size_t i = 0; i < x.size(); ++i)
        if (d.x > x[i] - 0.01f && d.x < x[i] + 0.092f) return int(i);
    return -1;
}
void tocco_coda(Cpu &c) {
    if (g_coda < 0) return;
    const int quale = std::exchange(g_coda, -1);
    std::uint32_t nodo = ld32(c.r[4].w[0]), icona = 0;
    int n = 0;
    for (; buono(nodo) && n < 16; ++n, nodo = ld32(nodo + 8))
        if (n == quale) icona = ld32(nodo);
    if (!buono(icona) || ld32(icona + 0x7C) != 0) return;
    const std::uint32_t sim = ld32(kSimDelGiocatore);
    g_detto += "annulla\n";
    if (quale == n - 1 || !buono(sim) || !buono(ld32(sim))) return ordina(Ordine::annulla);  // l'ultima: lo fa il gioco, che sa se si puo'
    st32(icona + 0x7C, 1);
    chiama(c, 0x00143490u, {ld32(ld32(sim) + 4), ld32(icona + 0xCC)});
}

// 0017C960(gestore): accende gli oggetti vicini al cursore. Col dito il cursore non c'e': resta acceso solo quello toccato, finche' ha il menu aperto.
bool in_costruzione() {
    const std::uint32_t gioco = ld32(0x003F8ACCu), modo = buono(gioco) ? ld32(gioco + 0x1F0) : 0;
    return modo == 9;  // 5 vita, 8 menu di pausa, 9 Compra o Costruisci, 10 tempo fermo
}
bool tocco_luci(Cpu &c) {
    if (!g_tocco_attivo.load(std::memory_order_relaxed) || in_costruzione()) return false;
    const std::uint32_t cur = ld32(kCursore);
    const bool menu = buono(cur) && ld32(cur + 0x84) == 1;
    std::uint32_t nodo = ld32(c.r[4].w[0] + 4);
    for (int i = 0; buono(nodo) && i < 600; ++i, nodo = ld32(nodo + 0x10))
        if (const std::uint32_t m = ld32(nodo + 0x1C); buono(m)) st32(m + 0x344, (ld32(m + 0x344) & ~1u) | (menu && m == g_bersaglio ? 1u : 0u));
    return true;
}
// 00126780 (fascio) e 00126AD0 (cerchio) del cursore
bool tocco_cursore_nascosto(Cpu &c) { return g_tocco_attivo.load(std::memory_order_relaxed) && ld32(c.r[4].w[0] + 0x38) == 0 && !in_costruzione(); }

// 00149BE0(elenco): disegna le voci. Quello di «Vai qui» non si mostra: il Sim parte e basta.
bool tocco_menu_nascosto(Cpu &c) {
    if (!g_tocco_attivo.load(std::memory_order_relaxed)) return false;
    if (g_vai_t && frames_run() - g_vai_t < 25) return true;
    leggi_righe(c, c.r[4].w[0]);
    return false;
}

// Il punto toccato sul pavimento, per l'anello che disegna l'app (segue la camera)
std::mutex g_segno_mutex;
Segno g_segno_ora;
Segno tocco_segno() {
    std::lock_guard<std::mutex> l(g_segno_mutex);
    return g_segno_ora;
}
void aggiorna_segno(std::uint32_t cam) {
    const Vista v = vista(cam);
    P2 p, q, u;
    Segno s{g_segno_n, 0, 0, 0, 0, false};
    const P3 w{g_segno.x + v.destra.x * 0.45f, g_segno.y + v.destra.y * 0.45f, 0};
    const float l = std::max(std::hypot(v.avanti.x, v.avanti.y), 0.01f);
    const P3 f{g_segno.x + v.avanti.x / l * 0.45f, g_segno.y + v.avanti.y / l * 0.45f, 0};
    if (g_segno_n && schermo(v, g_segno, p) && schermo(v, w, q) && schermo(v, f, u)) s = {g_segno_n, p.x, p.y, std::fabs(q.x - p.x), std::fabs(u.y - p.y), true};
    std::lock_guard<std::mutex> g(g_segno_mutex);
    g_segno_ora = s;
}

// Primo piano: sotto la distanza minima del gioco la camera continua ad avvicinarsi, si abbassa e alza lo sguardo fino al viso.
constexpr float kPrimoPiano = 2.9f, kInclinaVicino = 6.0f, kMiraTerra = 0.25f, kMiraViso = 1.55f;
float g_mira_z = kMiraTerra;
constexpr float kMuri = 3.0f;  // altezza dei muri
P3 g_occhi, g_sguardo;
P3 g_radice_prima;
P2 g_direzione_cammino;
std::uint64_t g_pov_fotogramma = 0;
std::uint64_t g_entrata_pov = 0;
P3 g_occhio_entrata{};
P2 g_angoli_entrata{};
std::uint32_t g_pov_lotto = 0, g_pov_sim = 0, g_pov_modello = 0, g_muri_prima = 0;
bool g_muri_pov = true;
float g_pov_yaw = 0, g_pov_altezza = 0;
bool g_pov_iniziale = true;
bool g_pov_in_marcia = false;
extern bool g_sotto;
extern std::uint32_t g_sotto_lotto;
std::uint32_t tocco_mira_z() { return raw(g_tocco_attivo.load(std::memory_order_relaxed) ? g_mira_z : kMiraTerra); }

// 00102F90(camera): una volta per fotogramma del gioco, prima che la camera si aggiorni
void tocco_camera(Cpu &c) {
    const std::uint32_t cam = c.r[4].w[0], gp = c.r[28].w[0];
    if (ld32(cam + 8) != 0) return;
    const bool tocco = g_tocco_attivo.load(std::memory_order_relaxed);
    const std::uint32_t lotto = ld32(kLotto);
    const bool era_prima_persona = g_visuale_app;
    if (const int cambia = g_cambia_visuale.exchange(0); (cambia == 1 && rileva_comandi()) || (cambia == 2 && g_visuale_app)) {
        if (!era_prima_persona && buono(lotto)) g_muri_prima = ld32(lotto + 32);
        if (ld32(cam + 0x334) != 3u) {
            g_occhi = leggi3(cam + 0x390);
            g_sguardo = leggi3(cam + 0x3B0);
        }
        g_forza_visuale = true;
        chiama(c, 0x00102EF0u, {cam});  // ESimsCam::ToggleFirstPerson
        g_forza_visuale = false;
        g_visuale_app = ld32(cam + 0x334) == 3u;
    }
    g_prima_persona = ld32(cam + 0x334) == 3u;
    if (!g_prima_persona) g_visuale_app = false;
    if (g_visuale_app && !era_prima_persona) {
        g_intorno = {};
        g_angoli_dito = {};
        g_entrata_pov = frames_run();
        g_occhio_entrata = g_occhi;
        const P3 direzione{g_sguardo.x - g_occhi.x, g_sguardo.y - g_occhi.y, g_sguardo.z - g_occhi.z};
        g_angoli_entrata = {std::atan2(direzione.y, direzione.x),
                            std::atan2(direzione.z, std::hypot(direzione.x, direzione.y))};
        g_pov_iniziale = true;
        g_pov_modello = 0;
        g_pov_lotto = lotto;
        g_muri_pov = true;
        if (buono(lotto)) chiama(c, 0x00145E48u, {lotto, 0});
    } else if (era_prima_persona && !g_visuale_app && lotto == g_pov_lotto && buono(lotto)) {
        chiama(c, 0x00145E48u, {lotto, g_muri_prima});
    }
    if (g_cambia_muri.exchange(false) && g_visuale_app && buono(lotto)) {
        g_muri_pov = !g_muri_pov;
        chiama(c, 0x00145E48u, {lotto, g_muri_pov ? 0u : 1u});
    }
    if (!tocco) return;
    // Consuma anche gli spostamenti arrivati dopo il vblank, prima di costruire la vista.
    // I tocchi brevi restano in coda per il normale giro di comandi.
    if (in_vita() && !in_costruzione()) gesti();
    if (g_cam.centra) {
        g_cam.centra = false;
        if (ld32(cam + 0x334) != 4u) st32(cam + 0x338, ld32(cam + 0x334)), st32(cam + 0x334, 4u);
    }
    aggiorna_segno(cam);
    const bool sotto = (g_visuale_app || ld32(cam + 0x334) != 3u) && ldf(cam + 0x398) < kMuri - 0.02f;
    if (sotto && !g_sotto) g_sotto_lotto = 0;  // si rileggono le stanze: nel frattempo si puo' aver costruito
    g_sotto = sotto;
    static const bool racconta = std::getenv("SIMS_LOG_CAM") != nullptr;
    if (static int n = 0; racconta && n++ % 25 == 0)
        std::fprintf(stderr, "cam %08X gp %08X modo %u limiti %.3f %.3f %.3f %.3f  d %.3f e %.3f giro %.1f  mira %.2f %.2f %.2f  occhio %.2f %.2f %.2f\n", cam, gp, ld32(cam + 0x334),
                     ldf(gp + 0xFFFF803Cu), ldf(gp + 0xFFFF8040u), ldf(gp + 0xFFFF8044u), ldf(gp + 0xFFFF8048u), ldf(cam + 0x3BC), ldf(cam + 0x3C4), ldf(cam + 0x3C0),
                     ldf(cam + 0x3B0), ldf(cam + 0x3B4), ldf(cam + 0x3B8), ldf(cam + 0x390), ldf(cam + 0x394), ldf(cam + 0x398));
    const std::uint32_t modo = ld32(cam + 0x334);
    if (modo == 3u || ld32(cam + 0x3E0) != 0) return;
    auto somma = [&](std::uint32_t o, float d) { stf(cam + o, ldf(cam + o) + d); };
    P2 da{0.5f, 0.5f}, a = da;
    const bool scivola = !g_cam.segue;
    if (g_cronometra && (g_cam.segue || g_cam.zoom != 1.f)) {
        std::lock_guard<std::mutex> l(g_mutex);
        const auto adesso = std::chrono::steady_clock::now();
        std::fprintf(stderr, "[gesto] %s lettura %.2f camera %.2f ms frame %llu\n",
                     g_cam.zoom != 1.f ? "zoom" : "pan",
                     std::chrono::duration<double, std::milli>(g_lettura_gesto - g_invio_gesto).count(),
                     std::chrono::duration<double, std::milli>(adesso - g_invio_gesto).count(),
                     static_cast<unsigned long long>(frames_run()));
        g_cronometra = false;
    }
    if (g_cam.segue) {
        da = g_cam.da;
        // Durante il contatto segui subito l'ultima coordinata. Solo un lancio
        // al rilascio aggiunge inerzia, mai un dito già fermo.
        a = g_cam.a;
        g_cam.da = a;
        if (g_dita.empty()) g_cam.segue = false;
    } else if (std::hypot(g_inerzia.x, g_inerzia.y) > 0.0008f) {
        a = {0.5f + g_inerzia.x * 2, 0.5f + g_inerzia.y * 2};  // un fotogramma del gioco sono due dello schermo
        g_inerzia = {g_inerzia.x * 0.63f, g_inerzia.y * 0.63f};
    }
    if (da.x != a.x || da.y != a.y) {
        const Vista v = vista(cam);
        P3 p, q;
        float t, u;
        // in primo piano la camera e' quasi orizzontale e il punto sul pavimento scappa lontanissimo: li' il dito sposta in proporzione alla distanza
        const float dist = ldf(cam + 0x3BC);
        const bool vicino = dist < ldf(gp + 0xFFFF8040u);
        if (!vicino) da.y = std::max(da.y, 0.2f), a.y = std::max(a.y, 0.2f);
        if (vicino || (pavimento(v, da, p, t) && pavimento(v, a, q, u))) {
            float dx, dy;
            if (vicino) {
                const float lr = std::max(std::hypot(v.destra.x, v.destra.y), 1e-4f), la = std::max(std::hypot(v.avanti.x, v.avanti.y), 1e-4f);
                // accelerazione come il trackpad del Mac: piano = preciso, veloce = molta strada
                const float passo = std::hypot((a.x - da.x) * display_aspect(), a.y - da.y), spinta = std::min(1.8f + 40.0f * passo, 6.5f);
                const float mx = -(a.x - da.x) * spinta * 2 / v.sx * dist / lr, my = (a.y - da.y) * spinta * 2 / v.sy * dist / la;
                dx = v.destra.x * mx + v.avanti.x * my, dy = v.destra.y * mx + v.avanti.y * my;
            } else {
                dx = p.x - q.x, dy = p.y - q.y;
            }
            const float sensibilita = g_sensibilita_camera.load(std::memory_order_relaxed);
            dx *= sensibilita;
            dy *= sensibilita;
            const float piu = scivola ? (vicino ? 0.7f : 0.35f) : 3.0f;  // quadretti per fotogramma: lasciando il dito la camera scivola poco, non attraversa il lotto
            if (const float l = std::hypot(dx, dy); l > piu) dx *= piu / l, dy *= piu / l;
            const float nx = std::clamp(ldf(cam + 0x3B0) + dx, 1.0f, 63.0f), ny = std::clamp(ldf(cam + 0x3B4) + dy, 1.0f, 63.0f);
            dx = nx - ldf(cam + 0x3B0);
            dy = ny - ldf(cam + 0x3B4);
            if (modo == 4u) st32(cam + 0x334, 2u);
            for (std::uint32_t o : {0x3B0u, 0x3C8u}) somma(o, dx), somma(o + 4, dy);
        }
    }
    if (g_cam.zoom != 1.0f) {
        const float lontano = ldf(gp + 0xFFFF803Cu), vicino = ldf(gp + 0xFFFF8040u), basso = ldf(gp + 0xFFFF8044u), in_alto = ldf(gp + 0xFFFF8048u);
        const float d = std::clamp(ldf(cam + 0x3BC) * g_cam.zoom, kPrimoPiano, lontano);
        const float e = d < vicino ? basso + (vicino - d) / (vicino - kPrimoPiano) * (kInclinaVicino - basso)
                                   : (d - vicino) / (lontano - vicino) * (in_alto - basso) + basso;
        stf(cam + 0x3BC, d), stf(cam + 0x3D4, d);
        stf(cam + 0x3C4, e), stf(cam + 0x3DC, e);
        g_cam.zoom = 1.0f;
    }
    {
        const float vicino = ldf(gp + 0xFFFF8040u), t = std::clamp((vicino - ldf(cam + 0x3BC)) / (vicino - kPrimoPiano), 0.0f, 1.0f);
        const float z = kMiraTerra + t * t * (3 - 2 * t) * (kMiraViso - kMiraTerra);
        if (ld32(cam + 0x334) == 2u && (z != kMiraTerra || g_mira_z != kMiraTerra)) stf(cam + 0x3B8, z), stf(cam + 0x3D0, z);
        g_mira_z = z;
    }
    if (g_cam.giro != 0.0f) {
        for (std::uint32_t o : {0x3C0u, 0x3D8u}) {
            float g = ldf(cam + o) + g_cam.giro;
            while (g < 0) g += 360;
            while (g >= 360) g -= 360;
            stf(cam + o, g);
        }
        g_cam.giro = 0;
    }
}

bool tocco_pareti_alzate() { return g_visuale_app && g_muri_pov; }

bool stereo_pausa(std::uint32_t punto) {
    static std::uint32_t sospeso = 0;
    const auto gestore = ld32(0x003F769C);
    const auto radio = buono(gestore) ? ld32(gestore + 1036) : 0;
    const auto gioco = ld32(0x003F8ACC);
    const bool attivo = ld32(0x0044D908) == 1 && buono(radio);
    if (punto == 0x00359048) {
        sospeso = attivo && buono(gioco) && ld32(gioco + 0x1F0) == 8 ? radio : 0;
        return sospeso != 0;
    }
    const bool stesso = attivo && sospeso == radio;
    sospeso = 0;
    return stesso;
}

// 00185C7C segue la copia della camera effettiva del lotto dentro ERC.
// La matrice e la focale appartengono così alla stessa immagine, anche durante una rotazione.
void tocco_cielo(Cpu &c) {
    const auto erc = c.r[21].w[0];
    if (buono(erc) && erc < 0x01fffc00u) cielo_camera(vista(erc - 0x20));
}

// La posa usata dalla camera nativa viene dalla testa del Sim scelto. L'originale
// può arretrare fino all'altro lato della stanza: qui l'osservatore resta agli occhi.
void tocco_occhi(Cpu &c) {
    if (!g_visuale_app) return;
    const std::uint32_t cam = c.r[18].w[0], posa = cam + 0x350;
    const P3 testa = leggi3(posa + 48), verso = leggi3(posa + 16);
    if (!std::isfinite(testa.x + testa.y + testa.z + verso.x + verso.y + verso.z)
        || std::hypot(verso.x, verso.y) < 0.3f) return;
    const std::uint32_t sim = ld32(kSimDelGiocatore), selezionato = buono(sim) ? ld32(sim) : 0;
    const std::uint32_t lotto = ld32(kLotto), gestore = buono(lotto) ? ld32(lotto + 4) : 0;
    if (selezionato != g_pov_sim || !buono(g_pov_modello) || lotto != g_pov_lotto) {
        g_pov_sim = selezionato;
        g_pov_lotto = lotto;
        g_pov_modello = 0;
        g_pov_iniziale = true;
        for (std::uint32_t n = buono(gestore) ? ld32(gestore + 4) : 0, i = 0; buono(n) && i < 600; n = ld32(n + 0x10), ++i) {
            const std::uint32_t m = ld32(n + 0x1C);
            if (buono(m) && ld32(m) == kClasseSim && chiama(c, 0x0017D9B8u, {m}) == selezionato) {
                g_pov_modello = m;
                break;
            }
        }
    }
    P3 radice = testa;
    if (buono(g_pov_modello)) {
        const P3 a = leggi3(g_pov_modello + 0x50), b = leggi3(g_pov_modello + 0x5C);
        radice = {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f};
    }
    const float testa_yaw = std::atan2(verso.y, verso.x);
    const std::uint64_t ora = frames_run();
    const float passo = float(std::min<std::uint64_t>(ora - g_pov_fotogramma, 5));
    g_pov_fotogramma = ora;
    if (g_pov_iniziale) {
        g_pov_iniziale = false;
        g_pov_yaw = testa_yaw;
        g_pov_in_marcia = false;
        // Scegli una sola volta il ramo dell'angolo durante l'ingresso, anche a cavallo di 180°.
        g_angoli_entrata.x = g_pov_yaw + std::remainder(g_angoli_entrata.x - g_pov_yaw, 6.283185307f);
        g_pov_altezza = testa.z - radice.z + 0.10f;
        g_radice_prima = radice;
        g_direzione_cammino = {0, 0};
    }
    if (passo > 0) {
        g_direzione_cammino = {std::lerp(g_direzione_cammino.x, (radice.x - g_radice_prima.x) / passo, 0.20f),
                              std::lerp(g_direzione_cammino.y, (radice.y - g_radice_prima.y) / passo, 0.20f)};
        g_radice_prima = radice;
    }
    // Le due soglie evitano di alternare testa e direzione del passo nelle partenze e nelle soste.
    const float velocita = std::hypot(g_direzione_cammino.x, g_direzione_cammino.y);
    g_pov_in_marcia = velocita > (g_pov_in_marcia ? 0.006f : 0.012f);
    const float rotta = g_pov_in_marcia ? std::atan2(g_direzione_cammino.y, g_direzione_cammino.x) : testa_yaw;
    const float differenza = std::remainder(rotta - g_pov_yaw, 6.283185307f);
    const float tGiro = g_pov_in_marcia ? 1.f : std::clamp((std::fabs(differenza) - 0.12f) / 0.16f, 0.f, 1.f);
    const float segui = tGiro * tGiro * (3.f - 2.f * tGiro);
    const float giro = differenza * segui * (1.0f - std::exp(-passo / (g_pov_in_marcia ? 8.0f : 14.0f)));
    g_pov_yaw += std::clamp(giro, -0.085f * passo, 0.085f * passo);

    float cerca = 1;
    if (g_intorno.rilasciato && ora >= g_intorno.rilasciato) {
        const float t = std::clamp((float(ora - g_intorno.rilasciato) - 125.0f) / 42.0f, 0.0f, 1.0f);
        cerca = 1.0f - t * t * (3.0f - 2.0f * t);
        if (t >= 1.0f) g_intorno = {};
    }
    const float risposta = 1.f - std::exp(-passo / 1.35f);
    g_angoli_dito.x = std::lerp(g_angoli_dito.x, g_intorno.yaw * cerca, risposta);
    g_angoli_dito.y = std::lerp(g_angoli_dito.y, g_intorno.pitch * cerca, risposta);
    const float ingresso = std::clamp(float(ora - g_entrata_pov) / 18.f, 0.f, 1.f);
    const float peso_ingresso = ingresso * ingresso * (3.f - 2.f * ingresso);
    const float yaw = std::lerp(g_angoli_entrata.x, g_pov_yaw, peso_ingresso) + g_angoli_dito.x;
    const float pitch = g_angoli_entrata.y * (1.f - peso_ingresso) + g_angoli_dito.y;
    const P3 occhio{radice.x + std::cos(g_pov_yaw) * 0.26f, radice.y + std::sin(g_pov_yaw) * 0.26f, radice.z + g_pov_altezza};
    auto accompagna = [passo](P3 &pos, P3 destinazione, float tempo) {
        const float peso = 1.0f - std::exp(-passo / tempo);
        pos = {std::lerp(pos.x, destinazione.x, peso), std::lerp(pos.y, destinazione.y, peso), std::lerp(pos.z, destinazione.z, peso)};
    };
    // Occhio e direzione condividono la stessa origine. Il passo del Sim non trascina lo sguardo.
    if (ingresso < 1.f) {
        g_occhi = {std::lerp(g_occhio_entrata.x, occhio.x, peso_ingresso),
                   std::lerp(g_occhio_entrata.y, occhio.y, peso_ingresso),
                   std::lerp(g_occhio_entrata.z, occhio.z, peso_ingresso)};
    } else accompagna(g_occhi, occhio, 5);
    g_sguardo = {g_occhi.x + std::cos(yaw) * std::cos(pitch) * 6,
                 g_occhi.y + std::sin(yaw) * std::cos(pitch) * 6,
                 g_occhi.z + std::sin(pitch) * 6};
    if (g_prova_vista) { g_occhi = g_prova_occhio; g_sguardo = g_prova_mira; }
    if (static const bool traccia = std::getenv("SIMS_LOG_POV") != nullptr; traccia)
        std::fprintf(stderr, "pov %llu %08X radice %.3f %.3f %.3f occhi %.3f %.3f %.3f yaw %.3f pitch %.3f ritorno %.3f muri %u\n",
                     static_cast<unsigned long long>(ora), g_pov_modello, radice.x, radice.y, radice.z,
                     g_occhi.x, g_occhi.y, g_occhi.z, yaw, pitch, cerca, buono(lotto) ? ld32(lotto + 32) : 99u);
    stf(cam + 0x390, g_occhi.x);
    stf(cam + 0x394, g_occhi.y);
    stf(cam + 0x398, g_occhi.z);
    stf(cam + 0x3C8, g_sguardo.x);
    stf(cam + 0x3CC, g_sguardo.y);
    stf(cam + 0x3D0, g_sguardo.z);
    stf(cam + 0x39C, 0);
    stf(cam + 0x3A0, 0);
    stf(cam + 0x3A4, 1);
}

// ---------------------------------------------------------------- soffitto
// Il gioco non ha tetti: la sua camera sta sempre sopra i muri (alti 3). Col dito si scende dentro la stanza e sopra i muri si vedrebbe il
// cielo, quindi il soffitto lo disegniamo noi, a filo dei muri, solo quando l'occhio e' piu' basso: da sopra non esiste, percio' la vista
// larga e quella col controller restano identiche.
// Le stanze si leggono dai pavimenti (EIFloor: +78 numero, +7C gruppi {prossimo, shader, vertici, quante strisce, strisce da 16 byte
// {stanza, riga, prima colonna, ultima colonna, con i bit 80 e 40 per le diagonali}}); la stanza 0 e' l'esterno.
// Limite noto: anche un recinto o una piscina sono stanze e ricevono il soffitto.
constexpr std::uint32_t kVtPavimento = 0x003B7578u;
constexpr std::uint32_t kPunti = 0x000B0000u, kUv = 0x000B4000u, kColori = 0x000B6000u;  // appunti sotto 000C0000, copiati subito dal gioco
bool g_sotto = false;          // l'occhio e' sotto il filo dei muri
std::uint32_t g_sotto_lotto = 0;
std::uint8_t g_stanza[64][64];  // [riga][colonna], 0 = niente soffitto

void leggi_stanze() {
    std::memset(g_stanza, 0, sizeof g_stanza);
    for (std::uint32_t a = 0x00400000u; a < 0x01FFFF00u; a += 4) {
        const std::uint32_t v = ld32(a);
        if (v == kVtPavimento) {
            const std::uint32_t n = ld32(a + 0x78);
            if (n == 0 || n > 250) continue;
            int giri = 0;
            for (std::uint32_t g = ld32(a + 0x7C); buono(g) && giri++ < 64; g = ld32(g)) {
                const std::uint32_t quante = ld32(g + 12), s = ld32(g + 16);
                if (quante > 4096 || !buono(s)) break;
                for (std::uint32_t i = 0; i < quante; ++i) {
                    const std::uint32_t w = ld32(s + i * 16), y = w >> 8 & 63u, x0 = w >> 16 & 63u, x1 = w >> 24 & 63u;
                    if ((w & 255u) == n) for (std::uint32_t x = x0; x <= x1; ++x) g_stanza[y][x] = std::uint8_t(n);
                }
            }
        }
    }
}

// 00172A00(pavimento, contesto): prima del primo pavimento del fotogramma
void tocco_soffitto(Cpu &c) {
    // In soggettiva decide il pulsante dei muri. La preferenza "da vicino"
    // riguarda lo zoom della visuale esterna e non deve prevalere sui muri alzati.
    if (g_visuale_app ? !tocco_pareti_alzate() : !g_soffitto_vicino.load(std::memory_order_relaxed)) return;
    const auto lotto = ld32(kLotto);
    if (!buono(lotto) || ld32(lotto + 32) == 1u) return;
    static std::uint64_t ultimo = 0;
    if (!g_sotto || !g_tocco_attivo.load(std::memory_order_relaxed) || frames_run() == ultimo) return;
    ultimo = frames_run();
    if (g_sotto_lotto != ld32(kLotto)) g_sotto_lotto = ld32(kLotto), leggi_stanze();
    const std::uint32_t rc = c.r[5].w[0];
    constexpr std::uint32_t kStato = 0x00450800u;
    std::uint32_t prima[12];
    for (int i = 0; i < 12; ++i) prima[i] = ld32(kStato + i * 4);
    metodo(c, rc, 0x44, 0xEC);           // matrice del mondo
    // Stesso stato del pavimento (il cielo, disegnato appena prima, lascia spenta la scrittura della profondita'), poi via la texture
    if (const std::uint32_t g = ld32(c.r[4].w[0] + 0x7C); buono(g)) metodo(c, ld32(g + 4), 0xD8, 0x14, {rc});
    metodo(c, rc, 0x44, 0x12C, {8});
    const std::uint32_t f12 = c.f[12];
    c.f[12] = raw(0.2f);
    metodo(c, rc, 0x44, 0x1A4);
    c.f[12] = f12;
    metodo(c, rc, 0x44, 0x11C, {0, 0});  // senza texture
    for (int y = 1; y < 63; ++y)
        for (int x = 1; x < 63; ++x) {
            const int n = g_stanza[y][x];
            if (!n) continue;
            int fine = x;
            while (fine < 63 && g_stanza[y][fine] == n) ++fine;
            std::uint32_t k = 0;
            for (int u = x; u <= fine; ++u)
                for (int j = 0; j < 2; ++j, ++k) {
                    stf(kPunti + k * 16, float(u)), stf(kPunti + k * 16 + 4, float(y + j)), stf(kPunti + k * 16 + 8, kMuri), st32(kPunti + k * 16 + 12, 0);
                    stf(kUv + k * 8, float(u)), stf(kUv + k * 8 + 4, float(y + j));
                    st32(kColori + k * 4, 0x80302C2Au);  // tinta unita, grigio scuro
                }
            const std::uint32_t a[7] = {rc, k, kPunti, kUv, kColori, 0, 0};
            kernel::guest_call(c, ld32(ld32(rc + 0x44) + 0x24), a, 7);
            x = fine - 1;
        }
    for (int i = 0; i < 12; ++i) st32(kStato + i * 4, prima[i]);
    st32(rc + 0x54, 1);
}

// Banco: «dito tocca x y», «dito giu|muovi|su id x y», «dito stato», «dito detto» (x e y da 0 a 1 sull'immagine intera)
void sims_tocco_prova(const std::string &riga, std::FILE *out) {
    std::istringstream s(riga);
    std::string op;
    s >> op;
    if (op == "modo") {  // «dito modo 0»: come col controller
        int m = 1;
        s >> m;
        g_dito_voluto = m != 0;
        return;
    }
    if (op == "pulsante") {
        int b = 0;
        s >> std::hex >> b;
        return tocco_pulsante(std::uint16_t(b));
    }
    if (op == "visuale") return tocco_prima_persona();
#if TARGET_OS_OSX
    if (op == "osserva") {
        g_prova_vista = bool(s >> g_prova_occhio.x >> g_prova_occhio.y >> g_prova_occhio.z
                               >> g_prova_mira.x >> g_prova_mira.y >> g_prova_mira.z);
        return;
    }
    if (op == "cielo") {
        const auto v = cielo_vista();
        std::fprintf(out, "ora %.4f, sole %.3f %.3f %.3f, visibile %d, muri %u\n",
                     v.ora, v.astro[0], v.astro[1], v.astro[2], v.visibile, ld32(ld32(kLotto) + 32));
        return;
    }
#endif
    if (op == "muri") return tocco_muri();
    if (op == "fov") {
        float gradi = 85;
        s >> gradi;
        g_fov_prima_persona = std::clamp(gradi, 65.0f, 110.0f);
        return;
    }
    if (op == "bisogno") {
        int bisogno = -1;
        s >> bisogno;
        if (bisogno >= 0 && bisogno <= 8) g_bisogno = bisogno, g_bisogno_t = frames_run();
        return;
    }
    if (op == "veloce") {
        int m = 0;
        s >> m;
        g_veloce = m != 0;
        return;
    }
    g_dito_voluto = true;
    float x = 0, y = 0;
    int id = 0;
    if (op == "tocca") {
        s >> x >> y;
        tocco_dito(1, 0, x, y);
        tocco_dito(1, 2, x, y);
    } else if (op == "giu" || op == "muovi" || op == "su") {
        s >> id >> x >> y;
        tocco_dito(id, op == "giu" ? 0 : op == "muovi" ? 1 : 2, x, y);
    } else if (op == "detto") {
        std::fprintf(out, "%s", g_detto.c_str());
        g_detto.clear();
    } else if (op == "mappa") {
        for (const Pezzo &k : g_mappa)
            if (vivo(k))
                std::fprintf(out, "  %s %08X %.3f,%.3f %.3f,%.3f a=%.2f %s\n", k.cosa == Cosa::forma ? "forma" : k.cosa == Cosa::testo ? "testo" : "quadro", k.chi, k.x0, k.y0, k.x1, k.y1, k.alfa, k.scritta.c_str());
    } else if (op == "stato") {
        const Segno q = tocco_segno();
        std::fprintf(out, "segno %u %.3f %.3f %.3f %.3f %d\n", q.numero, q.x, q.y, q.rx, q.ry, q.visibile);
        std::fprintf(out, "vita=%d schermata=%d righe=%zu tenuti=%X\n", in_vita(), g_schermata.load(), g_righe_t + 6 >= frames_run() ? g_righe.size() : 0, g_tenuti);
        if (g_righe_t + 6 >= frames_run())
            for (const Riga &r : g_righe) std::fprintf(out, "  %08X %.3f %.3f %.3f %.3f\n", r.voce, r.x0, r.y0, r.x1, r.y1);
    }
}
void sims_traccia(const std::string &, std::FILE *) {}
}  // namespace ps2

#ifdef __SWITCH__
namespace nxsim {
Screen screen() {
    using namespace ps2;
    Screen out;
    out.scene = in_costruzione() ? 2 : g_vita && in_vita() ? 1 : 0;
    auto commands = comandi();
    const std::uint64_t latest = commands.empty() ? 0 : commands.front().frame;
    for (const auto &c : commands) {
        // The name keyboard draws the same key twice on one button, once
        // beside the label and once under it. Keep the leftmost glyph.
        if (std::any_of(commands.begin(), commands.end(), [&](const auto &other) {
            return c.tasto == other.tasto && c.x0 > other.x0 &&
                   c.x0 - other.x0 < .09f && std::fabs(c.y0+c.y1-other.y0-other.y1) < .02f;
        })) continue;
        out.context.label(c.tasto, c.scritta);
        out.icons.push_back({c.tasto, (c.x0 + c.icona_dx) * .5f, (c.y0 + c.y1) * .5f,
                             (c.y1 - c.y0) * .5f, c.alfa});
    }
    if (const auto d = conferma_visibile(commands); d.si) {
        out.context.yes = d.si;
        out.context.no = d.no;
    }
    for (const auto &k : g_mappa)
        if (k.cosa == Cosa::testo && vivo(k) && k.t >= latest &&
            (k.scritta == "Premi A" || k.scritta == "Tocca per iniziare" ||
             (cy(k) > .88f && k.scritta.starts_with("? 2003 Electronic Arts Inc."))))
            out.context.title = commands.empty() && schermata_avvio() == Avvio::altro;
    return out;
}

void look(float horizontal, float vertical) {
    using namespace ps2;
    if (!g_visuale_app || (!horizontal && !vertical)) return;
    g_intorno.yaw = std::clamp(g_intorno.yaw - horizontal * .052f, -3.f, 3.f);
    g_intorno.pitch = std::clamp(g_intorno.pitch - vertical * .035f, -.95f, .95f);
    g_intorno.rilasciato = frames_run();
}
} // namespace nxsim
#endif
