"""Headless .bbcfbot validation and v9.0.1 BotNet inference (component test).

Requires numpy, and MSVC x86 tools for inference. No game files are changed.
Upstream format/runtime: HaiKamDesu/BBCF-Improvement-Mod, pinned v9.0.1 commit below.
"""
from __future__ import annotations

import argparse
import collections
import configparser
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import time
import urllib.request
import zlib

import numpy as np


UPSTREAM = "87439d1f3c7418bec0d3144990fe8acded3347e1"
PALETTE_SLOTS = 100
FOREIGN, AUGMENT = 2, 3
ROOT = Path(__file__).resolve().parents[1]
PACKAGE = struct.Struct("<8sIQiI")
SEGMENT = struct.Struct("<IHBBIIbBBB32s")
WIDTHS = ((1, 88), (2, 49), (3, 84), (5, 96), (6, 10), (7, 80), (8, 96))
MAX_RAW = 128 * 1024 * 1024  # per recording, not the whole corpus
CHARS = ("Ragna Jin Noel Rachel Taokaka Tager Litchi Arakune Bang Carl Hakumen Nu "
         "Tsubaki Hazama Mu Makoto Valkenhayn Platinum Relius Izayoi Amane Bullet "
         "Azrael Kagura Kokonoe Terumi Celica Lambda Hibiki Nine Naoto Izanami "
         "Susanoo Es Mai Jubei").split()
SIDE = np.dtype([("x", "<i4"), ("y", "<i4"), ("action", "<u4"),
                 ("atime", "<i2"), ("hitstun", "<i2"), ("blockstun", "<i2"),
                 ("hitstop", "<i2"), ("hp", "<i4"), ("heat", "<i4"),
                 ("barrier", "<i4"), ("od", "<i4"), ("odtime", "<i2"),
                 ("facing", "u1"), ("flags", "u1")])
FRAME = np.dtype([("round", "<u2"), ("frame", "<u2"), ("sin", "<u2"),
                  ("oin", "<u2"), ("s", SIDE), ("o", SIDE)])
assert FRAME.itemsize == 88 and SEGMENT.size == 52


def require(condition, message):
    if not condition:
        raise ValueError(message)


def fnv64(data):
    # This is the PACKAGE's required checksum, not a cryptographic hash.
    value = 1469598103934665603  # upstream's seed (intentionally not standard FNV)
    for byte in data:
        value = ((value ^ byte) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return value


def read_package(data):
    data = memoryview(data)
    require(len(data) >= PACKAGE.size + 8, "truncated package header")
    magic, version, steam, character, count = PACKAGE.unpack_from(data)
    require(magic == b"BBCFBOT\x01" and version == 1, "unsupported package magic/version")
    require(steam > 0 and 0 <= character < 36 and 1 <= count <= 32, "invalid package identity/count")
    entries, offset = {}, PACKAGE.size
    for _ in range(count):
        require(offset < len(data) - 8, "truncated entry header")
        length = data[offset]
        offset += 1
        require(0 < length < 64 and offset + length + 8 <= len(data) - 8, "invalid entry name length")
        name = bytes(data[offset:offset + length]).decode("ascii")
        offset += length
        require(re.fullmatch(r"[A-Za-z0-9_.-]+", name) and name not in (".", ".."), "unsafe entry name")
        require(name not in entries, f"duplicate entry: {name}")
        size, = struct.unpack_from("<Q", data, offset)
        offset += 8
        require(size <= 1 << 31 and offset + size <= len(data) - 8, f"truncated/oversized {name}")
        entries[name] = data[offset:offset + size]
        offset += size
    require(offset + 8 == len(data), "trailing data or missing package checksum")
    stored, = struct.unpack_from("<Q", data, offset)
    require(stored == fnv64(data[:offset]), "package checksum mismatch")
    for name in ("bot.ini", "frames.bin", "replays.txt", "actions.txt", "model.bin"):
        require(name in entries and len(entries[name]) > 0, f"missing trained-bot file: {name}")
    return steam, character, entries


def model_info(data):
    require(len(data) >= 24, "truncated neural model header")
    magic, version, actions, hidden, numeric, vocab = struct.unpack_from("<6I", data)
    require(magic == 0x4E4E4242 and 1 <= version <= 6, "unsupported neural model")
    require(1 < actions < 4096 and 0 < hidden <= 1024 and 0 < numeric < 512 and
            vocab == actions - 1, "invalid neural model dimensions/vocabulary")
    mech, objects, combo, victim, plan = version >= 3, version >= 4, version == 5, version >= 6, version >= 2
    slots = 8 if victim else 4
    extras = (42 if mech else 0) + (18 * slots if objects else 0) + (6 if combo else 0) + (42 if victim else 0)
    require(1 <= numeric - extras <= 34, "unsupported neural feature layout")
    ins = 120 + (64 if objects else 0) + numeric
    p = 16 if plan else 0
    floats = ((84 if mech else 0) + (44 if victim else 0) + actions * 112 + 72 +
              hidden * ins + hidden + 12 * hidden * hidden + 12 * hidden +
              (actions * (hidden + 17) if plan else 0) + 9 * (hidden + p) + 9 +
              16 * (hidden + p + 9) + 16)
    offset = 24 + vocab * 4
    require(len(data) == offset + floats * 4, "truncated/trailing neural weights")
    weights = np.frombuffer(data[offset:], dtype="<f4")
    require(np.isfinite(weights).all(), "non-finite neural weights")
    hashes = np.frombuffer(data[24:offset], dtype="<u4")
    require(len(np.unique(hashes)) == vocab, "duplicate neural vocabulary hashes")
    return dict(version=version, actions=actions, hidden=hidden, numeric=numeric,
                weights=floats, finite_weights=True)


def route_info(data):
    require(len(data) >= 16, "truncated route model")
    magic, version, features, hidden = struct.unpack_from("<4I", data)
    require(magic == 0x43534B50 and version == 2 and features in (85, 93) and
            0 < hidden <= 512, "invalid route model header")
    floats = 2 * features + hidden * features + hidden + hidden + 1
    if version == 2:
        floats += hidden * hidden + hidden
    require(len(data) == 16 + floats * 4, "truncated/trailing route weights")
    require(np.isfinite(np.frombuffer(data[16:], dtype="<f4")).all(), "non-finite route weights")
    return dict(version=version, features=features, hidden=hidden, finite_weights=True)


def segments(data):
    offset = 0
    while offset < len(data):
        require(offset + SEGMENT.size <= len(data), "truncated recording header")
        h = SEGMENT.unpack_from(data, offset)
        magic, ver, side, opp, n, size, winner, colour, from_file, own, filename = h
        require(magic == 0x53494142 and 1 <= ver <= 8, "unsupported recording magic/version")
        require(side in (0, 1) and 0 <= opp < 36 and winner in (-1, 0, 1) and
                colour <= PALETTE_SLOTS and own <= 36 and filename[31] <= AUGMENT, "invalid recording metadata")
        width = sum(w for v, w in WIDTHS if ver >= v)
        require(0 < n and n * width <= MAX_RAW and size > 0, "oversized/empty recording")
        start, end = offset + SEGMENT.size, offset + SEGMENT.size + size
        require(end <= len(data), "truncated compressed recording")
        name = filename[:31].split(b"\0", 1)[0].decode("ascii")
        yield dict(version=ver, side=side, opponent=opp, frames=n, bytes=size,
                   winner=winner, mark=filename[31], character_plus_one=own, filename=name,
                   colour=colour - 1 if from_file == 1 and colour else None), data[start:end]
        offset = end


def decode_segment(h, packed):
    widths = [w for v, w in WIDTHS if h["version"] >= v]
    n = h["frames"]
    expected = n * sum(widths)
    decoder = zlib.decompressobj()
    raw = decoder.decompress(packed, expected + 1)
    require(decoder.eof and not decoder.unused_data and not decoder.unconsumed_tail and
            len(raw) == expected, "invalid recording deflate stream/decoded size")
    arrays, offset = [], 0
    for width in widths:
        a = np.frombuffer(raw, dtype=np.uint8, count=n * width, offset=offset)
        if h["version"] >= 4:
            a = np.cumsum(a.reshape(width, n), axis=1, dtype=np.uint8).T.copy()
        else:
            a = a.reshape(n, width).copy()
        arrays.append(a)
        offset += n * width
    return arrays


def clocks(fr, side):
    actions = fr[side]["action"]
    new = np.r_[True, (actions[1:] != actions[:-1]) | (fr["round"][1:] != fr["round"][:-1])]
    start = np.maximum.accumulate(np.where(new, np.arange(len(fr)), 0))
    return np.minimum(np.arange(len(fr)) - start, 30000)


def probe_rows(fr, arrays, version, length):
    """Three deterministic contiguous windows; reset at windows, gaps and round boundaries."""
    n = len(fr)
    present = {v: a for (v, _), a in zip((x for x in WIDTHS if version >= x[0]), arrays)}
    self_time, opp_time = clocks(fr, "s"), clocks(fr, "o")
    for start in sorted({0, max(0, (n - length) // 2), max(0, n - length)}):
        for j in range(start, min(start + length, n)):
            reset = (j == start or fr["round"][j] != fr["round"][j - 1] or
                     int(fr["frame"][j]) != int(fr["frame"][j - 1]) + 1)
            yield (struct.pack("<Iii", int(reset), int(self_time[j]), int(opp_time[j])) +
                   b"".join(present[v][j].tobytes() if v in present else bytes(w) for v, w in WIDTHS))


def bundled_scorecard(data):
    """Report provenance explicitly: these numbers are NOT measured by this tool."""
    out = {"source": "package scorecard.txt; not rerun", "categories": {}}
    for line in bytes(data).decode("utf-8").splitlines():
        fields = line.split("\t")
        if fields[0] == "overall" and len(fields) >= 2:
            out["overall"] = float(fields[1])
        elif fields[0] == "category" and len(fields) >= 4:
            out["categories"][fields[1]] = float(fields[3])
        elif fields[0] == "meta" and len(fields) >= 3:
            out[fields[1]] = fields[2]
    return out


def replay_metadata(entries, name):
    """Read v9.0.1 replay caches. They may also contain rows for removed replays."""
    result = {}
    for line_no, line in enumerate(bytes(entries.get(name, b"")).decode("utf-8-sig").splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        fields = line.split()
        error = f"invalid {name} row {line_no}"
        require(len(fields) == 2 and re.fullmatch(r"-?[0-9]+", fields[1]), error)
        key, value = fields[0], int(fields[1])
        if name == "dates.tsv":
            if value == 0:  # older caches kept unknown dates
                continue
            require(2015 <= value // 10000 < 2100 and 1 <= value // 100 % 100 <= 12 and
                    1 <= value % 100 <= 31, error)
        else:
            require(re.fullmatch(r"[^/]+/[12]", key) and -1 <= value < PALETTE_SLOTS, error)
            if value == -1:
                continue
        require(key not in result or result[key] == value, f"conflicting {name} row {line_no}")
        result[key] = value
    return result


def package_health(entries, headers):
    """Static coverage only. The game may load a subset and recover metadata locally."""
    dates = replay_metadata(entries, "dates.tsv")
    colours = replay_metadata(entries, "colours.tsv")
    opponents, slots = collections.Counter(), collections.Counter()
    dated = from_cache = from_header = 0
    newest = 0
    for h, _ in headers:
        if h["mark"] == AUGMENT:
            continue
        opponents[CHARS[h["opponent"]]] += 1
        name = h["filename"]
        if name in dates:
            dated += 1
            newest = max(newest, dates[name])
        if h["mark"] == FOREIGN:
            continue
        key = f'{name}/{h["side"] + 1}'
        if key in colours:
            from_cache += 1
            slots[colours[key] + 1] += 1
        elif h["colour"] is not None:
            from_header += 1
            slots[h["colour"] + 1] += 1

    total = sum(opponents.values())
    expected = ["mech.bin", "stepedges.tsv"]
    if total >= 100:
        expected += ["routescore.bin"] + [f"routescore_{i}.bin" for i in range(1, 5)]
    missing = [name for name in expected if not entries.get(name)]
    warnings = []
    if missing:
        warnings.append("Missing or empty runtime files: " + ", ".join(missing))
    if not dated or dated * 100 < total * 90:
        warnings.append(f"Dates known for {dated}/{total} replays. Re-export from v9.0.1 with the original replay files.")
    if "colours.tsv" not in entries:
        warnings.append("No colours.tsv; only replay-sourced header colours are trusted.")
    return dict(replays=total, dates_known=dated, newest_date=newest or None,
                colours_from_tsv=from_cache, colours_from_headers=from_header,
                colour_slots=dict(slots), missing_runtime_files=missing,
                matchups_under_20={char: opponents[char] for char in CHARS if opponents[char] < 20},
                warnings=warnings)


def audit(entries, steam, character, wire, sample_segments, sample_frames):
    ini = configparser.ConfigParser(interpolation=None)
    ini.read_string(bytes(entries["bot.ini"]).decode("utf-8-sig"))
    bot = ini["Bot"]
    require(bot.getint("SteamId") == steam and bot.getint("Character") == character,
            "bot.ini identity disagrees with package")
    headers = list(segments(entries["frames.bin"]))
    require(headers, "no recordings")
    files = bytes(entries["replays.txt"]).decode("utf-8-sig").splitlines()
    files = [f.strip() for f in files if f.strip()]
    require(len(files) == len(headers) == bot.getint("Replays"), "replay/segment/INI counts disagree")
    require(len(set(files)) == len(files), "duplicate replay filenames")
    health = package_health(entries, headers)
    selected = set(np.linspace(0, len(headers) - 1, min(sample_segments, len(headers)), dtype=int).tolist())
    versions, opponents, marks = collections.Counter(), collections.Counter(), collections.Counter()
    auxiliary = collections.Counter()
    frames, rounds, gaps, probes = 0, 0, 0, 0
    examples = []
    wire.write(b"GBPROBE1" + struct.pack("<I", 0))
    for i, (h, packed) in enumerate(headers):
        require(h["filename"] == files[i], f"replay/segment identity mismatch at {i}")
        require(h["character_plus_one"] in (0, character + 1), f"wrong recorded character at {i}")
        arrays = decode_segment(h, packed)
        fr = arrays[0].view(FRAME).reshape(-1)
        require(((fr["round"] >= 1) & (fr["round"] <= 6)).all(), f"invalid round at {i}")
        for key in ("sin", "oin"):
            # Recorder stores the full u16 battle word (e.g. 0x105). BotNet consumes
            # only its low byte; the auxiliary high bits are NOT corrupt directions.
            require(((fr[key] & 15) <= 9).all(), f"invalid recorded direction at {i}")
            auxiliary[key] += int((fr[key] > 255).sum())
        for key in ("s", "o"):
            require((fr[key]["facing"] <= 1).all(), f"invalid facing at {i}")
        rd = fr["round"].astype(np.int32)
        tick = fr["frame"].astype(np.int32)
        require((np.diff(rd) >= 0).all() and ((np.diff(rd) > 0) | (np.diff(tick) > 0)).all(),
                f"recording time moves backwards/duplicates at {i}")
        gaps += int(((np.diff(rd) == 0) & (np.diff(tick) != 1)).sum())
        rounds += len(np.unique(rd))
        versions[h["version"]] += 1
        opponents[CHARS[h["opponent"]]] += 1
        marks[h["mark"]] += 1
        frames += len(fr)
        if i in selected:
            before = probes
            for row in probe_rows(fr, arrays, h["version"], sample_frames):
                wire.write(row)
                probes += 1
            examples.append(dict(segment=i, replay=h["filename"], opponent=CHARS[h["opponent"]],
                                 recording_frames=len(fr), probe_frames=probes - before))
    require(frames == bot.getint("Frames"), "decoded frame count disagrees with bot.ini")
    wire.seek(8)
    wire.write(struct.pack("<I", probes))
    wire.flush()
    return dict(name=bot["Name"], character=CHARS[character], steam_id=str(steam),
                replays=len(headers), decoded_frames=frames, rounds=rounds, timeline_gaps=gaps,
                recording_versions=dict(versions), opponent_replays=dict(opponents), marks=dict(marks),
                auxiliary_input_frames=dict(auxiliary), package_health=health,
                probe_frames=probes, sampled_segments=examples, all_recordings_decoded=True)


def build_probe(cache, vcvars):
    require(os.name == "nt", "native inference currently needs Windows/MSVC; use --audit-only elsewhere")
    cache.mkdir(parents=True, exist_ok=True)
    sources = []
    for name in ("BotNet.cpp", "BotNet.h", "BotData.h", "LICENSE"):
        target = cache / name
        if not target.exists():
            relative = name if name == "LICENSE" else "src/Game/ReplayAi/" + name
            url = f"https://raw.githubusercontent.com/HaiKamDesu/BBCF-Improvement-Mod/{UPSTREAM}/{relative}"
            with urllib.request.urlopen(url, timeout=45) as response:
                data = response.read(1024 * 1024 + 1)
            require(len(data) <= 1024 * 1024, "oversized upstream source")
            target.write_bytes(data)
        sources.append(target)
    exe = cache / "ghostbot_net_probe.exe"
    adapter = Path(__file__).with_name("ghostbot_net_probe.cpp")
    if exe.exists() and exe.stat().st_mtime >= max(p.stat().st_mtime for p in sources + [adapter]):
        return exe
    require(vcvars.is_file(), f"MSVC vcvarsall.bat not found: {vcvars}; pass --vcvars")
    build = cache / "build-probe.cmd"
    build.write_text(f'@echo off\ncall "{vcvars}" x86 || exit /b 1\n'
                     f'cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /DUNICODE /D_UNICODE '
                     f'/I"{cache}" "{adapter}" "{cache / "BotNet.cpp"}" '
                     f'/Fe"{exe}" /link psapi.lib\nexit /b %errorlevel%\n', encoding="utf-8")
    result = subprocess.run(["cmd.exe", "/d", "/c", str(build)], cwd=cache, capture_output=True, text=True, timeout=120)
    require(result.returncode == 0, "native probe build failed:\n" + result.stdout + result.stderr)
    return exe


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bot", type=Path)
    parser.add_argument("--out", type=Path, default=ROOT / "work/ghostbot-headless/report.json")
    parser.add_argument("--audit-only", action="store_true", help="skip native inference; never reported as full PASS")
    parser.add_argument("--sample-segments", type=int, default=12)
    parser.add_argument("--window-frames", type=int, default=256)
    parser.add_argument("--seed", type=int, default=12345)
    parser.add_argument("--cache", type=Path, default=ROOT / "work/ghostbot-headless",
                        help="parent directory for commit-specific source and executable caches")
    parser.add_argument("--vcvars", type=Path, default=Path("C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Auxiliary/Build/vcvarsall.bat"))
    args = parser.parse_args(argv)
    require(1 <= args.sample_segments <= 100 and 1 <= args.window_frames <= 4096 and
            1 <= args.seed <= 0xFFFFFFFF, "invalid probe budget/seed")
    started = time.perf_counter()
    report = dict(status="FAIL", scope="headless package/recording audit + v9.0.1 BotNet component",
                  full_ghost_runtime=False, head_to_head_matches=0, upstream_commit=UPSTREAM,
                  input=str(args.bot.resolve()), limitations=[
                      "No game simulation, collision, case search/following or closed-loop opponent.",
                      "Recorded states may be training data; no held-out accuracy or win-rate claim.",
                      "Neural state resets at each sampled window/round/gap; inputs are teacher-forced.",
                      "Timing covers BotNet only, not the full Ghost Bot; no BBCF_CPU strength comparison."])
    args.out.parent.mkdir(parents=True, exist_ok=True)
    try:
        steam, character, entries = read_package(args.bot.read_bytes())
        report["package"] = dict(checksum_verified=True, bytes=args.bot.stat().st_size,
                                 entries={k: len(v) for k, v in entries.items()})
        report["model"] = model_info(entries["model.bin"])
        report["route_models"] = {k: route_info(v) for k, v in entries.items() if re.fullmatch(r"routescore(?:_[1-7])?\.bin", k)}
        if "scorecard.txt" in entries:
            report["bundled_scorecard_not_remeasured"] = bundled_scorecard(entries["scorecard.txt"])
        with tempfile.TemporaryDirectory(prefix="probe-", dir=args.out.parent) as temp:
            temp = Path(temp)
            with (temp / "probe.bin").open("w+b") as wire:
                report["recordings"] = audit(entries, steam, character, wire, args.sample_segments, args.window_frames)
            if not args.audit_only:
                exe = build_probe(args.cache.resolve() / f"runtime-{UPSTREAM}", args.vcvars.resolve())
                (temp / "model.bin").write_bytes(entries["model.bin"])
                run = subprocess.run([str(exe), str(temp), str(temp / "probe.bin"), str(args.seed)],
                                     capture_output=True, text=True, timeout=180)
                require(run.returncode == 0, "native probe failed: " + run.stdout + run.stderr)
                native = json.loads(run.stdout)
                require(native["frames"] == report["recordings"]["probe_frames"] and
                        native["finite_state"] and native["valid_inputs"] and native["deterministic"],
                        "native probe assertions failed")
                report["native_neural_probe"] = native
            report["status"] = "AUDIT_ONLY" if args.audit_only else "PASS"
    except Exception as error:
        report["error"] = str(error)
    report["elapsed_seconds"] = round(time.perf_counter() - started, 3)
    args.out.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"status": report["status"], "report": str(args.out),
                      "warnings": report.get("recordings", {}).get("package_health", {}).get("warnings", []),
                      "elapsed_seconds": report["elapsed_seconds"], "error": report.get("error")}, ensure_ascii=False))
    return 0 if report["status"] in ("PASS", "AUDIT_ONLY") else 1


if __name__ == "__main__":
    sys.exit(main())
