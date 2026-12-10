package ai

import (
	"encoding/json"
	"os"
	"path/filepath"
	"sort"
	"testing"

	"bbcf-ai/internal/bbtools"
	"bbcf-ai/internal/jonbin"
)

// TestSimulateComboDustloopExample pins SimulateCombo to Dustloop's
// documented worked example (BBCF/Damage): Hakumen 5C (1100, P1 100,
// P2 92) > j.214C (2500, P1 90, P2 92) > 5C must total 1100+1380+558=3038
// under Base x 60% ComboRate x P1 x cumulative P2. The repeated normal
// takes no same-move proration.
func TestSimulateComboDustloopExample(t *testing.T) {
	db := &MoveDB{Code: "ha", Moves: map[string]*GameMove{
		"NmlAtk5C": {SkillName: "NmlAtk5C", Kind: KindGroundNormal,
			Hits: []HitSpec{{Damage: 1100, AttackP1: 100, AttackP2: 92, MinDmgPct: 10, SMP: 85}}},
		"j214C": {SkillName: "j214C", Kind: KindAirSpecial,
			Hits: []HitSpec{{Damage: 2500, AttackP1: 90, AttackP2: 92, MinDmgPct: 15, SMP: 85}}},
	}}
	got := SimulateCombo(db, []ComboStep{{Skill: "NmlAtk5C"}, {Skill: "j214C"}, {Skill: "NmlAtk5C"}})
	if got == nil || got.TotalDamage != 3038 {
		t.Fatalf("Dustloop example: got %+v, want total 3038", got)
	}
	if got.Steps[1].StepDamage != 1380 || got.Steps[2].StepDamage != 558 {
		t.Fatalf("Dustloop example steps: %+v", got.Steps)
	}
}

// TestSimulateComboJinRoute45Partial pins the first four steps of Jin's
// 2B > 5C > 2C > 3C route to the in-game observed 1673 damage (training
// screenshot): 600 + 367 + 379 + 327 under the documented formula.
func TestSimulateComboJinRoute45Partial(t *testing.T) {
	hit := func(dmg, p1, p2 int) []HitSpec {
		return []HitSpec{{Damage: dmg, AttackP1: p1, AttackP2: p2, MinDmgPct: 10, SMP: 85}}
	}
	db := &MoveDB{Code: "jn", Moves: map[string]*GameMove{
		"NmlAtk2B": {SkillName: "NmlAtk2B", Kind: KindGroundNormal, Hits: hit(600, 90, 85)},
		"NmlAtk5C": {SkillName: "NmlAtk5C", Kind: KindGroundNormal, Hits: hit(800, 100, 89)},
		"NmlAtk2C": {SkillName: "NmlAtk2C", Kind: KindGroundNormal, Hits: hit(930, 90, 89)},
		"NmlAtk3C": {SkillName: "NmlAtk3C", Kind: KindGroundNormal, Hits: hit(900, 90, 89)},
	}}
	got := SimulateCombo(db, []ComboStep{{Skill: "NmlAtk2B"}, {Skill: "NmlAtk5C"}, {Skill: "NmlAtk2C"}, {Skill: "NmlAtk3C"}})
	if got == nil || got.TotalDamage != 1673 {
		t.Fatalf("Jin partial: got %+v, want total 1673", got)
	}
}

func TestGameDataCombosAll36(t *testing.T) {
	root := filepath.Join("..", "..")
	vanillaDir := filepath.Join(root, "work", "vanilla")
	entries, err := os.ReadDir(vanillaDir)
	if err != nil {
		t.Skipf("vanilla unpacked scripts not present: %v", err)
	}

	var codes []string
	for _, e := range entries {
		if e.IsDir() && len(e.Name()) == 2 {
			codes = append(codes, e.Name())
		}
	}
	sort.Strings(codes)
	if len(codes) == 0 {
		t.Skip("no unpacked character scripts found")
	}

	pass3k := 0
	pass4kMeter := 0
	pass4kOD := 0

	for _, code := range codes {
		scrPath := filepath.Join(vanillaDir, code, "scr_"+code+".bin")
		eaPath := filepath.Join(vanillaDir, code, "scr_"+code+"ea.bin")
		rawScr, err := os.ReadFile(scrPath)
		if err != nil {
			t.Fatalf("%s: read scr: %v", code, err)
		}
		scrBin, err := bbtools.ParseBinary(rawScr)
		if err != nil {
			t.Fatalf("%s: parse scr: %v", code, err)
		}
		var eaBin *bbtools.BinScript
		if rawEA, err := os.ReadFile(eaPath); err == nil {
			eaBin, _ = bbtools.ParseBinary(rawEA)
		}
		var hbs map[string]jonbin.Envelope
		if rawHB, err := os.ReadFile(filepath.Join(root, "data", "hitboxes", code+".json")); err == nil {
			_ = json.Unmarshal(rawHB, &hbs)
		}

		db := ExtractMoveDB(code, scrBin, eaBin, hbs)
		if code == "rg" && db.Moves["NmlAtk5D"].StateName != "NmlAtk5D" {
			t.Fatal("Ragna's story-only action replaced his regular 5D")
		}
		plan := GenerateCombos(db)

		dmg0, dmg50, dmgOD := 0, 0, 0
		not0, not50, notOD := "(none)", "(none)", "(none)"
		if plan.BestMeterless != nil {
			dmg0 = plan.BestMeterless.TotalDamage
			not0 = plan.BestMeterless.Notation()
		}
		if plan.BestMeter50 != nil {
			dmg50 = plan.BestMeter50.TotalDamage
			not50 = plan.BestMeter50.Notation()
		}
		if plan.BestMeterOD != nil {
			dmgOD = plan.BestMeterOD.TotalDamage
			notOD = plan.BestMeterOD.Notation()
		}

		// Bars recalibrated for the documented damage formula (60% combo
		// rate x P1 x cumulative P2): the old invented step curve inflated
		// follow-up damage ~1.5x, so the previous 3000/3700/4000 bars no
		// longer describe any real route. Observed minima after the fix:
		// meterless 2430 (jb), 50H 2772 (tb), OD 3151 (iz).
		if dmg0 >= 2400 {
			pass3k++
		}
		if dmg50 >= 2700 {
			pass4kMeter++
		}
		if dmgOD >= 3100 {
			pass4kOD++
		}

		t.Logf("[%s] 0-Heat=%4d | 50-Heat=%4d | OD+50=%4d | launcher=%-10s | edges=%2d",
			code, dmg0, dmg50, dmgOD, plan.BestLauncher, len(plan.TempEdges))
		t.Logf("     0H: %s", not0)
		t.Logf("    50H: %s", not50)
		if dmgOD > dmg50 {
			t.Logf("    ODH: %s", notOD)
		}
	}

	t.Logf("SUMMARY (%d chars): Meterless>=2400: %d/%d | 50-Heat>=2700: %d/%d | OD+50>=3100: %d/%d",
		len(codes), pass3k, len(codes), pass4kMeter, len(codes), pass4kOD, len(codes))
	if pass3k != len(codes) {
		t.Errorf("expected all %d chars to reach >=2400 meterless damage, got %d/%d", len(codes), pass3k, len(codes))
	}
	if pass4kMeter != len(codes) {
		t.Errorf("expected all %d chars to reach >=2700 50-Heat damage, got %d/%d", len(codes), pass4kMeter, len(codes))
	}
	if pass4kOD != len(codes) {
		t.Errorf("expected all %d chars to reach >=3100 OD+50 damage, got %d/%d", len(codes), pass4kOD, len(codes))
	}
}
