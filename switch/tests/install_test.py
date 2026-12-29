import contextlib
import hashlib
import io
import struct
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import install


class Card:
    def __init__(self):
        self.files = {"sims-switch.ps2": b"save"}
        self.inside = False
        self.writes = []
        self.corrupt = False

    def cwd(self, name):
        if name not in ("/sdmc:/switch", "FuoriTutti"):
            raise ValueError(name)
        self.inside = name == "FuoriTutti"

    def nlst(self):
        return list(self.files) if self.inside else ["FuoriTutti"]

    def retrbinary(self, command, callback, blocksize):
        data = self.files[command.removeprefix("RETR ")]
        for i in range(0, len(data), 3):
            callback(data[i:i+3])

    def storbinary(self, command, src, blocksize, callback, rest):
        name = command.removeprefix("STOR ")
        self.writes.append((name, rest))
        data = src.read()
        callback(data)
        self.files[name] = self.files.get(name, b"")[:rest or 0] + data
        if self.corrupt:
            self.files[name] += b"!"

    def rename(self, old, new):
        if new in self.files:
            raise FileExistsError(new)
        self.files[new] = self.files.pop(old)


class FakeAssistant:
    def __init__(self):
        self.files = {}
        self.writes = []
        self.correct_card = True
        self.corrupt = False

    def call(self, operation, path=None, expected=None):
        if operation == "sleep_get":
            return {"handheld_sleep_plan": 5, "console_sleep_plan": 5}
        if operation == "list_directory":
            names = (["FuoriTutti"] if self.files else []) if path == "/switch" else self.files
            return {"entries": [{"name": n} for n in names]}
        if operation == "hash_file":
            if "/.overlays/" in path:
                return {"matched": self.correct_card}
            data = self.files[Path(path).name]
            sha = hashlib.sha256(data).hexdigest()
            return {"matched": sha == expected, "hash": sha, "size": len(data)}
        raise ValueError(operation)

    def put(self, path, remote):
        if remote != "/switch/FuoriTutti/" + path.name or path.name in self.files:
            raise ValueError(remote)
        self.files[path.name] = path.read_bytes() + (b"!" if self.corrupt else b"")
        self.writes.append(path.name)


class UpdateAssistant(FakeAssistant):
    def call(self, operation, path=None, expected=None):
        if operation == "list_directory":
            return {"entries": [{"name": n, "type": "file", "size": size} for n, size in
                    zip(install.PAL, (79, 3135696, 2140110848)) if n in self.files]}
        return super().call(operation, path, expected)

    def put(self, path, remote):
        if remote != "/switch/FuoriTutti/FuoriTutti.nro":
            raise ValueError(remote)
        self.files[install.NRO] = path.read_bytes() + (b"!" if self.corrupt else b"")
        self.writes.append(remote)


class InstallTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=Path(__file__).parent)
        self.addCleanup(tmp.cleanup)
        self.files = []
        for name in ("sims.iso", install.NRO):
            path = Path(tmp.name) / name
            path.write_bytes(b"pack-" + name.encode())
            self.files.append((path, install.digest(path)))
        self.part = "sims.iso." + self.files[0][1][:16] + ".part"
        self.card = Card()

    def send(self):
        with contextlib.redirect_stdout(io.StringIO()):
            install.send(self.card, self.files)

    def test_title_before_and_after_home_shortcut(self):
        nro = self.files[1][0]
        size = 3 * 4096
        data = bytearray(size + 56 + 0x4000)
        struct.pack_into("<I", data, 4, 128)
        data[16:20] = b"NRO0"
        struct.pack_into("<I", data, 24, size)
        for i in range(3):
            struct.pack_into("<II", data, 32 + 8*i, 4096*i, 4096)
        data[128:132] = b"MOD0"
        struct.pack_into("<4sI", data, 128+52, b"LNY2", 1)
        data[size:size+4] = b"ASET"
        struct.pack_into("<QQ", data, size+24, 56, 0x4000)
        for title in (b"Fuori Tutti", b"The Sims Fuori Tutti", b"The Sims Fuori Tutti Extra"):
            struct.pack_into("64s", data, size+56, title)
            nro.write_bytes(data)
            if title.endswith(b" Extra"):
                with self.assertRaisesRegex(RuntimeError, "Metadati"):
                    install.check_nro(nro)
            else:
                install.check_nro(nro)
                for marker in (b"prova-mini.txt", b"profilo-mini.csv", b"/ProvaMondo/live.txt"):
                    modified = data.copy()
                    modified[4096:4096 + len(marker)] = marker
                    nro.write_bytes(modified)
                    with self.assertRaisesRegex(RuntimeError, "versione di prova"):
                        install.check_nro(nro)

    def test_resume_then_verify_without_rewriting(self):
        self.card.files[self.part] = b"pack-"
        self.send()
        self.assertEqual(self.card.writes[0], (self.part, 5))
        self.assertTrue(self.card.writes[-1][0].startswith(install.NRO + "."))
        self.assertEqual(self.card.files["sims-switch.ps2"], b"save")
        self.send()
        self.assertEqual(len(self.card.writes), 2)

    def test_different_files_preserved(self):
        for name in (self.part, install.NRO):
            self.card = Card()
            self.card.files[name] = b"other"
            with self.assertRaises(RuntimeError):
                self.send()
            self.assertEqual(self.card.files[name], b"other")
            self.assertEqual(self.card.writes, [])

    def test_corruption_blocks_launch(self):
        self.card.corrupt = True
        with self.assertRaises(RuntimeError):
            self.send()
        self.assertNotIn("sims.iso", self.card.files)
        self.assertNotIn(install.NRO, self.card.files)

    def assistant(self, device):
        with patch.object(install, "digest", return_value="known-overlay"), contextlib.redirect_stdout(io.StringIO()):
            install.send_assistant(device, self.files)

    def test_assistant_integrity_and_repeat(self):
        device = FakeAssistant()
        self.assistant(device)
        device.files["sims-switch.ps2"] = b"save"
        self.assistant(device)
        self.assertEqual(device.writes, ["sims.iso", install.NRO])
        self.assertEqual(device.files["sims-switch.ps2"], b"save")

    def test_assistant_guards(self):
        device = FakeAssistant()
        device.correct_card = False
        with self.assertRaises(RuntimeError):
            self.assistant(device)
        self.assertFalse(device.writes)
        device.correct_card = True
        device.files[install.NRO] = b"existing"
        with self.assertRaises(RuntimeError):
            self.assistant(device)
        self.assertFalse(device.writes)
        device.files.clear()
        device.corrupt = True
        with self.assertRaises(RuntimeError):
            self.assistant(device)
        self.assertEqual(device.writes, ["sims.iso"])

    def test_program_only(self):
        device = UpdateAssistant()
        device.files = dict.fromkeys(install.PAL, b"untouched")
        device.files["sims-switch.ps2"] = b"save"
        device.files[install.NRO] = b"previous"
        new = self.files[-1][0]
        old = new.with_name("old.nro")
        old.write_bytes(b"previous")
        backups = old.parent / "backup"
        with patch.object(install, "check_assistant"), contextlib.redirect_stdout(io.StringIO()):
            for _ in range(2):
                install.update_program(device, new, old, backups)
        self.assertEqual(len(device.writes), 1)
        self.assertEqual(next(backups.iterdir()).read_bytes(), old.read_bytes())
        self.assertEqual(device.files["sims-switch.ps2"], b"save")
        self.assertEqual(device.files[install.NRO], new.read_bytes())
        for name in install.PAL:
            self.assertEqual(device.files[name], b"untouched")

    def test_update_refuses_unknown_and_detects_corruption(self):
        device = UpdateAssistant()
        device.files[install.NRO] = b"unknown"
        new = self.files[-1][0]
        old = new.with_name("old.nro")
        old.write_bytes(b"previous")
        def update():
            with patch.object(install, "check_assistant"), self.assertRaises(RuntimeError):
                install.update_program(device, new, old, old.parent / "backup")
        update()
        device.files.update(dict.fromkeys(install.PAL, b"untouched"))
        update()
        self.assertFalse(device.writes)
        device.files[install.NRO] = old.read_bytes()
        device.corrupt = True
        update()
        self.assertEqual(len(device.writes), 1)
