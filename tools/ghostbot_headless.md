# Headless Ghost Bot tests

This runs without BBCF, Steam, a window, audio, or input injection. It does **not**
simulate fights or replace the Improvement Mod's full Ghost Bot runtime.

From the repository root on Windows (Python + numpy and VS 2022 x86 C++ tools):

```powershell
python tools/ghostbot_headless.py "path\to\bot.bbcfbot" --out work/ghostbot-headless/report.json
python -m unittest discover -s tools -p test_ghostbot_headless.py
```

The default test:

1. Checks the export's own checksum, bounds, identity, entry names and duplicates.
2. Decodes **every** recording, checking versions 1–8, deflate lengths, column-delta
   reconstruction, replay identity/counts, frame totals, inputs, facing and timeline order.
3. Checks all neural weights and included route-model weights for dimensions, exact size
   and finite values. Route models are structurally checked, **not executed**.
4. Fetches the unmodified `BotNet.cpp`, `BotNet.h`, `BotData.h` and GPLv3 license from
   upstream [v9.0.1](https://github.com/HaiKamDesu/BBCF-Improvement-Mod/releases/tag/v9.0.1) commit `87439d1f3c7418bec0d3144990fe8acded3347e1` into `work/`.
   It builds `ghostbot_net_probe.cpp` with those sources as an x86 console program.
   The build and downloaded sources are reused on later runs; no Python ML framework is needed.
5. Runs that actual neural component on first/middle/last contiguous windows from 12
   evenly spaced recordings, including the first and last. Action clocks are reconstructed
   from action changes, not the recording's usually-zero action timer. All object slots,
   mechanics and victim effects are supplied. The same seed is run twice; every output
   must be legal, the recurrent state finite, and both output sequences identical.

`--sample-segments N`, `--window-frames N`, and `--seed N` control the deterministic
probe budget. `--vcvars PATH` overrides the compiler environment script. The default
temperatures are all 1.0: a documented smoke-test setting, not a claimed replica of
the full runtime's gameplay settings. The native JSON includes per-step timings and
peak working-set memory. No game installation or bot export is modified or installed.

`--audit-only` works without MSVC or on other platforms; it reports `AUDIT_ONLY`,
not an inference pass. Failures write a `FAIL` report and return a nonzero exit code.
The first inference run needs network access for the pinned sources; subsequent runs
can use the populated `--cache` offline. Each commit has its own `runtime-<commit>` subdirectory. Do not redistribute the compiled helper
without fulfilling the upstream GPLv3 license; the cached license and sources are retained.

## What the results mean

`recordings.package_health` lists missing runtime files, matchups with fewer than 20
recordings, dated replays and colour counts. The audit reads v9.0.1 `dates.tsv`
by filename and `colours.tsv` by filename and side (`/1` or `/2`). Colour slots
are displayed as 1–100. A replay-sourced header colour is the fallback. Coverage
describes the whole export; the game can load a subset and supplement it from a
local replay cache. Live search timing is only available in the game.

A v9.0 export can pass with a warning about missing metadata. For fewer than 90%
known dates, re-export on the original PC with its replay files available, using
v9.0.1 on both PCs. The audit leaves the export unchanged.

`PASS` means a package/recording audit and **BotNet component smoke test** passed.
It does not test the Ghost runtime's closest-case search, following, route selection,
input-hook ownership, actual combo damage or match strength. Recorded states may
have trained the shipped model. Windows reset recurrent state and teacher-force the
recorded current input; no held-out prediction score is claimed.

Any bundled scorecard is reported separately as `bundled_scorecard_not_remeasured`.
It is not a new measurement or a win rate. `head_to_head_matches` is explicitly zero.

Full closed-loop, hidden-window gameplay still requires the BBCF engine. Upstream's
`Automation::Enabled` / `OnFrame` controls are compiled out of normal release DLLs
(`src/Core/Automation.cpp`, `BBCF_DEV_TOOLS`). A developer-build game harness and
exclusive input control for each bot are required for a trustworthy Ghost-vs-BBCF_CPU
match benchmark. This utility does not bypass that gate or invent an approximate
combat simulator and call it a measured match.
