package ai

import "testing"

func TestLateCancelOf(t *testing.T) {
	m := &GameMove{
		SkillName:         "NmlAtk2B",
		HitOrBlockCancels: []string{"NmlAtk5D"},
		LateCancels:       map[string]int{"NmlAtk5A": 20, "NmlAtk2A": 20, "NmlAtk5D": 20, "NmlAtk3C": 20},
		LateBuffered:      map[string]bool{"NmlAtk2A": true, "NmlAtk5A": true},
	}
	if lc, ok := lateCancelOf(m, "NmlAtk2A", "NmlAtk2A"); !ok || lc.Frame != 20 || !lc.Buffered {
		t.Errorf("2A late = %+v,%t want {20 true},true", lc, ok)
	}
	if lc, ok := lateCancelOf(m, "NmlAtk3C", "NmlAtk3C"); !ok || lc.Buffered {
		t.Errorf("3C late = %+v,%t want unbuffered", lc, ok)
	}
	if _, ok := lateCancelOf(m, "NmlAtk5D", "NmlAtk5D"); ok {
		t.Error("5D has a regular cancel and must keep normal timing")
	}
	if _, ok := lateCancelOf(m, "NmlAtk6A", "NmlAtk6A"); ok {
		t.Error("6A is not a late-cancel target")
	}
	if got := lateCancelTargets(m.LateCancels); len(got) != 4 || got[0] != "NmlAtk2A" || got[3] != "NmlAtk5D" {
		t.Errorf("targets = %v", got)
	}
}

// Alias late targets must export under the executed state name: routes
// carry StateName (Mai com1_2nd_4NOT executes com1_2nd), and the loader
// safety filter matches late presses by that name.
func TestExportedLateTargetsCanonicalizeStateNames(t *testing.T) {
	db := &MoveDB{Moves: map[string]*GameMove{
		"com1_2nd_4NOT": {SkillName: "com1_2nd_4NOT", StateName: "com1_2nd"},
		"com1_2nd_B":    {SkillName: "com1_2nd_B", StateName: "com1_2nd"},
		"NmlAtk2A":      {SkillName: "NmlAtk2A", StateName: "NmlAtk2A"},
	}}
	m := &GameMove{LateCancels: map[string]int{"com1_2nd_4NOT": 10, "com1_2nd_B": 12, "NmlAtk2A": 9, "Mystery": 5}}
	got := exportedLateTargets(db, m)
	want := []string{"Mystery", "NmlAtk2A", "com1_2nd"}
	if len(got) != len(want) {
		t.Fatalf("targets = %v, want %v", got, want)
	}
	for i := range want {
		if got[i] != want[i] {
			t.Fatalf("targets = %v, want %v", got, want)
		}
	}
}

// Hakumen 2B (startup 7, hitstun 19) > 2A (startup 6) via the frame-20
// buffered entry connects on the last stun frame (Dustloop BnB 2B > 2A >
// 6A > 6B). One extra frame of startup, or an unbuffered entry with the
// normal 2F margin, must not fit.
func TestLateStunNeed(t *testing.T) {
	buf := lateCancel{Frame: 20, Buffered: true}
	if d, need := lateStunNeed(buf, 7, 6, 2); d != 13 || need != 19 {
		t.Errorf("buffered need = %d,%d want 13,19", d, need)
	}
	if _, need := lateStunNeed(buf, 7, 7, 2); need <= 19 {
		t.Errorf("7F follow-up need %d must exceed 19F stun", need)
	}
	if _, need := lateStunNeed(lateCancel{Frame: 20}, 7, 6, 2); need != 21 {
		t.Errorf("unbuffered need = %d want 21", need)
	}
	if f := lateMinFrame(buf); f != 19 {
		t.Errorf("buffered min frame = %d want 19", f)
	}
	if f := lateMinFrame(lateCancel{Frame: 20}); f != 21 {
		t.Errorf("unbuffered min frame = %d want 21", f)
	}
}
