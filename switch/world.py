"""Prepare one private 3D capture for the standalone Switch geometry test."""
import argparse
import math
from pathlib import Path
import struct
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
# Layout emitted by scena.mm, including the capture number and distance.
TRIANGLE = struct.Struct("<15f12I")
VERTEX = struct.Struct("<5f2I")


def pack(source):
    size = source.stat().st_size
    if not size or size % TRIANGLE.size or size > TRIANGLE.size * 500000:
        raise ValueError("Cattura vuota, troncata o troppo grande")
    textures = {}
    for path in source.parent.glob("tex-????????-*x*-70.rgba"):
        key = int(path.name.split("-")[1], 16)
        if key in textures:
            textures[key] = None
        else:
            textures[key] = path
    pixels = bytearray(b"\x80" * 4)
    loaded = {}
    materials = [(0, 1, 1, 0)]
    ids = {}
    vertices = bytearray()
    batches = []
    lo, hi = [math.inf]*3, [-math.inf]*3
    capture = None
    for n, row in enumerate(TRIANGLE.iter_unpack(source.read_bytes())):
        key, mode, alpha, blend, _, _, _, depth, stamp = row[18:]
        if capture is None:
            capture = stamp >> 16
        if stamp >> 16 != capture or not all(map(math.isfinite, row[:15])):
            raise ValueError("Servono coordinate finite e una sola scena")
        if mode > 127 or depth > 1 or blend > 0x1ffff:
            raise ValueError("Stato grafico non valido")
        # This capture uses GEQUAL with KEEP on failure. Never draw opaque
        # rectangles when a different alpha test needs a new implementation.
        if not key:
            mode = 0
        if alpha & 1:
            if alpha & 15 != 11 or alpha >> 12:
                raise ValueError("Test alfa non supportato")
            mode |= ((alpha >> 4) & 255) << 8
        eq = blend & 511 if blend & 1 else 0
        if eq not in (0, 137, 177, 201, 209) or (eq == 201 and blend >> 9 > 128):
            raise ValueError("Combinazione di colori non supportata")
        if eq == 209:
            mode |= (blend >> 9) << 16 | 1 << 24
        if key and key not in loaded:
            path = textures.get(key)
            if not path:
                raise ValueError(f"Texture {key:08x} assente o ambigua")
            w, h = map(int, path.name.split("-")[2].split("x"))
            if not (0 < w <= 4096 and 0 < h <= 4096 and path.stat().st_size == w*h*4
                    and len(pixels) + w*h*4 <= 64 << 20):
                raise ValueError("Dimensione texture non valida")
            data = path.read_bytes()
            checksum = 2166136261
            for byte in data:
                checksum = ((checksum ^ byte) * 16777619) & 0xffffffff
            if checksum != key:
                raise ValueError(f"Texture {key:08x} alterata")
            loaded[key] = (len(pixels)//4, w, h)
            pixels.extend(data)
        if (key or mode) and (key, mode) not in ids:
            ids[key, mode] = len(materials)
            materials.append((*(loaded[key] if key else (0,1,1)), mode))
        idx = ids[key, mode] if key or mode else 0
        # Preserve order even for transparent geometry. Texture changes alone
        # need no new draw call, since each vertex carries its material index.
        flags = depth | (eq << 1) | ((blend >> 9) << 10 if eq == 201 else 0)
        if not batches or batches[-1][2] != flags:
            batches.append([3*n, 0, flags])
        batches[-1][1] += 3
        for i in range(3):
            point = row[5*i:5*i+5]
            for j in range(3):
                lo[j] = min(lo[j], point[j])
                hi[j] = max(hi[j], point[j])
            vertices.extend(VERTEX.pack(*point, row[15+i], idx))
    center = [(x+y)/2 for x, y in zip(lo, hi)]
    radius = math.dist(center, hi)
    if not 0 < radius < 3.4e38 or len(batches) > 65536 or len(materials) > 4096:
        raise ValueError("Scena fuori dai limiti della prova")
    header = struct.pack("<4s4I4f", b"WLD2", len(vertices)//VERTEX.size, len(materials),
                         len(pixels)//4, len(batches), *center, radius)
    return b"".join((header, vertices, b"".join(struct.pack("<4I", *m) for m in materials),
                     pixels, b"".join(struct.pack("<3I", *b) for b in batches)))


def shaders(tmp):
    import mini
    with (tmp / "world_shaders.inc").open("w") as out:
        for stage, kind in (("vert", 0), ("frag", 1)):
            shader = tmp / (stage + ".dksh")
            subprocess.run([mini.BIN/"uam", "-s", stage, "-o", shader, HERE/"tests"/("world."+stage)], check=True, cwd=tmp)
            data = shader.read_bytes()
            magic, _, ctrl, size, offset, count = struct.unpack_from("<4s5I", data)
            if (magic != b"DKSH" or ctrl+size != len(data) or count != 1 or
                    offset+36 > ctrl or struct.unpack_from("<I", data, offset)[0] != kind):
                raise ValueError(f"Shader {stage} non valido")
            out.write(f"alignas(256) static const unsigned char world_{stage}[] = {{")
            out.write(",".join(map(str, data)) + "};\n")


def build(output):
    import mini
    exe, flags = mini.compiler()
    with tempfile.TemporaryDirectory(dir=output) as folder:
        tmp = Path(folder)
        def run(cmd):
            subprocess.run(cmd, check=True, cwd=tmp)
        shaders(tmp)
        obj, elf = tmp/"world.o", tmp/"world.elf"
        run([exe, *flags, "-D__SWITCH__", "-std=gnu++20", "-O2", "-ffunction-sections",
             "-fdata-sections", "-I", tmp, "-I", HERE, "-c", HERE/"tests/world_gpu.cpp", "-o", obj])
        mini.link([obj, mini.KIT/"gpu/libnx/lib/libdeko3d.a"], elf, run)
        run([mini.BIN/"nacptool", "--create", "Prova Mondo", "Matteo", "0.1.0", "world.nacp"])
        run([mini.BIN/"elf2nro", elf, "ProvaMondo.nro", "--nacp=world.nacp"])
        nro = tmp/"ProvaMondo.nro"
        if nro.read_bytes()[16:20] != b"NRO0":
            raise ValueError("Programma Switch non valido")
        nro.replace(output/nro.name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve()
    if args.source.resolve() == (output/"world.bin").resolve():
        parser.error("Scegli una cartella diversa per conservare la cattura originale")
    blob = pack(args.source)
    output.mkdir(parents=True, exist_ok=True)
    if args.build:
        build(output)
    with tempfile.TemporaryDirectory(dir=output) as folder:
        path = Path(folder)/"world.bin"
        path.write_bytes(blob)
        path.replace(output/path.name)
    v, m, p, b = struct.unpack_from("<4I", blob, 4)
    print(f"{v//3} triangoli, {m} materiali, {p} texel, {b} gruppi, {len(blob)} byte")
