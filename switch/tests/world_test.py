import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

from build import check_isolated
from world import HERE, TRIANGLE, pack


class WorldTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.checker = Path(tmp.name)/"check"
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20",
                        HERE/"tests/world_check.cpp", "-o", cls.checker], check=True)

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.source = Path(tmp.name)/"tri.bin"
        self.output = Path(tmp.name)/"world.bin"
        data = bytes([32, 64, 128, 255])
        key = 2166136261
        for b in data:
            key = (key ^ b) * 16777619 & 0xffffffff
        self.texture = Path(tmp.name)/f"tex-{key:08x}-1x1-70.rgba"
        self.texture.write_bytes(data)
        def tri(t, depth, stamp=1):
            return TRIANGLE.pack(0,0,0,0,0, 1,0,0,1,0, 0,1,0,0,1,
                                 1,2,3,t,4,0,0,0,0,0,depth,stamp << 16)
        self.data = tri(key, 1) + tri(0, 1) + tri(key, 0) + tri(key, 1)
        self.source.write_bytes(self.data)

    def check(self, data, expected):
        self.output.write_bytes(data)
        result = subprocess.run([self.checker, self.output], capture_output=True, text=True)
        self.assertEqual(result.returncode, expected)
        return result.stdout.strip()

    def test_roundtrip(self):
        blob = pack(self.source)
        self.assertEqual(self.check(blob, 0), "4 2 2 3")
        self.assertEqual(struct.unpack_from("<9I", blob, len(blob)-36), (0,6,1, 6,3,0, 9,3,1))
        self.assertEqual(struct.unpack_from("<II", blob, 36+20), (1,1))
        self.assertEqual(struct.unpack_from("<II", blob, 36+3*28+20), (1,0))
        for bad in (blob[:-1], blob+b"!", b"", blob[4:]):
            self.check(bad, 1)
        for pos in (4, 36+24, 36+12*28+16, len(blob)-12):
            bad = bytearray(blob)
            struct.pack_into("<I", bad, pos, 0xffffffff)
            self.check(bad, 1)

    def test_alpha_and_blend(self):
        row = list(TRIANGLE.unpack_from(self.data))
        for eq, fix in ((0, 0), (137, 0), (177, 0), (201, 72), (209, 80)):
            row[20:22] = 0x40b, eq | (fix << 9)
            self.source.write_bytes(TRIANGLE.pack(*row))
            blob = pack(self.source)
            self.assertEqual(self.check(blob, 0), "1 2 2 1")
            mode = struct.unpack_from("<I", blob, 36 + 3*28 + 16 + 12)[0]
            self.assertEqual(mode, 4 | (64 << 8) | ((1 << 24) | (fix << 16) if eq == 209 else 0))
            flags = struct.unpack_from("<I", blob, len(blob)-4)[0]
            self.assertEqual(flags, 1 | (eq << 1) | (fix << 10 if eq == 201 else 0))
        for alpha, blend in ((1, 0), (0x140b, 0), (0, 3), (0, 201 | (129 << 9))):
            row[20:22] = alpha, blend
            self.source.write_bytes(TRIANGLE.pack(*row))
            with self.assertRaises(ValueError):
                pack(self.source)

    def test_texture(self):
        self.texture.write_bytes(bytes(4))
        with self.assertRaises(ValueError):
            pack(self.source)
        self.texture.unlink()
        with self.assertRaises(ValueError):
            pack(self.source)

    def test_bad_source(self):
        for bad in (b"", self.data[:-1], self.data[:-4]+struct.pack("<I", 2 << 16),
                    struct.pack("<f", float("nan"))+self.data[4:]):
            self.source.write_bytes(bad)
            with self.assertRaises(ValueError):
                pack(self.source)

    def test_comparison_stays_out_of_the_game_folder(self):
        good = (b"sdmc:/switch/FuoriTutti\0Dettagli in /switch/FuoriTutti/switch.log.\0"
                b"sdmc:/switch/ProvaMondo/live.txt\0/prova.ps2\0")
        check_isolated(good)
        for bad in (good + b"sdmc:/switch/FuoriTutti/tempi.csv\0", good + b"/sims-switch.ps2\0",
                    good.replace(b"live.txt", b"altro"), good.replace(b"/prova.ps2", b"")):
            with self.assertRaises(RuntimeError):
                check_isolated(bad)
