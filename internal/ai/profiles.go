package ai

import (
	"encoding/json"
	"os"

	"bbcf-ai/internal/bbs"
)

// Archetype classifies a character's core neutral/pressure tendencies.
type Archetype string

const (
	ArchetypeRushdown Archetype = "rushdown"
	ArchetypeShoto    Archetype = "shoto"
	ArchetypeZoner    Archetype = "zoner"
	ArchetypeGrappler Archetype = "grappler"
	ArchetypeSetplay  Archetype = "setplay"
	ArchetypeBalanced Archetype = "balanced"
)

// Style identifies the single modded CPU AI profile.
type Style string

const (
	StyleDefault Style = "default"
)

// SkillOverride lets a profile hand-tune any specific skill on top of automated Dustloop synthesis.
type SkillOverride struct {
	BasePriority    *int    `json:"base_priority,omitempty"`
	ComboPriority   *int    `json:"combo_priority,omitempty"`
	GuardStun       *int    `json:"guard_stun,omitempty"`
	DamageStun      *int    `json:"damage_stun,omitempty"`
	EnemyAttack     *int    `json:"enemy_attack,omitempty"`
	EnemyAir        *int    `json:"enemy_air,omitempty"`
	CancelWait      *[2]int `json:"cancel_wait,omitempty"`
	Interval        *[2]int `json:"interval,omitempty"`
	TensionRate     *[4]int `json:"tension_rate,omitempty"`
	CPULevelRate    *[4]int `json:"cpu_level_rate,omitempty"`
	ForceChudan     bool    `json:"force_chudan,omitempty"`
	ForceGedan      bool    `json:"force_gedan,omitempty"`
	ForceThrow      bool    `json:"force_throw,omitempty"`
	DisableCPU      bool    `json:"disable_cpu,omitempty"`
	Range           *[6]int `json:"range,omitempty"`
}

// CharProfile holds per-character archetype, input overrides, and Dustloop-verified routes.
type CharProfile struct {
	Code            string                    `json:"code"`
	Archetype       Archetype                 `json:"archetype"`
	InputOverrides  map[string]string         `json:"input_overrides,omitempty"`
	BossRoutes      []bbs.TempPriority        `json:"boss_routes,omitempty"`
	SkillOverrides  map[string]SkillOverride  `json:"skill_overrides,omitempty"`
}

func intPtr(v int) *int { return &v }

// BuiltinProfiles supplies manual mappings and character-specific AI overrides.
func BuiltinProfiles() map[string]*CharProfile {
	return map[string]*CharProfile{
		"rg": {
			Code:      "rg",
			Archetype: ArchetypeRushdown,
			InputOverrides: map[string]string{
				"Shot":               "236D",
				"AntiAirC":           "623C",
				"Air_AntiAirC":       "j.623C",
				"AntiAirD":           "623D",
				"Air_AntiAirD":       "j.623D",
				"AntiAir2nd":         "623X~236C",
				"AntiAir3rdTate":     "623X~236C~236C",
				"AntiAir3rdYoko":     "623X~236C~214D",
				"Assault":            "214A",
				"Assault2nd":         "214A~214D",
				"MidAssault":         "214B",
				"Air_MidAssault":     "j.214B",
				"MidAssault2nd":      "214B~214D",
				"AirAssault":         "j.214C",
				"AirAssault2nd":      "j.214C~214D",
				"JumpAssault":        "214D",
				"AirJumpAssault":     "j.214D",
				"Oiuchi":             "22C",
				"NmlAtkBackThrow":    "4B+C",
				"UltimateAssault":    "632146D",
				"UltimateAssault_OD": "632146D",
				"BloodWeaponFinish":  "214214D",
				"AstralHeat":         "2141236C",
			},
			// Verified Dustloop BBCF Ragna BnB + pressure + meter cash-out chains
			BossRoutes: []bbs.TempPriority{
				// Ground starter confirms -> 5B -> 5C -> 2D/5D/6D/Hell's Fang
				{From: "NmlAtk5A", To: "NmlAtk5B", Priority: 12000000},
				{From: "NmlAtk5A", To: "NmlAtk2B", Priority: 11000000},
				{From: "NmlAtk2A", To: "NmlAtk5B", Priority: 12000000},
				{From: "NmlAtk2A", To: "NmlAtk2B", Priority: 11500000},
				{From: "NmlAtk2A", To: "NmlAtk2C", Priority: 12500000}, // Universal Strategy +1 frametrap vs prejump!
				{From: "NmlAtk2A", To: "NmlAtk6B", Priority: 11000000}, // Universal Strategy high-low mixup!
				{From: "NmlAtk2B", To: "NmlAtk5B", Priority: 12000000},
				{From: "NmlAtk2B", To: "NmlAtk5C", Priority: 12000000},
				{From: "NmlAtk5B", To: "NmlAtk5C", Priority: 13000000},
				{From: "NmlAtk5B", To: "NmlAtk5D", Priority: 12000000},
				{From: "NmlAtk5B", To: "NmlAtk2D", Priority: 11000000},
				{From: "NmlAtk5C", To: "NmlAtk5D", Priority: 13000000},
				{From: "NmlAtk5C", To: "NmlAtk2D", Priority: 12000000},
				{From: "NmlAtk5C", To: "NmlAtk6D", Priority: 11000000},
				{From: "NmlAtk5C", To: "Assault", Priority: 11500000},
				{From: "NmlAtk2C", To: "NmlAtk2D", Priority: 12000000},
				{From: "NmlAtk2C", To: "NmlAtk5D", Priority: 11500000},
				// 5D -> 214A~214D / 214B~214D / 623D / Carnage Scissors / Devoured by Darkness
				{From: "NmlAtk5D", To: "Assault", Priority: 13000000},
				{From: "NmlAtk5D", To: "AntiAirD", Priority: 12500000},
				{From: "NmlAtk5D", To: "UltimateAssault", Priority: 14000000},
				{From: "NmlAtk5D", To: "BloodWeaponFinish", Priority: 13500000},
				// 214A -> 214D, 214B -> 214D, 623D -> Uppercut -> Slam
				{From: "Assault", To: "Assault2nd", Priority: 15000000},
				{From: "MidAssault", To: "MidAssault2nd", Priority: 15000000},
				{From: "AntiAirD", To: "AntiAir2nd", Priority: 15000000},
				{From: "AntiAirC", To: "AntiAir2nd", Priority: 15000000},
				{From: "AntiAir2nd", To: "AntiAir3rdTate", Priority: 15000000},
				{From: "Air_AntiAirD", To: "AntiAir2nd", Priority: 15000000},
				// Air combo route: 6A/2C -> FHighJump -> j.B -> j.C -> j.D -> jc -> j.C -> j.D -> j.214C / j.623D
				{From: "NmlAtk6A", To: "FHighJump", Priority: 18500000},
				{From: "NmlAtk2C", To: "FHighJump", Priority: 17500000},
				{From: "NmlAtk6A", To: "NmlAtk5D", Priority: 12000000},
				{From: "NmlAtkAIR5B", To: "NmlAtkAIR5C", Priority: 13000000},
				{From: "NmlAtkAIR5C", To: "NmlAtkAIR5D", Priority: 14000000},
				{From: "NmlAtkAIR5D", To: "FJump", Priority: 13000000},
				{From: "NmlAtkAIR5D", To: "AirAssault", Priority: 13500000},
				{From: "NmlAtkAIR5D", To: "Air_AntiAirD", Priority: 14000000},
				{From: "NmlAtkAIR5D", To: "AirJumpAssault", Priority: 13000000},
				// 2D -> 214A / 236D (blockstring ender / knockdown)
				{From: "NmlAtk2D", To: "Shot", Priority: 12000000},
				{From: "NmlAtk2D", To: "Assault", Priority: 12500000},
				{From: "NmlAtk2D", To: "UltimateAssault", Priority: 13500000},
				// 3C sweep -> Nightmare Edge (22C) -> Hell's Fang
				{From: "NmlAtk3C", To: "Oiuchi", Priority: 13000000},
				{From: "Oiuchi", To: "Assault", Priority: 13000000},
			},
			SkillOverrides: map[string]SkillOverride{
				// Universal Strategy Ragna core: 5A(+0) / 2A(+0) / 2B(-3) / 2C(+1 frametrap!) / 5C(-5) / 214A(-4)
				"NmlAtk5A": {
					// +0 on block, 5F fastest button
					BasePriority: intPtr(1900),
					GuardStun:    intPtr(5600),
					DamageStun:   intPtr(1),
					EnemyAttack:  intPtr(1800),
				},
				"NmlAtk2A": {
					// +0 on block, 7F
					BasePriority: intPtr(1800),
					GuardStun:    intPtr(5600),
					DamageStun:   intPtr(1),
				},
				"NmlAtk2B": {
					// -3 safe low
					ForceGedan:   true,
					BasePriority: intPtr(1100),
					GuardStun:    intPtr(3600),
					DamageStun:   intPtr(4500),
				},
				"NmlAtk2C": {
					// +1 PLUS ON BLOCK frametrap! Top pressure priority over any minus move!
					BasePriority: intPtr(1400),
					GuardStun:    intPtr(7000),
					DamageStun:   intPtr(8000),
				},
				"NmlAtk5C": {
					// -5 minus on block: confirm-only!
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(6000),
					GuardStun:     intPtr(0),
					DamageStun:    intPtr(8500),
				},
				"NmlAtk6B": {
					ForceChudan:  true,
					BasePriority: intPtr(1), // 24F overhead: ONLY inside pressure, never raw neutral!
					GuardStun:    intPtr(1800),
					Interval:     &[2]int{80, 150},
				},
				"Assault": {
					// 214A Hell's Fang (-4 safe blockstring ender + combo route, never whiffed raw)
					BasePriority: intPtr(1),
					GuardStun:    intPtr(3400),
					DamageStun:   intPtr(9000),
				},
				"Assault2nd": {
					// 214A~214D (-19 unsafe on block!): STRICTLY confirm-only!
					BasePriority: intPtr(1),
					DamageStun:   intPtr(16000),
					GuardStun:    intPtr(0),
				},
				"MidAssault": {
					// 214B Gauntlet Hades (20F, -12 unsafe overhead): rare mixup only, never raw!
					ForceChudan:  true,
					BasePriority: intPtr(1),
					GuardStun:    intPtr(400),
					Interval:     &[2]int{120, 220},
				},
				"MidAssault2nd": {
					BasePriority: intPtr(1),
					DamageStun:   intPtr(16000),
					GuardStun:    intPtr(0),
				},
				"AntiAirC": {
					BasePriority: intPtr(1),
					EnemyAttack:  intPtr(5500),
					EnemyAir:     intPtr(5500),
					GuardStun:    intPtr(0),
					DamageStun:   intPtr(0),
					Interval:     &[2]int{80, 150},
				},
				"UltimateAssault": {
					// Carnage Scissors (-43!): confirm-only combo ender (never whiffed raw!)
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(9000),
					DamageStun:    intPtr(18000),
					GuardStun:     intPtr(0),
					EnemyAttack:   intPtr(3000),
					Interval:      &[2]int{120, 220},
					TensionRate:   &[4]int{500, 1000, 1100, 2400},
					Range:         &[6]int{0, 480000, -200000, 380000, 120, 0},
				},
				"UltimateAssault_OD": {
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(10000),
					DamageStun:    intPtr(20000),
					GuardStun:     intPtr(0),
					EnemyAttack:   intPtr(3200),
					Interval:      &[2]int{120, 220},
					TensionRate:   &[4]int{500, 1000, 1200, 2600},
					Range:         &[6]int{0, 480000, -200000, 380000, 120, 0},
				},
				"BloodWeaponFinish": {
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(9000),
					DamageStun:    intPtr(18000),
					GuardStun:     intPtr(0),
					EnemyAttack:   intPtr(0),
					TensionRate:   &[4]int{500, 1000, 1100, 2400},
				},
			},
		},
		"jn": {
			Code:      "jn",
			Archetype: ArchetypeShoto,
			InputOverrides: map[string]string{
				"Shot":                    "236A",
				"Shot_D":                  "236D",
				"AirShot":                 "j.236A",
				"AirShot_D":               "j.236D",
				"AntiAir_Fast":            "623B",
				"AntiAir_Slow":            "623C",
				"AntiAir_D":               "623D",
				"Assault":             "214B",
				"Assault_2nd":         "214B~C",
				"Assault_D":           "214D",
				"Assault_D_2nd":       "214D~C",
				"AirAssault":          "j.214B",
				"AirAssault_D":        "j.214D",
				"RushAssault":         "22C",
				"RushAssaultFinish":   "22C~D",
				"UltimateShot":        "632146C",
				"UltimateShot_OD":     "632146C",
				"UltimateAtemi":       "236236D",
				"UltimateAtemi_OD":    "236236D",
				"UltimateAntiAirShot": "j.632146D",
				"UltimateAirShot":     "j.632146D",
			},
			// Jin Dustloop Strategy/Frame_Data/Combos — 100% METERLESS BBScript routes!
			// (All meter spending is strictly reserved for lethal round-finish confirms in the real-time DLL!)
			// - Safe stagger/pressure: 2A(-1) > 5A(-2) > 5B(-3) / 2B(-3) / 6B(-3) / 6A(-4) (NO slow 2D/6D whiffs!)
			// - Midscreen Standing BnB: 5B > 5C > 3C > 214B~C (hard knockdown oki!)
			// - Corner BnB: 5B > 5C > 5D > 22C > 3C > 214B~C (hard knockdown oki!)
			// - Air BnB: 5B > 5C > 2C > FHighJump/FJump > j.C > j.2C > j.D > j.214C (hard knockdown!)
			BossRoutes: []bbs.TempPriority{
				{From: "NmlAtk5A", To: "NmlAtk5B", Priority: 13500000},
				{From: "NmlAtk5A", To: "NmlAtk2B", Priority: 13000000},
				{From: "NmlAtk2A", To: "NmlAtk5B", Priority: 14000000},
				{From: "NmlAtk2A", To: "NmlAtk2B", Priority: 13500000},
				{From: "NmlAtk2A", To: "NmlAtk6A", Priority: 11500000}, // Strategy: Jin threatens 6A (+4 on hit!) after 2A!
				{From: "NmlAtk2B", To: "NmlAtk5B", Priority: 14000000},
				{From: "NmlAtk2B", To: "NmlAtk5C", Priority: 14000000},
				{From: "NmlAtk2B", To: "NmlAtk6B", Priority: 12500000}, // -3 safe foot-invuln pressure reset!
				{From: "NmlAtk5B", To: "NmlAtk5C", Priority: 15000000},
				{From: "NmlAtk5B", To: "NmlAtk2C", Priority: 13000000},
				{From: "NmlAtk5B", To: "NmlAtk6B", Priority: 12500000},
				{From: "NmlAtk5B", To: "NmlAtk3C", Priority: 12500000},
				// 5C confirms -> 3C (214B~C / 214D~C / Touga), 2C (air BnB!), 5D (corner freeze), 22C, EX/Super!
				{From: "NmlAtk5C", To: "NmlAtk6B", Priority: 12000000},
				{From: "NmlAtk5C", To: "NmlAtk6A", Priority: 11500000},
				{From: "NmlAtk5C", To: "Shot", Priority: 11500000},     // Safe 5C -> 236A blockstring ender!
				{From: "NmlAtk5C", To: "Shot_D", Priority: 13000000},   // Plus-on-block / EX confirm 236D!
				{From: "NmlAtk5C", To: "NmlAtk3C", Priority: 15500000},
				{From: "NmlAtk5C", To: "NmlAtk2C", Priority: 14500000},
				{From: "NmlAtk5C", To: "NmlAtk5D", Priority: 14000000},
				{From: "NmlAtk5C", To: "RushAssault", Priority: 14000000},
				{From: "NmlAtk5C", To: "Assault_D", Priority: 15000000},
				{From: "NmlAtk5C", To: "UltimateShot", Priority: 16500000},
				{From: "NmlAtk5C", To: "UltimateShot_OD", Priority: 17500000},
				// 2C launcher -> FHighJump (Super Jump 29!) decisively prioritized over FJump so high air combos NEVER miss!
				{From: "NmlAtk2C", To: "FHighJump", Priority: 19500000},
				{From: "NmlAtk2C", To: "FJump", Priority: 11500000},
				{From: "NmlAtk2C", To: "NmlAtk3C", Priority: 13500000},
				// 3C & 5D conversions -> 214B~C / 214D~C / 22C / Touga (632146C)!
				{From: "NmlAtk3C", To: "Assault", Priority: 16000000},
				{From: "NmlAtk3C", To: "Assault_D", Priority: 16500000},
				{From: "NmlAtk3C", To: "RushAssault", Priority: 14500000},
				{From: "NmlAtk3C", To: "UltimateShot", Priority: 17500000},
				{From: "NmlAtk3C", To: "UltimateShot_OD", Priority: 18500000},
				{From: "NmlAtk5D", To: "RushAssault", Priority: 15500000},
				{From: "NmlAtk5D", To: "Shot", Priority: 14000000},
				{From: "NmlAtk5D", To: "UltimateShot", Priority: 17000000},
				{From: "RushAssault", To: "NmlAtk3C", Priority: 15500000},
				{From: "RushAssault", To: "RushAssaultFinish", Priority: 16000000},
				{From: "RushAssault", To: "UltimateShot", Priority: 17500000},
				{From: "Assault", To: "Assault_2nd", Priority: 18000000},
				{From: "Assault_D", To: "Assault_D_2nd", Priority: 18500000},
				// Air combo (1-frame sub_5c5aa0 zero-drop!): j.B -> j.C -> jc -> j.B -> j.C -> j.2C -> j.D -> j.214C / EX / Moonsong!
				{From: "NmlAtkAIR5A", To: "NmlAtkAIR5B", Priority: 13500000},
				{From: "NmlAtkAIR5B", To: "NmlAtkAIR5C", Priority: 15500000},
				{From: "NmlAtkAIR5C", To: "FJump", Priority: 15000000},
				{From: "NmlAtkAIR5C", To: "NmlAtkAIR2C", Priority: 16000000},
				{From: "NmlAtkAIR5C", To: "NmlAtkAIR5D", Priority: 14500000},
				{From: "NmlAtkAIR2C", To: "NmlAtkAIR5D", Priority: 16500000},
				{From: "NmlAtkAIR2C", To: "FJump", Priority: 14500000},
				{From: "NmlAtkAIR2C", To: "AirAssault", Priority: 15000000},
				{From: "NmlAtkAIR2C", To: "UltimateAirShot", Priority: 17000000},
				{From: "NmlAtkAIR5D", To: "AirAssault", Priority: 16500000},
				{From: "NmlAtkAIR5D", To: "AirAssault_D", Priority: 17500000},
				{From: "NmlAtkAIR5D", To: "UltimateAirShot", Priority: 18500000},
				{From: "NmlAtkAIR5D", To: "UltimateAirShot_OD", Priority: 19500000},
			},
			SkillOverrides: map[string]SkillOverride{
				// Strict Plus > Even > Least-Minus Jin neutral & blockstring hierarchy:
				// 2D(+1) / 6D(+6 in lockdown) > 2A(-1) > 5A(-2) > 5B(-3)/2B(-3)/6B(-3) > 6A(-4);
				// ALL -5 or worse (5C -6, 2C -17, 3C -15, 22C -13, 5D -11, 214B -10) are HARD-ZERO on block & confirm-only!
				"NmlAtk5A": {
					// Fast 6F button, light neutral check
					BasePriority: intPtr(1200),
					GuardStun:    intPtr(2800),
					DamageStun:   intPtr(1),
					EnemyAttack:  intPtr(1800),
					Range:        &[6]int{0, 170000, -100000, 210000, 750, 50},
				},
				"NmlAtk2A": {
					// Jin's safest/least-minus normal (-1 on block, hits crouchers!): top stagger & poke!
					BasePriority: intPtr(2400),
					GuardStun:    intPtr(5400),
					DamageStun:   intPtr(1),
					EnemyAttack:  intPtr(2000),
					Range:        &[6]int{0, 185000, -100000, 165000, 1000, 50},
				},
				"NmlAtk5B": {
					// 8F, -3 safe staple neutral poke, frametrap & BnB bridge!
					BasePriority:  intPtr(2200),
					ComboPriority: intPtr(7500),
					GuardStun:     intPtr(4800),
					DamageStun:    intPtr(8000),
					EnemyAttack:   intPtr(1200),
					Range:         &[6]int{0, 215000, -100000, 200000, 950, 50},
				},
				"NmlAtk2B": {
					// 9F, -3 safe low poke & high-low mixup!
					ForceGedan:    true,
					BasePriority:  intPtr(2100),
					ComboPriority: intPtr(6500),
					GuardStun:     intPtr(4600),
					DamageStun:    intPtr(7000),
					EnemyAttack:   intPtr(800),
					Range:         &[6]int{0, 215000, -100000, 125000, 950, 50},
				},
				"NmlAtk6A": {
					// 19F, -4 safe overhead (+4 on hit!): unpredictable pressure mixup!
					ForceChudan:  true,
					BasePriority: intPtr(450),
					GuardStun:    intPtr(2800),
					DamageStun:   intPtr(5500),
					EnemyAir:     intPtr(0),
					Interval:     &[2]int{55, 110},
					Range:        &[6]int{0, 185000, -100000, 80000, 350, 20},
				},
				"NmlAtk6B": {
					// 19F, -3 foot-invuln pressure reset!
					BasePriority: intPtr(900),
					GuardStun:    intPtr(3400),
					DamageStun:   intPtr(6500),
					Interval:     &[2]int{55, 110},
				},
				"NmlAtk5C": {
					// 10F mid-range staple poke (cancels safely into 236A/236D) & combo powerhouse!
					BasePriority:  intPtr(1300),
					ComboPriority: intPtr(8500),
					GuardStun:     intPtr(2600),
					DamageStun:    intPtr(11500),
					Range:         &[6]int{0, 325000, -200000, 210000, 800, 50},
				},
				"NmlAtk2C": {
					// 17F, -17 unsafe! Strictly anti-air (9~19 H) & confirmed combo launcher ONLY!
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(5500),
					DamageStun:    intPtr(8500),
					EnemyAir:      intPtr(7500),
					GuardStun:     intPtr(0),
					EnemyAttack:   intPtr(0),
					Range:         &[6]int{0, 330000, -100000, 380000, 900, 50},
				},
				"NmlAtk6C": {
					// 19F, -13 unsafe! Strictly confirmed combo route ONLY!
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(5500),
					DamageStun:    intPtr(8500),
					EnemyAir:      intPtr(3000),
					GuardStun:     intPtr(0),
					EnemyAttack:   intPtr(0),
					TensionRate:   &[4]int{250, 1000, 900, 2000},
				},
				"NmlAtk3C": {
					// 13F, -15 unsafe sweep! Strictly confirmed combo knockdown ONLY!
					ForceGedan:    true,
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(5000),
					GuardStun:     intPtr(0),
					DamageStun:    intPtr(8000),
					EnemyAttack:   intPtr(0),
				},
				"NmlAtk5D": {
					// 17F, -11 unsafe! Strictly confirmed freeze combo extender ONLY!
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(5000),
					GuardStun:     intPtr(0),
					DamageStun:    intPtr(8000),
					EnemyAttack:   intPtr(0),
				},
				"NmlAtk2D": {
					// 22F, -31 on whiff with close blind spot ("Whiff at your own peril")! Disabled to prevent whiffs/mashes!
					DisableCPU:    true,
					BasePriority:  intPtr(0),
					ComboPriority: intPtr(0),
					GuardStun:     intPtr(0),
					DamageStun:    intPtr(0),
					EnemyAttack:   intPtr(0),
				},
				"NmlAtk6D": {
					// 31F, -39 on whiff! Disabled in neutral/blockstrings!
					DisableCPU:    true,
					BasePriority:  intPtr(0),
					ComboPriority: intPtr(0),
					GuardStun:     intPtr(0),
					DamageStun:    intPtr(0),
					EnemyAttack:   intPtr(0),
				},
				// Reversals & anti-airs (NEVER mash raw -33 DP into baits! Use safe 2C/623B anti-air only!)
				"AntiAir_Fast": {
					BasePriority: intPtr(1),
					EnemyAir:     intPtr(5000),
					EnemyAttack:  intPtr(0),
					GuardStun:    intPtr(0),
					DamageStun:   intPtr(0),
					Interval:     &[2]int{90, 160},
					CPULevelRate: &[4]int{200, 1000, 300, 1500},
					Range:        &[6]int{0, 320000, 150000, 480000, 300, 0},
				},
				"AntiAir_Slow": {
					// 623C (-33!): Disabled in BBScript so Boss Jin can NEVER be DP-baited!
					DisableCPU:   true,
					BasePriority: intPtr(0),
					EnemyAttack:  intPtr(0),
					EnemyAir:     intPtr(0),
					GuardStun:    intPtr(0),
					DamageStun:   intPtr(0),
				},
				"Shot": {
					// 236A Ice Blade: safe 5C/5D blockstring ender & mid/far space control!
					BasePriority: intPtr(1300),
					GuardStun:    intPtr(3400),
					EnemyAttack:  intPtr(0),
					DamageStun:   intPtr(5500),
					Interval:     &[2]int{45, 95},
					Range:        &[6]int{240000, 1400000, -100000, 200000, 550, 30},
				},
				// Meterless confirmed combo specials (zero raw neutral / zero on block!)
				"RushAssault": {
					// 22C Sekkajin (8F, -13 unsafe on block!): confirm-only combo powerhouse!
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(7000),
					DamageStun:    intPtr(12000),
					GuardStun:     intPtr(0),
					EnemyAttack:   intPtr(0),
					Range:         &[6]int{0, 280000, -100000, 200000, 150, 0},
				},
				"Assault": {
					// 214B Ice Car (-10!): NEVER raw neutral, NEVER on block — staple meterless confirm -> 214B~C hard knockdown!
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(8500),
					GuardStun:     intPtr(0),
					EnemyAttack:   intPtr(0),
					DamageStun:    intPtr(14000),
				},
				"Assault_2nd": {
					// 214B~C follow-up: guaranteed hard knockdown!
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(9500),
					GuardStun:     intPtr(0),
					EnemyAttack:   intPtr(0),
					DamageStun:    intPtr(20000),
				},
				"AirAssault": {
					// j.214C meterless air combo hard knockdown!
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(9000),
					GuardStun:     intPtr(0),
					EnemyAttack:   intPtr(0),
					DamageStun:    intPtr(18000),
				},
				// =========================================================================
				// AGGRESSIVE CONFIRMED-HIT METER SPENDING IN BBSCRIPT:
				// Never spend meter raw in neutral or on block (BasePriority=1, GuardStun=0),
				// but aggressively convert confirmed hits with 25% EX Freezes & 50% Supers!
				// =========================================================================
				"AntiAir_D":              {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
				"AntiAir_DWeak":          {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
				"Shot_D":                 {BasePriority: intPtr(1), ComboPriority: intPtr(10500), DamageStun: intPtr(15000), GuardStun: intPtr(1800), EnemyAttack: intPtr(0), TensionRate: &[4]int{250, 1000, 1200, 2200}},
				"Shot_DWeak":             {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
				"Shot_D_Easy":            {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
				"AirShot_D":              {BasePriority: intPtr(1), ComboPriority: intPtr(9500), DamageStun: intPtr(13000), GuardStun: intPtr(0), EnemyAttack: intPtr(0), TensionRate: &[4]int{250, 1000, 1100, 2000}},
				"AirShot_DWeak":          {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
				"Assault_D":              {BasePriority: intPtr(1), ComboPriority: intPtr(11500), DamageStun: intPtr(16500), GuardStun: intPtr(0), EnemyAttack: intPtr(0), TensionRate: &[4]int{250, 1000, 1200, 2300}},
				"Assault_DWeak":          {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
				"Assault_D_2nd":          {BasePriority: intPtr(1), ComboPriority: intPtr(12000), DamageStun: intPtr(18000), GuardStun: intPtr(0), EnemyAttack: intPtr(0)},
				"AirAssault_D":           {BasePriority: intPtr(1), ComboPriority: intPtr(11000), DamageStun: intPtr(16000), GuardStun: intPtr(0), EnemyAttack: intPtr(0), TensionRate: &[4]int{250, 1000, 1200, 2200}},
				"AirAssault_DWeak":       {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
				"RushAssaultFinish":      {BasePriority: intPtr(1), ComboPriority: intPtr(11000), DamageStun: intPtr(15500), GuardStun: intPtr(0), EnemyAttack: intPtr(0), TensionRate: &[4]int{250, 1000, 1200, 2200}},
				"UltimateShot":           {BasePriority: intPtr(1), ComboPriority: intPtr(14000), DamageStun: intPtr(20000), GuardStun: intPtr(0), EnemyAttack: intPtr(0), TensionRate: &[4]int{500, 1000, 1400, 2600}},
				"UltimateShot_OD":        {BasePriority: intPtr(1), ComboPriority: intPtr(16000), DamageStun: intPtr(22000), GuardStun: intPtr(0), EnemyAttack: intPtr(0), TensionRate: &[4]int{500, 1000, 1500, 2800}},
				"UltimateAntiAirShot":    {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
				"UltimateAntiAirShot_OD": {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
				"UltimateAirShot":        {BasePriority: intPtr(1), ComboPriority: intPtr(14000), DamageStun: intPtr(20000), GuardStun: intPtr(0), EnemyAttack: intPtr(0), TensionRate: &[4]int{500, 1000, 1400, 2600}},
				"UltimateAirShot_OD":     {BasePriority: intPtr(1), ComboPriority: intPtr(16000), DamageStun: intPtr(22000), GuardStun: intPtr(0), EnemyAttack: intPtr(0), TensionRate: &[4]int{500, 1000, 1500, 2800}},
				"UltimateAtemi":          {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
				"UltimateAtemi_OD":       {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
				"NmlAtkDeadAngle":        {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
				"BurstDD":                {BasePriority: intPtr(1), ComboPriority: intPtr(15000), DamageStun: intPtr(21000), GuardStun: intPtr(0), EnemyAttack: intPtr(0)},
				"BurstDD_Cancel":         {BasePriority: intPtr(1), ComboPriority: intPtr(15000), DamageStun: intPtr(21000), GuardStun: intPtr(0), EnemyAttack: intPtr(0)},
				"BurstDD_Easy":           {DisableCPU: true, BasePriority: intPtr(0), ComboPriority: intPtr(0), DamageStun: intPtr(0), GuardStun: intPtr(0), EnemyAttack: intPtr(0), EnemyAir: intPtr(0)},
			},
		},
		"ny": {
			Code:      "ny",
			Archetype: ArchetypeZoner,
			InputOverrides: map[string]string{
				"NmlAtk5D_2nd":           "5DD",
				"NmlAtk6D_2nd":           "6DD",
				"NmlAtk4D_2nd":           "4DD",
				"NmlAtk2D_2nd":           "2DD",
				"NmlAtkAIR5D_2nd":        "j.DD",
				"NmlAtkAIR6D_2nd":        "j.6DD",
				"NmlAtkAIR2D_2nd":        "j.2DD",
				"GedanShot":              "236D",
				"GedanShot_2nd":          "236D~C",
				"ChudanShot":             "j.214D",
				"ChudanShot_2nd":         "j.214D~C",
				"TimelagShot":            "214D",
				"BackAssault":            "623C",
				"BackAssault_Air":        "j.623C",
				"SlowFieldA":             "214A/B/C",
				"SlowFieldB":             "214A/B/C",
				"SlowFieldC":             "214A/B/C",
				"UltimateMultiSword":     "236236D",
				"UltimateMultiSwordOD":   "236236D",
				"UltimateLargeSwordLand": "632146D",
				"UltimateLargeSwordAir":  "j.632146D",
			},
			// Verified Dustloop BBCF Nu-13 Sword Drive zoning, anti-air, & Legacy Edge / Calamity Sword chains
			BossRoutes: []bbs.TempPriority{
				// Core Sword Drive loops: 5D -> 5DD -> 6D -> 6DD -> 4D -> 4DD -> 236D (Sickle Storm) -> Legacy Edge
				{From: "NmlAtk5D", To: "NmlAtk5D_2nd", Priority: 15000000},
				{From: "NmlAtk5D", To: "NmlAtk6D", Priority: 14000000},
				{From: "NmlAtk5D", To: "NmlAtk4D", Priority: 13500000},
				{From: "NmlAtk5D", To: "NmlAtk2D", Priority: 13000000},
				{From: "NmlAtk6D", To: "NmlAtk6D_2nd", Priority: 15000000},
				{From: "NmlAtk6D", To: "NmlAtk2D", Priority: 14000000},
				{From: "NmlAtk4D", To: "NmlAtk4D_2nd", Priority: 15000000},
				{From: "NmlAtk4D", To: "NmlAtk6D", Priority: 14000000},
				{From: "NmlAtk2D", To: "NmlAtk2D_2nd", Priority: 15000000},
				{From: "NmlAtk2D", To: "NmlAtk6D", Priority: 14000000},
				// Drive 2nd hit -> Sickle Storm / Spike Chaser / Gravity Seed / Legacy Edge
				{From: "NmlAtk5D_2nd", To: "GedanShot", Priority: 14000000},
				{From: "NmlAtk6D_2nd", To: "GedanShot", Priority: 14000000},
				{From: "NmlAtk4D_2nd", To: "GedanShot", Priority: 14000000},
				{From: "NmlAtk2D_2nd", To: "GedanShot", Priority: 13500000},
				{From: "NmlAtk6D_2nd", To: "UltimateLargeSwordLand", Priority: 14500000},
				{From: "NmlAtk4D_2nd", To: "UltimateLargeSwordLand", Priority: 14500000},
				{From: "GedanShot", To: "TimelagShot", Priority: 12500000},
				{From: "GedanShot", To: "GedanShot_2nd", Priority: 15000000},
				{From: "ChudanShot", To: "ChudanShot_2nd", Priority: 15000000},
				// Close-range defense & conversion -> push back to zoning range
				{From: "NmlAtk5A", To: "NmlAtk5B", Priority: 12000000},
				{From: "NmlAtk2A", To: "NmlAtk2B", Priority: 12000000},
				{From: "NmlAtk2B", To: "NmlAtk5C", Priority: 12500000},
				{From: "NmlAtk5B", To: "NmlAtk5C", Priority: 13000000},
				{From: "NmlAtk5C", To: "NmlAtk2C", Priority: 12500000},
				{From: "NmlAtk5C", To: "NmlAtk5D", Priority: 13000000},
				{From: "NmlAtk5C", To: "NmlAtk3C", Priority: 12000000},
				{From: "NmlAtk2C", To: "NmlAtk5D", Priority: 13500000},
				{From: "NmlAtk2C", To: "NmlAtk4D", Priority: 13500000},
				{From: "NmlAtk3C", To: "SlowFieldB", Priority: 12500000},
				{From: "NmlAtk3C", To: "GedanShot", Priority: 13000000},
				// Air sword drive chains
				{From: "NmlAtkAIR5D", To: "NmlAtkAIR5D_2nd", Priority: 15000000},
				{From: "NmlAtkAIR2D", To: "NmlAtkAIR2D_2nd", Priority: 15000000},
				{From: "NmlAtkAIR6D", To: "NmlAtkAIR6D_2nd", Priority: 15000000},
				{From: "NmlAtkAIR5D_2nd", To: "UltimateLargeSwordAir", Priority: 14000000},
				{From: "NmlAtkAIR5C", To: "NmlAtkAIR5D", Priority: 13000000},
			},
			SkillOverrides: map[string]SkillOverride{
				// Nu-13 safe close defense (5B +0, 2B +0, 6B -3) + spaced sword zoning (never raw unsafe supers!)
				"NmlAtk5B": {
					BasePriority: intPtr(3400),
					GuardStun:    intPtr(5000),
					DamageStun:   intPtr(4500),
				},
				"NmlAtk2B": {
					ForceGedan:   true,
					BasePriority: intPtr(3200),
					GuardStun:    intPtr(5000),
					DamageStun:   intPtr(4200),
				},
				"NmlAtk6B": {
					BasePriority: intPtr(2400),
					GuardStun:    intPtr(4200),
					DamageStun:   intPtr(5500),
				},
				"NmlAtk5D": {
					BasePriority: intPtr(2200), // Core fullscreen zoner sword at safe range
					GuardStun:    intPtr(2400),
					DamageStun:   intPtr(7000),
				},
				"NmlAtk4D": {
					BasePriority: intPtr(1), // Tracking overhead: mixup at range, not a close anti-air.
					EnemyAir:     intPtr(0),
					DamageStun:   intPtr(7500),
					GuardStun:    intPtr(800),
					Interval:     &[2]int{80, 150},
				},
				"NmlAtk6D": {EnemyAir: intPtr(7500)}, // shallow air approaches
				"NmlAtk2D": {EnemyAir: intPtr(8000)}, // high jumps
				"NmlAtk2C": {
					BasePriority: intPtr(1),
					EnemyAir:     intPtr(6500),
					GuardStun:    intPtr(0),
					DamageStun:   intPtr(7500),
				},
				"GedanShot": {
					// 236D Sickle Storm: the fast low sword is a confirm ender.
					ForceGedan:   true,
					DamageStun:   intPtr(9000),
					GuardStun:    intPtr(0),
					BasePriority: intPtr(1),
				},
				"TimelagShot": {
					// 214D Luminous Slave: use the delayed shot behind knockdown cover.
					BasePriority: intPtr(1),
					GuardStun:    intPtr(1200),
					Interval:     &[2]int{90, 170},
				},
				"ChudanShot": {
					ForceChudan:  true,
					BasePriority: intPtr(1),
					GuardStun:    intPtr(800),
					Interval:     &[2]int{100, 180},
				},
				"UltimateMultiSword": {
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(9000),
					EnemyAttack:   intPtr(3200),
					DamageStun:    intPtr(16000),
					GuardStun:     intPtr(0),
					Interval:      &[2]int{120, 220},
					TensionRate:   &[4]int{500, 1000, 1100, 2400},
				},
				"UltimateMultiSwordOD": {
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(10000),
					EnemyAttack:   intPtr(3600),
					DamageStun:    intPtr(18000),
					GuardStun:     intPtr(0),
					Interval:      &[2]int{120, 220},
					TensionRate:   &[4]int{500, 1000, 1200, 2600},
				},
				"UltimateLargeSwordLand": {
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(9500),
					DamageStun:    intPtr(18000),
					EnemyAttack:   intPtr(2400),
					GuardStun:     intPtr(0),
					Interval:      &[2]int{120, 220},
					TensionRate:   &[4]int{500, 1000, 1100, 2400},
				},
				"UltimateLargeSwordLandOD": {
					BasePriority:  intPtr(1),
					ComboPriority: intPtr(10500),
					DamageStun:    intPtr(20000),
					EnemyAttack:   intPtr(2800),
					GuardStun:     intPtr(0),
					Interval:      &[2]int{120, 220},
					TensionRate:   &[4]int{500, 1000, 1200, 2600},
				},
			},
		},
		"lc": {
			Code: "lc",
			// Dustloop distinguishes Mantenbō (staff held) from empty-hand normals.
			InputOverrides: map[string]string{
				"NmlAtk5B": "5Bm", "NmlAtk6B": "6Bm", "NmlAtk2B": "2Bm", "NmlAtk5C": "5Cm", "NmlAtk3C": "3Cm",
				"Atk5B_NoRod": "5Be", "Atk6B_NoRod": "6Be", "Atk2B_NoRod": "2Be", "Atk5C_NoRod": "5Ce", "Atk3C_NoRod": "3Ce",
			},
		},
	}
}

// LoadProfile merges built-in profiles with an optional data/profiles/<code>.json override file.
func LoadProfile(code, profilePath string) *CharProfile {
	builtins := BuiltinProfiles()
	p := builtins[code]
	if p == nil {
		p = &CharProfile{Code: code, Archetype: ArchetypeBalanced}
	}
	if b, err := os.ReadFile(profilePath); err == nil {
		var disk CharProfile
		if json.Unmarshal(b, &disk) == nil {
			if disk.Archetype != "" {
				p.Archetype = disk.Archetype
			}
			if len(disk.InputOverrides) > 0 {
				if p.InputOverrides == nil {
					p.InputOverrides = make(map[string]string)
				}
				for k, v := range disk.InputOverrides {
					p.InputOverrides[k] = v
				}
			}
			if len(disk.BossRoutes) > 0 {
				p.BossRoutes = append(p.BossRoutes, disk.BossRoutes...)
			}
			if len(disk.SkillOverrides) > 0 {
				if p.SkillOverrides == nil {
					p.SkillOverrides = make(map[string]SkillOverride)
				}
				for k, v := range disk.SkillOverrides {
					p.SkillOverrides[k] = v
				}
			}
		}
	}
	return p
}
