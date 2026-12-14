package ai

import (
	"fmt"
	"regexp"
	"sort"
	"strconv"
	"strings"

	"bbcf-ai/internal/dustloop"
	"bbcf-ai/internal/mapper"
)

var activePattern = regexp.MustCompile(`^\d+(?:\(\d+\)\d+)*$`)
var frameNumbers = regexp.MustCompile(`\d+`)

// Move choices for the remaining roster (Dustloop starter pokes/key moves and
// verified script windows). A tier ranking alone never makes an input
// executable or affordable; every entry below is a real N-input normal or a
// special with a registered SkillEstRange window.
var neutralTools = map[string]map[string]string{
	"ca": {"NmlAtk5B": "poke", "NmlAtk5C": "poke"},
	"mi": {"NmlAtk5B": "poke", "ShockWave": "zone"},
	"rc": {"NmlAtk6B": "poke", "ShotLandA": "zone", "ShotLandB": "zone", "ShotLandC": "zone", "ShotFlogLand": "setup"},
	"lc": {"NmlAtk6B": "poke", "NmlAtk5C": "poke"},
	"es": {"NmlAtk5C": "poke", "ShotA": "zone", "NmlAtk5D": "setup"},
	"ma": {"NmlAtk5C": "poke"},
	"iz": {"NmlAtk2C": "poke", "Shot_A": "zone"},
	"jn": {"NmlAtk5B": "poke", "NmlAtk5C": "poke", "Shot": "zone"},
	"nt": {"NmlAtk5B": "poke", "NmlAtk5C": "poke"},
	"kk": {"NmlAtk3C": "poke", "Shot_A": "setup", "Shot_B": "setup", "Shot_C": "setup"},
	"ph": {"NmlAtk5B": "poke", "NmlAtk4B": "poke"},
	"vh": {"NmlAtk5B": "poke", "NmlAtk6C": "poke"},
	"bn": {"NmlAtk5B": "poke", "NmlAtk6A": "poke"},
	"ar": {"NmlAtk6A": "poke", "CurseShotLand": "setup"},
	"su": {"NmlAtk5B": "poke", "NmlAtk6B": "poke"},
	"ny": {"NmlAtk5D": "zone", "NmlAtk4D": "zone", "NmlAtk2D": "zone", "NmlAtk6D": "zone",
		"NmlAtkAIR5D": "zone", "NmlAtkAIR2D": "zone", "NmlAtkAIR6D": "zone",
		"GedanShot": "ender", "TimelagShot": "setup", "ChudanShot": "air-mix"},
	// Second pass: the rest of the roster.
	"am": {"NmlAtk5B": "poke", "NmlAtk6B": "poke", "Ginga": "setup"},
	"az": {"NmlAtk5B": "poke", "NmlAtk5C": "poke"},
	"bl": {"NmlAtk5B": "poke", "NmlAtk2C": "poke"},
	"ce": {"NmlAtk5B": "poke", "NmlAtk5C": "poke", "NmlAtk2C": "poke"},
	"ha": {"NmlAtk5B": "poke", "NmlAtk4C": "poke", "NmlAtk5C": "poke"},
	"hb": {"NmlAtk5B": "poke", "NmlAtk5C": "poke"},
	"hz": {"NmlAtk5B": "poke", "NmlAtk3C": "poke", "SpecialShot": "zone"},
	"jb": {"NmlAtk2B": "poke", "NmlAtk5C": "poke"},
	"kg": {"NmlAtk6B": "poke", "NmlAtk2B": "poke"},
	"mk": {"NmlAtk5B": "poke", "NmlAtk5C": "poke"},
	"mu": {"NmlAtk5C": "poke", "NmlAtk6C": "zone"},
	"no": {"NmlAtk5B": "poke", "NmlAtk5C": "poke", "Special236A": "zone", "Special236B": "zone"},
	"pt": {"NmlAtk5B": "poke", "NmlAtk3C": "poke"},
	"rg": {"NmlAtk5B": "poke", "NmlAtk5C": "poke", "Shot": "zone"},
	"rl": {"NmlAtk5B": "poke", "Shot_C": "setup"},
	"rm": {"NmlAtk5B": "poke", "NmlAtk5D": "zone", "NmlAtk6D": "zone", "NmlAtk2D": "zone", "NmlAtk4D": "zone"},
	"tb": {"NmlAtk5B": "poke", "NmlAtk5C": "poke"},
	"tg": {"NmlAtk5B": "poke", "NmlAtk6B": "poke"},
	"tk": {"NmlAtk5B": "poke", "NmlAtk5C": "poke", "NmlAtk3C": "poke"},
	"tm": {"NmlAtk5B": "poke", "NmlAtk6B": "poke"},
}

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

func airNormalInput(m *GameMove) (int, int, bool) {
	if m == nil || m.Kind != KindAirNormal || m.HeatCost != 0 || m.RequiresOD || m.FollowupOnly ||
		m.IsCPUDisabled || m.IsStoryOrDebug || m.HasSpecialCond || !strings.HasPrefix(m.SkillName, "NmlAtkAIR") {
		return 0, 0, false
	}
	dir, btn, ok := parseNormalDirBtn(strings.TrimPrefix(m.SkillName, "NmlAtkAIR"))
	return dir, btn, ok && m.HasValidExec && m.ExecMotion == "N" && m.ExecDir == dir && m.ExecBtn == btn
}

func specialExecInput(m *GameMove) (string, int, int, bool) {
	if m == nil || m.RequiresOD || m.FollowupOnly || m.IsCPUDisabled ||
		m.IsStoryOrDebug || m.HasSpecialCond || m.IsChargeMove || !m.HasValidExec ||
		m.ExecBtn == 0 || m.HeatCost > 50 || strings.HasPrefix(m.SkillName, "NmlAtk") {
		return "", 0, 0, false
	}
	if !m.Kind.IsSpecial() && !m.Kind.IsSuper() && m.Kind != KindThrow {
		return "", 0, 0, false
	}
	mot := m.ExecMotion
	if mot == "360" {
		mot = "6248"
	} else if !isSupportedMotion(mot) || mot == "N" {
		return "", 0, 0, false
	}
	dir := m.ExecDir
	if dir < 1 || dir > 9 {
		dir = 5
	}
	return mot, dir, m.ExecBtn, true
}

func isTrueGroundedCmdThrow(name string, m *GameMove, mv *dustloop.Move) bool {
	if m == nil || m.Kind.IsAir() {
		return false
	}
	if name == "NmlAtkThrow" || name == "NmlAtkBackThrow" || name == "NmlAtkAirThrow" {
		return false
	}
	low := strings.ToLower(name)
	if strings.Contains(low, "oiuchi") || strings.Contains(low, "atemi") ||
		strings.Contains(low, "antiair") || strings.Contains(low, "anti_air") ||
		strings.Contains(low, "astral") || strings.Contains(low, "air") {
		return false
	}
	if mv != nil {
		if mv.IsAirMove || mv.IsAstral {
			return false
		}
		g := strings.TrimSpace(mv.Guard)
		if strings.Contains(g, "Air") || strings.Contains(g, "All") ||
			strings.Contains(g, "Guard Break") || strings.EqualFold(g, "None") {
			return false
		}
		if strings.HasPrefix(g, "Throw") || strings.HasPrefix(g, "T(") || g == "Unblockable" {
			return true
		}
		return mv.IsThrow && g == ""
	}
	return m.Kind == KindThrow
}

// Only wait for a late hit when the published active windows, simulated hit
// count and the script's hit refresh agree. Single-hit moves that can hit on
// either side of a gap and conditional/projectile timelines are not enough.
func finalHitFrame(m *GameMove, mv *dustloop.Move) int {
	if mv == nil || !m.Kind.IsNormal() || m.LastRefreshFrame == 0 || len(m.Hits) < 2 {
		return 0
	}
	span := fixedActiveSpan(mv.Active)
	parts := frameNumbers.FindAllString(mv.Active, -1)
	if span == 0 || len(parts) != 2*len(m.Hits)-1 {
		return 0
	}
	frame := positiveFrames(mv.Startup) + span - positiveFrames(parts[len(parts)-1])
	if frame != m.LastRefreshFrame {
		return 0
	}
	return frame
}

// exportedLateTargets canonicalizes a move's late-gatling targets to the
// state names the plan exports. BBScript keys CancelEntryStart entries by
// skill token, and alias skills (e.g. Mai's com1_2nd_4NOT) execute a state
// whose name differs from the token. Routes export the state name, so a
// raw token list would make the loader's safety filter drop a verified
// route whose late press follows the active window.
func exportedLateTargets(db *MoveDB, m *GameMove) []string {
	raw := lateCancelTargets(m.LateCancels)
	if len(raw) == 0 {
		return nil
	}
	seen := make(map[string]bool, len(raw))
	out := make([]string, 0, len(raw))
	for _, tok := range raw {
		name := tok
		if target := db.Moves[tok]; target != nil && target.StateName != "" {
			name = target.StateName
		}
		if !seen[name] {
			seen[name] = true
			out = append(out, name)
		}
	}
	sort.Strings(out)
	return out
}

// WriteFighterPlan builds a self-contained per-character table containing verified move
// frame/hitbox/cancel rows (M) and strictly verified reproducible original combos (C).
func WriteFighterPlan(path string, db *MoveDB, cm *mapper.CharacterMap, dl *dustloop.CharacterData) (int, error) {
	var out strings.Builder
	out.WriteString("# M state startup lastActive lastFrame onBlock dir button reach damage reachY tags/cancels...\n")
	out.WriteString("# C starter target(0:standing,1:crouching,2:airborne) heat damage finisher hits stepDamage(csv) state:motion:dir:btn:minFrame...\n")
	written := make(map[string]bool)
	whiffs := make(map[string]bool)
	starterAA := make(map[string]bool)
	if dl != nil {
		for _, input := range dl.OverviewWhiffsCrouchers {
			whiffs[strings.ToUpper(strings.TrimSpace(input))] = true
		}
		for _, input := range dl.StarterAntiAirs {
			starterAA[strings.ToUpper(strings.TrimSpace(input))] = true
		}
	}
	// Precompute executable grounded specials/supers for special/super-cancellable normals
	// and damaging meterless air specials for air normals.
	var safeBlockSpecials []string
	var hitSpecials []string
	var hitSupers []string
	var airHitSpecials []string
	{
		seenSafe := make(map[string]bool)
		seenHit := make(map[string]bool)
		seenSup := make(map[string]bool)
		seenAir := make(map[string]bool)
		for _, sname := range db.MoveOrder {
			next := db.Moves[sname]
			if next == nil || next.StateName == "" || len(next.StateName) > 32 {
				continue
			}
			if _, _, _, ok := specialExecInput(next); !ok ||
				next.FollowupOnly || next.IsPuppet || next.RequiresOD {
				continue
			}
			var nmv *dustloop.Move
			if nsm := cm.Skills[next.SkillName]; nsm != nil {
				nmv = nsm.Move
			}
			if next.Kind.IsAir() || (nmv != nil && nmv.IsAirMove) {
				if next.HeatCost == 0 && next.TotalRawDamage > 0 && !seenAir[next.StateName] {
					seenAir[next.StateName] = true
					airHitSpecials = append(airHitSpecials, next.StateName)
				}
				continue
			}
			nextProj := nmv != nil && strings.Contains(nmv.Attribute, "P")
			nextCmdThrow := isTrueGroundedCmdThrow(next.SkillName, next, nmv)
			nextInvuln := nmv != nil && (nmv.IsReversal || nmv.IsAstral)
			if nextCmdThrow || (nmv != nil && nmv.IsAstral) {
				continue
			}
			if next.HeatCost == 50 && next.Kind.IsSuper() && next.TotalRawDamage > 0 && !seenSup[next.StateName] {
				seenSup[next.StateName] = true
				hitSupers = append(hitSupers, next.StateName)
				continue
			}
			if next.HeatCost != 0 || (next.TotalRawDamage <= 0 && !nextProj) {
				continue
			}
			if next.Kind.IsSpecial() && next.TotalRawDamage > 0 && !seenHit[next.StateName] {
				seenHit[next.StateName] = true
				hitSpecials = append(hitSpecials, next.StateName)
			}
			if next.IsInvuln || nextInvuln || seenSafe[next.StateName] {
				continue
			}
			safe := nextProj
			if !safe && nmv != nil {
				blk := strings.ReplaceAll(strings.TrimSpace(nmv.OnBlock), "±0", "0")
				if n, e := strconv.Atoi(blk); e == nil && n >= -5 && n <= 150 {
					safe = true
				}
			}
			if safe {
				seenSafe[next.StateName] = true
				safeBlockSpecials = append(safeBlockSpecials, next.StateName)
			}
		}
		sort.Strings(safeBlockSpecials)
		sort.Strings(hitSpecials)
		sort.Strings(hitSupers)
		sort.Strings(airHitSpecials)
	}
	for _, name := range db.MoveOrder {
		m := db.Moves[name]
		if m == nil || m.IsStoryOrDebug || m.StateName == "" || len(m.StateName) > 32 {
			continue
		}
		// Prefer the registered state's own frame data over one-button aliases.
		if m.StateName != name && db.Moves[m.StateName] != nil || written[m.StateName] {
			continue
		}
		var mv *dustloop.Move
		sm := cm.Skills[name]
		if sm != nil && sm.Move != nil {
			mv = sm.Move
		}
		isAir := m.Kind.IsAir() || (mv != nil && mv.IsAirMove)
		use := neutralTools[db.Code][name]
		dir, btn, starter := normalInput(m)
		airDir, airBtn, airStarter := airNormalInput(m)
		specMot, specDir, specBtn, specExec := specialExecInput(m)
		// Buff/install moves (e.g. Es Chage 214D -> StoreValue(2, 31, 0, 1))
		// and slot-gated followups (e.g. Es Assault_2nd -> SLOT_31) export
		// with their real inputs and buff:N / reqslot:N tags for live checks.
		isBuffMove := !isAir && m.BuffsSlot > 0 && m.HasValidExec && m.ExecBtn != 0 &&
			!m.IsChargeMove && !m.IsStoryOrDebug && !m.RequiresOD && m.HeatCost == 0 &&
			(m.ExecMotion == "N" || isSupportedMotion(m.ExecMotion))
		isSlotGated := m.RequiredSlot > 0 && m.HasValidExec && m.ExecBtn != 0 &&
			!m.IsChargeMove && !m.IsStoryOrDebug && !m.RequiresOD && m.HeatCost <= 50 &&
			(m.ExecMotion == "N" || isSupportedMotion(m.ExecMotion))
		if (isBuffMove || isSlotGated) && !specExec {
			specMot, specDir, specBtn, specExec = m.ExecMotion, m.ExecDir, m.ExecBtn, true
			if specDir < 1 || specDir > 9 {
				specDir = 5
			}
		}

		// Jubei HexaEdge moves carry a stock condition that specialExecInput
		// rejects; their rows must still export with the real input.
		isHexa := db.Code == "jb" && strings.HasPrefix(name, "HexaEdge")
		if isHexa && m.HasValidExec && m.ExecBtn != 0 && !m.IsChargeMove {
			specMot, specDir, specBtn, specExec = m.ExecMotion, m.ExecDir, m.ExecBtn, true
			if specDir < 1 || specDir > 9 {
				specDir = 5
			}
		}
		if isAir && !airStarter && use != "air-mix" {
			starter = false
		}
		// Air normal follow-ups (e.g. Hazama j.5C_2, Jubei AN_NmlAtkAIR6D) are
		// continuation-only in neutral, but their rows must carry the real input for combo playback.
		airFollowup := false
		if isAir && !airStarter && !specExec && m.HasValidExec && m.ExecMotion == "N" {
			if d, b, ok := parseNormalDirBtn(strings.TrimPrefix(name, "NmlAtkAIR")); ok {
				airDir, airBtn, airFollowup = d, b, true
			} else if m.ExecDir >= 1 && m.ExecDir <= 9 && m.ExecBtn != 0 {
				airDir, airBtn, airFollowup = m.ExecDir, m.ExecBtn, true
			}
		}
		// Continuation-only skills (chain follow-ups like AZcombo2,
		// Assault_3rdTate, Tsubaki's _2 normals) still need rows carrying
		// their real executable input so combo playback can be validated.
		// The loader tags them followup and never starts a string with them.
		followExec := m.FollowupOnly && m.HasValidExec && m.ExecBtn != 0 && m.HeatCost <= 50 &&
			!m.IsChargeMove && (m.ExecMotion == "N" || isSupportedMotion(m.ExecMotion))
		motion := "N"
		if airStarter || airFollowup {
			dir, btn = airDir, airBtn
		} else if !starter && specExec {
			motion, dir, btn = specMot, specDir, specBtn
		} else if followExec {
			motion = m.ExecMotion
			dir, btn = m.ExecDir, m.ExecBtn
			if dir < 1 || dir > 9 {
				dir = 5
			}
		} else if m.IsPuppet {
			// Puppet attacks are commanded by the main character's D-inputs;
			// rows carry that real input so combo playback can validate it.
			// The followup tag keeps neutral starter pickers from ever
			// starting a string with a puppet move.
			motion, dir, btn = m.ExecMotion, m.ExecDir, m.ExecBtn
			if dir < 1 || dir > 9 {
				dir = 5
			}
		} else if m.FollowupOnly && m.HasValidExec && m.ExecMotion == "N" &&
			m.ExecDir >= 1 && m.ExecDir <= 9 && m.ExecBtn != 0 {
			// Continuation normals keep their real input in the row so combo
			// playback validation can compare it; the loader never starts
			// a string with a followup-only row.
			dir, btn = m.ExecDir, m.ExecBtn
		}

		startup, lastActive, lastFrame, onBlock := max(1, m.StartupFrames+1), 0, 0, 999
		reach, damage := m.ReachMaxX, m.TotalRawDamage
		reachY := 0
		if sm != nil {
			if sm.HasHitbox && sm.ReachMaxX > 0 {
				reach = sm.ReachMaxX
				reachY = max(0, sm.ReachMaxY)
			}
			if mv != nil {
				if tot, _, ok := parseDustloopStartup(mv.Startup); ok && tot > 0 {
					startup = tot
				} else if s := positiveFrames(mv.Startup); s > 0 {
					startup = s
				}
				if s := positiveFrames(mv.Startup); s > 0 {
					if span := fixedActiveSpan(mv.Active); span > 0 && !strings.Contains(mv.Attribute, "P") && !mv.IsAirMove {
						lastActive = s + span - 1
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

		isCmdThrow := !isAir && isTrueGroundedCmdThrow(name, m, mv)
		isLow := !isAir && ((mv != nil && mv.IsLow) || (mv == nil && m.IsLow))
		isOverhead := !isAir && !isLow && ((mv != nil && mv.IsOverhead) || (mv == nil && m.IsOverhead))
		isInvuln := !isAir && damage > 0 && !strings.HasPrefix(name, "NmlAtk") &&
			((mv != nil && mv.IsReversal && !mv.IsAstral) || (mv == nil && m.IsInvuln))
		inpUpper := strings.ToUpper(strings.TrimSpace(strings.TrimPrefix(name, "NmlAtk")))
		if mv != nil && mv.Input != "" {
			inpUpper = strings.ToUpper(strings.TrimSpace(mv.Input))
		}
		isHeadInv := !isAir && damage > 0 && (m.InvulnMask&0x0008) != 0 && (m.InvulnMask&0x0010) == 0 && !isInvuln
		isFootInv := !isAir && damage > 0 && (m.InvulnMask&0x0020) != 0 && (m.InvulnMask&0x0010) == 0 && !isInvuln
		isProjInv := (m.InvulnMask & (0x0100 | 0x80000)) != 0
		isThrowInv := (m.InvulnMask & (0x0040 | 0x8000)) != 0
		isAntiAir := !isAir && ((mv != nil && mv.IsAntiAir) || starterAA[inpUpper] || isHeadInv)
		isProj := !isAir && mv != nil && strings.Contains(mv.Attribute, "P")

		// Close BBScript blind spot #5: derive exact onBlock from BBCF.exe's proven
		// sub_572630 AttackLevel blockstun table ([9,11,13,16,18,20]) + Op11028 override
		// whenever Dustloop omits OnBlock (999) on a grounded non-projectile strike.
		if onBlock == 999 && !isAir && !isProj && !isCmdThrow && !m.SpawnsDelayedHit && !m.HasLandingUpon &&
			damage > 0 && m.AttackLevel >= 0 {
			tot := lastFrame
			if tot <= startup {
				tot = m.PrimaryTotalFrames
			}
			if tot <= startup {
				tot = m.TotalFrames
			}
			if tot > startup {
				defaultBlockstun := [6]int{9, 11, 13, 16, 18, 20}
				al := m.AttackLevel
				if al > 5 {
					al = 5
				}
				bs := defaultBlockstun[al]
				if m.BlockstunOverride >= 0 {
					bs = m.BlockstunOverride
				}
				est := bs - (tot - startup)
				if est >= -150 && est <= 150 {
					onBlock = est
				}
			}
		}

		driveChain := db.Code == "ny" && strings.HasPrefix(name, "NmlAtk") && strings.HasSuffix(name, "D_2nd")
		if !starter && !airStarter && !specExec && !followExec && !airFollowup && !m.IsPuppet && !isHexa && !isBuffMove && !isSlotGated && onBlock == 999 && lastActive == 0 && !isCmdThrow && !isOverhead && !isInvuln && !driveChain && m.HeatCost < 50 {
			continue
		}
		if !starter && !airStarter && !specExec && !followExec && !airFollowup && !m.IsPuppet {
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
		if m.HasHitbox && m.ReachMinX > 0 {
			fmt.Fprintf(&out, "\tnear:%d", m.ReachMinX)
		}
		if m.ForwardMoveX != 0 {
			// Forward lunge during startup: press-time separation exceeds
			// contact-time separation by this amount, so the loader's
			// salvage check must credit it before comparing to reach.
			fmt.Fprintf(&out, "\tfwd:%d", m.ForwardMoveX)
		}
		if frame := finalHitFrame(m, mv); frame > 0 {
			fmt.Fprintf(&out, "\tfinalhit:%d", frame)
		}
		if isAir {
			out.WriteString("\tair")
		}
		if btn != 0 && motion != "N" {
			fmt.Fprintf(&out, "\tmot:%s", motion)
		}
		if m.HeatCost > 0 {
			fmt.Fprintf(&out, "\theat:%d", m.HeatCost)
		}
		if late := exportedLateTargets(db, m); len(late) > 0 {
			// Late gatlings (CancelEntryStart) are pressed after the active
			// window; readers only accept such steps for listed targets.
			fmt.Fprintf(&out, "\tlate:%s", strings.Join(late, ","))
		}
		if use == "poke" && starter {
			out.WriteString("\tpoke")
		} else if use != "" && use != "poke" && btn != 0 && m.HeatCost == 0 && sm != nil && sm.VanillaRange != nil {
			r := sm.VanillaRange
			if r[1] > 0 && r[1] >= r[0] && r[3] >= r[2] {
				fmt.Fprintf(&out, "\t%s:%d:%d:%d:%d", use, max(0, r[0]), r[1], r[2], r[3])
			}
		}
		if db.Code == "ny" && use == "zone" && listContains(m.HitOrBlockCancels, name+"_2nd") {
			// The first sword spawns a separate attack object. Its name is the hit credit.
			suffix := strings.Replace(strings.TrimPrefix(name, "NmlAtk"), "AIR", "Air", 1)
			fmt.Fprintf(&out, "\tsword:NY_Sword%s", suffix)
		} else if driveChain {
			out.WriteString("\tsword:NY_SwordDChain")
		}
		if starter && whiffs[strings.TrimPrefix(name, "NmlAtk")] {
			out.WriteString("\tstanding-only")
		}
		if isLow {
			out.WriteString("\tlow")
		}
		if isOverhead {
			out.WriteString("\toverhead")
		}
		if isCmdThrow {
			out.WriteString("\tcmdthrow")
		}
		if isInvuln {
			out.WriteString("\tinvuln")
		}
		if isAntiAir {
			out.WriteString("\tantiair")
		}
		if isProj {
			out.WriteString("\tproj")
		}
		if m.FollowupOnly || m.IsPuppet {
			out.WriteString("\tfollowup")
		}
		if m.HardKnockdown {
			out.WriteString("\thkd")
		}
		if isHeadInv {
			out.WriteString("\theadinv")
		}
		if isFootInv {
			out.WriteString("\tfootinv")
		}
		if isProjInv {
			out.WriteString("\tprojinv")
		}
		if isThrowInv {
			out.WriteString("\tthrowinv")
		}
		if m.HasGuardPoint {
			out.WriteString("\tguardpoint")
		}
		if m.IgnoresBurst {
			out.WriteString("\tnoburst")
		}
		if m.DealsChip {
			out.WriteString("\tchip")
		}
		if !isAir && m.AirBlockAttr > 0 && damage > 0 {
			out.WriteString("\tairunblock")
		}
		if m.SpawnsDelayedHit {
			out.WriteString("\tdelayed")
		}
		if !isAir && m.LeavesGround {
			out.WriteString("\tleavesground")
		}
		if isBuffMove {
			fmt.Fprintf(&out, "\tbuff:%d", m.BuffsSlot)
		}
		if m.RequiredSlot > 0 {
			fmt.Fprintf(&out, "\treqslot:%d", m.RequiredSlot)
		}
		var links []string
		seen := make(map[string]bool)
		if !isAir {
			for group, cancels := range [][]string{m.HitOrBlockCancels, m.HitCancels} {
				for _, target := range cancels {
					next := db.Moves[target]
					if next == nil || next.StateName == "" || next.StateName == m.StateName || seen[next.StateName] {
						continue
					}
					allowed := false
					if _, _, ok := normalInput(next); ok {
						allowed = true
					} else if _, _, _, ok := specialExecInput(next); ok && !next.Kind.IsAir() &&
						next.HeatCost == 0 && !next.IsInvuln && !next.FollowupOnly && !next.IsPuppet && !next.RequiresOD {
						var nmv *dustloop.Move
						if nsm := cm.Skills[next.SkillName]; nsm != nil {
							nmv = nsm.Move
						}
						nextProj := nmv != nil && strings.Contains(nmv.Attribute, "P")
						nextCmdThrow := isTrueGroundedCmdThrow(next.SkillName, next, nmv)
						nextInvuln := nmv != nil && (nmv.IsReversal || nmv.IsAstral)
						if !nextCmdThrow && !nextInvuln && (next.TotalRawDamage > 0 || nextProj) {
							if group == 1 {
								allowed = true
							} else if nextProj {
								allowed = true
							} else if nmv != nil {
								blk := strings.ReplaceAll(strings.TrimSpace(nmv.OnBlock), "±0", "0")
								if n, e := strconv.Atoi(blk); e == nil && n >= -6 && n <= 150 {
									allowed = true
								}
							}
						}
					}
					if allowed {
						seen[next.StateName] = true
						prefix := "B:"
						if group == 1 {
							prefix = "H:"
						}
						links = append(links, prefix+next.StateName)
					}
				}
			}
			if m.CanBlockSpecCancel && m.Kind == KindGroundNormal && !m.FollowupOnly {
				for _, specState := range safeBlockSpecials {
					if specState != m.StateName && !seen[specState] {
						seen[specState] = true
						links = append(links, "B:"+specState)
					}
				}
			}
			if m.CanSpecialCancel && m.Kind == KindGroundNormal && !m.FollowupOnly {
				for _, specState := range hitSpecials {
					if specState != m.StateName && !seen[specState] {
						seen[specState] = true
						links = append(links, "H:"+specState)
					}
				}
			}
			if m.CanSuperCancel && m.Kind == KindGroundNormal && !m.FollowupOnly {
				for _, supState := range hitSupers {
					if supState != m.StateName && !seen[supState] {
						seen[supState] = true
						links = append(links, "H:"+supState)
					}
				}
			}
		} else {
			for group, cancels := range [][]string{m.HitOrBlockCancels, m.HitCancels} {
				for _, target := range cancels {
					next := db.Moves[target]
					if _, _, ok := airNormalInput(next); ok && next.StateName != m.StateName && !seen[next.StateName] {
						seen[next.StateName] = true
						prefix := "B:"
						if group == 1 {
							prefix = "H:"
						}
						links = append(links, prefix+next.StateName)
					}
				}
			}
			if m.CanSpecialCancel && m.Kind == KindAirNormal && !m.FollowupOnly {
				for _, specState := range airHitSpecials {
					if specState != m.StateName && !seen[specState] {
						seen[specState] = true
						links = append(links, "H:"+specState)
					}
				}
			}
		}
		sort.Strings(links)
		for _, link := range links {
			fmt.Fprintf(&out, "\t%s", link)
		}
		out.WriteByte('\n')
	}

	combos := GenerateReproducibleCombos(db, cm, dl)
	count := 0
	for _, c := range combos {
		if !written[c.Starter] || len(c.Steps) == 0 {
			continue
		}
		var stepDamage strings.Builder
		for i, d := range c.StepDamage {
			if i > 0 {
				stepDamage.WriteByte(',')
			}
			fmt.Fprintf(&stepDamage, "%d", d)
		}
		if stepDamage.Len() == 0 {
			stepDamage.WriteByte('-')
		}
		fmt.Fprintf(&out, "C\t%s\t%d\t%d\t%d\t%s\t%d\t%s", c.Starter, c.Target, c.Heat, c.Damage, c.Finisher, c.Hits, stepDamage.String())
		for _, step := range c.Steps {
			fmt.Fprintf(&out, "\t%s", formatReproStep(step))
		}
		fmt.Fprintf(&out, "\tcarry:%d", c.Carry)
		fmt.Fprintf(&out, "\tcontact:%d:%d:%d", c.ContactMinX, c.ContactX, c.ContactMaxX)
		if c.MinWallRoom > 0 {
			fmt.Fprintf(&out, "\troom:%d", c.MinWallRoom)
		}
		if c.Counter {
			out.WriteString("\tch")
		}
		if c.Corner {
			out.WriteString("\tcorner")
		}
		if c.Minerva {
			out.WriteString("\tminerva")
		}
		out.WriteByte('\n')
		count++
	}
	if count == 0 {
		return 0, fmt.Errorf("%s: no reproducible game-data combos verified", db.Code)
	}
	return count, writeFileEnsuringDir(path, []byte(out.String()))
}
