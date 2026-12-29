#!/usr/bin/env python3
"""Mette nel C++ generato le chiamate per lo schermo largo. Si rilancia dopo ogni traduzione; se ci sono gia' non cambia niente."""
import pathlib, sys
G = pathlib.Path(sys.argv[1])
HOOKS = {"0024C4E0": "perspective", "002B1598": "perspective", "0024C598": "ortho", "0024C700": "viewport",
         "00185C7C": "@tocco_cielo", "00296E38": "quad", "00297320": "quads", "002970C8": "tile",
         "00298EF8": "matrix", "00299228": "matrix", "00296198": "strip", "002963F0": "strip",
         "0021C5E8": "lingua_profilo", "0021ABC8": "lingua_partita",
         "00124CE0": "@tocco_cursore", "00102F90": "@tocco_camera", "001051F4": "@tocco_occhi", "00172A00": "@tocco_soffitto", "0021D430": "@tocco_logo",
         "0017CBB8": "@tocco_lista", "00223FF0": "?mappa_forma", "00138C08": "@mappa_testo", "00149BE0": "?tocco_menu_nascosto", "002567B8": "?tocco_premuto", "00142380": "@tocco_coda",
         "0017C960": "?tocco_luci", "00126780": "?tocco_cursore_nascosto", "00126AD0": "?tocco_cursore_nascosto"}
# Primo piano: 00105400 mette il punto guardato a 0,25 da terra, da vicino l'altezza la decide lo zoom del dito.
f = G / "unit_0001.cpp"
t = f.read_text(); prima = t
for et in ("00104014", "00105418"):  # i due posti che scrivono l'altezza
    testa, resto = t.split(f"\nL_{et}:\n", 1)
    inizio = resto[:400]
    if "static_cast<std::int32_t>(0x3E800000u)" in inizio:
        resto = inizio.replace("static_cast<std::int32_t>(0x3E800000u)", "static_cast<std::int32_t>(ps2::tocco_mira_z())", 1) + resto[400:]
    elif "tocco_mira_z" not in inizio: sys.exit(f"mira {et}: costante non trovata")
    t = testa + f"\nL_{et}:\n" + resto
if '"ps2/largo.hpp"' not in t: t = t.replace('#include "units.hpp"\n', '#include "units.hpp"\n#include "ps2/largo.hpp"\n', 1)
if t != prima: f.write_text(t); print("gancio mira")
f = G / "unit_0000.cpp"
t = f.read_text()
testa, resto = t.split("\nL_00102EF0:\n", 1)
blocco, fine = resto.split("\nL_00102F2C:\n", 1)
if "tocco_forza_visuale" not in blocco:
    lettura = "    set32(c.r[2], ld32((c.r[16].w[0] + 364u)));\n"
    if blocco.count(lettura) != 1: sys.exit("interruttore prima persona: lettura non trovata")
    blocco = blocco.replace(lettura, lettura + "    if (ps2::tocco_forza_visuale()) c.r[2].d[0] = 1;\n")
    if '"ps2/largo.hpp"' not in testa: testa = testa.replace('#include "units.hpp"\n', '#include "units.hpp"\n#include "ps2/largo.hpp"\n', 1)
    f.write_text(testa + "\nL_00102EF0:\n" + blocco + "\nL_00102F2C:\n" + fine)
# La dissolvenza delle pareti usa distanza iniziale e inverso della fascia di transizione.
# In soggettiva la fascia finisce a un millesimo, prima del piano vicino della camera.
f = G / "unit_0013.cpp"
prima = t = f.read_text()
testa, resto = t.split("\nL_0014FA80:\n", 1)
blocco, fine = resto.split("\nL_0014FCFC:\n", 1)
for reg, valore in ((13, "0u"), (14, "0x447A0000u")):
    originale = f"    c.f[{reg}] = c.r[1].w[0];"
    nuovo = f"    c.f[{reg}] = ps2::tocco_pareti_alzate() ? {valore} : c.r[1].w[0];"
    blocco = blocco.replace(originale, nuovo)
    if blocco.count(nuovo) != 2: sys.exit("dissolvenza pareti non trovata")
t = testa + "\nL_0014FA80:\n" + blocco + "\nL_0014FCFC:\n" + fine
if '"ps2/largo.hpp"' not in t: t = t.replace('#include "units.hpp"\n', '#include "units.hpp"\n#include "ps2/largo.hpp"\n', 1)
if t != prima: f.write_text(t)
for addr, fn in HOOKS.items():
    f = G / f"unit_{(int(addr, 16) - 0x100000) // 0x4000:04X}.cpp"
    t = f.read_text()
    nome = fn[1:] if fn[0] == "@" else f"largo_{fn}"
    call = f"L_{addr}:\n    ps2::{nome}(c);\n"
    if fn[0] == "?": call = f"L_{addr}:\n    if (ps2::{fn[1:]}(c)) {{ c.pc = c.r[31].w[0]; return; }}\n"
    if call in t: continue
    if t.count(f"\nL_{addr}:\n") != 1: sys.exit(f"{addr}: etichetta non trovata in {f.name}")
    t = t.replace(f"\nL_{addr}:\n", "\n" + call)
    if '"ps2/largo.hpp"' not in t: t = t.replace('#include "units.hpp"\n', '#include "units.hpp"\n#include "ps2/largo.hpp"\n', 1)
    f.write_text(t)
    print("gancio", addr, f.name)
# Compra usa il massimo di quattro rapporti sia per la barra sia per il permesso
# di acquisto. Dimezza i pesi e riduce a un quarto il peso delle copie, lasciando intatti
# il controllo dei byte residui, il prezzo e i limiti di Costruisci.
f = G / "unit_0024.cpp"
prima = t = f.read_text()
testa, resto = t.split("\nL_00190C68:\n", 1)
blocco, fine = resto.split("\nL_00190D14:\n", 1)
for peso in (0x3C400000, 0x3B830000, 0x3B2E0000, 0x3C4C0000):
    a = f"0x{peso:08X}u"
    b = f"0x{peso - (0x01000000 if peso == 0x3C4C0000 else 0x00800000):08X}u"
    if peso == 0x3C4C0000:
        blocco = blocco.replace("0x3BCC0000u", b)  # dalla versione con pesi dimezzati
    if blocco.count(a) + blocco.count(b) != 1:
        sys.exit("Compra: peso della barra non trovato")
    blocco = blocco.replace(a, b)
t = testa + "\nL_00190C68:\n" + blocco + "\nL_00190D14:\n" + fine
if t != prima: f.write_text(t)
# La pausa nativa sospende già il brano. Evita la selezione della musica del menu
# e la chiamata a Stop durante il ritorno alla stessa radio.
f = G / "unit_0096.cpp"
prima = t = f.read_text()
for punto, salto in (("00359048", "{ c.pc = c.r[31].w[0]; return; }"), ("00359014", "goto L_00359024;")):
    a = f"L_{punto}:\n"
    b = a + f"    if (ps2::stereo_pausa(0x{punto}u)) {salto}\n"
    if b not in t:
        assert t.count(a)==1
        t = t.replace(a,b)
if '"ps2/largo.hpp"' not in t: t = t.replace('#include "units.hpp"\n', '#include "units.hpp"\n#include "ps2/largo.hpp"\n', 1)
if t != prima: f.write_text(t)
