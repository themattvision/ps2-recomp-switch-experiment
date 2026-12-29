#pragma once
// Rapporto dello schermo vero e agganci per lo schermo largo (runtime/src/sims_largo.cpp).
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

namespace ps2 {
struct Cpu;
extern std::atomic<float> g_display_aspect;  // larghezza / altezza della superficie; 0 = 4:3
float display_aspect();
struct CieloVista { bool visibile; float raggi[9]; float ora, astro[3]; };
void tocco_cielo(Cpu &c);
CieloVista cielo_vista();
void largo_perspective(Cpu &c);
void largo_viewport(Cpu &c);
void largo_ortho(Cpu &c);
void largo_matrix(Cpu &c);
void largo_strip(Cpu &c);
void largo_quad(Cpu &c);
void largo_quads(Cpu &c);
void largo_tile(Cpu &c);
// La lingua scelta nell'app (--language) vince su quella scritta nel salvataggio.
void largo_lingua_profilo(Cpu &c);
void largo_lingua_partita(Cpu &c);

// Tocco (runtime/src/sims_tocco.cpp) e banco di prova (runtime/src/sims_banco.cpp): una volta per fotogramma, prima dei tasti.
void sims_fotogramma();
void tocco_logo_visibile();
void tocco_logo(Cpu &c);
extern std::atomic<bool> g_soffitto_vicino;
extern std::atomic<float> g_sensibilita_camera;
extern std::atomic<bool> g_prima_persona;
extern std::atomic<float> g_fov_prima_persona;
float tocco_fov();
void tocco_prima_persona(bool solo_uscita = false);
void tocco_muri();
bool tocco_pareti_alzate();
bool stereo_pausa(std::uint32_t punto);
bool tocco_forza_visuale();
void tocco_occhi(Cpu &c);
void tocco_cursore(Cpu &c);
void tocco_camera(Cpu &c);
void tocco_soffitto(Cpu &c);                             // il soffitto delle stanze, quando la camera scende sotto il filo dei muri
bool tocco_premuto(Cpu &c);
void tocco_lista(Cpu &c);
bool tocco_menu_nascosto(Cpu &c);
bool mappa_forma(Cpu &c);
void mappa_testo(Cpu &c);
float mappa_quadri(std::uint32_t tex, const float *rettangolo, std::uint32_t ra);
extern std::atomic<bool> g_dito_voluto;                  // l'app vuole il dito (falso: controller, tutto com'era sulla console)
extern std::atomic<bool> g_tocco_attivo;                 // il dito comanda davvero: voluto e fuori da Compra e Costruisci
inline bool rileva_comandi() {
#ifdef __SWITCH__
    return true;
#else
    return g_tocco_attivo.load(std::memory_order_relaxed);
#endif
}
extern std::atomic<int> g_schermata;                     // 0 menu, filmati e dialoghi; 1 vita; 2 Compra o Costruisci (li' servono i tasti)
extern std::atomic<bool> g_veloce;                       // tempo veloce tenuto dal pulsante dell'app
void tocco_pulsante(std::uint16_t tasti);                // pulsante dell'app (es. menu di pausa): una pressione breve
void parole_col_dito();
void parole_col_controller();
void tocco_dito(int id, int fase, float x, float y);     // fase 0 giu', 1 muove, 2 su, 3 annullato; x e y da 0 a 1
// L'anello sul punto toccato del pavimento: posizione e raggi da 0 a 1; numero cambia a ogni tocco nuovo
bool tasto_timbro(std::uint32_t superficie, float x, float y, float kx, float ky, std::uint32_t ra);
bool menu_sposta(std::uint32_t ra, float &dx, float &dy);
struct Segno { std::uint32_t numero = 0; float x = 0, y = 0, rx = 0, ry = 0; bool visibile = false; };
Segno tocco_segno();
void tocco_coda(Cpu &c);
std::uint32_t tocco_mira_z();                              // altezza del punto guardato quando la camera segue un Sim
bool tocco_luci(Cpu &c);
bool tocco_cursore_nascosto(Cpu &c);
void sims_banco();
void sims_tocco_prova(const std::string &riga, std::FILE *out);
void sims_traccia(const std::string &riga, std::FILE *out);
}  // namespace ps2
