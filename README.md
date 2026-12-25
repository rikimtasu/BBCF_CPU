# BBCF CPU AI

A single-profile offline CPU AI mod for the Steam version of **BlazBlue: Centralfiction** covering all 36 characters. CPU AI v7.4.1 targets [BBCF Improvement Mod v9.0.1](https://github.com/HaiKamDesu/BBCF-Improvement-Mod/releases/tag/v9.0.1), including its default 4 GB mode. The loader remains 32-bit and checks the Steam executable's x86 layout and hook sites.

Every runtime decision is driven strictly by extracted BBCF game data:
- **Per-character move tables & verified original combos** ([`dist/fighters`](dist/fighters)): `.jonbin` hitboxes, Dustloop/BBScript frame and cancel tables, and original combos generated from game data and strictly verified against BBScript cancel legality, hitstun/untechable decay, pushback, and vertical launch/jump `.jonbin` overlap.
- **System ranges & grounded tags** ([`dist/char_tactics.tsv`](dist/char_tactics.tsv)): Exceed Accel ranges, Crush Trigger `.jonbin` reach, grounded overhead state names, and anti-air normals.
- **Live game state**: hitboxes, guard levels, invulnerability flags, blockstun/hitstun, Heat, Overdrive, Barrier, and Active Flow meters.

The AI always prefers attacking first over defending (frame-1 startup interrupts, anti-airs, forward pressure) and prioritizes building [Active Flow](https://www.dustloop.com/w/BBCF/Frame_Data#Building_Active_Flow) over everything else (OD/Exceed Accel catalysts, Crush Trigger guard breaks, throws, throw rejects, overheads, and never locking out Active Flow with Burst). On a fresh wakeup it answers a committed, imminent strike with its invulnerable reversal instead of sitting in guard, and it conserves Heat when a paid route's gain over the free route (or over a cheaper paid tier) is marginal, unless the spend kills or triggers Active Flow.

## Configuration

Edit [`dist/bbcf_cpu_ai.ini`](dist/bbcf_cpu_ai.ini) next to `BBCF.exe`, or press **F9** in-game to open the overlay (enable/disable, CPU vs CPU Modded vs Vanilla, replay-inspired style, safety bypasses, and hotkey). Online and Replay Theater modes automatically bypass the mod and load vanilla files.

### Replay-inspired style

`bbcf-ai replays --url <replay-database>` can mine the replay database for per-character move and transition preferences. For example:

```powershell
$env:BBCF_REPLAY_URL = 'https://your-replay-upload-host.example'
go run ./cmd/bbcf-ai replays --url $env:BBCF_REPLAY_URL --per-char 6 all
go run ./cmd/bbcf-ai build --plans-only all
```

The v9 API is served from the replay upload host. If API v2 is unavailable, the fetcher tries the v1 JSON listing on that host, then the older Dash endpoint; set `BBCF_REPLAY_LISTING_URL` when the metadata listing is served from a separate host (for example, `https://bbreplay.ovh`). Replay files use the upload host's `/download/<filename>` route by default; set `BBCF_REPLAY_DOWNLOAD_URL` when downloads are hosted elsewhere. `replays` exports all available mined profiles to `dist/ghost_profiles.tsv` (and `build` refreshes the sidecar from the cache); deploy/package copies it next to the fighter plans. The loader uses these scores to bias eligible, already-legal neutral, pressure, zoning, and hit-confirm choices. It cannot add an illegal move or unverified route; defensive reactions and route validation keep priority.

**F9 → Replay-Inspired Ghost Style** shows the active character's replay count, known dates and matches against the current opponent. It flags fewer than 20 matches or less than 90% date coverage, following v9.0.1. These are sample sizes for the aggregate profile. Older profiles still work; `bbcf-ai replays --offline all` adds coverage from cached `.dat` files. When scores tie, the miner prefers more recent wins relative to the latest replay of that matchup, then sorts by token. Undated replays have no age penalty.

The CPU uses aggregate `.dat` preferences. It does not play a `.bbcfbot` or run the Improvement Mod's per-frame search. Set `EnableGhostStyle = 0` or `GhostStyleWeight = 0` to disable just the preferences. **To play against the Improvement Mod's own Ghost Bot, turn off Enable CPU AI Mod in F9 before starting the match.** Both can control the CPU slot. Separate Ghost recording and test processes (`BBCF_IM_WORKER > 0`) automatically skip this loader's hooks.

## Build from source

Requires Go 1.24+, Visual Studio 2022 Community (x86 C++ tools + Windows SDK), and a Steam install of BBCF:

```powershell
$env:BBCF_GAME_DIR = 'C:\path\to\BlazBlue Centralfiction'
go build -trimpath -buildvcs=false -o bbcf-ai.exe ./cmd/bbcf-ai
.\bbcf-ai.exe build all
.\bbcf-ai.exe verify all
go test ./...
.\loader\build.bat
.\loader\build.bat test
.\release\package.ps1
```

The build writes patched single-profile `MatchInit` PACs to `dist/data/Char/`, fighter plans to `dist/fighters/`, and system tactics to `dist/char_tactics.tsv`. Run `.\bbcf-ai.exe deploy` to stage the DLL, INI, and data under `<BBCF_GAME_DIR>\BBCF_CPU_AI\`.

Each fighter plan carries an `M` row per move:

```
M  state  startup  lastActive  lastFrame  onBlock  dir  button  reach  damage  reachY  tags...
```

Frame columns are absolute action frames (`lastActive` is the last active frame, `lastFrame` the last frame of the move). Tags mark move properties (`air`, `low`, `overhead`, `hkd`, `invuln`, `followup`, ...), the input motion (`mot:236`), the Heat cost (`heat:50`), and cancel targets (`B:<state>`). `late:<state>,...` lists late gatlings (BBScript `CancelEntryStart`): follow-ups that open only after the active window, which the plan readers accept up to the move's `lastFrame`.

It also carries a `C` row per verified route:

```
C  starter  target  heat  damage  finisher  hits  stepDamage  state:motion:dir:btn:minFrame...  carry:<units>  contact:<minX>:<nominalX>:<maxX>
```

`target` is 0 standing / 1 crouching / 2 airborne, `heat` is the meter the route spends, `stepDamage` is the exact simulated damage of the starter and of every following step, `finisher` names the last damaging state of the route, and the trailing `carry:<units>` token records how far the route forces the opponent toward the corner (selection prefers longer carries within its damage tolerance). Routes are stored as a ladder: one free route per starter and target, plus a 50 Heat route only when it deals strictly more damage, so Heat is never spent on a route that is not worth it. Directions are relative to the attacker, so mirrored versions of a route are separate rows.

`contact` gives the modeled horizontal separation at the starter hit. The interval includes the reach limits of the follow-ups. `room:<units>` is the space a midscreen route needs behind the opponent for pushback. A move with a close dead zone also has a `near:<units>` tag on its `M` row. `finalhit:<frame>` requires a new hit in the last active window before continuing, as with the second hit of Ragna's 6C. In Training Replay, P2 moves into the route's interval before attacking. With CPU vs CPU enabled, P2 waits for a whiff and checks whether the starter can connect before P1 recovers.

Each step is `state:motion:dir:btn:minFrame`, where `minFrame` is the earliest frame of the previous move's action on which the step may be pressed. Motion `N` is a direction plus button, and a numeric motion (`236`, `632146`, ...) is a special input. Bridge steps have no move row:

- `J` / `HJ`: jump / high-jump cancel into an air segment.
- `RC`: Rapid Cancel (A+B+C, 50 Heat); the next step is pressed from neutral.
- `OD`: Overdrive activation (A+B+C+D) before a boosted Distortion Drive.
- `66`: micro-dash out of a dash cancel, or from neutral after `LK`. The loader keeps forward held until the attack-cancel frame.
- `LK`: wait for the previous move to recover before pressing the next step, on the ground or in the air. The verifier charges the remaining recovery and a 4-frame margin against the opponent's hitstun or untechable time.

## Headless Ghost Bot checks

`python tools/ghostbot_headless.py "path\to\bot.bbcfbot"` validates every recorded
frame, reports date and colour coverage, and smoke-tests the original v9.0.1 neural component without starting BBCF.
It is **not** a head-to-head match simulation. See
[`tools/ghostbot_headless.md`](tools/ghostbot_headless.md) for requirements, results,
and the distinction between component tests and gameplay benchmarks.

## Credits

Go asset tools build on formats documented by [dantarion/bbtools](https://github.com/dantarion/bbtools) and command data from [MorphRed/BBTools-py3](https://github.com/MorphRed/BBTools-py3). The overlay uses [Dear ImGui](https://github.com/ocornut/imgui).
