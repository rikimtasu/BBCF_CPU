"""Synthetic fixtures only: the private exported bot is never a repo test dependency."""
import io
from contextlib import redirect_stdout
import json
from pathlib import Path
import struct
import tempfile
import unittest
import zlib

import numpy as np

import ghostbot_headless as G


def package(entries, character=4):
    data = G.PACKAGE.pack(b"BBCFBOT\x01", 1, 123, character, len(entries))
    for name, value in entries:
        name = name.encode("ascii")
        data += bytes([len(name)]) + name + struct.pack("<Q", len(value)) + value
    return data + struct.pack("<Q", G.fnv64(data))


def entries():
    return [(name, b"fixture") for name in ("bot.ini", "frames.bin", "actions.txt", "replays.txt", "model.bin")]


def encoded(version, arrays):
    if version < 4:
        return zlib.compress(b"".join(a.tobytes() for a in arrays))
    out = []
    for a in arrays:
        previous = np.vstack([np.zeros((1, a.shape[1]), dtype=np.uint8), a[:-1]])
        out.append((a - previous).T.tobytes())
    return zlib.compress(b"".join(out))


def model(version=6):
    # Independent tiny model: 2 actions (one vocabulary hash + unknown), hidden size 1.
    numeric = {1: 34, 2: 34, 3: 76, 4: 148, 5: 154, 6: 262}[version]
    embed = 2 * (48 + 48 + 16) + 9 * 8
    ins = 120 + (64 if version >= 4 else 0) + numeric
    scales = (84 if version >= 3 else 0) + (44 if version >= 6 else 0)
    plan = 16 if version >= 2 else 0
    count = scales + embed + ins + 1 + 24 + (36 if plan else 0) + 9 * (1 + plan) + 9 + 16 * (10 + plan) + 16
    return struct.pack("<7I", 0x4E4E4242, version, 2, 1, numeric, 1, 7) + bytes(count * 4)


class PackageTests(unittest.TestCase):
    def test_identity_and_checksum(self):
        steam, char, files = G.read_package(package(entries()))
        self.assertEqual((steam, char), (123, 4))
        self.assertEqual(bytes(files["frames.bin"]), b"fixture")
        self.assertEqual(G.fnv64(b"abc"), 16242233503745875709)

    def test_corruption_truncation_trailing_data(self):
        data = package(entries())
        for bad in (data[:-1], data + b"extra", data[:-8] + bytes(8), data[:24]):
            with self.subTest(length=len(bad)), self.assertRaises(ValueError):
                G.read_package(bad)

    def test_duplicate_and_unsafe_names(self):
        for name in ("../file", "..", "/file", "C:evil", "folder\\file", "bot.ini"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                G.read_package(package(entries() + [(name, b"x")]))

    def test_missing_model_and_bad_character(self):
        for data in (package(entries()[:-1]), package(entries(), character=36)):
            with self.assertRaises(ValueError):
                G.read_package(data)


class RecordingTests(unittest.TestCase):
    def test_v901_colour_limits_and_provenance(self):
        def recording(slot, source):
            header = G.SEGMENT.pack(0x53494142, 1, 0, 0, 1, 1, 0, slot, source, 5, b"test.dat")
            return next(G.segments(header + b"x"))[0]

        for slot in (24, 48, 100):
            self.assertEqual(recording(slot, 1)["colour"], slot - 1)
        self.assertIsNone(recording(0, 1)["colour"])
        self.assertIsNone(recording(1, 0)["colour"])
        with self.assertRaises(ValueError):
            recording(101, 1)

    def test_v901_metadata_coverage(self):
        def row(i):
            return dict(filename=f"{i}.dat", side=i % 2, colour=47, opponent=1, mark=0), b""

        headers = [row(i) for i in range(20)]
        files = {"dates.tsv": b"".join(f"{i}.dat\t20261201\r\n".encode() for i in range(18)) +
                              b"18.dat 0\nremoved.dat 20261225\n",
                 "colours.tsv": b"0.dat/1 0\n1.dat/1 23\n1.dat/2 99\n2.dat/2 45\n",
                 "mech.bin": b"x", "stepedges.tsv": b"x"}
        health = G.package_health(files, headers)
        self.assertEqual(health["dates_known"], 18)
        self.assertEqual(health["newest_date"], 20261201)
        self.assertEqual(health["colour_slots"], {1: 1, 100: 1, 48: 18})
        self.assertEqual(health["warnings"], [])
        self.assertNotIn("Jin", health["matchups_under_20"])
        self.assertEqual(health["matchups_under_20"]["Ragna"], 0)
        headers[0][0]["mark"] = G.FOREIGN
        headers[1][0]["mark"] = G.AUGMENT
        health = G.package_health(files, headers)
        self.assertEqual(health["colour_slots"], {48: 18})
        self.assertEqual(health["matchups_under_20"]["Jin"], 19)
        self.assertTrue(health["warnings"])

    def test_v901_malformed_metadata(self):
        for name, data in (("dates.tsv", b"a.dat 20261320"), ("dates.tsv", b"a.dat missing"),
                           ("colours.tsv", b"a.dat/0 1"), ("colours.tsv", b"a.dat/1 100"),
                           ("colours.tsv", b"a.dat/1 1\na.dat/1 2")):
            with self.subTest(data=data), self.assertRaises(ValueError):
                G.replay_metadata({name: data}, name)

    def test_all_eight_versions_decode_exactly(self):
        rng = np.random.default_rng(765)
        totals = (88, 137, 221, 221, 317, 327, 407, 503)
        for version in range(1, 9):
            arrays = [rng.integers(0, 256, (7, w), dtype=np.uint8) for v, w in G.WIDTHS if version >= v]
            self.assertEqual(sum(a.shape[1] for a in arrays), totals[version - 1])
            decoded = G.decode_segment(dict(version=version, frames=7), encoded(version, arrays))
            for before, after in zip(arrays, decoded):
                np.testing.assert_array_equal(before, after)

    def test_deflate_bounds_and_complete_stream(self):
        h = dict(version=1, frames=1)
        for packed in (zlib.compress(bytes(87)), zlib.compress(bytes(89)),
                       zlib.compress(bytes(88)) + b"extra", zlib.compress(bytes(88))[:-1]):
            with self.assertRaises(ValueError):
                G.decode_segment(h, packed)

    def test_recording_header_and_partial_tail(self):
        packed = zlib.compress(bytes(88))
        header = G.SEGMENT.pack(0x53494142, 1, 0, 0, 1, len(packed), 0, 1, 0, 5, b"test.dat")
        rows = list(G.segments(header + packed))
        self.assertEqual(rows[0][0]["filename"], "test.dat")
        for bad in (header[:-1], header + packed[:-1], header + packed + b"x"):
            with self.assertRaises(ValueError):
                list(G.segments(bad))

    def test_clocks_reset_on_action_and_round(self):
        f = np.zeros(5, dtype=G.FRAME)
        f["round"] = [1, 1, 1, 2, 2]
        f["s"]["action"] = [2, 2, 3, 3, 3]
        np.testing.assert_array_equal(G.clocks(f, "s"), [0, 1, 0, 0, 1])

    def test_probe_wire_padding_and_round_resets(self):
        f = np.zeros(4, dtype=G.FRAME)
        f["round"] = [1, 1, 2, 2]
        f["frame"] = [8, 9, 0, 1]
        a = np.frombuffer(f.tobytes(), dtype=np.uint8).reshape(4, 88)
        rows = list(G.probe_rows(f, [a], 1, 4))
        self.assertEqual(len(rows), 4)
        self.assertEqual([struct.unpack_from("<I", r)[0] for r in rows], [1, 0, 1, 0])
        self.assertEqual(len(rows[0]), 515)
        self.assertEqual(rows[0][12:100], f[:1].tobytes())
        self.assertEqual(rows[0][100:], bytes(415))

    def test_audit_counts_and_identity(self):
        f = np.zeros(3, dtype=G.FRAME)
        f["round"] = 1
        f["frame"] = [1, 2, 3]
        f["sin"] = f["oin"] = 5
        f["sin"][1] = 0x105  # native recorder preserves auxiliary game-input bits
        packed = zlib.compress(f.tobytes())
        header = G.SEGMENT.pack(0x53494142, 1, 0, 0, 3, len(packed), 0, 1, 0, 5, b"test.dat")
        files = {"bot.ini": b"[Bot]\nName=test\nSteamId=123\nCharacter=4\nReplays=1\nFrames=3\n",
                 "frames.bin": header + packed, "replays.txt": b"test.dat\n"}
        wire = io.BytesIO()
        report = G.audit(files, 123, 4, wire, 1, 3)
        self.assertEqual(report["package_health"]["dates_known"], 0)
        self.assertTrue(report["package_health"]["warnings"])
        files.update({"dates.tsv": b"test.dat\t20261225\n", "colours.tsv": b"test.dat/1\t99\n"})
        current = G.audit(files, 123, 4, io.BytesIO(), 1, 3)
        self.assertEqual(current["package_health"]["colour_slots"], {100: 1})
        self.assertEqual(current["package_health"]["dates_known"], 1)
        self.assertEqual(report["decoded_frames"], 3)
        self.assertEqual(report["auxiliary_input_frames"]["sin"], 1)
        self.assertEqual(struct.unpack_from("<I", wire.getvalue(), 8)[0], 3)
        files["replays.txt"] = b"other.dat\n"
        with self.assertRaisesRegex(ValueError, "identity mismatch"):
            G.audit(files, 123, 4, io.BytesIO(), 1, 3)


class ModelTests(unittest.TestCase):
    def test_all_six_neural_versions(self):
        for version in range(1, 7):
            self.assertEqual(G.model_info(model(version))["version"], version)

    def test_truncated_trailing_nonfinite_weights(self):
        good = model()
        for bad in (good[:-1], good + bytes(4), good[:-4] + struct.pack("<f", float("nan"))):
            with self.assertRaises(ValueError):
                G.model_info(bad)

    def test_route_model_shapes(self):
        for features in (85, 93):
            floats = 2 * features + 2 * features + 2 + 4 + 2 + 2 + 1
            data = struct.pack("<4I", 0x43534B50, 2, features, 2) + bytes(floats * 4)
            self.assertTrue(G.route_info(data)["finite_weights"])
            with self.assertRaises(ValueError):
                G.route_info(data + b"extra")

    def test_imported_scores_are_not_test_results(self):
        report = G.bundled_scorecard(b"scorecard\t1\noverall\t86.9\ncategory\tdefence\tDefence\t77.6\n")
        self.assertEqual(report["overall"], 86.9)
        self.assertIn("not rerun", report["source"])

    def test_failed_cli_writes_failure_report(self):
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "report.json"
            missing = Path(d) / "absent.bbcfbot"
            with redirect_stdout(io.StringIO()):
                self.assertEqual(G.main([str(missing), "--audit-only", "--out", str(out)]), 1)
            report = json.loads(out.read_text(encoding="utf-8"))
            self.assertEqual(report["status"], "FAIL")
            self.assertEqual(report["head_to_head_matches"], 0)
            self.assertNotIn("native_neural_probe", report)


if __name__ == "__main__":
    unittest.main()
