// Package ai synthesizes BBCF MatchInit CPU AI patches (Boss and Human styles)
// grounded in Dustloop Universal Strategy:
//   - Prefer fast, safe normals in neutral; tighten ranges to avoid whiffs
//   - Hard-gate slow/unsafe moves and ALL meter-spending moves out of neutral/whiffs
//     (BasePriority=1, GuardStun=0) so meter & heavies are spent strictly on hit-confirms
//   - Build cohesive safe blockstrings + Universal Strategy mixups (tick throw, frametrap, high-low)
package ai

import (
	"strings"

	"bbcf-ai/internal/bbs"
	"bbcf-ai/internal/dustloop"
	"bbcf-ai/internal/mapper"
)

// Tuning holds macro parameters differentiating Boss-style vs Human-like CPU AI.
type Tuning struct {
	Style Style

	// Neutral preference by startup & safety (SkillEstBasePriority)
	FastSafeNeutralPri   int // startup <= 8F && onBlock >= -5
	MedSafeNeutralPri    int // startup 9..11F && onBlock >= -5
	SlowSafeNeutralPri   int // startup 12..14F && onBlock >= -5
	MinusNeutralPri      int // onBlock -6..-7
	UnsafeOrSlowNeutral  int // startup >= 15F || onBlock <= -8 || meter move

	// Safe blockstring hierarchy (SkillEstEnemyGuardStun)
	PlusOrEvenBlockWeight int // onBlock >= 0
	SafeBlockWeight       int // onBlock -4..-1
	MarginalBlockWeight   int // onBlock -7..-5 (only safe if spaced/canceled)
	SafeOverheadBlock     int // IsOverhead && onBlock >= -6
	RiskyOverheadBlock    int // IsOverhead && onBlock < -6
	TickThrowBlock        int // NmlAtkThrow during pressure

	// Hit-confirm & combo conversion hierarchy (SkillEstEnemyDamageStun / ComboPriority)
	FastConfirmWeight  int // medium starters (9..11F)
	HeavyConfirmWeight int // launchers / heavy confirm extenders
	SuperConfirmWeight int // 50-meter Distortion Drive combo enders
	ExConfirmWeight    int // 25-meter EX confirm extenders

	// Defensive & anti-air discipline
	ReversalAttackWeight int
	SuperReversalWeight  int
	FastAbareWeight      int // <= 6F safe abare
	AntiAirWeight        int

	ReversalInterval      [2]int
	SuperReversalInterval [2]int
	MixupInterval         [2]int
	ReversalLevelRate     [4]int
	SuperLevelRate        [4]int
	SuperTensionRate      [4]int
	ExTensionRate         [4]int
	RoutePriorityScale    float64
	CalibrateHitboxRanges bool
}

// DefaultTuning returns the single calibrated Universal Strategy profile.
func DefaultTuning() Tuning {
	return Tuning{
		Style:                 StyleDefault,
		FastSafeNeutralPri:    2500, // Aggressive, decisive fast neutral pokes ONLY (<=10F, safe)
		MedSafeNeutralPri:     1600,
		SlowSafeNeutralPri:    0,    // NEVER throw >=12F slow moves in neutral!
		MinusNeutralPri:       0,    // NEVER throw minus moves in neutral!
		UnsafeOrSlowNeutral:   0,    // True ZERO neutral weight (not 1!)
		PlusOrEvenBlockWeight: 6400, // Strictly prefer PLUS (+1+) & EVEN (+0) over minus
		SafeBlockWeight:       4400, // -1..-4 safe links (5B/2B/6B/236A etc.)
		MarginalBlockWeight:   800,  // Safe when canceled into specials
		SafeOverheadBlock:     2500, // Unpredictable overhead mixups in pressure!
		RiskyOverheadBlock:    200,
		TickThrowBlock:        0,    // Suppress BBScript raw throws (DLL fires conditioned throws only!)
		FastConfirmWeight:     5500,
		HeavyConfirmWeight:    11500,
		SuperConfirmWeight:    22000,
		ExConfirmWeight:       18000,
		ReversalAttackWeight:  2600, // Let Iron Instant-Block guard & punish instead of raw DP spam
		SuperReversalWeight:   1800,
		FastAbareWeight:       2200,
		AntiAirWeight:         8000,
		ReversalInterval:      [2]int{110, 200},
		SuperReversalInterval: [2]int{160, 260},
		MixupInterval:         [2]int{55, 115},
		ReversalLevelRate:     [4]int{200, 1000, 250, 1400},
		SuperLevelRate:        [4]int{200, 1000, 450, 1800},
		SuperTensionRate:      [4]int{500, 1000, 1400, 2800},
		ExTensionRate:         [4]int{250, 1000, 1200, 2400},
		RoutePriorityScale:    1.0,
		CalibrateHitboxRanges: true,
	}
}

// GeneratePatch builds a MatchInit-only BBScript patch driven by BBCF binary data and Dustloop frame data.
func GeneratePatch(
	scr *bbs.Script,
	cm *mapper.CharacterMap,
	dl *dustloop.CharacterData,
	profile *CharProfile,
	comboPlan *CharComboPlan,
) *bbs.MatchInitPatch {
	t := DefaultTuning()
	patch := &bbs.MatchInitPatch{
		SkillPatches:   make(map[string]*bbs.SkillPatch),
		ReplaceTempPri: true,
	}

	isZoner := (profile != nil && profile.Archetype == ArchetypeZoner) ||
		((profile == nil || profile.Archetype == "" || profile.Archetype == ArchetypeBalanced) && dl != nil && dl.OverviewArchetype == "zoner")

	// Index Starter Guide & Overview insights (read Starter first, then Overview!)
	normTok := func(s string) string {
		s = strings.ToLower(strings.TrimSpace(s))
		s = strings.ReplaceAll(s, " ", "")
		s = strings.ReplaceAll(s, "j.5", "j.")
		return s
	}
	starterKeySet := make(map[string]bool)
	starterAASet := make(map[string]bool)
	starterPokeSet := make(map[string]bool)
	whiffsCrouchSet := make(map[string]bool)
	if dl != nil {
		for _, k := range dl.StarterKeyMoves {
			starterKeySet[normTok(k)] = true
		}
		for _, k := range dl.StarterAntiAirs {
			starterAASet[normTok(k)] = true
		}
		for _, k := range dl.StarterPokes {
			starterPokeSet[normTok(k)] = true
		}
		for _, k := range dl.OverviewWhiffsCrouchers {
			whiffsCrouchSet[normTok(k)] = true
		}
	}

	for _, sk := range scr.Skills {
		if sk.IsDebug || strings.HasPrefix(sk.Name, "DS_") || sk.Name == "NmlAtkExcite" ||
			sk.Name == "NmlAtkDeadAngle" || strings.HasPrefix(sk.Name, "BurstDD") {
			continue
		}

		sm := cm.Skills[sk.Name]
		sp := &bbs.SkillPatch{}
		touched := false

		// Universal Strategy: Crush Trigger (25 Heat) is a poor raw neutral/pressure tool; suppress raw usage.
		if sk.Name == "NmlAtkGuardCrush" {
			sp.SetBasePriority = intPtr(1)
			sp.SetEnemyGuardStun = intPtr(0)
			sp.SetEnemyAttack = intPtr(0)
			patch.SkillPatches[sk.Name] = sp
			continue
		}

		// Universal Strategy: Suppress BBScript raw throw spam in Boss mode (DLL fires conditioned throws
		// strictly after opponent guards 3+ hits & exits throw-invuln, followed by Dash Pickup BnB!).
		if sk.Name == "NmlAtkThrow" || sk.Name == "NmlAtkBackThrow" {
			sp.SetThrow = true
			sp.SetBasePriority = intPtr(1)
			sp.SetEnemyGuardStun = intPtr(0)
			sp.SetEnemyAttack = intPtr(0)
			iv := [2]int{220, 340}
			sp.SetInterval = &iv
			patch.SkillPatches[sk.Name] = sp
			continue
		}

		if sm != nil && sm.Move != nil {
			m := sm.Move
			spendsMeter := sm.RequiresTension >= 25 || m.IsDistortion || m.IsAstral
			isSafeOnBlock := m.HasOnBlock && m.OnBlockNum >= -4
			isStrictlyPlus := m.HasOnBlock && m.OnBlockNum >= 1
			isPlusOrEven := m.HasOnBlock && m.OnBlockNum >= 0
			isUnsafeOnBlock := m.HasOnBlock && m.OnBlockNum <= -5
			isSlowMove := m.StartupNum >= 13
			isWhiffPunishable := m.RecoveryNum >= 16
			moveKey := normTok(m.Input)
			isStarterKey := starterKeySet[moveKey]
			isStarterAA := starterAASet[moveKey]
			isStarterPoke := starterPokeSet[moveKey]
			whiffsCrouchers := whiffsCrouchSet[moveKey]

			// 1. Mixup tags directly from Dustloop guard column
			if m.IsOverhead {
				sp.SetChudan = true
				touched = true
			}
			if m.IsLow {
				sp.SetGedan = true
				touched = true
			}
			if m.IsThrow {
				sp.SetThrow = true
				touched = true
			}

			// 2. Neutral priority (SkillEstBasePriority): strictly prefer Starter Key Moves & plus/even/least-minus
			//    fast moves; suppress anything minus (-5+), slow (>=13F), high-recovery (>=16F), or metered!
			if !m.IsAirMove && !m.IsThrow {
				switch {
				case spendsMeter || m.IsReversal || isUnsafeOnBlock || isSlowMove || isWhiffPunishable:
					sp.SetBasePriority = intPtr(t.UnsafeOrSlowNeutral)
					touched = true
				case isStrictlyPlus:
					pri := t.FastSafeNeutralPri + 600
					if isStarterKey || isStarterPoke {
						pri += 350
					}
					if whiffsCrouchers {
						pri -= 400
					}
					sp.SetBasePriority = intPtr(pri)
					touched = true
				case isPlusOrEven && m.StartupNum > 0 && m.StartupNum <= 9:
					pri := t.FastSafeNeutralPri + 200
					if isStarterKey || isStarterPoke {
						pri += 350
					}
					if whiffsCrouchers {
						pri -= 400
					}
					sp.SetBasePriority = intPtr(pri)
					touched = true
				case m.StartupNum > 0 && m.StartupNum <= 8 && m.OnBlockNum >= -2:
					pri := t.FastSafeNeutralPri
					if isStarterKey || isStarterPoke {
						pri += 300
					}
					if whiffsCrouchers {
						pri -= 450
					}
					sp.SetBasePriority = intPtr(pri)
					touched = true
				case m.StartupNum > 0 && m.StartupNum <= 10 && isSafeOnBlock:
					pri := t.MedSafeNeutralPri
					if isStarterKey || isStarterPoke {
						pri += 300
					}
					sp.SetBasePriority = intPtr(pri)
					touched = true
				case isSafeOnBlock:
					pri := t.SlowSafeNeutralPri
					if isStarterKey || isStarterPoke {
						pri += 250
					}
					sp.SetBasePriority = intPtr(pri)
					touched = true
				default:
					sp.SetBasePriority = intPtr(t.MinusNeutralPri)
					touched = true
				}
			}

			// 3. Blockstring discipline (SkillEstEnemyGuardStun):
			//    Strictly prefer PLUS (+1+) > EVEN (+0) > -1/-2 > -3/-4; HARD ZERO (-5 or worse)!
			if m.IsReversal || m.IsAstral || spendsMeter {
				sp.SetEnemyGuardStun = intPtr(0)
				touched = true
			} else if m.HasOnBlock && !m.IsAirMove {
				switch {
				case isUnsafeOnBlock:
					sp.SetEnemyGuardStun = intPtr(0)
					touched = true
				case m.IsOverhead:
					sp.SetEnemyGuardStun = intPtr(t.SafeOverheadBlock)
					iv := t.MixupInterval
					sp.SetInterval = &iv
					touched = true
				case isStrictlyPlus:
					sp.SetEnemyGuardStun = intPtr(t.PlusOrEvenBlockWeight + 1000)
					touched = true
				case isPlusOrEven:
					sp.SetEnemyGuardStun = intPtr(t.PlusOrEvenBlockWeight)
					touched = true
				case m.OnBlockNum >= -2:
					sp.SetEnemyGuardStun = intPtr(t.SafeBlockWeight + 800)
					touched = true
				default: // -4..-3
					sp.SetEnemyGuardStun = intPtr(t.SafeBlockWeight)
					touched = true
				}
			}

			// 4. Hit-confirm & combo conversion hierarchy (SkillEstEnemyDamageStun / ComboPriority):
			//    Keep light jabs suppressed on hitstun so combos always escalate into heavy/EX/Super confirms!
			if !m.IsReversal && !m.IsAstral && !m.IsThrow {
				vanillaDmg, hasVanillaDmg := sk.VanillaNum["SkillEstEnemyDamageStun"]
				isLightStarter := sk.Name == "NmlAtk5A" || sk.Name == "NmlAtk2A" || sk.Name == "NmlAtkAIR5A"
				if isLightStarter {
					sp.SetEnemyDamageStun = intPtr(1)
					touched = true
				} else if !(hasVanillaDmg && vanillaDmg <= 10) {
					hitW := t.HeavyConfirmWeight
					comboPri := 0
					switch {
					case m.IsDistortion || sm.RequiresTension >= 50:
						hitW = t.SuperConfirmWeight
						comboPri = 8000
					case sm.RequiresTension >= 25:
						hitW = t.ExConfirmWeight
						comboPri = 7000
					case m.StartupNum > 0 && m.StartupNum <= 10:
						hitW = t.FastConfirmWeight
						comboPri = 3000
					default:
						hitW = t.HeavyConfirmWeight
						comboPri = 5000
					}
					if hasVanillaDmg && vanillaDmg > hitW {
						hitW = vanillaDmg
					}
					sp.SetEnemyDamageStun = intPtr(hitW)
					if comboPri > 0 {
						if vc, ok := sk.VanillaNum["SkillEstComboPriority"]; ok && vc > comboPri {
							comboPri = vc
						}
						sp.SetComboPriority = intPtr(comboPri)
					}
					touched = true
				}
			}

			// 5. Anti-airs: true Dustloop Head-invuln / ground-only OR Starter Guide curated Anti-Airs!
			if (m.IsAntiAir || isStarterAA) && !spendsMeter && !m.IsAirMove {
				aaW := t.AntiAirWeight
				if v, ok := sk.VanillaNum["SkillEstEnemyAir"]; ok && v > aaW {
					aaW = v
				}
				sp.SetEnemyAir = intPtr(aaW)
				sp.SetJumpAvoidPriority = intPtr(aaW + 1200)
				touched = true
			}

			// 6. Defensive discipline:
			//    - Prefer fast safe <=6F abare interrupts first
			//    - Never spend non-invuln meter into enemy attacks (EnemyAtack=0!)
			//    - Invuln reversals/supers only fire with BasePriority=1, GuardStun=0, and cooldowns
			if m.IsReversal && !m.IsAstral {
				atkW := t.ReversalAttackWeight
				iv := t.ReversalInterval
				if m.IsDistortion || sm.RequiresTension >= 50 {
					atkW = t.SuperReversalWeight
					iv = t.SuperReversalInterval
				}
				sp.SetEnemyAttack = intPtr(atkW)
				sp.SetBasePriority = intPtr(1)
				sp.SetEnemyGuardStun = intPtr(0)
				sp.SetInterval = &iv
				lr := t.ReversalLevelRate
				sp.SetCPULevelRate = &lr
				touched = true
			} else if spendsMeter {
				// Non-invuln meter moves must NEVER be thrown at enemy attacks in neutral!
				sp.SetEnemyAttack = intPtr(0)
				touched = true
			} else if !m.IsAirMove && m.StartupNum > 0 && m.StartupNum <= 6 && isSafeOnBlock && !m.IsThrow {
				sp.SetEnemyAttack = intPtr(t.FastAbareWeight)
				touched = true
			} else if !m.IsAirMove && (isSlowMove || isUnsafeOnBlock) && !m.IsAntiAir {
				// Don't try to challenge opponent attacks with slow/unsafe moves
				sp.SetEnemyAttack = intPtr(1)
				touched = true
			}

			// 7. Meter scaling (0..1000 BBCF Tension units)
			if sm.RequiresTension >= 50 && !m.IsAstral {
				tr := t.SuperTensionRate
				sp.SetTensionValueRate = &tr
				lr := t.SuperLevelRate
				sp.SetCPULevelRate = &lr
				touched = true
			} else if sm.RequiresTension >= 25 && !m.IsAstral {
				tr := t.ExTensionRate
				sp.SetTensionValueRate = &tr
				touched = true
			}
		}

		// 8. Hard-lock anti-whiff SkillEstRange & binary MoveDB slow/unmapped special lockdown!
		//    - Set outRate (rng[5]) = 0 on EVERY skill in Boss mode so sub_5c5f80 NEVER swings out of range!
		//    - For normals with .jonbin hitboxes, calibrate to 80% of true reach (zero tip whiffs!)
		//    - For ANY slow (>=12F startup or >=16F recovery), unsafe, or unmapped special/super move,
		//      zero BasePriority AND cap/zero neutral inRate so slow moves NEVER whiff in neutral!
		var mvDB *GameMove
		if comboPlan != nil && comboPlan.DB != nil {
			mvDB = comboPlan.DB.Moves[sk.Name]
		}
		isBinarySlowOrSpec := mvDB != nil && !mvDB.Kind.IsAir() &&
			(mvDB.StartupFrames >= 12 || mvDB.RecoveryFrames >= 16 || mvDB.Kind.IsSpecial() || mvDB.Kind.IsSuper() || mvDB.HeatCost >= 25)
		if isBinarySlowOrSpec && (sm == nil || sm.Move == nil) {
			sp.SetBasePriority = intPtr(0)
			if mvDB != nil && !mvDB.IsInvuln {
				sp.SetEnemyAttack = intPtr(0)
			}
			touched = true
		}

		if sk.HasRange {
			rng := sk.RangeVals
			rangeChanged := false

			if rng[5] != 0 {
				rng[5] = 0 // ZERO out-of-range weight!
				rangeChanged = true
			}

			if t.CalibrateHitboxRanges && sm != nil && sm.HasHitbox &&
				strings.HasPrefix(sk.Name, "NmlAtk") && !strings.Contains(sk.Name, "Throw") {
				if sm.ReachMaxX >= 80000 && sm.ReachMaxX <= 950000 {
					// 80% contact box: strictly inside true hitbox so backwalk can NEVER whiff-punish!
					safeMaxX := (sm.ReachMaxX * 80 / 100 / 10000) * 10000
					if safeMaxX < rng[1] && (!isZoner || !strings.Contains(sk.Name, "D")) {
						rng[1] = safeMaxX
						rangeChanged = true
					}
				}
			}

			isSlowOrUnsafe := isBinarySlowOrSpec ||
				(sm != nil && sm.Move != nil && !sm.Move.IsAirMove &&
					(sm.Move.StartupNum >= 12 || sm.Move.RecoveryNum >= 16 ||
						(sm.Move.HasOnBlock && sm.Move.OnBlockNum <= -5) ||
						sm.RequiresTension >= 25 || sm.Move.IsDistortion))
			// A ranged tool can be slow in melee and still be the right neutral choice
			// in its registered X/Y window. Keep the native in-range weight for it.
			if neutralTools[cm.Code][sk.Name] == "zone" && mvDB != nil && mvDB.HeatCost == 0 &&
				!mvDB.RequiresOD && !mvDB.FollowupOnly && !mvDB.IsCPUDisabled && !mvDB.HasSpecialCond {
				sp.SetBasePriority = intPtr(t.MedSafeNeutralPri)
				touched = true
			} else if isSlowOrUnsafe {
				if rng[4] > 0 {
					rng[4] = 0 // Zero neutral range weight on slow/unsafe/specials (only fires on hit-confirm!)
					rangeChanged = true
				}
			} else if sm != nil && (sm.RequiresTension >= 25 || (sm.Move != nil && sm.Move.IsDistortion)) {
				if rng[4] > 120 {
					rng[4] = 120
					rangeChanged = true
				}
			}

			if rangeChanged {
				sp.SetRange = &rng
				touched = true
			}
		}

		// 9. Apply hand-curated profile overrides
		if profile != nil {
			if ov, ok := profile.SkillOverrides[sk.Name]; ok {
				touched = true
				if ov.DisableCPU {
					f := false
					sp.SetCPUAvailable = &f
				}
				if ov.BasePriority != nil {
					v := *ov.BasePriority
					sp.SetBasePriority = &v
				}
				if ov.ComboPriority != nil {
					v := *ov.ComboPriority
					sp.SetComboPriority = &v
				}
				if ov.GuardStun != nil {
					v := *ov.GuardStun
					sp.SetEnemyGuardStun = &v
				}
				if ov.DamageStun != nil {
					v := *ov.DamageStun
					sp.SetEnemyDamageStun = &v
				}
				if ov.EnemyAttack != nil {
					v := *ov.EnemyAttack
					sp.SetEnemyAttack = &v
				}
				if ov.EnemyAir != nil {
					v := *ov.EnemyAir
					sp.SetEnemyAir = &v
				}
				if ov.CancelWait != nil {
					cw := *ov.CancelWait
					sp.SetCancelWait = &cw
				}
				if ov.Interval != nil {
					iv := *ov.Interval
					sp.SetInterval = &iv
				}
				if ov.TensionRate != nil {
					tr := *ov.TensionRate
					sp.SetTensionValueRate = &tr
				}
				if ov.CPULevelRate != nil {
					lr := *ov.CPULevelRate
					sp.SetCPULevelRate = &lr
				}
				if ov.ForceChudan {
					sp.SetChudan = true
				}
				if ov.ForceGedan {
					sp.SetGedan = true
				}
				if ov.ForceThrow {
					sp.SetThrow = true
				}
				if ov.Range != nil {
					r := *ov.Range
					sp.SetRange = &r
				}
			}
		}

		if touched {
			patch.SkillPatches[sk.Name] = sp
		}
	}

	// 10. Directed combo & safe blockstring transition graph (SkillEstExTempPriority)
	validNode := func(name string) bool {
		if _, ok := scr.SkillByName[name]; ok {
			return true
		}
		switch name {
		case "FJump", "BJump", "NJump", "FHighJump", "BHighJump", "NHighJump", "FDash", "BDash", "AirFDash", "AirBDash":
			return true
		}
		return false
	}

	seenEdge := make(map[string]bool)
	addEdge := func(from, to string, pri int) {
		if !validNode(from) || !validNode(to) || from == to {
			return
		}
		key := from + "->" + to
		if seenEdge[key] {
			return
		}
		seenEdge[key] = true
		scaled := int(float64(pri) * t.RoutePriorityScale)
		patch.ExtraTempPriority = append(patch.ExtraTempPriority, bbs.TempPriority{
			From:     from,
			To:       to,
			Priority: scaled,
		})
	}

	// Direct BBCF game-data synthesized combos (>=3,000 meterless & 4,000-5,000+ metered!)
	// Extracted directly from scr_XX.bin + scr_XXea.bin + .jonbin (zero Dustloop wiki combo dependency!).
	// Emitted FIRST so game-data optimal routes ALWAYS lead on all 36 characters!
	if comboPlan != nil {
		// Ensure every skill participating in optimal meterless/metered routes has strong
		// hit-confirm & combo priorities in MatchInit (even if unmapped on Dustloop!).
		boostComboSkill := func(skillName string, heatCost int, isSuper bool, isOD bool) {
			if _, ok := scr.SkillByName[skillName]; !ok {
				return
			}
			if skillName == "NmlAtk5A" || skillName == "NmlAtk2A" || skillName == "NmlAtkAIR5A" {
				return
			}
			sp, exists := patch.SkillPatches[skillName]
			if !exists {
				sp = &bbs.SkillPatch{}
				patch.SkillPatches[skillName] = sp
			}
			targetHitW := t.HeavyConfirmWeight
			targetComboPri := 6500
			if isSuper || heatCost >= 50 {
				targetHitW = t.SuperConfirmWeight
				targetComboPri = 10000
				if isOD {
					targetHitW += 3000
					targetComboPri += 2000
				}
				if sp.SetTensionValueRate == nil {
					tr := t.SuperTensionRate
					sp.SetTensionValueRate = &tr
				}
			} else if heatCost >= 25 {
				targetHitW = t.ExConfirmWeight
				targetComboPri = 8500
				if sp.SetTensionValueRate == nil {
					tr := t.ExTensionRate
					sp.SetTensionValueRate = &tr
				}
			}
			if sp.SetEnemyDamageStun == nil || *sp.SetEnemyDamageStun < targetHitW {
				sp.SetEnemyDamageStun = intPtr(targetHitW)
			}
			if sp.SetComboPriority == nil || *sp.SetComboPriority < targetComboPri {
				sp.SetComboPriority = intPtr(targetComboPri)
			}
		}

		for _, r := range []*ComboRoute{comboPlan.BestMeterOD, comboPlan.BestMeter50, comboPlan.BestMeterless} {
			if r == nil {
				continue
			}
			for _, step := range r.Steps {
				if comboPlan.DB != nil {
					if mv := comboPlan.DB.Moves[step.Skill]; mv != nil {
						boostComboSkill(mv.SkillName, mv.HeatCost, mv.Kind.IsSuper(), mv.IsODVariant)
					}
				}
			}
		}

		for _, tp := range comboPlan.TempEdges {
			addEdge(tp.From, tp.To, tp.Priority)
		}
	}

	// Optional profile utility/pressure edges (never override game-data combo edges above!)
	if profile != nil {
		for _, r := range profile.BossRoutes {
			addEdge(r.From, r.To, r.Priority)
		}
	}

	// Only mine safe Dustloop blockstrings validated against ActionBegin AddChain cancels!
	// All combo routing now comes directly from BBCF binary game data (comboPlan).
	isValidChain := func(from, to string) bool {
		if act, ok := scr.Actions[from]; ok {
			for _, ch := range act.Chains {
				if ch == to {
					return true
				}
			}
		}
		return false
	}
	if dl != nil {
		for _, seq := range dl.Blockstrings {
			for i := 0; i < len(seq)-1; i++ {
				a := resolveRouteToken(seq[i], cm)
				b := resolveRouteToken(seq[i+1], cm)
				if a != "" && b != "" && isValidChain(a, b) {
					addEdge(a, b, 9500000)
				}
			}
		}
	}

	return patch
}

func resolveRouteToken(tok string, cm *mapper.CharacterMap) string {
	low := strings.ToLower(strings.TrimSpace(tok))
	switch low {
	case "jc", "j.c.", "jump":
		return "FJump"
	case "hjc", "hj", "sj", "sjc", "highjump", "superjump", "29", "28":
		return "FHighJump"
	case "iad":
		return "AirFDash"
	}
	norm := strings.ReplaceAll(low, " ", "")
	norm = strings.ReplaceAll(norm, "j.5", "j.")
	if sk, ok := cm.InputToSkill[norm]; ok {
		return sk
	}
	return ""
}
