import csv
import runpy
import struct
import tempfile
import unittest
from pathlib import Path

tool = runpy.run_path(str(Path(__file__).resolve().parents[1] / "tools/ps5/reference_roster.py"))


class ReferenceRosterTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.trace = Path(directory.name) / "events.tsv"
        frames = self.trace.parent / "frames"
        frames.mkdir()
        for i in range(2):
            header = struct.pack("<2sIHHI", b"BM", 58, 0, 0, 54)
            info = struct.pack("<IiiHHIIiiII", 40, 1, 1, 1, 24, 0, 4, 0, 0, 0, 0)
            (frames / f"frame_{i:03}.bmp").write_bytes(header + info + bytes(4))
        self.key = "AB12"
        self.registry = {self.key: "fighter", "CD34": "other"}
        self.rows = [(1,"startup","","","0"), (1,"request",self.key.ljust(64,"0"),"","0"),
                     (1,"bound",self.key,"fighter","1"), (1,"init-complete",self.key,"fighter","1"),
                     (1,"frame-capture","","","0"), (1,"sampled-A","","","0"), (1,"frame-capture","","","1")]

    def read(self, rows, cutoff=7):
        with self.trace.open("w", newline="") as stream:
            writer = csv.writer(stream, delimiter="\t")
            writer.writerow("sequence thread event build_id module base".split())
            for i, row in enumerate(rows, 1):
                writer.writerow([i, *row])
        return tool["read_run"](self.trace, self.registry, cutoff)

    def test_includes_later_menu_requests(self):
        later = [(2,"request","CD34".ljust(64,"0"),"","0"), (2,"bound","CD34","other","2"),
                 (2,"init-complete","CD34","other","2")]
        self.assertEqual(self.read(self.rows + later), {"fighter", "other"})

    def test_failure_after_menu_is_rejected(self):
        with self.assertRaises(ValueError):
            self.read(self.rows + [(2,"harvest-fallback","","","0")])

    def test_concurrent_premature_use_is_rejected(self):
        with self.assertRaises(ValueError):
            self.read(self.rows[:3] + [(2,"reuse",self.key,"fighter","1")] + self.rows[3:], 8)

    def test_requires_actual_frame_after_one_input(self):
        for cutoff in (5, 6, 8):
            with self.subTest(cutoff=cutoff), self.assertRaises(ValueError):
                self.read(self.rows, cutoff)
        (self.trace.parent / "frames/frame_001.bmp").write_bytes(b"BM")
        with self.assertRaises(ValueError):
            self.read(self.rows)

    def test_observed_startup_stops_at_input_and_validates_raw_ids(self):
        self.read(self.rows)
        raw = self.key.ljust(64, "0")
        self.assertEqual(tool["observed_startup"](self.trace, {raw: "fighter"}), {"fighter"})
        with self.assertRaises(ValueError):
            tool["observed_startup"](self.trace, {})

    def test_first_play_notice_requires_prior_observed_frame(self):
        more = self.rows + [(1,"sampled-A","","","0"), (1,"frame-capture","","","1")]
        with self.assertRaises(ValueError):
            self.read(more, 9)
        (self.trace.parent / "first-play-ack.txt").write_text("7")
        (self.trace.parent / "screen-text.log").write_text("frame_001.bmp\tMilestones Started playing")
        self.assertEqual(self.read(more, 9), {"fighter"})
        with self.assertRaises(ValueError):
            self.read(more, 7)

    def test_reload_reuses_initialized_module(self):
        later = [(1,"unload-request","","","1"), (1,"request",self.key.ljust(64,"0"),"","0"),
                 (1,"reuse",self.key,"fighter","1")]
        self.assertEqual(self.read(self.rows + later), {"fighter"})
