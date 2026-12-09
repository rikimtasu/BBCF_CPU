package ai

import (
	"fmt"
	"os"
	"sort"
	"strings"

	"bbcf-ai/internal/dustloop"
	"bbcf-ai/internal/mapper"
	"bbcf-ai/internal/replay"
)

// CharTactics holds runtime per-character tactical metadata exported to BBCF_CPU_AI/char_tactics.tsv
// and loaded by bbcf_cpu_ai_loader.dll so ALL 36 playable characters get accurate .jonbin hitbox gates,
// anti-airs, fastest punishes, heavy punishes, overhead guards, and archetype spacing.
type CharTactics struct {
	Abbr            string
	ArchetypeID     int // 0=all-rounder, 1=rushdown, 2=zoner, 3=grappler, 4=setplay, 5=puppet
	Reach5A         int
	Reach2A         int
	Reach5B         int
	Reach2B         int
	Reach5C         int
	Reach2C         int
	Reach5D         int
	AntiAirDir      int // relative numpad 1..9 (e.g. 2 for 2C, 6 for 6A)
	AntiAirBtn      int // 16=A, 32=B, 64=C, 128=D
	FastPunishDir   int
	FastPunishBtn   int
	HeavyPunishDir  int
	HeavyPunishBtn  int
	OverheadActName string // e.g. "NmlAtk6B" or "NmlAtk6A" or "-"
	LauncherActName string // Best game-data launcher for High-Jump Cancel (e.g. "NmlAtk2C", "NmlAtk6A")
	ODCancelActName string // Best game-data heavy normal for Confirmed Cancel-OD (e.g. "NmlAtk5C")
	OpenKind        int    // Cherry-picked BBCF_IM replay opener: 0=poke, 1=FDash, 2=IAD, 3=BDash, 4=FHighJump
	OpenDir         int    // Numpad dir for openKind==0 (e.g. 5 for 5B, 2 for 2B)
	OpenBtn         int    // Button mask for openKind==0 (16=A, 32=B, 64=C, 128=D)
	ReplayAggPct    int    // Winning pro aggression score 25..98 mined from BBCF_IM replays
}

func archetypeToID(s string) int {
	switch strings.ToLower(strings.TrimSpace(s)) {
	case "rushdown":
		return 1
	case "zoner":
		return 2
	case "grappler":
		return 3
	case "setplay":
		return 4
	case "puppet":
		return 5
	default:
		return 0
	}
}

func parseNormalDirBtn(inp string) (dir int, btn int, ok bool) {
	s := strings.ToUpper(strings.TrimSpace(inp))
	if len(s) != 2 {
		return 0, 0, false
	}
	d := int(s[0] - '0')
	if d < 1 || d > 9 {
		return 0, 0, false
	}
	switch s[1] {
	case 'A':
		return d, 16, true
	case 'B':
		return d, 32, true
	case 'C':
		return d, 64, true
	case 'D':
		return d, 128, true
	}
	return 0, 0, false
}

// BuildCharTactics synthesizes runtime tactical constants for one character from
// direct BBCF game-data combo analysis + cherry-picked BBCF_IM replays + .jonbin hitbox envelopes.
func BuildCharTactics(
	code string,
	cm *mapper.CharacterMap,
	dl *dustloop.CharacterData,
	prof *CharProfile,
	comboPlan *CharComboPlan,
	replayIns *replay.CharReplayInsights,
) CharTactics {
	ct := CharTactics{
		Abbr:            code,
		ArchetypeID:     0,
		Reach5A:         165000,
		Reach2A:         175000,
		Reach5B:         225000,
		Reach2B:         205000,
		Reach5C:         300000,
		Reach2C:         255000,
		Reach5D:         330000,
		AntiAirDir:      2,
		AntiAirBtn:      64, // 2C default
		FastPunishDir:   2,
		FastPunishBtn:   16, // 2A default
		HeavyPunishDir:  5,
		HeavyPunishBtn:  64, // 5C default
		OverheadActName: "-",
		LauncherActName: "NmlAtk2C",
		ODCancelActName: "NmlAtk5C",
		OpenKind:        1, // Default: FDash
		OpenDir:         5,
		OpenBtn:         32, // 5B
		ReplayAggPct:    78,
	}
	if comboPlan != nil {
		if comboPlan.BestLauncher != "" {
			ct.LauncherActName = comboPlan.BestLauncher
		}
		if comboPlan.BestODCancelFrom != "" {
			ct.ODCancelActName = comboPlan.BestODCancelFrom
		}
	}
	if replayIns != nil && replayIns.Metrics.WinRounds > 0 {
		ct.ReplayAggPct = replayIns.Metrics.AggressionPct
		// Cherry-pick the highest-winrate SAFE round-start opener (never raw throw or slow punishable mash!)
		for _, op := range replayIns.BestOpeners {
			switch op.Token {
			case "FDash":
				ct.OpenKind = 1
				goto openerPicked
			case "IAD":
				ct.OpenKind = 2
				goto openerPicked
			case "BDash":
				ct.OpenKind = 3
				goto openerPicked
			case "FHighJump":
				ct.OpenKind = 4
				goto openerPicked
			}
			// Check if normal button opener is safe & fast (<= 13F startup, >= -5 on block)
			tok := op.Token
			if len(tok) == 2 && (tok[0] == '4' || tok[0] == '3') {
				if cm != nil {
					if _, exists := cm.InputToSkill[strings.ToLower(tok)]; !exists {
						if tok[0] == '4' {
							tok = "5" + tok[1:]
						} else {
							tok = "2" + tok[1:]
						}
					}
				}
			}
			if d, b, ok := parseNormalDirBtn(tok); ok {
				safe := true
				if cm != nil {
					if skName, exists := cm.InputToSkill[strings.ToLower(tok)]; exists {
						if sm := cm.Skills[skName]; sm != nil && sm.Move != nil {
							if sm.Move.StartupNum >= 14 || (sm.Move.HasOnBlock && sm.Move.OnBlockNum <= -6) {
								safe = false
							}
						}
					}
				}
				if safe {
					ct.OpenKind = 0
					ct.OpenDir = d
					ct.OpenBtn = b
					goto openerPicked
				}
			}
		}
	openerPicked:
	}

	if prof != nil && prof.Archetype != "" && prof.Archetype != ArchetypeBalanced {
		ct.ArchetypeID = archetypeToID(string(prof.Archetype))
	} else if dl != nil && dl.OverviewArchetype != "" {
		ct.ArchetypeID = archetypeToID(dl.OverviewArchetype)
	}

	// 1. Exact .jonbin guaranteed hit reaches (shrunk 18% from static tip so backwalk can't whiff-bait!)
	reachFor := func(inp string, fallback int) int {
		if cm == nil {
			return fallback
		}
		skName, ok := cm.InputToSkill[strings.ToLower(inp)]
		if !ok {
			return fallback
		}
		sm := cm.Skills[skName]
		if sm == nil || !sm.HasHitbox || sm.ReachMaxX <= 0 {
			return fallback
		}
		// Shrink 18% for anti-whiff discipline, clamp to sane BBCF range
		r := int(float64(sm.ReachMaxX) * 0.82)
		if r < 110000 {
			r = 110000
		}
		if r > 1400000 {
			r = 1400000
		}
		return r
	}

	ct.Reach5A = reachFor("5a", ct.Reach5A)
	ct.Reach2A = reachFor("2a", ct.Reach2A)
	ct.Reach5B = reachFor("5b", ct.Reach5B)
	ct.Reach2B = reachFor("2b", ct.Reach2B)
	ct.Reach5C = reachFor("5c", ct.Reach5C)
	ct.Reach2C = reachFor("2c", ct.Reach2C)
	ct.Reach5D = reachFor("5d", ct.Reach5D)

	if dl == nil {
		return ct
	}

	whiffsCrouch := make(map[string]bool)
	for _, w := range dl.OverviewWhiffsCrouchers {
		whiffsCrouch[strings.ToUpper(strings.TrimSpace(w))] = true
	}

	// 2. Pick best Anti-Air normal from Starter Guide AntiAirs first, then Cargo IsAntiAir
	pickedAA := false
	for _, aa := range dl.StarterAntiAirs {
		if d, b, ok := parseNormalDirBtn(aa); ok {
			ct.AntiAirDir, ct.AntiAirBtn = d, b
			pickedAA = true
			break
		}
	}
	if !pickedAA {
		bestStartup := 999
		for _, m := range dl.Moves {
			if m.IsAntiAir && !m.IsAirMove && !m.IsDistortion {
				if d, b, ok := parseNormalDirBtn(m.Input); ok {
					st := m.StartupNum
					if st <= 0 {
						st = 14
					}
					if st < bestStartup {
						bestStartup = st
						ct.AntiAirDir, ct.AntiAirBtn = d, b
						pickedAA = true
					}
				}
			}
		}
	}

	// 3. Pick fastest punish normal that does NOT whiff crouchers
	bestFast := 999
	for _, m := range dl.Moves {
		if m.IsAirMove || m.IsThrow || m.StartupNum <= 0 || m.StartupNum > 10 {
			continue
		}
		up := strings.ToUpper(strings.TrimSpace(m.Input))
		if whiffsCrouch[up] {
			continue
		}
		if d, b, ok := parseNormalDirBtn(up); ok && (b == 16 || b == 32) {
			if m.StartupNum < bestFast {
				bestFast = m.StartupNum
				ct.FastPunishDir, ct.FastPunishBtn = d, b
			}
		}
	}

	// 4. Pick best heavy punish normal (prefer fast 5C / 5B / 2B / 2C with good reach)
	bestHeavyScore := -1
	for _, m := range dl.Moves {
		if m.IsAirMove || m.IsThrow || m.StartupNum <= 0 || m.StartupNum > 14 {
			continue
		}
		up := strings.ToUpper(strings.TrimSpace(m.Input))
		if whiffsCrouch[up] {
			continue
		}
		if d, b, ok := parseNormalDirBtn(up); ok && (b == 32 || b == 64) {
			score := 100 - m.StartupNum*4
			if b == 64 {
				score += 25 // Prefer C-normal starter for unscaled proration
			}
			if d == 5 {
				score += 10
			}
			if m.HasOnBlock && m.OnBlockNum >= -6 {
				score += 15
			}
			if score > bestHeavyScore {
				bestHeavyScore = score
				ct.HeavyPunishDir, ct.HeavyPunishBtn = d, b
			}
		}
	}

	// 5. Primary grounded overhead action state (for instant startup defense across all 36 chars!)
	if cm != nil {
		for _, m := range dl.Moves {
			if m.IsOverhead && !m.IsAirMove {
				if sk, ok := cm.InputToSkill[strings.ToLower(strings.TrimSpace(m.Input))]; ok && sk != "" {
					ct.OverheadActName = sk
					break
				}
			}
		}
	}

	return ct
}

// WriteCharTacticsTSV exports sorted per-character tactics to a simple TSV loaded by bbcf_cpu_ai_loader.dll.
func WriteCharTacticsTSV(entries []CharTactics, outPath string) error {
	sort.Slice(entries, func(i, j int) bool { return entries[i].Abbr < entries[j].Abbr })
	var b strings.Builder
	b.WriteString("# abbr\tarch\tr5A\tr2A\tr5B\tr2B\tr5C\tr2C\tr5D\taaDir\taaBtn\tfastDir\tfastBtn\thvyDir\thvyBtn\toverheadAct\tlauncherAct\todCancelAct\topenKind\topenDir\topenBtn\treplayAgg\n")
	for _, e := range entries {
		fmt.Fprintf(&b, "%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%s\t%s\t%s\t%d\t%d\t%d\t%d\n",
			e.Abbr, e.ArchetypeID,
			e.Reach5A, e.Reach2A, e.Reach5B, e.Reach2B, e.Reach5C, e.Reach2C, e.Reach5D,
			e.AntiAirDir, e.AntiAirBtn, e.FastPunishDir, e.FastPunishBtn,
			e.HeavyPunishDir, e.HeavyPunishBtn, e.OverheadActName, e.LauncherActName, e.ODCancelActName,
			e.OpenKind, e.OpenDir, e.OpenBtn, e.ReplayAggPct)
	}
	return writeRosterTSV(outPath, b.String())
}

// Pilot builds replace only the selected characters in the shared DLL tables.
func writeRosterTSV(path, generated string) error {
	header, rows, _ := strings.Cut(generated, "\n")
	byChar := make(map[string][]string)
	updated := make(map[string]bool)
	for _, row := range strings.Split(strings.TrimSpace(rows), "\n") {
		if code, _, ok := strings.Cut(row, "\t"); ok {
			updated[code] = true
			byChar[code] = append(byChar[code], row)
		}
	}
	old, err := os.ReadFile(path)
	if err != nil && !os.IsNotExist(err) {
		return err
	}
	for _, row := range strings.Split(string(old), "\n") {
		row = strings.TrimSuffix(row, "\r")
		if code, _, ok := strings.Cut(row, "\t"); ok && len(code) == 2 && !updated[code] {
			byChar[code] = append(byChar[code], row)
		}
	}
	var codes []string
	for code := range byChar {
		codes = append(codes, code)
	}
	sort.Strings(codes)
	var out strings.Builder
	fmt.Fprintln(&out, header)
	for _, code := range codes {
		fmt.Fprintln(&out, strings.Join(byChar[code], "\n"))
	}
	return writeFileEnsuringDir(path, []byte(out.String()))
}
