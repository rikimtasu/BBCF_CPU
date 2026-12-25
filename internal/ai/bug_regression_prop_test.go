package ai

import (
	"math"
	"math/rand/v2"
	"testing"
)

// Property tests encoding historical bug fixes from git history:
// - 616b26f: BBCF documented damage formula (60% ComboRate, P1*cumP2, no SMP on repeated normals, OD 1.10x)
// - e2ac243: BBCF flat hitstun decay (-2@120, -5@300, -10@480, 1@660) + StarterRating consumption
// - 8a18fae: Clamp negative AirPushbackY initial launch velocity upward
// - e7b9407: lateStunNeed bounds
// - 953872f: ParentEntryFrames > 0 never accepted as route starter
// - 0e04e9c / 91ace6a: pruneDominated eliminates strictly dominated routes
func TestPropSimulateComboBBCFFormula(t *testing.T) {
	rng := rand.New(rand.NewPCG(61, 626))
	for trial := 0; trial < 300; trial++ {
		p1 := 70 + rng.IntN(41)  // 70..110
		p2a := 75 + rng.IntN(20) // 75..94
		p2b := 75 + rng.IntN(20) // 75..94
		dmg1 := 200 + rng.IntN(900)
		dmg2 := 300 + rng.IntN(1200)
		useOD := rng.IntN(2) == 1
		repeatNormal := rng.IntN(2) == 1

		db := &MoveDB{
			Moves: map[string]*GameMove{
				"NmlAtk5B": {
					StateName: "NmlAtk5B",
					Kind:      KindGroundNormal,
					Hits: []HitSpec{{
						Damage:    dmg1,
						AttackP1:  p1,
						AttackP2:  p2a,
						SMP:       80,
						MinDmgPct: 10,
					}},
				},
				"Spec236A": {
					StateName: "Spec236A",
					Kind:      KindGroundSpecial,
					Hits: []HitSpec{{
						Damage:    dmg2,
						AttackP1:  100,
						AttackP2:  p2b,
						SMP:       80,
						MinDmgPct: 10,
					}},
				},
			},
		}

		steps := []ComboStep{{Skill: "NmlAtk5B"}}
		if useOD {
			steps = append(steps, ComboStep{Skill: "OD"})
		}
		if repeatNormal {
			// Repeated normal MUST NOT apply SMP (commit 616b26f).
			steps = append(steps, ComboStep{Skill: "NmlAtk5B"})
		} else {
			// Repeated special MUST apply SMP on its 2nd use.
			steps = append(steps, ComboStep{Skill: "Spec236A"}, ComboStep{Skill: "Spec236A"})
		}

		sim := SimulateCombo(db, steps)
		if sim == nil {
			t.Fatalf("trial %d: SimulateCombo returned nil", trial)
		}

		// Compute reference BBCF damage directly.
		want := dmg1 // hit 1: scale 1.0 (before OD)
		initP1 := float64(p1) / 100.0
		cumP2 := float64(p2a) / 100.0
		odMult := 1.0
		if useOD {
			odMult = 1.10
		}
		if repeatNormal {
			sc := math.Max(0.10, 0.60*initP1*cumP2) * odMult
			want += max(1, int(math.Floor(float64(dmg1)*sc)))
		} else {
			sc2 := math.Max(0.10, 0.60*initP1*cumP2) * odMult
			want += max(1, int(math.Floor(float64(dmg2)*sc2)))
			cumP2 *= float64(p2b) / 100.0
			sc3 := math.Max(0.10, 0.60*initP1*cumP2*0.80) * odMult
			want += max(1, int(math.Floor(float64(dmg2)*sc3)))
		}
		if sim.TotalDamage != want {
			t.Fatalf("trial %d (OD=%v repeatNormal=%v): got TotalDamage=%d, want %d", trial, useOD, repeatNormal, sim.TotalDamage, want)
		}
	}
}

func TestPropHitstunDecayExhaustive(t *testing.T) {
	for stun := 0; stun <= 80; stun++ {
		prev := decayStun(stun, 0)
		for elapsed := 0; elapsed <= 800; elapsed++ {
			got := decayStun(stun, elapsed)
			if got < 0 {
				t.Fatalf("decayStun(%d, %d) = %d < 0", stun, elapsed, got)
			}
			if got > prev {
				t.Fatalf("decayStun non-monotonic in elapsed: decayStun(%d,%d)=%d > decayStun(%d,%d)=%d",
					stun, elapsed, got, stun, elapsed-1, prev)
			}
			prev = got
			if stun > 0 {
				var want int
				switch {
				case elapsed >= 660:
					want = 1
				case elapsed >= 480:
					want = max(1, stun-10)
				case elapsed >= 300:
					want = max(1, stun-5)
				case elapsed >= 120:
					want = max(1, stun-2)
				default:
					want = stun
				}
				if got != want {
					t.Fatalf("decayStun(%d, %d) = %d, want %d", stun, elapsed, got, want)
				}
			}
		}
	}
}

func TestPropInitialLaunchVelocityUpward(t *testing.T) {
	rng := rand.New(rand.NewPCG(8, 18))
	for trial := 0; trial < 200; trial++ {
		airY := -50000 + rng.IntN(100000)
		mv := &GameMove{AirPushbackY: airY}
		vel := initialLaunchVelocityY(mv, 24000)
		if vel <= 0 {
			t.Fatalf("initialLaunchVelocityY(AirPushbackY=%d) = %d <= 0 (must launch upward)", airY, vel)
		}
	}
}

func TestPropLateStunNeedBounds(t *testing.T) {
	rng := rand.New(rand.NewPCG(7, 9407))
	for trial := 0; trial < 500; trial++ {
		curStartup := 4 + rng.IntN(20)
		nextStartup := 4 + rng.IntN(20)
		margin := 1 + rng.IntN(6)
		entry := rng.IntN(40)
		lc := lateCancel{Frame: entry, Buffered: rng.IntN(2) == 1}
		delay, need := lateStunNeed(lc, curStartup, nextStartup, margin)
		if delay < 0 {
			t.Fatalf("trial %d: negative delay=%d", trial, delay)
		}
		if need < delay+nextStartup {
			t.Fatalf("trial %d: need=%d < delay(%d)+nextStartup(%d)", trial, need, delay, nextStartup)
		}
	}
}

func TestPropParentEntryNeverStarter(t *testing.T) {
	mv := &GameMove{
		StateName:         "Mai236A",
		Kind:              KindGroundSpecial,
		ExecMotion:        "236",
		ExecDir:           5,
		ExecBtn:           16,
		StartupFrames:     8,
		TotalFrames:       28,
		ParentEntryFrames: 5,
		Hitstun:           20,
		TotalRawDamage:    600,
		Hits:              []HitSpec{{Damage: 600, AttackP1: 100, AttackP2: 85, MinDmgPct: 10}},
	}
	db := &MoveDB{
		Moves:     map[string]*GameMove{"Mai236A": mv},
		MoveOrder: []string{"Mai236A"},
	}
	index := map[string]*reproMoveInfo{
		"Mai236A": {mv: mv, startup: 8, reachMaxX: 150000, reachMaxY: 150000},
	}
	if _, _, ok := verifyReproducibleCombo(db, index, []string{"Mai236A", "Mai236A"}, 0, 0, nil, false, false); ok {
		t.Fatal("move with ParentEntryFrames > 0 was accepted as route starter")
	}
}

func TestPropMergeDustloopFirstPrunesDominated(t *testing.T) {
	rng := rand.New(rand.NewPCG(4, 90))
	for trial := 0; trial < 100; trial++ {
		freeDmg := 1500 + rng.IntN(2000)
		weakPaidDmg := freeDmg - rng.IntN(500) // strictly dominated by 0H route
		strongPaidDmg := freeDmg + 200 + rng.IntN(1000)
		routes := []ReproCombo{
			{Starter: "NmlAtk5B", Target: 0, Heat: 0, Damage: freeDmg, Hits: 4, Finisher: "SpecA"},
			{Starter: "NmlAtk5B", Target: 0, Heat: 50, Damage: weakPaidDmg, Hits: 4, Finisher: "SuperA"},
			{Starter: "NmlAtk5B", Target: 0, Heat: 100, Damage: strongPaidDmg, Hits: 6, Finisher: "SuperB"},
		}
		merged := mergeDustloopFirst(nil, routes)
		if len(merged) == 0 {
			t.Fatalf("trial %d: lost the free route", trial)
		}
		for _, r := range merged {
			if r.Heat == 50 && r.Damage == weakPaidDmg {
				t.Fatalf("trial %d: dominated 50H route (%d dmg <= 0H %d dmg) was not pruned", trial, weakPaidDmg, freeDmg)
			}
		}
	}
}
