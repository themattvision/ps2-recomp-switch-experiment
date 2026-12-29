#!/usr/bin/env python3
"""Local, sequential devkitA64 build. No downloads or game data packaging."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
HERE = ROOT / "switch"
MIN_FREE = 30 * 1024**3


def check_isolated(data):
    """The comparison may read the game's disc files, never write beside them."""
    folder = b"/switch/FuoriTutti"
    allowed = (b"\0", b".", b" ", b"/switch.log.")  # base folder and Italian messages
    at = -1
    while (at := data.find(folder, at + 1)) >= 0:
        if not data.startswith(allowed, at + len(folder)):
            raise RuntimeError("La prova usa ancora la cartella del gioco, " +
                               data[at:at + 60].split(b"\0")[0].decode("ascii", "replace"))
    if b"sims-switch.ps2" in data:
        raise RuntimeError("La prova contiene il percorso della scheda personale")
    for name in (b"/ProvaMondo/live.txt", b"/prova.ps2"):
        if name not in data:
            raise RuntimeError("Nella prova manca " + name.decode())


def package(run, nacptool, elf2nro, elf, nro, nacp):
    # Keep the personal artwork outside the repository and the NRO path stable
    # so the HOME shortcut continues to work after program-only updates.
    icon = ROOT.parent / "Da conservare" / "FuoriTutti.jpg"
    run([str(nacptool), "--create", "The Sims Fuori Tutti", "Matteo", "0.1.0", str(nacp)])
    args = [str(elf2nro), str(elf), str(nro), f"--nacp={nacp}"]
    if icon.is_file():
        args.append(f"--icon={icon}")
    run(args)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Check only, without writing or compiling")
    parser.add_argument("--mini", action="store_true", help="Use the local Apple Clang and verified libnx kit")
    parser.add_argument("--emulator", action="store_true", help="Build a separate instrumented NRO for Ryujinx")
    parser.add_argument("--live-stq", action="store_true", help="Exercise production GPU batches in the emulator")
    parser.add_argument("--live-scene", action="store_true", help="Check the mixed GPU path in ProvaMini")
    parser.add_argument("--scene-gpu", action="store_true", help="Use verified mixed batches with periodic rechecks")
    parser.add_argument("--world-compare", action="store_true", help="Compare one live 3D scene offscreen in a separate NRO")
    parser.add_argument("--compare-dir", type=Path, help="Existing local scratch directory for the comparison build")
    parser.add_argument("--trace-dma", action="store_true", help="Count PAL graphics submissions in ProvaMini only")
    parser.add_argument("--vu-reference", action="store_true", help="Use the original VU1 math for comparison")
    args = parser.parse_args()
    if args.world_compare and (not args.scene_gpu or args.emulator):
        parser.error("--world-compare richiede --mini --scene-gpu su console")
    if args.compare_dir and (not args.world_compare or not args.compare_dir.is_dir()):
        parser.error("--compare-dir richiede --world-compare e una cartella esistente")
    if args.scene_gpu and not args.mini:
        parser.error("--scene-gpu richiede --mini")
    if args.scene_gpu and args.emulator:
        args.live_scene = True
    scene = args.scene_gpu or args.live_scene
    if args.live_scene and not (args.live_stq and args.emulator and args.trace_dma):
        parser.error("--live-scene richiede --emulator --live-stq --trace-dma")
    if args.trace_dma and not args.emulator:
        parser.error("--trace-dma richiede --emulator")
    if args.live_stq and not args.emulator:
        parser.error("--live-stq requires --emulator")
    if args.emulator and not args.mini:
        parser.error("--emulator requires --mini")
    sdk = Path(os.environ.get("DEVKITPRO", "/opt/devkitpro"))
    compiler = sdk / "devkitA64/bin/aarch64-none-elf-g++"
    elf2nro = sdk / "tools/bin/elf2nro"
    nacptool = sdk / "tools/bin/nacptool"
    if args.mini:
        import mini
        compiler, mini_flags = mini.compiler()
        sdk = mini.SDK
        elf2nro, nacptool = mini.BIN / "elf2nro", mini.BIN / "nacptool"
        print("Kit locale Clang e libnx verificato")
    generated = ROOT / "generated/sims"
    probes = {}
    if args.trace_dma:
        import dma_probe
        pal = (ROOT.parent / "sd/switch/FuoriTutti/SLES_520.47").read_bytes()
        probes = {generated / name: dma_probe.instrument(generated / name, pal) for name in dma_probe.SITES}
    cache = HERE / "build"
    output = args.compare_dir.resolve() if args.compare_dir else cache
    def available():
        return min(shutil.disk_usage(HERE).free, shutil.disk_usage(output.parent if output == cache else output).free)
    sources = []
    for folder in ("runtime/src", "runtime/src/ipu", "runtime/src/gs", "runtime/src/iop"):
        sources.extend(sorted((ROOT / folder).glob("*.cpp")))
    graphics = HERE / "graphics.cpp"
    graphics_units = [ROOT / "runtime/src/gs" / name for name in ("gs.cpp", "raster.cpp")]
    sources = [p for p in sources if p not in graphics_units] + [graphics]
    sources += [ROOT / name for name in (
        "recomp/r5900.cpp", "host/main.cpp", "host/crash.cpp", "host/switch_file.cpp",
        "switch/host.cpp", "switch/input.cpp", "switch/audio.cpp")]
    units = sorted(generated.glob("*.cpp"))
    sources += units
    arm_vu = HERE / "vu_bodies.cpp"
    accelerated = args.mini and not args.vu_reference
    if accelerated:
        sources.append(arm_vu)
    required = sources + graphics_units + [generated / "units.hpp", generated / "table.cpp", generated / "vu1_table.cpp",
                          ROOT / "runtime/src/sims_tocco.cpp", ROOT / "runtime/src/sims_largo.cpp"]
    missing = [str(p.relative_to(ROOT)) for p in required if not p.is_file()]
    sdk_missing = [str(p) for p in (compiler, elf2nro, nacptool,
                   sdk / "libnx/switch.specs", sdk / "libnx/switch.ld",
                   sdk / "libnx/include/switch.h", sdk / "libnx/lib/libnx.a") if not p.is_file()]
    free = available()
    # Keep the full cold-build allowance. On the mini an existing build
    # gives an upper estimate for incremental object, ELF and NRO staging.
    # Recheck before every compilation and again with the actual link inputs.
    margin = (512 if args.trace_dma else 1024) << 20
    if args.mini and (cache / "FuoriTutti.nro").is_file():
        cached = list((cache / "obj").rglob("*.o"))
        if len(cached) >= len(sources):
            # Measured incremental link uses under 80 MiB for ELF and NRO
            # together. The release has no instrumented translation units.
            # Keep the link guard on the actual inputs as well.
            if scene and not args.emulator:
                margin = max(256 << 20, 3 * sum(p.stat().st_size for p in cached))
            else:
                margin = max((320 if scene else 512) << 20, 4 * sum(p.stat().st_size for p in cached))
    print(f"Sorgenti totali {len(sources)}, unità tradotte {len(units)}")
    print(f"Spazio libero {free / 1024**3:.1f} GiB, riserva 30 GiB più {margin >> 20} MiB di lavoro")
    for label, paths in (("Sorgente mancante", missing), ("SDK mancante", sdk_missing)):
        for path in paths:
            print(f"{label} {path}")
    if not units:
        print("Nessuna unità tradotta disponibile")
    if missing or sdk_missing or not units or free < MIN_FREE + margin:
        if free < MIN_FREE + margin:
            print(f"Servono anche {margin >> 20} MiB per i file in lavorazione")
        return 1
    if args.check:
        print("Prerequisiti presenti. Compilazione e console non verificate.")
        return 0

    pal_shader = None
    if args.mini and (not args.emulator or args.live_stq):
        import compile_gpu
        gpu = output / "gpu"
        gpu.mkdir(parents=True, exist_ok=True)
        pal_shader = compile_gpu.compile_compute(HERE, "pal", gpu)
        stq_shader = compile_gpu.compile_compute(HERE, "stq", pal_shader.parent)
        if scene:
            scene_shader = compile_gpu.compile_compute(HERE / "tests", "stq", pal_shader.parent, scene=True)
            if args.world_compare:
                import world
                world.shaders(pal_shader.parent)
        deko = mini.KIT / "gpu/libnx/lib/libdeko3d.a"
        if not deko.is_file():
            raise RuntimeError("Libreria deko3d assente nel kit locale")

    # Keep one compiler active and yield CPU priority to the Mac desktop.
    os.nice(10)
    output.mkdir(exist_ok=True)
    env = dict(os.environ, DEVKITPRO=str(sdk))
    arch = ["-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE"]
    if args.mini:
        arch = mini_flags
    flags = arch + ["-std=gnu++20", "-O2", "-ffunction-sections", "-fdata-sections",
                    "-D__SWITCH__", "-DPS2_NO_LIVE", "-DPS2_WINDOW",
                    "-Wno-unused-label", "-Wno-unused-variable"]
    # Exceptions stay enabled because the runtime throws and catches C++ errors.
    for include in (ROOT / "runtime/include", ROOT / "recomp", ROOT / "host", generated,
                    sdk / "libnx/include"):
        flags += ["-I", str(include)]
    headers = []
    for folder in (ROOT / "runtime", ROOT / "recomp", ROOT / "host", HERE, generated):
        headers.extend(folder.rglob("*.hpp"))
        headers.extend(folder.rglob("*.h"))
    headers.extend((sdk / "libnx/include").rglob("*.h"))
    # These three headers belong only to the optional graphics comparison.
    # An edit to the probe must not recompile the translated CPU units.
    world_headers = {HERE / name for name in ("world.hpp", "world_draw.hpp", "world_renderer.hpp")}
    latest_header = max((p.stat().st_mtime_ns for p in headers if p not in world_headers), default=0)
    signature = hashlib.sha256(repr((flags, compiler.stat().st_mtime_ns)).encode()).hexdigest()
    objects = []
    with (output / "build.log").open("a") as log:
        def run(command):
            if available() < MIN_FREE + (128 << 20):
                raise RuntimeError("Operazione sospesa per conservare 30 GiB liberi")
            log.write(repr([str(x) for x in command]) + "\n")
            log.flush()
            subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)

        for index, source in enumerate(sources, 1):
            # Preserve the directory hierarchy, including duplicate names such as hw.cpp.
            obj = output / "obj" / source.relative_to(ROOT).with_suffix(".o")
            model = args.emulator and source in (HERE / "host.cpp", HERE / "input.cpp", graphics)
            if model:
                obj = obj.with_name(source.stem + "-emulator.o")
                if args.live_stq and source == graphics:
                    obj = obj.with_name("graphics-scene.o" if args.live_scene else "graphics-live-stq.o")
            if source == graphics and args.scene_gpu:
                obj = obj.with_name("graphics-scene-run-test.o" if args.emulator else "graphics-scene-run.o")
                if args.world_compare:
                    obj = obj.with_name("graphics-world-compare.o")
            comparison_host = args.world_compare and source == HERE / "host.cpp"
            if comparison_host:
                obj = obj.with_name("host-world-compare.o")
            trace = args.trace_dma and (source in probes or source == HERE / "host.cpp")
            if trace:
                obj = obj.with_name(source.stem + "-dma-test.o")
            vu_runtime = accelerated and source == ROOT / "runtime/src/vu_micro.cpp"
            if vu_runtime:
                obj = obj.with_name("vu_micro-check.o" if args.emulator else
                                    "vu_micro-world-compare.o" if args.world_compare else "vu_micro-arm.o")
            stamp = obj.with_suffix(".stamp")
            objects.append(obj)
            newest = max(source.stat().st_mtime_ns, latest_header)
            if trace:
                newest = max(newest, (HERE / "dma_probe.py").stat().st_mtime_ns, (HERE / "build.py").stat().st_mtime_ns)
            if source == arm_vu:
                deps = [HERE / "build.py", HERE / "vu_arm.inc", generated / "vu1_001.cpp", generated / "vu1_003.cpp"]
                newest = max(newest, *(p.stat().st_mtime_ns for p in deps))
            if vu_runtime:
                newest = max(newest, (HERE / "vu_compare.inc").stat().st_mtime_ns, (HERE / "build.py").stat().st_mtime_ns)
            if source.name in ("system.cpp", "vu_micro.cpp", "vif.cpp", "gif.cpp", "graphics.cpp", "host.cpp"):
                newest = max(newest, (ROOT / "runtime/src/switch_timing.inc").stat().st_mtime_ns)
            if model and source == HERE / "host.cpp":
                newest = max(newest, (HERE / "tests/mini_pace.inc").stat().st_mtime_ns)
            if source.name == "vu_micro.cpp":
                profile = ROOT / "runtime/src/switch_vu_profile.inc"
                if profile.exists():
                    newest = max(newest, profile.stat().st_mtime_ns)
            if source == graphics:
                deps = graphics_units + [ROOT / "runtime/src/gs/switch_draw.inc"]
                if scene:
                    deps += [scene_shader, HERE / "scene_batch.inc", HERE / "scene_texture.inc",
                             HERE / "scene_tiles.inc", HERE / "scene_gpu.inc"]
                    if args.world_compare:
                        deps += [HERE / "world_live.inc", HERE / "world_compare.inc",
                                 pal_shader.parent / "world_shaders.inc", *world_headers]
                if pal_shader:
                    deps += [pal_shader, stq_shader, HERE / "pal_gpu.inc", HERE / "stq_gpu.inc",
                             HERE / "stq_pack.inc", HERE / "build.py"]
                newest = max(newest, *(p.stat().st_mtime_ns for p in deps))
            # Borrow only up-to-date objects. Never write into the game's
            # build directory when producing a separate diagnostic on SSD.
            reuse = cache / obj.relative_to(output)
            valid = next((p for p in (obj, reuse) if p.is_file() and p.with_suffix(".stamp").is_file()
                          and p.with_suffix(".stamp").read_text() == signature
                          and p.stat().st_mtime_ns > newest), None)
            if valid:
                objects[-1] = valid
                continue
            if available() < MIN_FREE + margin:
                raise RuntimeError("Build sospesa per conservare 30 GiB liberi")
            obj.parent.mkdir(parents=True, exist_ok=True)
            extra = ["-Dmain=ps2_main"] if source == ROOT / "host/main.cpp" else []
            if comparison_host:
                extra += ["-DNX_WORLD_COMPARE"]
            if source == arm_vu:
                extra += ["-ffp-contract=off"]
            if vu_runtime:
                extra += ["-DNX_ARM_VU"]
                if args.world_compare:
                    extra += ["-DNX_WORLD_COMPARE"]
                if args.emulator:
                    extra += ["-DNX_ARM_CHECK"]
            if source == graphics:
                extra += ["-O3"]
                if pal_shader:
                    extra += ["-DNX_PAL_GPU", "-DNX_STQ_GPU", "-I", str(pal_shader.parent)]
                if scene:
                    extra += ["-DNX_SCENE_GPU"]
                if args.scene_gpu:
                    extra += ["-DNX_SCENE_WRITEBACK"]
                if args.world_compare:
                    extra += ["-DNX_WORLD_COMPARE"]
            if model:
                extra += ["-DNX_EMULATOR_TEST"]
            if trace:
                extra += ["-DNX_TRACE_DMA"]
            print(f"Compilazione {index}/{len(sources)} {source.relative_to(ROOT)}", flush=True)
            temporary = obj.with_suffix(".o.tmp")
            instrumented = obj.with_suffix(".probe.cpp") if source in probes else None
            try:
                if instrumented:
                    instrumented.write_text(probes[source])
                run([str(compiler), *flags, *extra, "-c", str(instrumented or source), "-o", str(temporary)])
                temporary.replace(obj)
                stamp.write_text(signature)
            finally:
                temporary.unlink(missing_ok=True)
                if instrumented:
                    instrumented.unlink(missing_ok=True)
        if available() < MIN_FREE + max(margin, 3 * sum(o.stat().st_size for o in objects)):
            raise RuntimeError("Collegamento sospeso per conservare 30 GiB liberi")
        stem = "ProvaConfronto" if args.world_compare else "ProvaMini" if args.emulator else "FuoriTutti"
        elf = output / (stem + ".elf")
        nro = output / (stem + ".nro")
        nacp = output / (stem + ".nacp")
        if args.mini:
            if pal_shader:
                objects.append(deko)
            mini.link(objects, elf, run)
        else:
            run([str(compiler), *arch, f"-specs={sdk / 'libnx/switch.specs'}", *map(str, objects),
                 "-L", str(sdk / "libnx/lib"), "-lnx", "-o", str(elf)])
        package(run, nacptool, elf2nro, elf, nro, nacp)
        if args.world_compare:
            check_isolated(nro.read_bytes())
    print(f"Creato {nro}")
    print("Avvio e prestazioni richiedono ancora la prova sulla console.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"Build interrotta. {error}", file=sys.stderr)
        sys.exit(1)
