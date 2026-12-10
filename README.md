# BBCF CPU AI

A single-profile offline CPU AI mod for the Steam version of **BlazBlue: Centralfiction** covering all 36 characters.

Every runtime decision is driven strictly by extracted BBCF game data:
- **Per-character move tables & verified original combos** ([`dist/fighters`](dist/fighters)): `.jonbin` hitboxes, Dustloop/BBScript frame and cancel tables, and original combos generated from game data and strictly verified against BBScript cancel legality, hitstun/untechable decay, pushback, and vertical launch/jump `.jonbin` overlap.
- **System ranges & grounded tags** ([`dist/char_tactics.tsv`](dist/char_tactics.tsv)): Exceed Accel ranges, Crush Trigger `.jonbin` reach, grounded overhead state names, and anti-air normals.
- **Live game state**: hitboxes, guard levels, invulnerability flags, blockstun/hitstun, Heat, Overdrive, Barrier, and Active Flow meters.

The AI always prefers attacking first over defending (frame-1 startup interrupts, anti-airs, forward pressure) and prioritizes building [Active Flow](https://www.dustloop.com/w/BBCF/Frame_Data#Building_Active_Flow) over everything else (OD/Exceed Accel catalysts, Crush Trigger guard breaks, throws, throw rejects, overheads, and never locking out Active Flow with Burst).

## Configuration

Edit [`dist/bbcf_cpu_ai.ini`](dist/bbcf_cpu_ai.ini) next to `BBCF.exe`, or press **F9** in-game to open the minimal overlay (enable/disable, CPU vs CPU Modded vs Vanilla, safety bypasses, and hotkey). Online and Replay Theater modes automatically bypass the mod and load vanilla files.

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
C  starter  target  heat  damage  finisher  hits  stepDamage  state:motion:dir:btn:minFrame...  carry:<units>
```

`target` is 0 standing / 1 crouching / 2 airborne, `heat` is the meter the route spends, `stepDamage` is the exact simulated damage of the starter and of every following step, `finisher` names the last damaging state of the route, and the trailing `carry:<units>` token records how far the route forces the opponent toward the corner (selection prefers longer carries within its damage tolerance). Routes are stored as a ladder: one free route per starter and target, plus a 50 Heat route only when it deals strictly more damage, so Heat is never spent on a route that is not worth it. Directions are relative to the attacker, so mirrored versions of a route are separate rows.

Each step is `state:motion:dir:btn:minFrame`, where `minFrame` is the earliest frame of the previous move's action on which the step may be pressed. Motion `N` is a direction plus button, and a numeric motion (`236`, `632146`, ...) is a special input. Bridge steps have no move row:

- `J` / `HJ`: jump / high-jump cancel into an air segment.
- `RC`: Rapid Cancel (A+B+C, 50 Heat); the next step is pressed from neutral.
- `OD`: Overdrive activation (A+B+C+D) before a boosted Distortion Drive.
- `66`: micro-dash out of a dash-cancelable move.
- `LK`: link. Nothing is pressed: the previous move fully recovers, then the next step is pressed from neutral while the opponent is still in stun. The verifier charges the full recovery against hitstun with a 4-frame margin.

## Credits

Go asset tools build on formats documented by [dantarion/bbtools](https://github.com/dantarion/bbtools) and command data from [MorphRed/BBTools-py3](https://github.com/MorphRed/BBTools-py3). The overlay uses [Dear ImGui](https://github.com/ocornut/imgui).
