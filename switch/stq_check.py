"""Run the real STQ compute module on private captures in a disposable emulator."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

import mini
from compile_gpu import compile_compute
from mini_room import HERE, RYU, TOOLS


def check_reference(scene, files, exe):
    # One-based draws in the frozen, digest-checked GS recordings only.
    # The replay reader rejects any intervening transfer or state change.
    runs = {
        "still": [(21691, 437)] * 8,
        "motion": [(23042, 384), (23037, 383), (23032, 383), (23031, 377),
                   (23033, 375), (23031, 372), (22843, 370), (22245, 370)],
    }[scene]
    if len(files) != len(runs):
        raise ValueError("Serie STQ incompleta")
    check([(path, str(first), str(count)) for path, (first, count) in zip(files, runs)], exe)


def build(work, *, scene=False):
    compile_compute(HERE / "tests", "stq", work, scene=scene)
    def run(cmd):
        subprocess.run(cmd, check=True, cwd=work)
    compiler, flags = mini.compiler()
    if scene:
        flags = [*flags, "-DSCENE_TILES"]
    obj, elf = work / "stq.o", work / "stq.elf"
    run([compiler, *flags, "-D__SWITCH__", "-std=gnu++20", "-O2", "-ffunction-sections",
         "-fdata-sections", "-I", work, "-c", HERE / "tests/stq_probe.cpp", "-o", obj])
    mini.link([obj, mini.KIT / "gpu/libnx/lib/libdeko3d.a"], elf, run)
    run([mini.BIN / "nacptool", "--create", "STQ locale", "Matteo", "0.1.0", "stq.nacp"])
    run([mini.BIN / "elf2nro", elf, "stq.nro", "--nacp=stq.nacp"])


def verify_report(rows, count):
    if not 1 <= count <= 16 or rows != [f"{i},0,0" for i in range(count)] + ["end,0"]:
        raise RuntimeError("Il confronto STQ in emulazione non è riuscito")


def check(frames, exe=None, *, scene=False):
    # One scene fixture is bounded by an 8 MiB atlas, 8192 records, tile
    # lists and two surfaces. Retain the reserve throughout the emulator run.
    def room(remaining):
        extra=(64+16*remaining)<<20 if scene else 1<<30
        if shutil.disk_usage(TOOLS).free < (30<<30)+extra:
            raise RuntimeError("Spazio insufficiente per preservare la riserva di 30 GiB")
    if not 1 <= len(frames) <= 16:
        raise ValueError("Servono da 1 a 16 campioni")
    room(len(frames))
    with tempfile.TemporaryDirectory(prefix="STQ-", dir=TOOLS) as temp:
        work = Path(temp)
        build(work, scene=scene)
        dest = work / "sdcard/stq"
        dest.mkdir(parents=True)
        if exe is None:
            exe = work / "replay"
            target = "replay-pages-bin" if scene else "replay-bin"
            subprocess.run(["make", "-s", target, f"REPLAY_BIN={exe}"], cwd=HERE, check=True)
        for i, frame in enumerate(frames):
            if scene:
                room(len(frames)-i)
                args = ["--scene", frame]
            else:
                path, first, count = frame
                args = ["--stq", first, count, path]
            subprocess.run([exe, *args, dest / f"{i}.bin"], check=True)
        cmd = ["sandbox-exec", "-p", '(version 1)(allow default)(deny network-outbound (remote ip "*:*"))',
               RYU, "--no-gui", "--root-data-dir", work, "--disable-main-input-config",
               "--disable-docked-mode", "--audio-volume", "0", work / "stq.nro"]
        report = dest / "report.csv"
        with (work / "stq.log").open("w") as log:
            proc = subprocess.Popen(cmd, cwd=work, stdout=log, stderr=subprocess.STDOUT)
            try:
                end = time.monotonic() + 60
                while time.monotonic() < end and proc.poll() is None:
                    if scene:
                        room(0)
                    if report.exists() and "end," in report.read_text():
                        break
                    time.sleep(.2)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(5)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait()
        rows = report.read_text().splitlines() if report.exists() else []
        print("Ryujinx, indice e differenze colore e profondità", *rows, sep="\n")
        if not rows or not rows[-1].startswith("end,"):
            print((work / "stq.log").read_text(errors="replace")[-1400:])
        verify_report(rows, len(frames))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--frame", nargs=3, action="append", required=True, metavar=("FILE", "FIRST", "COUNT"))
    check(parser.parse_args().frame)
