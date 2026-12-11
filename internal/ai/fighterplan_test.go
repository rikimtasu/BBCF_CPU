package ai

import (
	"fmt"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"testing"

	"bbcf-ai/internal/bbs"
	"bbcf-ai/internal/mapper"
)

func TestFighterFrameWindows(t *testing.T) {
	if got := fixedActiveSpan("4(11)5"); got != 20 {
		t.Fatalf("included recovery inside Susano'o 6B: %d", got)
	}
	for _, unknown := range []string{"until landing", "4~11", "2(900)3"} {
		if fixedActiveSpan(unknown) != 0 {
			t.Errorf("assumed fixed recovery for %q", unknown)
		}
	}
}

func TestNativeSwordRange(t *testing.T) {
	// A steeply angled sword has a large Y minimum. The PAC must preserve both
	// that lane and its positive in-range weight when the DLL yields to BBScript.
	r := [6]int{300000, 700000, 400000, 1200000, 500, 10}
	sk := &bbs.SkillBlock{Name: "NmlAtk2D", HasRange: true, RangeVals: r}
	script := &bbs.Script{Skills: []*bbs.SkillBlock{sk}}
	cm := &mapper.CharacterMap{Code: "ny"}
	move := &GameMove{Kind: KindGroundNormal, RecoveryFrames: 34}
	plan := &CharComboPlan{DB: &MoveDB{Moves: map[string]*GameMove{sk.Name: move}}}
	patch := GeneratePatch(script, cm, nil, nil, plan).SkillPatches[sk.Name]
	r[5] = 0
	if patch == nil || patch.SetRange == nil || *patch.SetRange != r ||
		patch.SetBasePriority == nil || *patch.SetBasePriority <= 0 {
		t.Fatalf("native 2D lost its zoning window or priority: %+v", patch)
	}
}

func TestOKISelection(t *testing.T) {
	cases := []struct {
		mv   *GameMove
		want int
	}{
		{&GameMove{Kind: KindGroundNormal, HardKnockdown: true}, 3},
		{&GameMove{Kind: KindGroundSpecial, Wallbounce: true}, 2},
		{&GameMove{Kind: KindGroundSpecial, Groundbounce: true}, 2},
		{&GameMove{Kind: KindGroundNormal, Restand: true}, 2},
		{&GameMove{Kind: KindGroundSuper}, 2},
		{&GameMove{Kind: KindAirNormal}, 0},
		{&GameMove{Kind: KindGroundNormal}, 1},
		{nil, 0},
	}
	for i, c := range cases {
		if got := okiTierOf(c.mv); got != c.want {
			t.Errorf("case %d: okiTierOf() = %d, want %d", i, got, c.want)
		}
	}
	if !preferOKIRoute(4000, 1, 3900, 3) {
		t.Error("3900-damage HKD route should beat a 4000-damage standing ender")
	}
	if preferOKIRoute(4000, 1, 3700, 3) {
		t.Error("3700 is more than 5% below the 4000 maximum and must not win")
	}
	if !preferOKIRoute(2000, 0, 1950, 2) {
		t.Error("1950-damage knockdown route should beat a 2000-damage air ender (120 floor)")
	}
	if preferOKIRoute(4000, 3, 4000, 3) {
		t.Error("same tier must not replace the maximum-damage route")
	}
	if preferOKIRoute(4000, 2, 3950, 2) {
		t.Error("equal tier must not replace the maximum-damage route")
	}
}

type exportedMove struct {
	lastActive, lastFrame int
	dir, btn              int
	heat                  int
	late                  map[string]bool
}

// allowsLate reports whether state is a listed late gatling of mv that is
// still pressed before mv's last frame.
func (mv exportedMove) allowsLate(state string, frame int) bool {
	return mv.late[state] && frame <= mv.lastFrame
}

func TestExportedFighterPlansValid(t *testing.T) {
	files, err := filepath.Glob(filepath.Join("..", "..", "dist", "fighters", "??.tsv"))
	if err != nil || len(files) == 0 {
		t.Skipf("exported fighter plans not present: %v", err)
	}
	routes := 0
	for _, path := range files {
		raw, err := os.ReadFile(path)
		if err != nil {
			t.Fatal(err)
		}
		moves := map[string]exportedMove{}
		for _, line := range strings.Split(string(raw), "\n") {
			f := strings.Split(line, "\t")
			if len(f) < 11 || f[0] != "M" {
				continue
			}
			mv := exportedMove{}
			if _, e := fmt.Sscanf(strings.Join(f[2:11], " "), "%d %d %d %d %d %d %d %d %d",
				new(int), &mv.lastActive, &mv.lastFrame, new(int), &mv.dir, &mv.btn, new(int), new(int), new(int)); e != nil {
				t.Fatalf("%s: malformed M row %q", path, line)
			}
			for _, tag := range f[11:] {
				if strings.HasPrefix(tag, "late:") {
					mv.late = map[string]bool{}
					for _, s := range strings.Split(strings.TrimPrefix(tag, "late:"), ",") {
						mv.late[s] = true
					}
				}
				if strings.HasPrefix(tag, "heat:") {
					if n, e := strconv.Atoi(strings.TrimPrefix(tag, "heat:")); e == nil {
						mv.heat = n
					}
				}
			}
			moves[f[1]] = mv
		}
		for _, line := range strings.Split(string(raw), "\n") {
			f := strings.Split(line, "\t")
			if len(f) < 9 || f[0] != "C" {
				continue
			}
			routes++
			starter, heat, dmg := f[1], atoi(f[3]), atoi(f[4])
			prev, ok := moves[starter]
			if !ok {
				t.Fatalf("%s: starter %s has no move row", path, starter)
			}
			if f[7] != "-" {
				sum := 0
				for _, s := range strings.Split(f[7], ",") {
					sum += atoi(s)
				}
				if sum != dmg {
					t.Fatalf("%s: %s stepDamage sums to %d, route damage is %d", path, starter, sum, dmg)
				}
			}
			heatSum := 0
			for _, tok := range f[8:] {
				if strings.HasPrefix(tok, "room:") {
					if atoi(strings.TrimPrefix(tok, "room:")) <= 0 {
						t.Fatalf("%s: invalid wall room %q", path, tok)
					}
					continue
				}
				if strings.HasPrefix(tok, "contact:") {
					p := strings.Split(tok, ":")
					if len(p) != 4 || atoi(p[1]) < 0 || atoi(p[1]) > atoi(p[2]) || atoi(p[2]) > atoi(p[3]) || atoi(p[3]) <= 0 {
						t.Fatalf("%s: %s invalid starter contact interval %q", path, starter, tok)
					}
					continue
				}
				if strings.HasPrefix(tok, "carry:") || tok == "ch" || tok == "corner" || tok == "minerva" {
					continue
				}
				parts := strings.Split(tok, ":")
				if len(parts) != 5 {
					t.Fatalf("%s: malformed step %q", path, tok)
				}
				state, motion, dir, btn, minFrame := parts[0], parts[1], atoi(parts[2]), atoi(parts[3]), atoi(parts[4])
				if prev.lastActive > 0 && minFrame > prev.lastActive && !prev.allowsLate(state, minFrame) {
					t.Fatalf("%s: %s step %s pressed at frame %d after previous active window %d", path, starter, state, minFrame, prev.lastActive)
				}
				if motion == "J" || motion == "HJ" {
					prev = exportedMove{}
					continue
				}
				if motion == "RC" {
					if btn != 112 {
						t.Fatalf("%s: %s RC step presses button %d, want 112 (A+B+C)", path, starter, btn)
					}
					heatSum += 50
					prev = exportedMove{}
					continue
				}
				if motion == "OD" {
					if btn != 240 {
						t.Fatalf("%s: %s OD step presses button %d, want 240 (A+B+C+D)", path, starter, btn)
					}
					prev = exportedMove{}
					continue
				}
				if motion == "LK" {
					if state != "Link" || btn != 0 {
						t.Fatalf("%s: %s link step is %s button %d, want Link with no press", path, starter, state, btn)
					}
					prev = exportedMove{}
					continue
				}
				if motion == "66" {
					if state != "ShortDash" {
						t.Fatalf("%s: %s dash step has state %s, want ShortDash", path, starter, state)
					}
					prev = exportedMove{}
					continue
				}
				mv, ok := moves[state]
				if !ok {
					t.Fatalf("%s: %s step %s has no move row", path, starter, state)
				}
				if mv.btn != 0 && mv.btn != btn {
					t.Fatalf("%s: %s step %s presses button %d, row registers %d", path, starter, state, btn, mv.btn)
				}
				if motion == "N" && mv.btn != 0 && mv.dir != dir {
					t.Fatalf("%s: %s step %s presses dir %d, row registers %d", path, starter, state, dir, mv.dir)
				}
				heatSum += mv.heat
				prev = mv
			}
			if heatSum != heat {
				t.Fatalf("%s: %s steps spend %d Heat, route declares %d", path, starter, heatSum, heat)
			}
		}
	}
	if routes < 1300 {
		t.Fatalf("exported route count dropped to %d", routes)
	}
}

func atoi(s string) int {
	n, _ := strconv.Atoi(s)
	return n
}

func TestPilotBuildKeepsOtherFighters(t *testing.T) {
	p := filepath.Join(t.TempDir(), "fighters.tsv")
	for _, rows := range []string{"# header\naz\told\nrg\tkeep\n", "# header\naz\tnew1\naz\tnew2\n"} {
		if err := writeRosterTSV(p, rows); err != nil {
			t.Fatal(err)
		}
	}
	got, err := os.ReadFile(p)
	if err != nil || string(got) != "# header\naz\tnew1\naz\tnew2\nrg\tkeep\n" {
		t.Fatalf("after pilot build: %q (%v)", got, err)
	}
}
