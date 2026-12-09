package ai

import (
	"fmt"
	"regexp"
	"sort"
	"strconv"
	"strings"

	"bbcf-ai/internal/mapper"
)

var activePattern = regexp.MustCompile(`^\d+(?:\(\d+\)\d+)*$`)
var frameNumbers = regexp.MustCompile(`\d+`)

func positiveFrames(text string) int {
	n, err := strconv.Atoi(strings.TrimSpace(text))
	if err != nil || n <= 0 || n > 600 {
		return 0
	}
	return n
}

// Parentheses are inactive frames between hits, not the start of recovery.
// Leave variable, landing-dependent and projectile timelines unknown.
func fixedActiveSpan(active string) int {
	active = strings.ReplaceAll(active, " ", "")
	if !activePattern.MatchString(active) {
		return 0
	}
	span := 0
	for _, s := range frameNumbers.FindAllString(active, -1) {
		n := positiveFrames(s)
		if n == 0 || span+n > 600 {
			return 0
		}
		span += n
	}
	return span
}

func normalInput(m *GameMove) (int, int, bool) {
	if m == nil || m.Kind != KindGroundNormal || m.HeatCost != 0 || m.RequiresOD || m.FollowupOnly ||
		m.IsCPUDisabled || m.IsStoryOrDebug || m.HasSpecialCond || !strings.HasPrefix(m.SkillName, "NmlAtk") {
		return 0, 0, false
	}
	dir, btn, ok := parseNormalDirBtn(strings.TrimPrefix(m.SkillName, "NmlAtk"))
	return dir, btn, ok && m.HasValidExec && m.ExecMotion == "N" && m.ExecDir == dir && m.ExecBtn == btn
}

// WriteFighterPlan builds a self-contained per-character file. A pilot build
// can replace its own plans without dropping the other characters' routes.
func WriteFighterPlan(path, gameDir string, db *MoveDB, cm *mapper.CharacterMap, whiffsCrouchers []string) (int, error) {
	trials, err := loadTrials(gameDir, db.Code)
	if err != nil {
		return 0, err
	}
	var out strings.Builder
	out.WriteString("# M state startup lastActive lastFrame onBlock dir button reach damage reachY cancels... (B: block or hit, H: hit only)\n")
	out.WriteString("# T sample starter hitCredit target(0:standing,1:crouching,2:airborne) initialHeat hitObjectives packedInput:frames...\n")
	written := make(map[string]bool)
	whiffs := make(map[string]bool)
	for _, input := range whiffsCrouchers {
		whiffs[strings.ToUpper(strings.TrimSpace(input))] = true
	}
	for _, name := range db.MoveOrder {
		m := db.Moves[name]
		if m == nil || m.Kind.IsAir() || m.IsStoryOrDebug || m.StateName == "" || len(m.StateName) > 32 {
			continue
		}
		// Prefer the registered state's own frame data over one-button aliases.
		if m.StateName != name && db.Moves[m.StateName] != nil || written[m.StateName] {
			continue
		}
		dir, btn, starter := normalInput(m)
		startup, lastActive, lastFrame, onBlock := max(1, m.StartupFrames+1), 0, 0, 999
		reach, damage := m.ReachMaxX, m.TotalRawDamage
		reachY := 0
		sm := cm.Skills[name]
		if sm != nil {
			if sm.HasHitbox && sm.ReachMaxX > 0 {
				reach = sm.ReachMaxX
				reachY = max(0, sm.ReachMaxY)
			}
			if mv := sm.Move; mv != nil {
				if s := positiveFrames(mv.Startup); s > 0 {
					startup = s
					if span := fixedActiveSpan(mv.Active); span > 0 && !strings.Contains(mv.Attribute, "P") && !mv.IsAirMove {
						lastActive = startup + span - 1
						if r := positiveFrames(mv.Recovery); r > 0 {
							lastFrame = lastActive + r
						}
					}
				}
				block := strings.ReplaceAll(strings.TrimSpace(mv.OnBlock), "±0", "0")
				if n, e := strconv.Atoi(block); e == nil && n >= -150 && n <= 150 {
					onBlock = n
				}
				if n, e := strconv.Atoi(mv.Damage); e == nil && n > 0 {
					damage = n
				}
			}
		}
		if !starter && onBlock == 999 && lastActive == 0 {
			continue
		}
		if !starter {
			dir, btn = 0, 0
		}
		if reach <= 0 && sm != nil && sm.VanillaRange != nil {
			reach = sm.VanillaRange[1]
		}
		if reach <= 0 {
			reach = 140000
		}
		written[m.StateName] = true
		fmt.Fprintf(&out, "M\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d", m.StateName, startup, lastActive, lastFrame, onBlock, dir, btn, reach*4/5, damage, reachY*4/5)
		if starter && whiffs[strings.TrimPrefix(name, "NmlAtk")] {
			out.WriteString("\tstanding-only")
		}
		var links []string
		seen := make(map[string]bool)
		for group, cancels := range [][]string{m.HitOrBlockCancels, m.HitCancels} {
			for _, target := range cancels {
				next := db.Moves[target]
				if _, _, ok := normalInput(next); ok && next.StateName != m.StateName && !seen[next.StateName] {
					seen[next.StateName] = true
					prefix := "B:"
					if group == 1 {
						prefix = "H:"
					}
					links = append(links, prefix+next.StateName)
				}
			}
		}
		sort.Strings(links)
		for _, link := range links {
			fmt.Fprintf(&out, "\t%s", link)
		}
		out.WriteByte('\n')
	}
	count := 0
	for _, t := range trials {
		mv := db.Moves[t.starter]
		if mv == nil || !written[mv.StateName] {
			continue
		}
		fmt.Fprintf(&out, "T\t%s\t%s\t%s\t%d\t%d\t%d", t.sample, mv.StateName, t.credit, t.target, t.heat, t.hits)
		for i := 0; i < len(t.inputs); {
			j := i + 1
			for j < len(t.inputs) && t.inputs[j] == t.inputs[i] {
				j++
			}
			fmt.Fprintf(&out, "\t%d:%d", t.inputs[i], j-i)
			i = j
		}
		out.WriteByte('\n')
		count++
	}
	if count == 0 {
		return 0, fmt.Errorf("%s: no usable challenge recordings", db.Code)
	}
	return count, writeFileEnsuringDir(path, []byte(out.String()))
}
