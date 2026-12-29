#!/usr/bin/env python3
"""Compile GS shaders and the standalone deko3d comparison, entirely offline."""
from pathlib import Path
import os
import re
import struct
import subprocess
import tempfile

import mini
from mini import KIT


def explicit_bindings(glsl):
    # Naga names buffers after the WGSL bindings, but numbers the GLSL
    # block types independently. Optimisation can remove any of the inputs.
    seen = set()
    result = []
    for line in glsl.splitlines(keepends=True):
        if re.match(r"^(?:layout\([^)]+\) )?(?:readonly |writeonly )?(?:uniform|buffer) ", line):
            slot = re.search(r"\b_group_0_binding_([0-7])_(?:cs|vs|fs)\b", line)
            if not slot or slot[1] in seen or ("uniform " in line) != (slot[1] == "2" or slot[0].endswith("_6_fs")):
                raise ValueError(f"Unexpected buffer declaration {line!r}")
            seen.add(slot[1])
            line = f"layout(binding={slot[1]}) " + line
        result.append(line)
    if "2" not in seen and not {"0", "3", "4", "5"}.issubset(seen):
        raise ValueError("Missing GS parameter buffer")
    return "".join(result)


def compile_compute(src, name, gpu, *, scene=False):
    if scene and name != "stq":
        raise ValueError("Il percorso a tre passate richiede il programma STQ")
    kernel = name + "_kernel.inc"
    source = (src / (name + ".comp")).read_text().replace(
        f'#include "{kernel}"', Path(__file__).with_name(kernel).read_text())
    if name == "stq":
        source = source.replace('#include "scene_kernel.inc"',
                                Path(__file__).with_name("scene_kernel.inc").read_text() if scene else "")
    if scene:
        source = source.replace("#define STQ_PRECISE", "#define SCENE_TILES\n#define STQ_PRECISE")
        name = "scene"
    with tempfile.TemporaryDirectory(dir=gpu) as folder:
        work = Path(folder)
        (work / "shader.glsl").write_text(source)
        subprocess.run([KIT / "bin/uam", "-s", "comp", "-o", "shader.dksh", "shader.glsl"],
                       cwd=work, check=True)
        code = (work / "shader.dksh").read_bytes()
        magic, _, ctrl, size, offset, count = struct.unpack_from("<4s5I", code)
        if (magic != b"DKSH" or ctrl + size != len(code) or count != 1 or offset + 36 > ctrl or
                struct.unpack_from("<I", code, offset)[0] != 5 or
                struct.unpack_from("<3I", code, offset + 24) != (8, 8, 1)):
            raise ValueError(f"Modulo di calcolo {name} non valido")
        inc = gpu / (name + "_shader.inc")
        content = f"alignas(256) static const unsigned char {name}_shader[] = {{" + ",".join(map(str, code)) + "};\n"
        if not inc.exists() or inc.read_text() != content:
            (work / inc.name).write_text(content)
            (work / inc.name).replace(inc)
        return inc


def compile_pal():
    here = Path(__file__).resolve().parent
    gpu = here / "build/gpu"
    gpu.mkdir(parents=True, exist_ok=True)
    return compile_compute(here, "pal", gpu)


def compile_all():
    here = Path(__file__).resolve().parent
    src = (here.parent / "runtime/src/gs/gpu/gs.wgsl").read_text()
    out = here / "build/gpu"
    out.mkdir(parents=True, exist_ok=True)
    naga = KIT / "gpu/node_modules/.bin/naga"
    uam = KIT / "bin/uam"
    entries = re.findall(r"^@compute [^\n]+\nfn (\w+)\(", src, re.M)
    if "raster" not in entries or "display" not in entries:
        raise ValueError("Missing GS compute entry points")
    # Specialise at build time. An 8x8 group draws a single tile at scale 1.
    src = re.sub(r"^override ", "const ", src, flags=re.M)
    src = re.sub(r"const (TILE|ROWS): u32 = 16u;", r"const \1: u32 = 8u;", src)
    src = src.replace(" 1 << ", " 1i << ")
    # The single-output triangle path ends before the separate dual-source
    # blending entry points. The pinned Naga does not parse @blend_src.
    hw = (here.parent / "runtime/src/gs/gpu/hwdraw.wgsl").read_text().split("struct DualOut", 1)[0]
    hw = re.sub(r"^override ", "const ", hw, flags=re.M).replace(" 1 << ", " 1i << ")
    # Use the decoded texture path. Direct tiled reads in the full fragment
    # shader left random black pixels on the OLED even after a queue wait.
    if "const DIRECT: bool = false" not in hw:
        raise ValueError("Expected the decoded texture path")
    hw = hw.replace("DIRECT && (setups[b + 41u] & 1u) != 0u", "false")
    # This fixture uses GS flat shading. Keep the vertex tint exact even at
    # the outer edges of large triangles. Gouraud draws need a separate pair.
    hw = hw.replace("@location(0) col: vec4<f32>", "@location(0) @interpolate(flat) col: vec4<f32>")
    with tempfile.TemporaryDirectory(dir=out) as folder:
        tmp = Path(folder)
        for name in [*entries, "raster_mip", "vs", "fs", "rgba_repeat"]:
            stage, kind = {"vs": ("vert", 0), "fs": ("frag", 1), "rgba_repeat": ("frag", 1)}.get(name, ("comp", 5))
            entry = "raster" if name == "raster_mip" else name
            code = src.replace("HAS_MIP: bool = false", "HAS_MIP: bool = true") if name == "raster_mip" else src
            (tmp / "gs.wgsl").write_text(code if kind == 5 else hw)
            target = "gs." + stage
            if name == "rgba_repeat":
                glsl = (here / "rgba_repeat.frag").read_text()
            else:
                subprocess.run([naga, "--keep-coordinate-space", "--entry-point", entry, "--profile", "core450", "gs.wgsl", target],
                               cwd=tmp, check=True, env={"PATH": os.environ["PATH"], "NODE_NO_WARNINGS": "1"})
                glsl = explicit_bindings((tmp / target).read_text())
            (tmp / "bound.glsl").write_text(glsl)
            module = tmp / (name + ".dksh")
            subprocess.run([uam, "-s", stage, "-o", module.name, "bound.glsl"], cwd=tmp, check=True)
            data = module.read_bytes()
            magic, _, ctrl, size, offset, count = struct.unpack_from("<4s5I", data)
            if (magic != b"DKSH" or ctrl + size != len(data) or count != 1 or
                    offset + 36 > ctrl or struct.unpack_from("<I", data, offset)[0] != kind):
                raise ValueError(f"Invalid DKSH module {name}")
            dims = struct.unpack_from("<3I", data, offset + 24) if kind == 5 else ()
            if entry == "raster" and dims != (8, 8, 1):
                raise ValueError(f"Unexpected raster workgroup {dims}")
            print(name, len(data), dims)
        for module in tmp.glob("*.dksh"):
            module.replace(out / module.name)


def probe():
    here = Path(__file__).resolve().parent
    gpu = here / "build/gpu"
    lib = KIT / "gpu/libnx/lib/libdeko3d.a"
    exe, flags = mini.compiler()
    def run(command):
        subprocess.run(command, cwd=gpu, check=True)
    with tempfile.TemporaryDirectory(dir=gpu) as folder:
        work = Path(folder)
        obj, elf = work / "probe.o", work / "probe.elf"
        fixture = work / "fixture"
        inc = here.parent / "runtime/include"
        run([exe, "-std=c++20", "-O2", "-I", inc, "-Wl,-dead_strip", here / "tests/gpu_fixture.cpp",
             here.parent / "runtime/src/gs/raster.cpp", "-o", fixture])
        subprocess.run([fixture], cwd=work, check=True)
        with (work / "fixture.inc").open("w") as out:
            for name in ("tables", "draw", "expected", "params", "shader", "vs", "fs"):
                path = work / (name + ".bin")
                if name in ("shader", "vs", "fs"):
                    path = gpu / ({"shader": "raster", "fs": "rgba_repeat"}.get(name, name) + ".dksh")
                out.write("alignas(256) static const unsigned char gs_" + name + "[] = {\n")
                out.write(",".join(map(str, path.read_bytes())) + "};\n")
        run([exe, *flags, "-D__SWITCH__", "-std=gnu++20", "-O2", "-ffunction-sections",
             "-fdata-sections", "-I", work, "-c", here / "tests/gpu_probe.cpp", "-o", obj])
        mini.link([obj,lib], elf, run)
        nacp = work / "probe.nacp"
        run([mini.BIN / "nacptool", "--create", "Prova GPU locale", "Matteo", "0.1.0", nacp])
        run([mini.BIN / "elf2nro", elf, gpu / "ProvaGPU.nro", f"--nacp={nacp}"])


if __name__ == "__main__":
    compile_all()
    probe()
