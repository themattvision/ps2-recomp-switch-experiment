"""Verify the local PAL package, then optionally send it over the LAN."""
import argparse
import ftplib
import hashlib
import http.client
import ipaddress
import json
import os
from pathlib import Path
import struct
import sys
import time
from urllib.parse import urlencode, urlsplit


HERE = Path(__file__).resolve().parent
FILES = HERE.parents[1] / "sd/switch/FuoriTutti"
NRO = "FuoriTutti.nro"
BLOCK = 256 * 1024
PAL = {
    "patches.txt": "355a7719fba2092ee24538591dfb59489aea186b4f736877a5106b46a28c70ff",
    "SLES_520.47": "422a8fe362ca93c0d0a22b24ea43ef3698f5bcd3c81a984fe33ec3a20d000be6",
    "sims.iso": "9f0485e93f3da8dfc723ba2a7f099511363e1c7fa99d005dc521125687a3612d",
}


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def check_nro(path):
    data = path.read_bytes()
    require(len(data) >= 0x80 and data[16:20] == b"NRO0", "Intestazione NRO errata")
    mod, = struct.unpack_from("<I", data, 4)
    size, = struct.unpack_from("<I", data, 24)
    require(0x80 <= mod and mod + 60 <= size <= len(data) - 56, "Dimensioni NRO errate")
    require(data[mod:mod+4] == b"MOD0" and data[mod+52:mod+56] == b"LNY2"
            and struct.unpack_from("<I", data, mod + 56)[0] >= 1, "Modulo libnx non valido")
    end = 0
    for i in range(3):
        offset, length = struct.unpack_from("<II", data, 32 + 8*i)
        require(offset == end and length > 0 and not (offset | length) % 4096,
                "Segmenti NRO incoerenti")
        end = offset + length
    require(end == size and data[size:size+8] == b"ASET\0\0\0\0", "Sezione ASET assente")
    nacp, length = struct.unpack_from("<QQ", data, size + 24)
    require(nacp >= 56 and length == 0x4000 and size+nacp+length <= len(data)
            and data.startswith((b"Fuori Tutti\0", b"The Sims Fuori Tutti\0"), size+nacp),
            "Metadati del gioco errati")
    # The test NRO has the same title and can be renamed. Refuse it before
    # opening any connection, even if the diagnostic profile is absent.
    require(b"prova-mini.txt" not in data and b"profilo-mini.csv" not in data
            and b"/ProvaMondo/live.txt" not in data,
            "La versione di prova del mini non si installa sulla Switch")


def digest(path):
    with path.open("rb") as stream:
        h = hashlib.sha256()
        for data in iter(lambda: stream.read(BLOCK), b""):
            h.update(data)
        return h.hexdigest()


def check_sd(ftp, name, expected):
    h = hashlib.sha256()
    ftp.retrbinary("RETR " + name, h.update, blocksize=BLOCK)
    require(h.hexdigest() == expected, "Copia diversa sulla SD, file preservato " + name)


def entries(ftp):
    return {name.rsplit("/", 1)[-1].casefold() for name in ftp.nlst()}


def resume_offset(ftp, staging, path):
    # A previous interrupted transfer is reusable only after a byte comparison.
    offset = 0
    with path.open("rb") as source:
        def compare(block):
            nonlocal offset
            require(source.read(len(block)) == block, "Parte diversa sulla SD, copia interrotta")
            offset += len(block)
        ftp.retrbinary("RETR " + staging, compare, blocksize=BLOCK)
    return offset


def send(ftp, files):
    ftp.cwd("/sdmc:/switch")
    new_folder = "fuoritutti" not in entries(ftp)
    if new_folder:
        ftp.mkd("FuoriTutti")
    ftp.cwd("FuoriTutti")
    existing = set() if new_folder else entries(ftp)
    # Never overwrite saves, old builds, or any file with different contents.
    for path, sha in files:
        if path.name.casefold() in existing:
            check_sd(ftp, path.name, sha)
    for path, sha in files:
        if path.name.casefold() in existing:
            continue
        staging = path.name + "." + sha[:16] + ".part"
        offset = resume_offset(ftp, staging, path) if staging.casefold() in existing else 0
        if offset < path.stat().st_size:
            print("Invio", path.name, flush=True)
            started = time.monotonic()
            sent = 0
            def progress(block):
                nonlocal sent
                sent += len(block)
                if sent % (64 * 1024**2) == 0:
                    print(f"{sent/1024**2:.0f} MiB, {sent/1024**2/(time.monotonic()-started):.2f} MiB/s", flush=True)
            with path.open("rb") as src:
                src.seek(offset)
                ftp.storbinary("STOR " + staging, src, blocksize=BLOCK, callback=progress,
                               rest=offset or None)
        print("Rilettura", path.name, flush=True)
        if offset < path.stat().st_size:
            check_sd(ftp, staging, sha)
        require(path.name.casefold() not in entries(ftp), "Destinazione cambiata durante la copia")
        ftp.rename(staging, path.name)
    require({path.name.casefold() for path, _ in files} <= entries(ftp), "Pacchetto incompleto")
    print("Copia verificata sulla scheda SD")


class Assistant:
    """Keep the SD card and credentials on the local, paired Switch connection."""
    def __init__(self):
        private = Path.home() / "ProgettiApp/switch-assistant/.local"
        marker = private / "quarantine.json"
        require(not (marker.exists() or marker.is_symlink()), "Collegamento sospeso")
        require(not any(k.startswith("SWTOOL_") for k in os.environ),
                "Per l'invio usare il profilo locale senza variabili SWTOOL")
        sys.path.insert(0, str(private / "mini/scripts"))
        import swtool
        base, self.key = swtool.load_config()
        self.host = urlsplit(base).hostname
        self.client = swtool.open_session(base, self.key, 300)

    def call(self, name, **args):
        result = self.client.rpc("tools/call", {"name": name, "arguments": args})
        require(not result.get("isError"), "Operazione fallita sulla Switch, " + name)
        return json.loads(result["content"][0]["text"])

    def put(self, path, remote):
        # The raw API streams the file. The ordinary switchctl put-file command
        # reads its full input into RAM and is limited to 128 MiB.
        conn = http.client.HTTPConnection(self.host, 4150, timeout=120)
        size = path.stat().st_size
        try:
            with path.open("rb") as src:
                conn.putrequest("PUT", "/files?" + urlencode({"path": remote}), skip_accept_encoding=True)
                conn.putheader("Authorization", "Bearer " + self.key)
                conn.putheader("Content-Type", "application/octet-stream")
                conn.putheader("Content-Length", str(size))
                conn.putheader("Connection", "close")
                conn.endheaders()
                sent = 0
                while block := src.read(BLOCK):
                    conn.send(block)
                    sent += len(block)
                    if sent % (64 * 1024**2) == 0:
                        print(f"{path.name} {sent/size:.1%}", flush=True)
            reply = conn.getresponse()
            require(reply.status == 201 and json.loads(reply.read(1024))["written"] == size,
                    "Invio incerto, controllare la scheda prima di riprovare")
        finally:
            conn.close()


def check_assistant(device):
    overlay = "Assistente-Switch-Prova.ovl"
    identity = digest(HERE.parents[1] / "Da conservare" / overlay)
    require(device.call("hash_file", path="/switch/.overlays/" + overlay, expected=identity).get("matched"),
            "Scheda non riconosciuta")
    plans = device.call("sleep_get")
    require(plans["handheld_sleep_plan"] == plans["console_sleep_plan"] == 5,
            "Verificare lo standby prima della copia")


def update_program(device, nro, previous, backups):
    """Only for an already verified installation, after closing the game."""
    dest = "/switch/FuoriTutti"
    remote = dest + "/" + NRO
    check_assistant(device)
    entries = device.call("list_directory", path=dest)["entries"]
    sizes = {e["name"]: e["size"] for e in entries if e.get("type") == "file"}
    require(all(sizes.get(name) == size for name, size in zip(PAL, (79, 3135696, 2140110848))),
            "Dati PAL mancanti o dimensioni diverse, eseguire il controllo completo")
    new = digest(nro)
    old = digest(previous)
    before = device.call("hash_file", path=remote, expected=old)
    if before["hash"] == new and before["size"] == nro.stat().st_size:
        print("Programma già aggiornato")
        return
    require(before.get("matched") and before["hash"] == old and before["size"] == previous.stat().st_size,
            "Versione sulla Switch diversa dalla copia nota, nessuna sostituzione")
    backups.mkdir(parents=True, exist_ok=True)
    backup = backups / ("FuoriTutti-" + old + ".nro")
    if not backup.exists():
        with backup.open("xb") as out:
            out.write(previous.read_bytes())
    require(not backup.is_symlink() and digest(backup) == old, "Copia di sicurezza non verificata")
    device.put(nro, remote)
    after = device.call("hash_file", path=remote, expected=new)
    require(after.get("matched") and after["hash"] == new and after["size"] == nro.stat().st_size,
            "Aggiornamento incerto, controllare la scheda prima di riprovare")
    print("Aggiornato e verificato soltanto il programma")


def send_assistant(device, files):
    dest = "/switch/FuoriTutti"
    def listing(path):
        entries = device.call("list_directory", path=path)["entries"]
        return {entry["name"].casefold() for entry in entries}

    def verify(path, expected):
        answer = device.call("hash_file", path=dest + "/" + path.name, expected=expected)
        require(answer.get("matched") and answer["hash"] == expected
                and answer["size"] == path.stat().st_size, "File diverso sulla scheda, " + path.name)
        print("Verificato sulla SD", path.name, flush=True)

    check_assistant(device)
    present = "fuoritutti" in listing("/switch")
    old = listing(dest) if present else set()
    for path, sha in files:
        if path.name.casefold() in old:
            verify(path, sha)
    for path, sha in files:
        if path.name.casefold() in old:
            continue
        require(path.name.casefold() not in listing(dest) if present else "fuoritutti" not in listing("/switch"),
                "Destinazione cambiata durante la copia")
        device.put(path, dest + "/" + path.name)
        present = True
        verify(path, sha)
    require({path.name.casefold() for path, _ in files} <= listing(dest), "Pacchetto incompleto")
    print("Copia verificata tramite Assistente Switch")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--send", type=ipaddress.IPv4Address, help="IP di Sphaira per FTP")
    mode.add_argument("--assistant", action="store_true", help="Usa il mini abbinato ad Assistente Switch")
    mode.add_argument("--update-program", action="store_true", help="A gioco chiuso, aggiorna solo il programma già installato")
    args = parser.parse_args()
    nro = HERE / "build" / NRO
    check_nro(nro)
    if args.update_program:
        previous = FILES / NRO
        check_nro(previous)
        require(not previous.is_symlink() and not nro.is_symlink(), "Percorso programma non valido")
        backups = HERE.parents[2] / "switch-assistant-boot/Da conservare"
        update_program(Assistant(), nro, previous, backups)
        # Also recover the local reference after a lost response to a successful PUT.
        if digest(previous) != digest(nro):
            staged = previous.with_suffix(".nro.next")
            with staged.open("xb") as out:
                out.write(nro.read_bytes())
            require(digest(staged) == digest(nro), "Errore nella copia locale")
            staged.replace(previous)
        return
    # The executable goes last so an incomplete installation cannot be launched.
    paths = [FILES / name for name in PAL] + [nro]
    sizes = [79, 3135696, 2140110848, nro.stat().st_size]
    for path, size in zip(paths, sizes):
        require(path.resolve() == path and path.is_file() and path.stat().st_size == size,
                "File locale non valido " + path.name)
    files = [(path, digest(path)) for path in paths]
    for path, sha in files[:-1]:
        require(sha == PAL[path.name], "Impronta PAL diversa " + path.name)
    print("Pacchetto locale verificato", sum(sizes), "byte", flush=True)
    if args.assistant:
        send_assistant(Assistant(), files)
    elif args.send:
        require(any(args.send in ipaddress.ip_network(net) for net in
                    ("192.168.0.0/16", "10.0.0.0/8", "172.16.0.0/12")), "Serve un indirizzo LAN")
        with ftplib.FTP(timeout=45) as ftp:
            ftp.connect(str(args.send), 5000)
            ftp.login()
            # Verify the known overlay before releasing any game data to a LAN peer.
            check_sd(ftp, "/sdmc:/switch/.overlays/Assistente-Switch-Prova.ovl",
                     digest(HERE.parents[1] / "Da conservare/Assistente-Switch-Prova.ovl"))
            send(ftp, files)


if __name__ == "__main__":
    main()
