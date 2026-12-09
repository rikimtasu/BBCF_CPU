package ai

import (
	"encoding/json"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"testing"

	"bbcf-ai/internal/bbs"
	"bbcf-ai/internal/bbtools"
	"bbcf-ai/internal/dustloop"
	"bbcf-ai/internal/jonbin"
	"bbcf-ai/internal/mapper"
)

func TestReproducibleCombosAll36(t *testing.T) {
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

	totalRoutes := 0
	okiRoutes := 0
	freeRoutes := 0
	okiFreeRoutes := 0
	charsWithRoutes := 0
	for _, code := range codes {
		scrPath := filepath.Join(vanillaDir, code, "scr_"+code+".bin")
		eaPath := filepath.Join(vanillaDir, code, "scr_"+code+"ea.bin")
		scr, err := bbs.ParseBinaryFile(scrPath)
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
		dl, _ := dustloop.LoadCache(filepath.Join(root, "data", "dustloop", code+".json"))
		prof := LoadProfile(code, filepath.Join(root, "data", "profiles", code+".json"))
		cm := mapper.BuildCharacterMap(code, scr, dl, hbs, prof.InputOverrides)
		db := ExtractMoveDB(code, scr.Bin, eaBin, hbs)

		combos := GenerateReproducibleCombos(db, cm, dl)
		if len(combos) > 0 {
			charsWithRoutes++
			totalRoutes += len(combos)
		}
		// Count routes whose finisher leaves a knockdown/bounce/super ender.
		index := buildReproMoveIndex(db, cm, dl)
		stateTier := make(map[string]int, len(index))
		for _, info := range index {
			stateTier[info.mv.StateName] = okiTierOf(info.mv)
		}
		for _, c := range combos {
			if c.Heat == 0 {
				freeRoutes++
			}
			if stateTier[c.Finisher] >= 2 {
				okiRoutes++
				if c.Heat == 0 {
					okiFreeRoutes++
				}
			}
		}
		for _, c := range combos {
			for _, s := range c.Steps {
				if (s.Motion == "J" || s.Motion == "HJ") && s.Dir != 9 {
					t.Fatalf("%s: %s jump step %s has non-canonical dir=%d (want 9)", code, c.Starter, s.State, s.Dir)
				}
				if s.Motion == "N" && strings.HasPrefix(s.State, "NmlAtk") {
					tail := strings.TrimPrefix(strings.TrimPrefix(s.State, "NmlAtk"), "AIR")
					if len(tail) == 2 && tail[0] >= '1' && tail[0] <= '9' {
						wantDir := int(tail[0] - '0')
						if s.Dir != wantDir {
							t.Fatalf("%s: %s step %s has corrupted dir=%d (want %d)", code, c.Starter, s.State, s.Dir, wantDir)
						}
					}
				}
			}
		}
		// Pick best 0H standing and best 50H standing to log for human audit.
		var best0, best50, bestAir *ReproCombo
		for i := range combos {
			c := &combos[i]
			if c.Target == 0 && c.Heat == 0 && (best0 == nil || c.Damage > best0.Damage) {
				best0 = c
			}
			if c.Target == 0 && c.Heat > 0 && (best50 == nil || c.Damage > best50.Damage) {
				best50 = c
			}
			if c.Target == 2 && c.Heat == 0 && (bestAir == nil || c.Damage > bestAir.Damage) {
				bestAir = c
			}
		}
		fmtRoute := func(c *ReproCombo) string {
			if c == nil {
				return "(none)"
			}
			parts := []string{c.Starter}
			for _, s := range c.Steps {
				parts = append(parts, s.State)
			}
			return strings.Join(parts, " > ")
		}
		d0, d50, dAir := 0, 0, 0
		if best0 != nil {
			d0 = best0.Damage
		}
		if best50 != nil {
			d50 = best50.Damage
		}
		if bestAir != nil {
			dAir = bestAir.Damage
		}
		t.Logf("[%s] routes=%2d | 0H=%4d (%s) | 50H=%4d (%s) | AA=%4d (%s)",
			code, len(combos), d0, fmtRoute(best0), d50, fmtRoute(best50), dAir, fmtRoute(bestAir))
	}
	t.Logf("TOTAL: %d/%d chars have strictly verified reproducible combos (%d routes, %d ending in knockdown-tier okizeme, %d/%d meterless)", charsWithRoutes, len(codes), totalRoutes, okiRoutes, okiFreeRoutes, freeRoutes)
	if charsWithRoutes != len(codes) {
		t.Errorf("expected all %d characters to have verified reproducible combos, got %d", len(codes), charsWithRoutes)
	}
	if totalRoutes < 1300 {
		t.Errorf("expected at least 1300 verified routes after the wider search, got %d", totalRoutes)
	}
	// The paid classes (50H super vs Rapid Cancel lines, both cost 50) are
	// damage-optimized and dilute the overall knockdown-tier ratio, so
	// guard the absolute count (737 at the time of writing, vs 674+ routes
	// at the same metric before RC routes existed) and the meterless
	// population's ratio (unchanged by paid routes).
	if okiRoutes < 700 {
		t.Errorf("expected at least 700 knockdown-tier okizeme routes, got %d", okiRoutes)
	}
	if freeRoutes == 0 || okiFreeRoutes*100 < freeRoutes*18 {
		t.Errorf("expected at least 18%% of meterless routes to end in knockdown-tier okizeme, got %d/%d", okiFreeRoutes, freeRoutes)
	}
}
