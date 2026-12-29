import tempfile
import unittest
import hashlib
from unittest.mock import patch
import mini_room
from pathlib import Path

from mini_room import check_live_gpu, check_live_scene, check_vu_arm, diagnostic_sample, dma_calls, dma_totals, verify_samples


class MiniRoomTest(unittest.TestCase):
    def test_graphics_totals_match_only_the_selected_time_window(self):
        windows = [dict(frame="18", intervals="8"), dict(frame="26", intervals="8")]
        log = self.game / "gpu.csv"
        header = "frame,accelerated,checked,small,skipped,live_ms,live_total_ms,fallback_ms,disabled,mismatches\n"
        a = "10,102,12,100,20,3.0,306,25,0,0\n"
        b = "26,106,13,105,23,3.5,371,27,0,0\n"
        log.write_text(header + a + b + "34,120,14,106,25,4,480,28,3,1\n")
        self.assertEqual(mini_room.gpu_window(log, windows, "stq"), (4, 1, 3, 65, 2))
        self.assertEqual(mini_room.gpu_window(log, windows, "scene"), (4, 1, 5, .5, 2))
        log.write_text(header + a + a.replace("10,", "26,", 1))
        self.assertEqual(mini_room.gpu_window(log, windows, "scene"), (0, 0, 0, 0, 0))
        for data in (b, a, a+a+b, b+a, a+b.replace("106,", "2,"),
                     a+b.replace("3.5,", "nan,"), a+b.replace(",0,0\n", ",3,0\n"),
                     a+b.replace(",0,0\n", ",0,1\n"), a+"26,1\n"):
            log.write_text(header + data)
            with self.subTest(data=data), self.assertRaises(RuntimeError):
                mini_room.gpu_window(log, windows, "scene")
        log.write_text("checked,accelerated\n12,103\n")
        with self.assertRaises(RuntimeError):
            mini_room.gpu_window(log, windows, "stq")

    def test_oled_budget_weights_by_intervals_and_samples(self):
        first = dict(intervals="17", samples="1", core_ms="100", display_ms="5",
                     seconds="1.870", raster_ms="130", other_ms="70")
        second = dict(intervals="34", samples="2", core_ms="160", display_ms="8",
                      seconds="5.882", raster_ms="140", other_ms="60")
        self.assertEqual(mini_room.interval_budget([first, second]), (48, 136.25, 3, 200, 7, 5, 152))
        empty = dict(first, intervals="2", seconds="0.220", raster_ms="", other_ms="", samples="0")
        self.assertEqual(mini_room.interval_budget([empty, first])[:4], (18, 1700 / 18, 1, 200))
        with self.assertRaises(RuntimeError):
            mini_room.interval_budget([empty])

    def test_oled_budget_rejects_bad_samples(self):
        row = dict(intervals="16", samples="1", core_ms="100", display_ms="5",
                   seconds="1.760", raster_ms="130", other_ms="70")
        for change in (dict(samples="0"), dict(samples="2"), dict(raster_ms="nan"),
                       dict(core_ms=""), dict(other_ms="inf"), dict(display_ms="-1"),
                       dict(raster_ms="1600")):
            with self.subTest(change=change), self.assertRaises(RuntimeError):
                mini_room.interval_budget([dict(row, **change)])
        # Two adjacent 16-interval windows cannot both skip the probe.
        empty = dict(row, samples="0", raster_ms="", other_ms="")
        with self.assertRaisesRegex(RuntimeError, "Cadenza"):
            mini_room.interval_budget([row, empty, empty])

    def test_oled_csv_rejects_gaps_duplicates_and_invalid_rates(self):
        path = self.game / "tempi.csv"
        header = "frame,intervals,seconds,vblank_s,copies\n"
        first = "24,24,5.000,4.80,13\n"
        second = "49,25,5.000,5.00,12\n"
        path.write_text(header + first + second)
        self.assertEqual(mini_room.measure_csv(path, windows=2), (2, 4.9, 2.5))
        self.assertEqual(mini_room.measure_csv(path, start=1), (1, 5, 2.4))
        for line in ("", first, second.replace("49,", "52,"), second.replace("5.00,", "50.00,"),
                     second.replace("5.000,", "nan,")):
            path.write_text(header + first + line)
            with self.assertRaises(RuntimeError):
                mini_room.measure_csv(path, windows=2)

    def test_snapshot_bounds_check_both_hashes_and_exact_length(self):
        source = self.game / "limiti.vram"
        image = bytes(4 << 20)
        digest = hashlib.sha256(image).hexdigest()
        with patch.dict(mini_room.BOUNDARIES, {"test": (digest[:16], digest[:16])}), \
                patch.dict(mini_room.SAMPLES, {"test": (range(1), digest)}):
            source.write_bytes(image)
            with self.assertRaises(RuntimeError):
                mini_room.verify_boundaries(self.game, "test")
            with source.open("ab") as out:
                out.write(image)
            mini_room.verify_boundaries(self.game, "test")
            with patch.dict(mini_room.SAMPLES, {"test": (range(1), "0"*64)}):
                with self.assertRaises(RuntimeError):
                    mini_room.verify_boundaries(self.game, "test")
            with source.open("ab") as out:
                out.write(b"0")
            with self.assertRaises(RuntimeError):
                mini_room.verify_boundaries(self.game, "test")
            with source.open("r+b") as out:
                out.write(b"1")
            with self.assertRaisesRegex(RuntimeError, "limite 0"):
                mini_room.verify_boundaries(self.game, "test")

    def test_scene_requires_compared_triangles_and_no_gpu_errors(self):
        report = self.game / "gpu-scene.csv"
        header = "checked,triangles,small,unsupported,disabled,mismatches,gpu_ms,cpu_ms\n"
        valid = "2,1024,41,0,0,0,12.0,13.0\n"
        with self.assertRaises(RuntimeError):
            check_live_scene(self.game)
        for data in ("", "0,0,2,0,0,0,0,0\n", valid.replace("1024", "1023"),
                     "1,512,0,0,0,1,0,0\n" + valid, "1,512,0,0,3,0,0,0\n" + valid):
            report.write_text(header + data)
            with self.assertRaises(RuntimeError):
                check_live_scene(self.game)
        report.write_text(header + valid)
        check_live_scene(self.game)

    def test_scene_requires_direct_writes_during_capture(self):
        report = self.game / "gpu-scene.csv"
        report.write_text("checked,triangles,small,unsupported,disabled,mismatches,accelerated\n"
                          "16,21000,0,0,0,0,20\n")
        boundaries = "".join(f"[scene-gpu] {1316+2*i} 16 {12+i} 0 0\n" for i in range(9))
        check_live_scene(self.game, boundaries, True)
        for bad in ("", boundaries.split("\n", 1)[1], boundaries.replace("16 20 ", "16 12 "),
                    boundaries.replace("16 20 0 0", "16 20 0 3")):
            with self.assertRaises(RuntimeError):
                check_live_scene(self.game, bad, True)

    def test_multi_frame_capture_rejects_oversized_file(self):
        with (self.game / "scena_01316.gs").open("wb") as stream:
            stream.truncate((40 << 20) + 1)
        with self.assertRaisesRegex(RuntimeError, "Dimensione"):
            verify_samples(self.game, "motion", "[scena] 1 operazioni, completa 1\n" * 8)

    def test_dma_calls_match_their_interval_and_keep_unknown_returns(self):
        rows = ("[dma-sites] 1331 1 2 0 0\n[dma-sites] 1332 0 0 0 0\n"
                f"[dma-call] 1331 {0x2a2520} 25 300\n[dma-call] 1331 16 0 7\n")
        self.assertEqual(dma_calls("body", rows), [(1331, "002A2518", 25, 300),
                                                  (1331, "RA_00000010", 0, 7)])
        for bad in (rows.replace("1331 16", "1332 16"), rows.replace("25 300", "-1 300"),
                    rows.replace("25 300", "25"), rows.rsplit("\n", 2)[0]):
            with self.assertRaises(RuntimeError):
                dma_calls("body", bad)

    def test_dma_counts_require_complete_ordered_intervals(self):
        rows = "[dma-sites] 1331 1 0 0 2\n[dma-sites] 1332 0 3 0 0\n"
        self.assertEqual(dma_totals("body", rows), (1, 3, 0, 2))
        for bad in ("", rows + rows, rows.replace("1331", "1332"),
                    rows.replace("3 0", "3"), rows.replace("3 0", "-1 0")):
            with self.assertRaises(RuntimeError):
                dma_totals("body", bad)

    def test_require_accelerated_vu_and_matching_packets(self):
        report = self.game / "vu-arm.csv"
        data = ("key,calls,checked,kicks,mismatches\n"
                "F408BCBF8FDC72D0,64,33,12,0\n"
                "F7F5A8D582C68659,48,32,1,0\n"
                "493CB7353C8E745C,40,32,4,0\n"
                "1714C49AC2602BB8,53,32,3,0\n"
                "CD6795C4DB50CF5D,37,32,0,0\n")
        report.write_text(data)
        check_vu_arm(self.game)
        for bad in (data.rsplit("\n", 2)[0], data + data.splitlines()[1],
                    data.replace("12,0", "12,1"), data.replace("12,0", "0,0"),
                    data.replace("48,32", "48,31"), data.replace("37,32", "32,32"),
                    data.replace("40,32,4,0", "40,32,4,1"), data.replace("53,32,3,0", "53,32,0,0")):
            report.write_text(bad)
            with self.assertRaises(RuntimeError):
                check_vu_arm(self.game)

    def test_require_real_gpu_writes(self):
        report = self.game / "gpu-stq.csv"
        header = "checked,accelerated,skipped,disabled,gpu_ms,cpu_ms,live_ms\n"
        for line in ("", "7,1,0,0,0,0,0", "8,0,0,0,0,0,0", "10,120,0,3,0,0,0"):
            report.write_text(header + line)
            with self.assertRaises(RuntimeError):
                check_live_gpu(self.game)
        report.write_text(header + "8,1,0,0,0,0,0")
        check_live_gpu(self.game)

    def test_stq_requires_all_pixels_and_all_frames(self):
        from stq_check import verify_report
        verify_report(["0,0,0", "1,0,0", "end,0"], 2)
        for rows in ([], ["0,0,0", "end,0"], ["0,0,0", "1,0,0"],
                     ["0,0,0", "0,0,0", "end,0"], ["0,0,0", "1,0,0", "end,1"],
                     ["0,1,0", "1,0,0", "end,0"], ["0,0,0", "1,0,1", "end,0"]):
            with self.assertRaises(RuntimeError):
                verify_report(rows, 2)

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.game = Path(temp.name)
        self.log = self.game / "switch.log"
        self.times = self.game / "profilo-mini.csv"
        self.log.write_text("".join(f"[isolate] {n} {n % 2}\n" for n in range(1317, 1333)))
        self.times.write_text("".join(f"{n},2,0,9\n" for n in range(1316, 1334)))

    def test_only_work_inside_window(self):
        counts, work = diagnostic_sample(self.game)
        self.assertEqual(len(counts), 16)
        self.assertEqual(work, 32)

    def test_duplicate_or_missing_frame(self):
        for path in (self.log, self.times):
            original = path.read_text()
            path.write_text(original.replace("1325", "1324"))
            with self.assertRaises(RuntimeError):
                diagnostic_sample(self.game)
            path.write_text(original)

    def test_bad_work(self):
        original = self.times.read_text()
        for value in ("nan", "inf", "0", "-1"):
            self.times.write_text(original.replace("1325,2", f"1325,{value}"))
            with self.assertRaises(RuntimeError):
                diagnostic_sample(self.game)

    def test_empty_workload(self):
        self.log.write_text(self.log.read_text().replace(" 1\n", " 0\n"))
        with self.assertRaises(RuntimeError):
            diagnostic_sample(self.game)

    def test_incomplete_or_wrong_memory(self):
        report = "[scena] 1 operazioni, completa 1\n"
        with self.assertRaisesRegex(RuntimeError, "incompleta"):
            verify_samples(self.game, "motion", report * 7)
        sample = self.game / "scena.gs"
        sample.write_bytes(b"short")
        with self.assertRaisesRegex(RuntimeError, "Dimensione"):
            verify_samples(self.game, "body", report)
        with sample.open("wb") as stream:
            stream.truncate((8 << 20) + 1)
        with self.assertRaisesRegex(RuntimeError, "Memoria video diversa"):
            verify_samples(self.game, "body", report)
