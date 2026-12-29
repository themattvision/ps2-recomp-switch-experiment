"""Replay a fixed PAL route on the mini. No network, physical SD or console."""
import argparse
import csv
import hashlib
import math
import os
import shutil
from pathlib import Path
import statistics
import subprocess
import tempfile
import time

HERE = Path(__file__).resolve().parent
BASE = HERE.parents[1]
TOOLS = BASE / "Da conservare/Emulatore"
RYU = TOOLS / "Ryujinx.app/Contents/MacOS/Ryujinx"
PROFILE = TOOLS / "Ryubing"
NRO = HERE / "build/ProvaMini.nro"
# Reference is the room with the surname keyboard, physical OLED, 21 windows.
# Keep the multipliers fixed across revisions. Recalibrating on the candidate
# would hide an actual gain or regression. Neither is a clock frequency.
CPU, DISPLAY = 8.923, 5.693
ROUTE = ("140:cross:6", "710:start:6", "840:cross:6", "980:cross:6")
CONTROLS = ("140:A:6", "710:Plus:6", "840:A:6", "980:A:6", "1160:A:6", "1200:A:6",
            "1250:Right:6", "1280:A:6", "1350:Right:6", "1390:B:6", "1440:A:6")
SCREENS = (1158, 1192, 1236, 1276, 1348, 1360, 1388, 1402, 1438, 1498)
# A SHA-256 over the concatenated 4 MiB end states, in order. Never accept
# a new reference merely because both renderers now agree. Multi-frame
# references use the same PAL program, captured with raster from 7227905.
SAMPLES = {
    "body": (range(1330, 1332, 2), "10bb59f58fd05e7542d50e76b155d7b2fed3dc22bdbe641df313f58aeb79d372"),
    "motion": (range(1316, 1332, 2), "07487f52120ca7b8c78b1240dcb42c32921a89fa888cecb0c3159e04ba94253d"),
    "still": (range(1144, 1160, 2), "78f64e3783e2c18049eb634ca08f5b1b358959d5c0879471cd804eabce502c77"),
}
# Short labels only localize a divergence. The full digest above is still
# required. First label is the VRAM before any of the recorded commands.
BOUNDARIES = {
    "motion": ("72b9f499958126b8", "da0609e050666d3f", "8336e1e3b82f431a",
               "b3de6e9a449c103f", "a58c533fa095c0f0", "8cf654a9cf9aae5f",
               "1667224d456f59c4", "b049df72431011ff", "10bb59f58fd05e75"),
    "still": ("91225ce72089db71", "1e806bd03f9e7718", "42e8eece1e716a63",
              "d9fb31f6bf83487c", "f80c70f2125c8304", "07e290a95a789bd1",
              "6ee9aa8b43a805e5", "b2da3e60e046e76a", "9defa911416bbfb9"),
}


def check_vu_arm(game):
    with (game / "vu-arm.csv").open() as source:
        rows = list(csv.DictReader(source))
    expected = {"F408BCBF8FDC72D0", "F7F5A8D582C68659", "CD6795C4DB50CF5D",
                "493CB7353C8E745C", "1714C49AC2602BB8"}
    if len(rows) != len(expected) or {r["key"] for r in rows} != expected:
        raise RuntimeError("Programmi VU1 mancanti o duplicati")
    for r in rows:
        calls, checked = int(r["calls"]), int(r["checked"])
        if int(r["mismatches"]) or not 32 <= checked < calls:
            raise RuntimeError(f"Confronto VU1 fallito o incompleto per {r['key']}")
        if r["key"] != "CD6795C4DB50CF5D" and int(r["kicks"]) < 1:
            raise RuntimeError(f"Nessun pacchetto grafico confrontato per {r['key']}")
    print("VU1 ARM, confronti", sum(int(r["checked"]) for r in rows),
          "e pacchetti", sum(int(r["kicks"]) for r in rows))


def check_live_gpu(game):
    with (game / "gpu-stq.csv").open() as source:
        rows = list(csv.DictReader(source))
    if not rows or any(int(r["disabled"]) for r in rows):
        raise RuntimeError("Percorso GPU assente o disattivato")
    row = rows[-1]
    live, checked = int(row["accelerated"]), int(row["checked"])
    if live < 1 or checked < 8:
        raise RuntimeError("Manca la verifica della scrittura GPU nella memoria del gioco")
    print(f"GPU nel gioco, {checked} confronti e {live} gruppi renderizzati")


def check_live_scene(game, msg="", require_writes=False):
    log = game / "gpu-scene.csv"
    if not log.is_file():
        raise RuntimeError("Il gioco non ha registrato gruppi misti")
    with log.open() as source:
        rows = list(csv.DictReader(source))
    if not rows or any(int(r["disabled"]) or int(r["mismatches"]) for r in rows):
        diff = game / "scene-diff.txt"
        if diff.is_file():
            print(diff.read_text()[:3000])
        raise RuntimeError(f"Confronto GPU della scena fallito {rows[-1:]}")
    last = rows[-1]
    groups, triangles = int(last["checked"]), int(last["triangles"])
    live = int(last.get("accelerated", 0))
    if groups < 1 or triangles < 512 * (groups + live):
        raise RuntimeError(f"Nessun gruppo misto verificato {last}")
    bounds = [tuple(map(int, line.split()[1:])) for line in msg.splitlines() if line.startswith("[scene-gpu] ")]
    if bounds:
        print("GPU limiti della sequenza", bounds[0], bounds[-1])
    if require_writes and (live < 1 or groups < 16 or len(bounds) != 9 or
                           any(len(b) != 5 or b[4] for b in bounds) or
                           any(b[0] != a[0]+2 or b[2] < a[2] for a, b in zip(bounds, bounds[1:])) or
                           not bounds[0][2] < bounds[-1][2] <= live):
        raise RuntimeError(f"Mancano scritture GPU nella sequenza {bounds}")
    print(f"GPU scena verificata, gruppi {groups}, triangoli {triangles}, "
          f"piccoli {last['small']}, esclusi {last['unsupported']}, diretti {live}")


def dma_totals(scene, msg):
    frames, _ = SAMPLES[scene]
    rows = [tuple(map(int, line.split()[1:])) for line in msg.splitlines()
            if line.startswith("[dma-sites] ")]
    if (any(len(r) != 5 or min(r) < 0 for r in rows) or
            [r[0] for r in rows] != list(range(frames.start + 1, frames.stop + 1))):
        raise RuntimeError("Misura DMA incompleta")
    return tuple(sum(r[i] for r in rows) for i in range(1, 5))


def dma_calls(scene, msg):
    from dma_probe import CALLS
    from collections import Counter

    totals = dma_totals(scene, msg)
    expected = {int(row[1]): int(row[3]) for row in map(str.split, msg.splitlines())
                if row and row[0] == "[dma-sites]"}
    calls = [tuple(map(int, line.split()[1:])) for line in msg.splitlines()
             if line.startswith("[dma-call] ")]
    if (len(calls) != totals[1] or any(len(r) != 4 or min(r) < 0 for r in calls) or
            Counter(r[0] for r in calls) != Counter(expected)):
        raise RuntimeError("Invii DMA incompleti o fuori intervallo")
    # MIPS JAL writes the return address after the delay slot.
    return [(frame, f"{ra-8:08X}" if ra-8 in CALLS else f"RA_{ra:08X}", count, ns)
            for frame, ra, count, ns in calls]


def sample_limit(count):
    # Match the recording cap in graphics.cpp.
    return (40 if count > 1 else 96) << 20


def verify_boundaries(game, scene):
    labels = BOUNDARIES[scene]
    digest = hashlib.sha256()
    with (game / "limiti.vram").open("rb") as source:
        for i, label in enumerate(labels):
            image = source.read(4 << 20)
            if len(image) != 4 << 20 or hashlib.sha256(image).hexdigest()[:16] != label:
                raise RuntimeError(f"Memoria video diversa al limite {i} in {scene}")
            if i:
                digest.update(image)
        if source.read(1) or digest.hexdigest() != SAMPLES[scene][1]:
            raise RuntimeError(f"Sequenza di memoria video non valida in {scene}")
    print(f"Memoria video verificata in {scene}, stato iniziale e {len(labels)-1} immagini")


def verify_samples(game, scene, msg):
    frames, expected = SAMPLES[scene]
    reports = [line for line in msg.splitlines() if line.startswith("[scena] ")]
    if len(reports) != len(frames) or not all(line.endswith("completa 1") for line in reports):
        raise RuntimeError("Cattura grafica incompleta")
    digest = hashlib.sha256()
    files = []
    labels = BOUNDARIES.get(scene)
    for i, frame in enumerate(frames):
        path = game / ("scena.gs" if len(frames) == 1 else f"scena_{frame:05d}.gs")
        if not (8 << 20) < path.stat().st_size <= sample_limit(len(frames)):
            raise RuntimeError(f"Dimensione errata al campione {frame}")
        with path.open("rb") as f:
            if labels and not i:
                f.seek(20)  # magic and two ARM64 size fields
                if hashlib.sha256(f.read(4 << 20)).hexdigest()[:16] != labels[0]:
                    raise RuntimeError(f"Memoria video diversa già prima del campione {frame}")
            f.seek(-(4 << 20), os.SEEK_END)
            final = f.read()
            if labels and hashlib.sha256(final).hexdigest()[:16] != labels[i + 1]:
                raise RuntimeError(f"Prima differenza di memoria video dopo il campione {frame}")
            digest.update(final)
        files.append(path)
    if digest.hexdigest() != expected:
        raise RuntimeError(f"Memoria video diversa dal riferimento per {scene}")
    return files


def check_controls(game, msg, screens=SCREENS):
    if " 0 page writes, 0 block erases" not in msg:
        raise RuntimeError("Controllare le scritture sulla scheda di prova")
    # Fingerprints of small, visually checked PAL labels and post-overlay
    # glyphs. Exclude the moving camera and animated character.
    for frame in screens:
        pixels = (game / f"mini_{frame:05d}.rgba").read_bytes()
        if len(pixels) != 640 * 512 * 4:
            raise RuntimeError(f"Fotogramma incompleto a {frame}")

        def verify(x, y, w, h, digest):
            part = b"".join(pixels[(r*640+x)*4:(r*640+x+w)*4] for r in range(y, y+h))
            if hashlib.sha256(part).hexdigest()[:10] != digest:
                raise RuntimeError(f"Schermata diversa a {frame}, zona {x} {y}")

        if frame in (1158, 1192):
            verify(226, 76, 180, 21, "52f044675e" if frame == 1158 else "0c8dbb85cd")
        else:
            top = frame in (1236, 1276, 1438)
            verify(431, 397, 15, 23, "9ad42d6a8d" if top else "9e6dbd6930")
            verify(431, 448, 15, 23, "3a47e5cdd2")
            if frame in (1348, 1388, 1498):
                verify(112, 96, 102, 72, {1348:"1d30187744", 1388:"1495d48692", 1498:"03cdcc5e34"}[frame])
    if screens == SCREENS:
        print("OK tastiere, Crea un Sim, Corpo, cambio, annullamento e rientro, icone A e B")


def diagnostic_sample(game):
    frames = list(range(1317, 1333))
    commands = [(int(frame), int(count)) for _, frame, count in
                (line.split() for line in (game / "switch.log").read_text(errors="replace").splitlines()
                 if line.startswith("[isolate] "))]
    with (game / "profilo-mini.csv").open() as f:
        work = [(int(row[0]), float(row[1])) for row in csv.reader(f) if 1316 < int(row[0]) <= 1332]
    if ([f for f, _ in commands] != frames or [f for f, _ in work] != frames or
            not any(c for _, c in commands) or any(c < 0 for _, c in commands) or
            not all(math.isfinite(t) and t > 0 for _, t in work)):
        raise RuntimeError("Misura del lavoro incompleta")
    return commands, sum(t for _, t in work)


def isolate(args, parser):
    results = []
    for omit in (0, 1):
        with tempfile.TemporaryDirectory(prefix="CostoScena-", dir=TOOLS) as temp:
            profile = Path(temp)
            run(args, parser, profile, omit)
            game = profile / "sdcard/switch/FuoriTutti"
            results.append(diagnostic_sample(game))
    if results[0][0] != results[1][0]:
        raise RuntimeError("Numero di primitive diverso, tempi non confrontabili")
    print(f"16 intervalli sul mini, lavoro con disegno {results[0][1]:.2f} ms, "
          f"senza disegno {results[1][1]:.2f} ms. La seconda esecuzione non produce immagini valide.")


def oled_windows(path, start=0, windows=None):
    with path.open() as f:
        rows = [r for r in csv.DictReader(f) if int(r["frame"]) - int(r["intervals"]) >= start]
    if not rows:
        raise RuntimeError("Nessuna finestra completa nella stanza")
    if windows is not None and len(rows)!=windows:
        raise RuntimeError(f"Attese {windows} finestre, trovate {len(rows)}")
    last = None
    for r in rows:
        frame, delta = int(r["frame"]), int(r["intervals"])
        duration, rate = float(r["seconds"]), float(r["vblank_s"])
        if last is not None and frame-delta!=last:
            raise RuntimeError("Finestre discontinue o duplicate")
        # The device rounds seconds to milliseconds and rate to two decimals.
        if (delta<=0 or int(r["copies"])<0 or not math.isfinite(duration) or duration<=0.0005
                or not delta/(duration+0.0005)-0.005 <= rate <= delta/(duration-0.0005)+0.005):
            raise RuntimeError("Durata o velocità incoerente nel campione")
        last = frame
    return rows


def measure_csv(path, start=0, windows=None):
    return window_summary(oled_windows(path, start, windows))


def window_summary(rows):
    rate = statistics.median(float(r["vblank_s"]) for r in rows)
    copies = sum(int(r["copies"]) for r in rows) / sum(float(r["seconds"]) for r in rows)
    return len(rows), rate, copies


def interval_budget(rows):
    # host.cpp counts all intervals in core_ms. The raster timer instead
    # samples one interval in 17 with scene and STQ batching turned off.
    # Subtract weighted totals, never averages of five-second windows.
    intervals = samples = 0
    work = display = elapsed = sampled = 0.0
    phases = set(range(17))
    for row in rows:
        n = int(row["intervals"])
        try:
            count = int(row["samples"])
            core, screen = float(row["core_ms"]), float(row["display_ms"])
            if count:
                raster, other = float(row["raster_ms"]), float(row["other_ms"])
            else:
                if row["raster_ms"] or row["other_ms"]:
                    raise RuntimeError("Tempi di dettaglio senza campioni")
                raster = other = 0.0
        except (KeyError, TypeError, ValueError) as error:
            raise RuntimeError("Mancano i tempi della prova OLED") from error
        if not all(math.isfinite(x) and x >= 0 for x in (core, screen, raster, other)):
            raise RuntimeError("Tempi di dettaglio non validi")
        # A saved slice can begin at any offset in the sampling cycle.
        phases = {(p + n) % 17 for p in phases if len(range((-p) % 17, n, 17)) == count}
        if not phases:
            raise RuntimeError("Cadenza dei campioni incoerente")
        measured = count * (raster + other)
        # Each logged average is rounded independently to 0.001 ms.
        if measured > n * (core + .0005) + count * .001:
            raise RuntimeError("Il campione supera il tempo totale del gioco")
        intervals += n
        samples += count
        elapsed += float(row["seconds"]) * 1000
        work += core * n
        display += screen * n
        sampled += measured
    if not 0 < samples < intervals:
        raise RuntimeError("Servono intervalli con e senza misura di dettaglio")
    # The unassigned remainder includes pacing, reporting and clock skew.
    # It cannot be attributed specifically to SD writes or to GPU waits.
    return (intervals - samples, (work - sampled) / (intervals - samples),
            samples, sampled / samples, display / intervals,
            (elapsed - work - display) / intervals, elapsed / intervals)


def gpu_window(path, windows, kind):
    """Subtract cumulative group counters only at known PAL boundaries."""
    start = int(windows[0]["frame"]) - int(windows[0]["intervals"])
    end = int(windows[-1]["frame"])
    # STQ's live_ms is a running average. Only live_total_ms is additive.
    live = {"scene": "live_ms", "stq": "live_total_ms"}[kind]
    fields = ("accelerated", "checked", "small" if kind == "scene" else "skipped")
    previous = first = last = None
    with path.open() as stream:
        for row in csv.DictReader(stream):
            try:
                frame = int(row["frame"])
                counts = tuple(int(row[k]) for k in fields)
                totals = counts + (float(row[live]), float(row["fallback_ms"]))
                failed = int(row["disabled"]) or (kind == "scene" and int(row["mismatches"]))
            except (KeyError, ValueError, TypeError) as error:
                raise RuntimeError(f"Registro grafico incompleto o precedente ai contatori PAL in {path.name}") from error
            if frame < 0 or any(not math.isfinite(x) or x < 0 for x in totals):
                raise RuntimeError(f"Contatori grafici non validi in {path.name}")
            if previous is not None and (frame <= previous[0] or
                                         any(x < y for x, y in zip(totals, previous[1]))):
                raise RuntimeError(f"Contatori duplicati o azzerati in {path.name}")
            previous = frame, totals
            if start <= frame <= end and failed:
                raise RuntimeError(f"Percorso grafico disattivato o divergente in {path.name}")
            if frame == start:
                first = totals
            if frame == end:
                last = totals
    # Unchanged counters may not be emitted. Without both exact endpoints
    # the log alone cannot distinguish an idle path from an old capture.
    if first is None or last is None:
        raise RuntimeError(f"Mancano i limiti {start} e {end} in {path.name}")
    return tuple(b - a for a, b in zip(first, last))


def report(game, start):
    n, rate, copies = measure_csv(game / "tempi.csv", start)
    print(f"{n} finestre, {rate:.2f} intervalli PAL/s, {copies:.2f} copie/s inclusi i rinnovi")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--measure-csv", type=Path, nargs="+", help="Confronta registri OLED senza emulatore")
    parser.add_argument("--windows", type=int, help="Numero esatto di finestre attese per registro")
    parser.add_argument("--budget", action="store_true", help="Separa gli intervalli ordinari dai campioni di dettaglio OLED")
    parser.add_argument("--gpu-budget", action="store_true", help="Leggi i registri affiancati -scene.csv e -stq.csv agli stessi limiti PAL")
    parser.add_argument("--play", action="store_true", help="Leave control to the player in the room")
    parser.add_argument("--native-speed", action="store_true", help="No extra pacing on the Mac")
    parser.add_argument("--manual", action="store_true", help="Control the menus from boot")
    parser.add_argument("--controls", action="store_true", help="Replay Switch buttons in a disposable profile")
    parser.add_argument("--replay", nargs="?", const="body", choices=SAMPLES,
                        help="Replay the body editor or eight consecutive pictures with camera moving or still")
    parser.add_argument("--isolate", action="store_true", help="Measure work with and without drawing in disposable runs")
    parser.add_argument("--groups", type=Path, metavar="CSV",
                        help="After a verified replay, save drawing group timings in a new local CSV file")
    parser.add_argument("--pages", action="store_true",
                        help="Check VRAM dependencies and ordered tile lists offline on the same frames")
    parser.add_argument("--stq", action="store_true",
                        help="Check the perspective shader in a second offline emulator after replay")
    parser.add_argument("--live-stq", action="store_true", help="Require validated GPU writes inside the game")
    parser.add_argument("--live-scene", action="store_true", help="Require mixed GPU writes checked inside the game")
    parser.add_argument("--scene-gpu", action="store_true", help="Require direct mixed writes in the captured interval")
    parser.add_argument("--scene-probe", action="store_true", help="Verify mixed shader fixtures in a separate emulator")
    parser.add_argument("--check-vu", action="store_true", help="Require all selected ARM programs and packet comparisons")
    parser.add_argument("--check-dma", action="store_true", help="Verify and report the four PAL submission counters")
    parser.add_argument("--dma-csv", type=Path, help="Write verified VIF1 calls and inclusive times to a new CSV")
    args = parser.parse_args()
    if (args.budget or args.gpu_budget) and not args.measure_csv:
        parser.error("--budget e --gpu-budget richiedono --measure-csv")
    if args.measure_csv:
        for path in args.measure_csv:
            rows = oled_windows(path, windows=args.windows)
            n, rate, copies = window_summary(rows)
            print(f"{path.name}  {n} finestre  {rate:.3f} intervalli/s  {rate/50:.2%} PAL  "
                  f"{copies:.3f} copie/s inclusi i rinnovi")
            if args.budget:
                normal, work, samples, sampled, display, rest, total = interval_budget(rows)
                print(f"  Gioco in {normal} intervalli ordinari {work:.2f} ms, "
                      f"in {samples} campioni di dettaglio {sampled:.2f} ms")
                print(f"  Media su tutti gli intervalli {total:.2f} ms, "
                      f"di cui presentazione {display:.2f} ms e tempo non attribuito {rest:.2f} ms")
            if args.gpu_budget:
                for kind in ("scene", "stq"):
                    log = path.with_name(f"{path.stem}-{kind}.csv")
                    drawn, checks, skipped, live, fallback = gpu_window(log, rows, kind)
                    print(f"  {kind}  {drawn} gruppi diretti in {live:.3f} ms, "
                          f"{checks} verifiche, {skipped} gruppi piccoli o saltati, "
                          f"{fallback:.3f} ms di ritorno alla CPU")
        return
    if args.windows is not None:
        parser.error("--windows richiede --measure-csv")
    if args.scene_gpu:
        args.live_scene = True
    if args.live_scene:
        args.live_stq = True
    if args.scene_probe:
        args.pages = True
    args.snapshots = args.scene_gpu and not (args.pages or args.groups or args.stq or args.dma_csv)
    if args.dma_csv:
        args.check_dma = True
        if args.dma_csv.exists() or not args.dma_csv.parent.is_dir() or args.dma_csv == args.groups:
            parser.error("Indica un file DMA nuovo e separato in una cartella esistente")
    if args.pages and args.replay not in ("motion", "still"):
        parser.error("--pages richiede --replay motion oppure --replay still")
    if args.check_dma and not args.replay:
        parser.error("--check-dma richiede --replay")
    if args.check_vu and not args.replay:
        parser.error("--check-vu richiede --replay")
    if args.live_stq and args.replay not in ("motion", "still"):
        parser.error("--live-stq richiede --replay motion oppure --replay still")
    if args.stq and args.replay not in ("motion", "still"):
        parser.error("--stq richiede --replay motion oppure --replay still")
    if args.groups is not None:
        if not args.replay:
            parser.error("--groups richiede --replay")
        if args.groups.exists() or not args.groups.parent.is_dir():
            parser.error("Indica un file nuovo in una cartella esistente")
    if args.replay or args.isolate:
        # graphics.cpp caps multi-frame files at 40 MiB. Allow extra space for
        # the disposable profile, screenshots, logs and replay executable.
        samples = len(SAMPLES[args.replay][0]) if args.replay else 0
        overhead = 96 if args.live_scene else 128
        margin = overhead + samples * (sample_limit(samples) >> 20) if args.dma_csv or args.pages or args.live_scene else 1024
        if args.snapshots:
            margin = 128 + (samples + 1) * 4
        if shutil.disk_usage(TOOLS).free < (30 << 30) + (margin << 20):
            parser.error(f"Servono {margin} MiB oltre alla riserva di 30 GiB")
        args.controls = args.native_speed = True
    if not RYU.is_file() or not NRO.is_file():
        parser.error("Servono Ryujinx e la build separata ProvaMini")
    if args.controls:
        if args.manual or args.play:
            parser.error("Usa la prova dei comandi senza modalità interattiva")
        if args.isolate:
            if args.replay:
                parser.error("Misura del lavoro e registrazione grafica vanno eseguite separatamente")
            return isolate(args, parser)
        with tempfile.TemporaryDirectory(prefix="ProvaComandi-", dir=TOOLS) as temp:
            run(args, parser, Path(temp))
        return
    if subprocess.run(["pgrep", "-x", "Ryujinx"], stdout=subprocess.DEVNULL).returncode == 0:
        parser.error("Ryujinx è già aperto")
    run(args, parser, PROFILE)


def run(args, parser, profile, omit=None):
    game = profile / "sdcard/switch/FuoriTutti"
    game.mkdir(parents=True, exist_ok=True)
    if args.snapshots:
        (game / "solo-vram.txt").write_text("1")
    for name in ("sims.iso", "SLES_520.47", "patches.txt"):
        src = BASE / "sd/switch/FuoriTutti" / name
        dest = game / name
        if not dest.is_symlink() and not dest.exists():
            dest.symlink_to(src)
        if not dest.samefile(src):
            parser.error(f"File diverso nella scheda virtuale, {name}")
    if not args.manual and (game / "sims-switch.ps2").exists():
        parser.error("Scheda virtuale già usata, avvia in modalità manuale")
    cpu, screen = (1, 1) if args.native_speed else (CPU, DISPLAY)
    interactive = args.play or args.manual
    end = 0 if interactive else (1700 if args.native_speed else 1350)
    start = 0 if args.manual else 1150
    if args.controls:
        start, end = 1240, 1500 if omit is None else 1350
    screens = SCREENS if omit is None else tuple(n for n in SCREENS if n <= 1316)
    lines = [f"{cpu} {screen} {start} {end}"]
    if args.controls:
        lines += ["pad " + press for press in CONTROLS]
        lines += [f"screen {frame}" for frame in screens]
        if omit is not None:
            lines.append(f"isolate {omit}")
        if args.replay:
            frames, _ = SAMPLES[args.replay]
            lines.append(f"sample {frames.start},{len(frames)}")
    elif not args.manual:
        lines += ["press " + press for press in ROUTE]
    if not interactive and not args.controls:
        lines += ["shot 1150", "shot 1340"]
    (game / "prova-mini.txt").write_text("\n".join(lines) + "\n")
    cmd = ["sandbox-exec", "-p", '(version 1)(allow default)(deny network-outbound (remote ip "*:*"))',
           str(RYU), "--no-gui", "--root-data-dir", str(profile), "--disable-main-input-config",
           "--disable-docked-mode", "--system-language", "Italian", "--system-region", "Europe",
           "--audio-volume", "1" if interactive else "0", str(NRO)]
    with (profile / "prova.log").open("w") as log:
        if interactive:
            subprocess.Popen(cmd, cwd=TOOLS, env=dict(os.environ, HOME=str(profile)), stdin=subprocess.DEVNULL,
                             stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
            return
        status = game / "switch.log"
        previous = status.stat().st_mtime_ns if status.exists() else None
        proc = subprocess.Popen(cmd, cwd=TOOLS, env=dict(os.environ, HOME=str(profile)),
                                stdout=log, stderr=subprocess.STDOUT)
        try:
            until = time.monotonic() + (300 if args.controls else 180)
            while time.monotonic() < until:
                if (args.dma_csv or args.pages or args.live_scene) and shutil.disk_usage(profile).free < (30 << 30) + ((96 if args.live_scene else 128) << 20):
                    raise RuntimeError("Prova interrotta per conservare 30 GiB liberi")
                if status.exists() and status.stat().st_mtime_ns != previous:
                    msg = status.read_text(errors="replace")
                    if "[switch] uscita 0" in msg and f"stopped after {end} frames" in msg:
                        if args.controls:
                            check_controls(game, msg, screens)
                        if not args.controls or not args.native_speed:
                            report(game, start)
                        break
                if proc.poll() is not None:
                    raise RuntimeError("Ryujinx chiuso prima del termine della prova")
                time.sleep(.5)
            else:
                raise RuntimeError("Tempo esaurito durante la prova di Ryujinx")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
    if args.replay:
        if args.live_scene:
            check_live_scene(game, msg, args.scene_gpu)
        if args.snapshots:
            verify_boundaries(game, args.replay)
        else:
            files = verify_samples(game, args.replay, msg)
        if args.check_dma:
            print("DMA 2945B4 2A22A8 2A3384 2A3458", *dma_totals(args.replay, msg))
        if args.check_vu:
            check_vu_arm(game)
        if args.live_stq:
            check_live_gpu(game)
        if args.snapshots:
            return
        with tempfile.TemporaryDirectory(prefix="Lettore-", dir=profile) as directory:
            exe = Path(directory) / "replay"
            subprocess.run(["make", "replay-bin", f"REPLAY_BIN={exe}"], cwd=HERE, check=True)
            subprocess.run([exe, *files], cwd=HERE, check=True)
            if args.pages:
                probe = Path(directory) / "pages"
                subprocess.run(["make", "replay-pages-bin", f"REPLAY_BIN={probe}"], cwd=HERE, check=True)
                subprocess.run([probe, "--pages", *files], cwd=HERE, check=True)
                if args.scene_probe:
                    from stq_check import check
                    for i in range(0, len(files), 4):
                        check(files[i:i+4], probe, scene=True)
            if args.dma_csv:
                calls = dma_calls(args.replay, msg)
                with args.dma_csv.open("x", newline="") as out:
                    writer = csv.writer(out)
                    writer.writerow(["frame", "caller", "primitives", "inclusive_ns"])
                    writer.writerows(calls)
            if args.stq:
                from stq_check import check_reference
                check_reference(args.replay, files, exe)
            if args.groups is not None:
                # Never save a partial profile or overwrite an earlier run.
                data = subprocess.run([exe, "--groups", *files], cwd=HERE, check=True,
                                      stdout=subprocess.PIPE).stdout
                with args.groups.open("xb") as f:
                    f.write(data)


if __name__ == "__main__":
    main()
