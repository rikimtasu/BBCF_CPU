# BBCF CPU AI

This mod changes how offline CPU opponents fight in the Steam version of **BlazBlue: Centralfiction**. Both profiles cover all 36 characters. Boss starts attacks more often. Human waits longer between pokes and lets the game's AI handle more movement and setup decisions.

## Install on Windows

1. Download the Windows ZIP from [Releases](https://github.com/rikimtasu/BBCF_CPU/releases/latest) and extract it.
2. Close BBCF. Run `install.bat` from the extracted folder and confirm the location of `BBCF.exe`.
3. Start the game through Steam. Boss is the default. Press **F9** to open the settings menu and select Boss or Human, or set `Profile = boss` or `Profile = human` in `bbcf_cpu_ai.ini` next to `BBCF.exe` between matches.

The installer detects [BBCF-Improvement-Mod](https://github.com/HaiKamDesu/BBCF-Improvement-Mod) and chains the CPU loader through it. On a standalone install it uses `dinput8.dll`. It keeps existing CPU AI settings on upgrade. The default configuration bypasses the mod in Online and Replay Theater. Set `Enabled = 0` to use the vanilla CPU, or run `uninstall.bat` from the extracted folder to remove the mod.

## Combo sources

The mod includes combo recordings from the game's Challenge Mode. After a starter hits, the CPU checks the opponent's position and its own Heat to choose a matching recording. It plays the inputs with their original timing. To see a character's move ranges and recorded inputs, open its table in [`dist/fighters`](dist/fighters).

If a recording does not fit the situation, generated rules in [`dist/char_combos_exec.tsv`](dist/char_combos_exec.tsv) can supply the next move. [`dist/char_combos.txt`](dist/char_combos.txt) lists the routes the generator found and their **estimated damage**. The CPU can branch away from a printed route during a match.

## Build from source

The build uses Go 1.24 or later, Visual Studio 2022 Community with the x86 C++ tools and Windows SDK, and an installed Steam copy of BBCF. Run these commands from the repository root in PowerShell:

```powershell
$env:BBCF_GAME_DIR = 'C:\path\to\BlazBlue Centralfiction'
go build -trimpath -buildvcs=false -o bbcf-ai.exe ./cmd/bbcf-ai
.\bbcf-ai.exe build --style both all
.\bbcf-ai.exe verify --style both all
go test ./...
.\loader\build.bat
.\loader\build.bat test
.\release\package.ps1
```

The build reads the game files and writes modified packs to `dist/boss` and `dist/human`. `verify` checks that script edits stay in `MatchInit`, where the game sets CPU move priorities. The loader tests exercise battle inputs without starting BBCF. `package.ps1` assembles the installable ZIP in `release/`.

Run `.\bbcf-ai.exe build --plans-only all` to regenerate just the fighter plans. `.\bbcf-ai.exe fetch all` refreshes the [Dustloop](https://www.dustloop.com/w/BBCF) cache; per-character overrides go in `data/profiles/<char_code>.json`. The optional `replays` command measures common openings and attacks in winning rounds. It accepts `--url` or `BBCF_REPLAY_URL` for a remote replay service. To analyze local recordings, put the `.dat` files in `data/replays/raw/` and run `.\bbcf-ai.exe replays --offline all`.

The Go asset tools use the formats documented by [dantarion/bbtools](https://github.com/dantarion/bbtools) and command data from [MorphRed/BBTools-py3](https://github.com/MorphRed/BBTools-py3). [ASWTools](https://github.com/WistfulHopes/ASWTools) supports the optional BBScript text workflow. The overlay uses [Dear ImGui](https://github.com/ocornut/imgui); its [license](loader/imgui/LICENSE.txt) is included in the Windows package.
