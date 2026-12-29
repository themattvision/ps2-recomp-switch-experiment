"""Verify PAL DMA submission sites and instrument temporary mini sources only."""
from pathlib import Path
import struct

CALLS = (0x2A2518, 0x2A25E0, 0x2A310C, 0x2A3278)

# Function candidate, translated block, SW address, base/value registers, CHCR.
# The boundaries come from the PAL analyzer. Only a store with STR set counts.
SITES = {
    "unit_0065.cpp": [(0x294298, 0x294584, 0x2945B4, 3, 4, 0x10009000)],
    "unit_0068.cpp": [(0x2A2200, 0x2A2258, 0x2A22A8, 3, 2, 0x10009000),
                      (0x2A3320, 0x2A333C, 0x2A3384, 2, 3, 0x10009000),
                      (0x2A33D0, 0x2A342C, 0x2A3458, 2, 4, 0x1000A000)],
}


def word(elf, pc):
    if elf[:6] != b"\x7fELF\x01\x01" or len(elf) < 52:
        raise ValueError("Programma PAL non riconosciuto")
    offset, = struct.unpack_from("<I", elf, 28)
    size, count = struct.unpack_from("<HH", elf, 42)
    if size < 32 or offset + size * count > len(elf):
        raise ValueError("Intestazione ELF non valida")
    for i in range(count):
        kind, start, base, _, length, _, flags, _ = struct.unpack_from("<8I", elf, offset + i*size)
        if kind == 1 and flags & 1 and base <= pc and pc + 4 <= base + length and start + length <= len(elf):
            return struct.unpack_from("<I", elf, start + pc - base)[0]
    raise ValueError(f"Istruzione assente a {pc:08X}")


def instrument(source, elf, mmio=None):
    code = source.read_text()
    if source.name == "unit_0068.cpp":
        entry = code.split("\nL_002A2200:\n")[-1].split("\nL_002A2430:\n")[0]
        if ("st64((c.r[29].w[0]), c.r[31].d[0]);" not in entry.split("L_002A2220:")[0]
                or "c.r[31].d[0] = ld64((c.r[29].w[0]));" not in entry.split("L_002A241C:")[-1]):
            raise ValueError("Salvataggio del ritorno PAL non riconosciuto")
        for pc in CALLS:
            if word(elf, pc) != (0x0C000000 | (0x2A2200 >> 2)):
                raise ValueError(f"Chiamata PAL diversa a {pc:08X}")
    for fn, block, pc, reg, value, address in SITES[source.name]:
        if mmio is not None and mmio.get(pc) != address:
            raise ValueError(f"Indirizzo DMA non confermato a {pc:08X}")
        if word(elf, pc) != (0xAC000000 | reg << 21 | value << 16):
            raise ValueError(f"Istruzione PAL diversa a {pc:08X}")
        if code.count(f"\nL_{fn:08X}:") != 1:
            raise ValueError(f"Entrata mancante a {fn:08X}")
        label = f"\nL_{block:08X}:\n"
        if code.count(label) != 1:
            raise ValueError(f"Blocco mancante a {block:08X}")
        start = code.index(label) + len(label)
        end = code.index("\nL_", start)
        dst, src = f"c.r[{reg}].w[0]", f"c.r[{value}].w[0]"
        store = f"    st32(({dst}), {src});"
        before = code[start:end]
        marker = f"c.r[{reg}].d[0] = c.r[{reg}].d[0] | {address & 65535}ull;"
        # A later polling loop may reload the same address for a read.
        if marker not in before or before.split(marker, 1)[1].count(store) != 1:
            raise ValueError(f"Scrittura DMA ambigua a {pc:08X}")
        pos = start + before.index(store, before.index(marker))
        hook = f"    nx_dma_submit(0x{pc:X}, {dst}, {src}, c.r[29].w[0]);"
        code = code[:pos] + hook + code[pos + len(store):]
    return "extern void nx_dma_submit(unsigned, unsigned, unsigned, unsigned);\n" + code


if __name__ == "__main__":
    import argparse
    import tomllib
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("analysis", type=Path)
    config = tomllib.loads(parser.parse_args().analysis.read_text())
    base = Path(__file__).resolve().parents[2]
    elf = (base / "sd/switch/FuoriTutti/SLES_520.47").read_bytes()
    mmio = {int(k,16): int(v,16) for k,v in config["mmio"].items()}
    for name in SITES:
        instrument(base / "ps2-native-recomp/generated/sims" / name, elf, mmio)
    print("Siti verificati", sum(map(len, SITES.values())), "su", len(mmio), "accessi MMIO")
