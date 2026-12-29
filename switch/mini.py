"""Use Apple Clang and LLD with the private, extracted Switch SDK on this Mac."""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from headers import LAYER

KIT = Path(__file__).resolve().parents[2] / "Da conservare" / "kit-switch"
SDK = KIT / "sdk"
BIN = KIT / "bin"
NX = SDK / "libnx"
TARGET = SDK / "devkitA64/aarch64-none-elf"
VERSION = "15.2.0"
CRT = SDK / "devkitA64/lib/gcc/aarch64-none-elf" / VERSION / "pic"
LIB = TARGET / "lib/pic"
LIBS = [NX / "lib/libnx.a", LIB / "libstdc++.a", LIB / "libm.a", LIB / "libc.a",
        LIB / "libsysbase.a", LIB / "libpthread.a", CRT / "libgcc.a"]
INCLUDES = [TARGET / "include/c++" / VERSION, TARGET / "include/c++" / VERSION / "aarch64-none-elf",
            TARGET / "include", NX / "include"]


def compiler():
    if (SDK / ".verified-layer").read_text().strip() != LAYER:
        raise RuntimeError("SDK diverso da quello verificato")
    for path in [*INCLUDES, *LIBS, NX / "switch.ld", BIN / "zig", BIN / "elf2nro", BIN / "nacptool",
                 *(CRT / f"{name}.o" for name in ("crti", "crtbegin", "crtend", "crtn"))]:
        if not path.exists():
            raise RuntimeError(f"Manca {path}")
    exe = shutil.which("clang++")
    if not exe:
        raise RuntimeError("Manca clang++")
    # Clang does not implement devkitA64 GCC's -mtp=soft. Use libgcc's
    # emulated TLS for our C++ thread_local variables instead of TPIDR_EL0.
    flags = ["--target=aarch64-none-elf", "-march=armv8-a+crc+crypto", "-mtune=cortex-a57",
             "-fPIE", "-femulated-tls", "-nostdinc++"]
    for path in INCLUDES:
        flags.extend(["-isystem", str(path)])
    return Path(exe), flags


def link(objects, elf, run):
    # LLD requires an explicit PT_TLS for the thread locals inside libnx.
    # Keep the three LOAD segments and all original libnx symbols unchanged.
    script = (NX / "switch.ld").read_text()
    script = script.replace("PT_DYNAMIC;", "PT_DYNAMIC;\n    tls PT_TLS;")
    script, matches = re.subn(r"(\.(?:tdata|tbss) :\s*\{[^}]+\} :data)", r"\1 :tls", script)
    if matches != 2 or script.count("PT_TLS") != 1:
        raise RuntimeError("Schema del linker libnx inatteso")
    # LLD would otherwise materialize the entire zero-filled BSS before
    # .main.tls. libnx clears this area and initializes TLS at startup.
    script, matches = re.subn(r"(\.main\.tls ALIGN\(MAX\(ALIGNOF\(\.tdata\),ALIGNOF\(\.tbss\)\)\)) :",
                              r"\1 (NOLOAD) :", script)
    if matches != 1:
        raise RuntimeError("Sezione principale TLS di libnx inattesa")
    ld = elf.with_suffix(".ld")
    ld.write_text(script)
    run([BIN / "zig", "ld.lld", "-m", "aarch64elf", "-T", ld, "-pie", "--no-dynamic-linker",
         "--gc-sections", "-z", "text", "-z", "now", "-z", "max-page-size=4096", "--build-id=sha1",
         "--eh-frame-hdr", "-u", "main", CRT / "crti.o", CRT / "crtbegin.o", *objects,
         "--start-group", *LIBS, "--end-group", CRT / "crtend.o", CRT / "crtn.o", "-o", elf])


def overlay():
    exe, flags = compiler()
    root = KIT.parents[1] / "assistente-switch/overlay"
    out = KIT.parent / "Assistente-Switch-Prova.ovl"
    def run(cmd):
        subprocess.run(cmd, check=True)
    with tempfile.TemporaryDirectory(dir=KIT.parent) as temp:
        work = Path(temp)
        obj, elf = work / "overlay.o", work / "overlay.elf"
        nacp, ovl = work / "overlay.nacp", work / "overlay.ovl"
        run([exe, *flags, "-D__SWITCH__", "-std=gnu++20", "-Os", "-fno-exceptions",
             "-ffunction-sections", "-fdata-sections", "-isystem", root / "libs/libtesla/include",
             "-c", root / "src/main.cpp", "-o", obj])
        link([obj], elf, run)
        run([BIN / "nacptool", "--create", "Assistente Switch Prova", "Matteo Zampieri", "0.1.1", nacp])
        run([BIN / "elf2nro", elf, ovl, f"--nacp={nacp}"])
        run(["python3", "-BI", root / "tools/check_lny2.py", ovl])
        ovl.replace(out)
    print(out)


if __name__ == "__main__":
    overlay()
