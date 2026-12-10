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

// TestGroundWindowStagger pins the stagger/crumple window rules calibrated
// against Dustloop: Crumple(i) is the crumple duration (Hakumen 6A
// Crumple(29) = "Crumple Duration 29F"), Stagger(i) governs only when no
// Crumple op is set, and non-stagger reactions keep plain hitstun.
func TestGroundWindowStagger(t *testing.T) {
	cases := []struct {
		name string
		mv   GameMove
		want int
	}{
		{"plain hitstun", GameMove{Hitstun: 19}, 19},
		{"stagger reaction uses crumple duration", GameMove{Hitstun: 19, GroundedHitReaction: 2, Stagger: 42, Crumple: 29}, 29},
		{"stagger only uses stagger duration", GameMove{Hitstun: 19, GroundedHitReaction: 2, Stagger: 45}, 45},
		{"crumple below hitstun keeps hitstun", GameMove{Hitstun: 30, GroundedHitReaction: 2, Crumple: 23}, 30},
		{"crumple ignored without stagger reaction", GameMove{Hitstun: 19, GroundedHitReaction: 11, Crumple: 60}, 19},
	}
	for _, tc := range cases {
		if got := groundWindow(&tc.mv); got != tc.want {
			t.Errorf("%s: groundWindow=%d, want %d", tc.name, got, tc.want)
		}
	}
}

// TestDecayStunDustloop pins BBCF's documented flat decay deductions and
// starter-rating consumption (Long 0 / Normal 60 / Short 120 / Very Short
// 240), calibrated against Dustloop frame data (Hakumen 5A raw 2 = Normal,
// Tager 5A raw 1 = Short).
func TestDecayStunDustloop(t *testing.T) {
	cases := []struct{ base, at, want int }{
		{20, 0, 20}, {20, 119, 20}, {20, 120, 18}, {20, 299, 18},
		{20, 300, 15}, {20, 479, 15}, {20, 480, 10}, {20, 659, 10}, {20, 660, 1},
		{12, 480, 2}, {12, 660, 1},
	}
	for _, tc := range cases {
		if got := decayStun(tc.base, tc.at); got != tc.want {
			t.Errorf("decayStun(%d, %d) = %d, want %d", tc.base, tc.at, got, tc.want)
		}
	}
	ratings := map[int]int{0: 0, 2: 60, 1: 120, 3: 240}
	for raw, want := range ratings {
		if got := starterConsumed(raw); got != want {
			t.Errorf("starterConsumed(%d) = %d, want %d", raw, got, want)
		}
	}
}

// TestCounterOverrides pins CH starter property application: CH reaction,
// stagger/crumple durations and knockdown swap the normal-hit properties,
// absent CH ops fall back to the normal values.
func TestCounterOverrides(t *testing.T) {
	mv := &GameMove{
		Hitstun: 20, CounterHitstun: 25, AirUntechable: 30, CounterAirUntechable: 44,
		GroundedHitReaction: 0, CounterGroundedHitReaction: 2, HasCounterGroundedHitReaction: true,
		Stagger: 10, CounterStagger: 52, Crumple: 12, CounterCrumple: 42,
		HardKnockdown: true, CounterHardKnockdown: false, HasCounterHardKnockdown: true,
	}
	got := applyCounterOverrides(mv)
	if got.Hitstun != 25 || got.AirUntechable != 44 {
		t.Errorf("CH stun not applied: %+v", got)
	}
	if got.GroundedHitReaction != 2 || got.Stagger != 52 || got.Crumple != 42 {
		t.Errorf("CH reaction/durations not applied: %+v", got)
	}
	if got.HardKnockdown {
		t.Errorf("CH hard-knockdown override (off) not applied")
	}
	if groundWindow(got) != 42 {
		t.Errorf("CH crumple window=%d, want 42", groundWindow(got))
	}
	// Absent CH ops keep the normal-hit properties.
	plain := applyCounterOverrides(&GameMove{Hitstun: 20, CounterHitstun: 20, GroundedHitReaction: 11, Crumple: 29})
	if plain.GroundedHitReaction != 11 || plain.Crumple != 29 {
		t.Errorf("absent CH ops changed properties: %+v", plain)
	}
}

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
