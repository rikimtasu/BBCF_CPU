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

		if dmg0 >= 3000 {
			pass3k++
		}
		if dmg50 >= 4000 {
			pass4kMeter++
		}
		if dmgOD >= 4000 {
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

	t.Logf("SUMMARY (%d chars): Meterless>=3000: %d/%d | 50-Heat>=4000: %d/%d | OD+50>=4000: %d/%d",
		len(codes), pass3k, len(codes), pass4kMeter, len(codes), pass4kOD, len(codes))
	if pass3k != len(codes) {
		t.Errorf("expected all %d chars to reach >=3000 meterless damage, got %d/%d", len(codes), pass3k, len(codes))
	}
	if pass4kMeter != len(codes) {
		t.Errorf("expected all %d chars to reach >=4000 50-Heat damage, got %d/%d", len(codes), pass4kMeter, len(codes))
	}
	if pass4kOD != len(codes) {
		t.Errorf("expected all %d chars to reach >=4000 OD+50 damage, got %d/%d", len(codes), pass4kOD, len(codes))
	}
}
