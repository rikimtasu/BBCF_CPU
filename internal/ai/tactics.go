package ai

import (
	"fmt"
	"os"
	"sort"
	"strings"

	"bbcf-ai/internal/dustloop"
	"bbcf-ai/internal/mapper"
)

// CharTactics holds per-character game-data fields not stored in fighters/<abbr>.tsv.
type CharTactics struct {
	Abbr            string
	OverheadActName string // Grounded overhead state name (Dustloop IsOverhead -> BBScript)
	AntiAirDir      int    // Grounded anti-air normal numpad dir (Dustloop AntiAir)
	AntiAirBtn      int    // Grounded anti-air normal button bitmask (16=A, 32=B, 64=C, 128=D)
	AccelMinX       int    // Grounded Exceed Accel min range (BurstDD_Cancel)
	AccelMaxX       int    // Grounded Exceed Accel max range (BurstDD_Cancel / BurstDD_Easy .jonbin)
	CrushReach      int    // Grounded Crush Trigger 80% .jonbin reach (NmlAtkGuardCrush)
	AirDashCount    int    // Verified BBScript AirDashCount (0 for Tager/Nine, 1..2 for air-dashers)
}

func parseNormalDirBtn(inp string) (dir int, btn int, ok bool) {
	s := strings.ToUpper(strings.TrimSpace(inp))
	if len(s) != 2 {
		return 0, 0, false
	}
	if s[0] < '1' || s[0] > '9' {
		return 0, 0, false
	}
	dir = int(s[0] - '0')
	switch s[1] {
	case 'A':
		btn = 16
	case 'B':
		btn = 32
	case 'C':
		btn = 64
	case 'D':
		btn = 128
	default:
		return 0, 0, false
	}
	return dir, btn, true
}

// BuildCharTactics extracts verified per-character system ranges, anti-air, air-dash, and overhead tags.
func BuildCharTactics(code string, cm *mapper.CharacterMap, dl *dustloop.CharacterData, db *MoveDB) CharTactics {
	airDash := 1
	if code == "tg" || code == "ph" {
		airDash = 0
	}
	if db != nil {
		airDash = db.AirDashCount
	}
	ct := CharTactics{
		Abbr:            code,
		OverheadActName: "-",
		AntiAirDir:      2,
		AntiAirBtn:      64,
		AirDashCount:    airDash,
	}

	if cm != nil {
		if ea := cm.Skills["BurstDD_Cancel"]; ea != nil && ea.VanillaRange != nil {
			ct.AccelMinX = max(0, ea.VanillaRange[0])
			reach := ea.VanillaRange[1]
			if hit := cm.Skills["BurstDD_Easy"]; hit != nil && hit.HasHitbox && hit.ReachMaxX > 0 {
				reach = min(reach, hit.ReachMaxX)
			}
			ct.AccelMaxX = reach * 4 / 5
		}
		if crush := cm.Skills["NmlAtkGuardCrush"]; crush != nil && crush.HasHitbox {
			ct.CrushReach = crush.ReachMaxX * 4 / 5
		}
	}

	if dl == nil {
		return ct
	}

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
					}
				}
			}
		}
	}

	if cm != nil {
		for _, m := range dl.Moves {
			if m.IsOverhead && !m.IsAirMove {
				if sk, ok := cm.InputToSkill[strings.ToLower(strings.TrimSpace(m.Input))]; ok && sk != "" {
					if strings.HasPrefix(sk, "NmlAtk") {
						ct.OverheadActName = sk
						break
					}
					if ct.OverheadActName == "-" {
						ct.OverheadActName = sk
					}
				}
			}
		}
	}

	return ct
}

// WriteCharTacticsTSV writes the minimal verified per-character tactics table.
func WriteCharTacticsTSV(entries []CharTactics, outPath string) error {
	sort.Slice(entries, func(i, j int) bool { return entries[i].Abbr < entries[j].Abbr })
	var b strings.Builder
	b.WriteString("# abbr\toverheadAct\taaDir\taaBtn\taccelMinX\taccelMaxX\tcrushReach\tairDash\n")
	for _, e := range entries {
		fmt.Fprintf(&b, "%s\t%s\t%d\t%d\t%d\t%d\t%d\t%d\n",
			e.Abbr, e.OverheadActName, e.AntiAirDir, e.AntiAirBtn, e.AccelMinX, e.AccelMaxX, e.CrushReach, e.AirDashCount)
	}
	return writeRosterTSV(outPath, b.String())
}

func writeRosterTSV(path, generated string) error {
	lines := strings.Split(strings.TrimRight(generated, "\n"), "\n")
	if len(lines) < 2 {
		return writeFileEnsuringDir(path, []byte(generated))
	}
	header := lines[0]
	byChar := make(map[string][]string)
	if old, err := os.ReadFile(path); err == nil {
		for _, ln := range strings.Split(strings.TrimSpace(string(old)), "\n") {
			if ln == "" || strings.HasPrefix(ln, "#") {
				continue
			}
			if code, _, ok := strings.Cut(ln, "\t"); ok && code != "" {
				byChar[code] = append(byChar[code], ln)
			}
		}
	}
	fresh := make(map[string][]string)
	for _, ln := range lines[1:] {
		if code, _, ok := strings.Cut(ln, "\t"); ok && code != "" {
			fresh[code] = append(fresh[code], ln)
		}
	}
	for code, rows := range fresh {
		byChar[code] = rows
	}
	codes := make([]string, 0, len(byChar))
	for code := range byChar {
		codes = append(codes, code)
	}
	sort.Strings(codes)
	var merged strings.Builder
	merged.WriteString(header)
	merged.WriteByte('\n')
	for _, code := range codes {
		for _, ln := range byChar[code] {
			merged.WriteString(ln)
			merged.WriteByte('\n')
		}
	}
	return writeFileEnsuringDir(path, []byte(merged.String()))
}
