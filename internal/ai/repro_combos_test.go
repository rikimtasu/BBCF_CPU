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

func loadReproTestData(t *testing.T, code string) (*MoveDB, *mapper.CharacterMap, *dustloop.CharacterData) {
	t.Helper()
	root := filepath.Join("..", "..")
	vanillaDir := filepath.Join(root, "work", "vanilla", code)
	scr, err := bbs.ParseBinaryFile(filepath.Join(vanillaDir, "scr_"+code+".bin"))
	if err != nil {
		t.Fatalf("%s: parse scr: %v", code, err)
	}
	var eaBin *bbtools.BinScript
	if rawEA, err := os.ReadFile(filepath.Join(vanillaDir, "scr_"+code+"ea.bin")); err == nil {
		eaBin, _ = bbtools.ParseBinary(rawEA)
	}
	var hbs map[string]jonbin.Envelope
	if rawHB, err := os.ReadFile(filepath.Join(root, "data", "hitboxes", code+".json")); err == nil {
		_ = json.Unmarshal(rawHB, &hbs)
	}
	dl, _ := dustloop.LoadCache(filepath.Join(root, "data", "dustloop", code+".json"))
	prof := LoadProfile(code, filepath.Join(root, "data", "profiles", code+".json"))
	cm := mapper.BuildCharacterMap(code, scr, dl, hbs, prof.InputOverrides)
	return ExtractMoveDB(code, scr.Bin, eaBin, hbs), cm, dl
}

func TestTagerSledgehammerMovement(t *testing.T) {
	if _, err := os.Stat(filepath.Join("..", "..", "work", "vanilla", "tg", "scr_tg.bin")); os.IsNotExist(err) {
		t.Skipf("Tager's vanilla script not present: %v", err)
	}
	db, cm, dl := loadReproTestData(t, "tg")
	if db.RunStartSpeed != 0 || db.AirJumpCount != 0 {
		t.Fatalf("Tager should have neither a run nor an air jump, got speed=%d jumps=%d", db.RunStartSpeed, db.AirJumpCount)
	}
	if got := db.Moves["RollingAttack"].ForwardMoveX; got != 100000 {
		t.Errorf("A Sledgehammer moves %d units before contact, want the scripted 100000", got)
	}
	index := buildReproMoveIndex(db, cm, dl)
	if _, _, ok := VerifyReproducibleCombo(db, index, []string{"NmlAtk5A", "NmlAtk5B", "NmlAtk3C"}, 0, 0); !ok {
		t.Fatal("5A > 5B > 3C should verify from a standing target")
	}
	// With 3C's scripted 19000 launch, the low grounded launch reaches the
	// floor in this gravity model before Sledge's frame 20. An already airborne
	// target has enough height; the scripted forward movement still applies.
	if _, _, ok := VerifyReproducibleCombo(db, index, []string{"NmlAtk3C", "RollingAttack"}, 2, 0); !ok {
		t.Fatal("3C > A Sledgehammer should verify at the airborne starter height")
	}
}

func TestRagnaTrainingDropPrefixes(t *testing.T) {
	if _, err := os.Stat(filepath.Join("..", "..", "work", "vanilla", "rg", "scr_rg.bin")); os.IsNotExist(err) {
		t.Skip("Ragna vanilla script not present")
	}
	db, cm, dl := loadReproTestData(t, "rg")
	index := buildReproMoveIndex(db, cm, dl)
	// All three prefixes lost the combo in Training on a standing Ragna.
	for _, seq := range [][]string{
		{"NmlAtk5A", "NmlAtk2C"}, {"NmlAtk2A", "NmlAtk2C"},
		{"NmlAtk3C", "FJump", "NmlAtkAIR5A"},
	} {
		if _, _, ok := VerifyReproducibleCombo(db, index, seq, 0, 0); ok {
			t.Errorf("accepted dropped standing prefix %v", seq)
		}
	}
	if frame := finalHitFrame(db.Moves["NmlAtk6C"], cm.Skills["NmlAtk6C"].Move); frame != 26 {
		t.Errorf("6C's launching hit opens on frame 26, got %d", frame)
	}
	if _, _, ok := VerifyReproducibleCombo(db, index, []string{"NmlAtk5A", "NmlAtk5B"}, 0, 0); !ok {
		t.Error("lost the faster 5A > 5B conversion")
	}
	var end reproEnd
	if _, _, ok := verifyReproducibleCombo(db, index, []string{"NmlAtk3C", "AntiAirC"}, 0, 0, &end, false, false); !ok ||
		end.minX > 91466 || end.maxX < 91466 || end.maxX >= 406645 {
		t.Errorf("3C > 623C should fit the logged close spacing, not the approach distance: %+v", end)
	}
	ground := []string{"NmlAtk5A", "NmlAtk2A", "NmlAtk2B", "NmlAtk5B", "NmlAtk5C", "NmlAtk5D"}
	if _, _, ok := verifyReproducibleCombo(db, index, ground, 0, 0, &end, false, false); !ok || end.minWallRoom <= 0 {
		t.Errorf("midscreen 5A conversion should reserve room for its pushback: %+v", end)
	}
	if _, _, ok := verifyReproducibleCombo(db, index, ground, 0, 0, nil, false, true); ok {
		t.Error("the same string should not fit against a flush wall")
	}
}

func TestEsTrainingDropPrefixes(t *testing.T) {
	if _, err := os.Stat(filepath.Join("..", "..", "work", "vanilla", "es", "scr_es.bin")); os.IsNotExist(err) {
		t.Skip("Es vanilla script not present")
	}
	db, cm, dl := loadReproTestData(t, "es")
	index := buildReproMoveIndex(db, cm, dl)
	// Real Training Mode drops logged in BBCF loader.log:
	// - AntiAir (623C) > OD > UltimateAssaultOD (rising DP cannot OD-cancel)
	// - AntiAir (623C) > RC > grounded 2C (attacker is airborne after DP RC)
	// - Assault (214C) > Assault_2nd (Crest-only follow-up unavailable unbuffed)
	// - 5A > 2A > 5B > 2C midscreen (pushback pushes out of 2C reach)
	// - 2C > UltimateAssault on airborne launch (lunging super whiffs under)
	for _, tc := range []struct {
		seq    []string
		target int
		heat   int
	}{
		{[]string{"AntiAir", "OD", "UltimateAssaultOD"}, 0, 50},
		{[]string{"NmlAtk2C", "AntiAir", "OD", "UltimateAssaultOD"}, 0, 50},
		{[]string{"AntiAir", "RC", "NmlAtk2C"}, 0, 50},
		{[]string{"Assault", "Assault_2nd"}, 0, 0},
		{[]string{"NmlAtk5A", "NmlAtk2A", "NmlAtk5B", "NmlAtk2C"}, 0, 0},
		{[]string{"NmlAtk2C", "UltimateAssault"}, 2, 50},
	} {
		if _, _, ok := VerifyReproducibleCombo(db, index, tc.seq, tc.target, tc.heat); ok {
			t.Errorf("accepted dropped Es prefix %v (target=%d heat=%d)", tc.seq, tc.target, tc.heat)
		}
	}
	// Crisp, rock-solid Es midscreen conversions must still verify.
	for _, seq := range [][]string{
		{"NmlAtk5B", "NmlAtk5C", "NmlAtk3C", "AntiAir"},
		{"NmlAtk2C", "NmlAtk5C", "NmlAtk3C", "AntiAir"},
	} {
		if _, _, ok := VerifyReproducibleCombo(db, index, seq, 0, 0); !ok {
			t.Errorf("lost reliable Es midscreen route %v", seq)
		}
	}
}

// The defender's hurtbox front extends ~60,000 units toward the attacker
// (median hurtbox width 122k-129k in the collision PACs). A follow-up whose
// hitbox near edge is 210,000 from the attacker's center therefore connects
// at a center separation of 154,000, as starters repeatedly did in Training
// (confirmDx=110057 against a 140,000 nominal near edge).
func TestNearEdgeHurtboxWidth(t *testing.T) {
	starter := &GameMove{
		SkillName: "NmlAtk5B", StateName: "NmlAtk5B", Kind: KindGroundNormal,
		HasValidExec: true, ExecMotion: "N", ExecDir: 5, ExecBtn: 32,
		HasHitbox: true, ReachMaxX: 200000, ReachMaxY: 500000,
		StartupFrames: 8, TotalFrames: 20, Hitstun: 20, AirUntechable: 20, AttackLevel: 1,
		HitOrBlockCancels: []string{"NmlAtk5C"},
		TotalRawDamage:    660, Hits: []HitSpec{{Damage: 660, AttackP1: 80, AttackP2: 85}},
	}
	finisher := &GameMove{
		SkillName: "NmlAtk5C", StateName: "NmlAtk5C", Kind: KindGroundNormal,
		HasValidExec: true, ExecMotion: "N", ExecDir: 5, ExecBtn: 64,
		HasHitbox: true, ReachMinX: 210000, ReachMaxX: 300000, ReachMaxY: 500000,
		StartupFrames: 12, TotalFrames: 30, Hitstun: 19, AirUntechable: 19, AttackLevel: 4,
		TotalRawDamage: 900, Hits: []HitSpec{{Damage: 900, AttackP1: 80, AttackP2: 92}},
	}
	db := &MoveDB{Code: "test", MoveOrder: []string{starter.SkillName, finisher.SkillName},
		Moves: map[string]*GameMove{starter.SkillName: starter, finisher.SkillName: finisher}}
	index := buildReproMoveIndex(db, nil, nil)
	// Nominal starter contact 120000 + starter pushback (lvl1 table 34000)
	// leaves the finisher edge at 154000 center separation.
	if _, _, ok := VerifyReproducibleCombo(db, index, []string{"NmlAtk5B", "NmlAtk5C"}, 0, 0); !ok {
		t.Fatal("near-edge hitbox should connect through the defender's hurtbox front")
	}
}

func TestRecoveryLinkIntoRepeatedNormal(t *testing.T) {
	launcher := GameMove{
		SkillName: "NmlAtk5A", StateName: "NmlAtk5A", Kind: KindGroundNormal,
		HasValidExec: true, ExecMotion: "N", ExecDir: 5, ExecBtn: 16,
		HasHitbox: true, ReachMaxX: 300000, ReachMaxY: 500000,
		StartupFrames: 6, TotalFrames: 20, Hitstun: 15, AirUntechable: 40,
		GroundedHitReaction: 1, AirPushbackY: 24000, GravityOnHit: 1000,
		CanSpecialCancel: true, TotalRawDamage: 400, Hits: []HitSpec{{Damage: 400, AttackP1: 80, AttackP2: 80}},
	}
	special := GameMove{
		SkillName: "Special", StateName: "Special", Kind: KindGroundSpecial,
		HasValidExec: true, ExecMotion: "236", ExecDir: 5, ExecBtn: 16,
		HasHitbox: true, ReachMaxX: 300000, ReachMaxY: 500000,
		StartupFrames: 10, TotalFrames: 25, Hitstun: 15, AirUntechable: 40,
		AirPushbackY: 24000, GravityOnHit: 1000,
		TotalRawDamage: 700, Hits: []HitSpec{{Damage: 700, AttackP1: 80, AttackP2: 80}},
	}
	db := &MoveDB{Code: "test", MoveOrder: []string{launcher.SkillName, special.SkillName},
		Moves: map[string]*GameMove{launcher.SkillName: &launcher, special.SkillName: &special}}
	for _, combo := range GenerateReproducibleCombos(db, nil, nil) {
		if combo.Starter == "NmlAtk5A" && combo.Target == 0 && combo.Heat == 0 && len(combo.Steps) == 3 &&
			combo.Steps[0].State == "Special" && combo.Steps[1].Motion == "LK" && combo.Steps[2].State == "NmlAtk5A" {
			return
		}
	}
	t.Fatal("5A (launch) > special > Link > 5A is missing from the meterless standing plan")
}

func TestRunAfterRecovery(t *testing.T) {
	launcher := &GameMove{
		SkillName: "NmlAtk5B", StateName: "NmlAtk5B", Kind: KindGroundNormal,
		HasValidExec: true, ExecMotion: "N", ExecDir: 5, ExecBtn: 32,
		HasHitbox: true, ReachMaxX: 300000, ReachMaxY: 500000,
		StartupFrames: 9, TotalFrames: 16, Hitstun: 20, AirUntechable: 55,
		GroundedHitReaction: 1, AirPushbackY: 24000, GravityOnHit: 1000,
		TotalRawDamage: 700, Hits: []HitSpec{{Damage: 700, AttackP1: 80, AttackP2: 80}},
	}
	pickup := &GameMove{
		SkillName: "NmlAtk5A", StateName: "NmlAtk5A", Kind: KindGroundNormal,
		HasValidExec: true, ExecMotion: "N", ExecDir: 5, ExecBtn: 16,
		HasHitbox: true, ReachMaxX: 130000, ReachMaxY: 500000,
		StartupFrames: 6, TotalFrames: 20, Hitstun: 15, AirUntechable: 23,
		TotalRawDamage: 400, Hits: []HitSpec{{Damage: 400, AttackP1: 80, AttackP2: 80}},
	}
	db := &MoveDB{RunStartSpeed: 13000, MoveOrder: []string{launcher.SkillName, pickup.SkillName},
		Moves: map[string]*GameMove{launcher.SkillName: launcher, pickup.SkillName: pickup}}
	index := buildReproMoveIndex(db, nil, nil)
	if _, _, ok := VerifyReproducibleCombo(db, index, []string{"NmlAtk5B", "Link", "NmlAtk5A"}, 0, 0); ok {
		t.Fatal("pickup should be out of reach without the run")
	}
	route := []string{"NmlAtk5B", "Link", "ShortDash", "NmlAtk5A"}
	if _, _, ok := VerifyReproducibleCombo(db, index, route, 0, 0); !ok {
		t.Fatal("the run should close the gap before untechable time runs out")
	}
	db.RunStartSpeed = 0
	if _, _, ok := VerifyReproducibleCombo(db, index, route, 0, 0); ok {
		t.Fatal("character without a grounded run should not get the pickup")
	}
}

func TestAirRecoveryLink(t *testing.T) {
	launcher := &GameMove{
		SkillName: "NmlAtk5B", StateName: "NmlAtk5B", Kind: KindGroundNormal,
		HasValidExec: true, ExecMotion: "N", ExecDir: 5, ExecBtn: 32,
		HasHitbox: true, ReachMaxX: 300000, ReachMaxY: 500000,
		StartupFrames: 9, TotalFrames: 25, Hitstun: 20, AirUntechable: 60,
		GroundedHitReaction: 1, AirPushbackY: 24000, GravityOnHit: 1000,
		CanJumpCancel: true, TotalRawDamage: 700, Hits: []HitSpec{{Damage: 700, AttackP1: 80, AttackP2: 80}},
	}
	aerial := &GameMove{
		SkillName: "NmlAtkAIR5A", StateName: "NmlAtkAIR5A", Kind: KindAirNormal,
		HasValidExec: true, ExecMotion: "N", ExecDir: 5, ExecBtn: 16,
		HasHitbox: true, ReachMaxX: 300000, ReachMaxY: 500000,
		StartupFrames: 5, TotalFrames: 13, AirUntechable: 60,
		AirPushbackY: 24000, GravityOnHit: 1000,
		CanJumpCancel: true, TotalRawDamage: 400, Hits: []HitSpec{{Damage: 400, AttackP1: 80, AttackP2: 80}},
	}
	db := &MoveDB{JumpYVel: 34000, MoveOrder: []string{launcher.SkillName, aerial.SkillName},
		Moves: map[string]*GameMove{launcher.SkillName: launcher, aerial.SkillName: aerial}}
	index := buildReproMoveIndex(db, nil, nil)
	route := []string{"NmlAtk5B", "FJump", "NmlAtkAIR5A", "Link", "NmlAtkAIR5A"}
	if _, _, ok := VerifyReproducibleCombo(db, index, route, 0, 0); !ok {
		t.Fatal("air normal should link before landing")
	}
	if _, _, ok := VerifyReproducibleCombo(db, index, []string{"NmlAtk5B", "FJump", "NmlAtkAIR5A", "FJump", "NmlAtkAIR5A"}, 0, 0); ok {
		t.Fatal("character without an air jump should not get a second jump")
	}
	aerial.TotalFrames = 40
	if _, _, ok := VerifyReproducibleCombo(db, index, route, 0, 0); ok {
		t.Fatal("unspent air stun does not let an attacker link after landing")
	}
}

// An air hit with no scripted upward velocity must not relaunch the opponent.
// The verifier used to floor the post-hit velocity at +14000, sustaining
// juggles whose targets reached the floor in Training (CmnActBDownDown).
func TestAirHitWithoutScriptedLaunchFalls(t *testing.T) {
	launcher := &GameMove{
		SkillName: "NmlAtk5B", StateName: "NmlAtk5B", Kind: KindGroundNormal,
		HasValidExec: true, ExecMotion: "N", ExecDir: 5, ExecBtn: 32,
		HasHitbox: true, ReachMaxX: 300000, ReachMaxY: 500000,
		StartupFrames: 9, TotalFrames: 25, Hitstun: 20, AirUntechable: 60,
		GroundedHitReaction: 1, AirPushbackY: 24000, GravityOnHit: 1000,
		CanJumpCancel: true, TotalRawDamage: 700, Hits: []HitSpec{{Damage: 700, AttackP1: 80, AttackP2: 80}},
	}
	aerial := &GameMove{
		SkillName: "NmlAtkAIR5A", StateName: "NmlAtkAIR5A", Kind: KindAirNormal,
		HasValidExec: true, ExecMotion: "N", ExecDir: 5, ExecBtn: 16,
		HasHitbox: true, ReachMaxX: 300000, ReachMaxY: 500000,
		StartupFrames: 5, TotalFrames: 13, AirUntechable: 60,
		HitOrBlockCancels: []string{"NmlAtkAIR5B"},
		CanJumpCancel:     true, TotalRawDamage: 400, Hits: []HitSpec{{Damage: 400, AttackP1: 80, AttackP2: 80}},
	}
	aerialB := &GameMove{
		SkillName: "NmlAtkAIR5B", StateName: "NmlAtkAIR5B", Kind: KindAirNormal,
		HasValidExec: true, ExecMotion: "N", ExecDir: 5, ExecBtn: 32,
		HasHitbox: true, ReachMaxX: 300000, ReachMaxY: 500000,
		StartupFrames: 5, TotalFrames: 13, AirUntechable: 60,
		CanJumpCancel: true, TotalRawDamage: 400, Hits: []HitSpec{{Damage: 400, AttackP1: 80, AttackP2: 80}},
	}
	db := &MoveDB{JumpYVel: 34000, MoveOrder: []string{launcher.SkillName, aerial.SkillName, aerialB.SkillName},
		Moves: map[string]*GameMove{launcher.SkillName: launcher, aerial.SkillName: aerial, aerialB.SkillName: aerialB}}
	index := buildReproMoveIndex(db, nil, nil)
	// Two no-launch air hits plus a link: gravity (2200) must let the target
	// fall to the floor before the third hit can connect.
	long := []string{"NmlAtk5B", "FJump", "NmlAtkAIR5A", "NmlAtkAIR5B", "Link", "NmlAtkAIR5A"}
	if _, _, ok := VerifyReproducibleCombo(db, index, long, 0, 0); ok {
		t.Fatal("air string sustained by an invented relaunch velocity")
	}
	// The same string with a scripted upward velocity on the air normals is a
	// real juggle and must still verify.
	aerial.AirPushbackY, aerialB.AirPushbackY = 24000, 24000
	if _, _, ok := VerifyReproducibleCombo(db, index, long, 0, 0); !ok {
		t.Fatal("scripted air launch should sustain the juggle")
	}
}

// Grounded specials chain into their air-classified follow-ups through
// explicit BBScript cancels (Ragna 623D~236C~214D): the cancel table is
// the legality proof even though the planes differ, so the meterless
// follow-up chain verifies. The late follow-ups (214A~214D, 214B~214D)
// only fit on counter hit under the documented timing model.
func TestRagnaGroundedSpecialFollowups(t *testing.T) {
	db, _, _ := loadReproTestData(t, "rg")
	index := buildReproMoveIndex(db, nil, nil)
	cases := []struct {
		seq     []string
		target  int
		counter bool
		wantOK  bool
	}{
		{[]string{"AntiAirD", "AntiAir2nd", "AntiAir3rdTate"}, 0, false, true},
		{[]string{"AntiAirD", "AntiAir2nd", "AntiAir3rdTate"}, 1, false, true},
		{[]string{"AntiAirC", "AntiAir2nd"}, 0, false, true},
		{[]string{"AntiAirC", "AntiAir2nd", "AntiAir3rdTate"}, 0, false, true},
		{[]string{"MidAssault", "MidAssault2nd"}, 0, false, false},
		{[]string{"MidAssault", "MidAssault2nd"}, 0, true, true},
		{[]string{"Assault", "Assault2nd"}, 1, false, false},
		{[]string{"Assault", "Assault2nd"}, 1, true, true},
		// Special-cancelling out of a hard-knockdown sweep during its
		// active frames (the Dustloop BnB string) must verify.
		{[]string{"NmlAtk5B", "NmlAtk5C", "NmlAtk2D", "AntiAirD", "AntiAir2nd", "AntiAir3rdTate"}, 0, false, true},
	}
	for _, tc := range cases {
		dmg, _, ok := verifyReproducibleCombo(db, index, tc.seq, tc.target, 0, nil, tc.counter, false)
		if ok != tc.wantOK {
			t.Errorf("%v target=%d counter=%v: ok=%v dmg=%d, want ok=%v", tc.seq, tc.target, tc.counter, ok, dmg, tc.wantOK)
		}
	}
}

// Dustloop notations translate to skill sequences: follow-up chains,
// jump-cancel bridges, dash prefixes and per-page abbreviations.
func TestDustloopNotationMapping(t *testing.T) {
	rgDB, rgCM, _ := loadReproTestData(t, "rg")
	rgIndex := buildReproMoveIndex(rgDB, rgCM, nil)
	cases := []struct {
		code     string
		notation string
		wantSeq  []string
	}{
		{"rg", "5B > 5C > 2D > 623D~236C~214D",
			[]string{"NmlAtk5B", "NmlAtk5C", "NmlAtk2D", "AntiAirD", "AntiAir2nd", "AntiAir3rdTate"}},
		{"rg", "5B > 5C > hjc > j.C > jc > j.214C~214D",
			[]string{"NmlAtk5B", "NmlAtk5C", "FHighJump", "NmlAtkAIR5C", "FJump", "AirAssault", "AirAssault2nd"}},
	}
	for _, tc := range cases {
		db, cm := rgDB, rgCM
		index := rgIndex
		if tc.code != "rg" {
			var dl *dustloop.CharacterData
			db, cm, dl = loadReproTestData(t, tc.code)
			index = buildReproMoveIndex(db, cm, dl)
		}
		mp := newDlMapper(db, index, false)
		parsed, ok := mp.mapNotation(tc.notation)
		if !ok {
			t.Fatalf("%s %q: map failed at %q", tc.code, tc.notation, mp.fail)
		}
		if len(parsed.seq) != len(tc.wantSeq) {
			t.Fatalf("%s %q: seq=%v want %v", tc.code, tc.notation, parsed.seq, tc.wantSeq)
		}
		for i := range tc.wantSeq {
			if parsed.seq[i] != tc.wantSeq[i] {
				t.Fatalf("%s %q: seq=%v want %v", tc.code, tc.notation, parsed.seq, tc.wantSeq)
			}
		}
	}

	muDB, muCM, muDL := loadReproTestData(t, "mu")
	muIndex := buildReproMoveIndex(muDB, muCM, muDL)
	mp := newDlMapper(muDB, muIndex, false)
	parsed, ok := mp.mapNotation("(2B) 5C 6C Tachiw")
	if !ok || len(parsed.seq) != 3 || parsed.seq[0] != "NmlAtk2B" || parsed.seq[2] != "NmlAtk6C" {
		t.Fatalf("mu Tachiw truncation: ok=%v seq=%v fail=%q", ok, parsed.seq, mp.fail)
	}
	if parsed, ok := mp.mapNotation("66 5C 5/6B+.C"); ok {
		t.Fatalf("mu throw-ish token must not map: %v", parsed.seq)
	}
}

// The Dustloop generation pass finds Ragna's meterless Inferno Divider
// follow-up route from the wiki table.
func TestDustloopGenerationRagna(t *testing.T) {
	db, cm, dl := loadReproTestData(t, "rg")
	index := buildReproMoveIndex(db, cm, dl)
	routes := generateDustloopCombos(db, index, dl)
	found := false
	for _, c := range routes {
		r := c.combo
		if r.Heat == 0 && r.Finisher == "AntiAir3rdTate" {
			found = true
		}
		t.Logf("dl route %s tgt=%d heat=%d dmg=%d fin=%s wiki=%v", r.Starter, r.Target, r.Heat, r.Damage, r.Finisher, c.wiki)
	}
	if !found {
		t.Fatalf("expected meterless AntiAir3rdTate-finisher route in %d Dustloop routes", len(routes))
	}
}

// Damage-first merge: a wiki route whose documented damage beats the
// beam route for its slot replaces it; a weaker wiki route does not.
// Dominated routes (same slot, no more damage, stricter flags) prune.
func TestMergeDustloopFirstAndPrune(t *testing.T) {
	mk := func(starter string, heat, dmg int, counter, corner bool, room int) ReproCombo {
		return ReproCombo{
			Starter: starter, Target: 0, Heat: heat, Damage: dmg,
			Steps:       []ReproStep{{State: "NmlAtk5B", Motion: "N", Dir: 5, Button: 32}},
			Finisher:    "NmlAtk5B",
			Counter:     counter,
			Corner:      corner,
			MinWallRoom: room,
		}
	}
	beam := []ReproCombo{
		mk("NmlAtk5B", 0, 3000, false, false, 0),
		mk("NmlAtk5C", 0, 3500, false, false, 0),
		mk("NmlAtk5B", 50, 2500, false, false, 0), // dominated by the free 3000 route
	}
	wikiWin := &dlCandidate{combo: func() *ReproCombo { r := mk("NmlAtk5B", 0, 2500, false, false, 0); return &r }(), wiki: true, rankDmg: 3200}
	wikiLose := &dlCandidate{combo: func() *ReproCombo { r := mk("NmlAtk5C", 0, 2000, false, false, 0); return &r }(), wiki: true, rankDmg: 3100}
	out := mergeDustloopFirst([]*dlCandidate{wikiWin, wikiLose}, beam)
	byStarter := map[string]ReproCombo{}
	for _, r := range out {
		byStarter[r.Starter+"|"+itoa(r.Heat)] = r
	}
	if got := byStarter["NmlAtk5B|0"]; got.Damage != 2500 {
		t.Errorf("wiki winner should replace beam slot: got %+v", got)
	}
	if got := byStarter["NmlAtk5C|0"]; got.Damage != 3500 {
		t.Errorf("beam route should survive weaker wiki route: got %+v", got)
	}
	if _, ok := byStarter["NmlAtk5B|50"]; ok {
		t.Error("dominated paid route should be pruned")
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
		db, cm, dl := loadReproTestData(t, code)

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
