package ai

import (
	"fmt"
	"math"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"

	"bbcf-ai/internal/bbs"
	"bbcf-ai/internal/bbtools"
	"bbcf-ai/internal/jonbin"
)

// MoveKind classifies a BBCF action directly from its binary AttackDefaults_* & Move_Condition opcodes.
type MoveKind int

const (
	KindUnknown MoveKind = iota
	KindGroundNormal
	KindAirNormal
	KindGroundSpecial
	KindAirSpecial
	KindGroundSuper
	KindAirSuper
	KindThrow
	KindAstral
)

func (k MoveKind) IsAir() bool {
	return k == KindAirNormal || k == KindAirSpecial || k == KindAirSuper
}

func (k MoveKind) IsNormal() bool {
	return k == KindGroundNormal || k == KindAirNormal
}

func (k MoveKind) IsSpecial() bool {
	return k == KindGroundSpecial || k == KindAirSpecial
}

func (k MoveKind) IsSuper() bool {
	return k == KindGroundSuper || k == KindAirSuper
}

// HitSpec represents a single damaging hit extracted directly from BBCF bytecode.
type HitSpec struct {
	Damage          int
	AttackP1        int  // Initial proration % (default 100)
	AttackP2        int  // Forced/combo proration % (default 100)
	MinDmgPct       int  // Minimum damage floor % (10 normal, 15 special, 20 super, 25 OD super)
	SMP             int  // Same-move proration % (default 85)
	SingleProration bool // Multi-hit move prorates once instead of per hit
}

// GameMove holds complete move & combat properties extracted purely from BBCF scr_XX.bin + scr_XXea.bin + .jonbin.
type GameMove struct {
	SkillName string
	StateName string // Actual @State name (may differ via CallState)
	Kind      MoveKind

	// Resource & availability flags from MatchInit Move_Register
	InputCode    int
	RawInputs    []string
	ExecMotion   string // Executable C++ motion: "N", "236", "214", "623", "421", "22", "41236", "63214", "236236", "214214", "632146", "2363214"
	ExecDir      int    // Relative numpad dir 1..9 for ExecMotion == "N"
	ExecBtn      int    // Button mask: 16=A, 32=B, 64=C, 128=D
	IsChargeMove bool
	HasValidExec bool
	HeatCost     int // 0, 25, 50, or 100
	RequiresOD   bool
	IsODVariant  bool
	IsPuppet     bool // attack owned by a puppet entity (e.g. NirvanaAtk*), not a registered skill
	// Azrael weakpoint system: WeakpointApply marks a drive move whose hit
	// applies that weakpoint (1=upper, 2=lower); WeakpointConsume marks the
	// synthesized consumed variant (same state/input, boosted properties
	// from the move's upon(12) branch) usable only while that weakpoint is
	// active on the opponent.
	WeakpointApply   int
	WeakpointConsume int
	// Celica Minerva command normals: the main state only signals the
	// Minerva puppet; damage/physics/startup are merged from the ea
	// MinervaAtk* state in analyzeMoveState.
	IsMinervaCommand bool
	FollowupOnly     bool
	NeutralOnly      bool
	HitstunOnly      bool
	DisallowSame     bool
	MaxChain         int
	SharedGatling    string
	ConditionFlags   map[string]bool
	HasSpecialCond   bool // Character-specific stock/stance/slot condition that might fail mid-combo
	IsStoryOrDebug   bool
	IsCPUDisabled    bool

	// Direct damage & proration extracted from @State (+ spawned projectiles / follow-up states)
	Hits           []HitSpec
	TotalRawDamage int
	AttackLevel    int
	StarterRating  int

	// Timing & reach from Sprite timeline + .jonbin
	StartupFrames  int
	ActiveFrames   int
	RecoveryFrames int
	TotalFrames        int
	PrimaryTotalFrames int // TotalFrames of primary branch (before any post-Recovery alternate Label)
	// ParentEntryFrames: frames a direct-input entry (Mai 236X) spends in its
	// motion-only parent state before the parent enters this move's state.
	ParentEntryFrames int
	ReachMaxX         int
	ReachMinX         int
	ReachMaxY         int
	ReachMinY         int
	HasHitbox         bool

	// Hit physics / juggle / stun properties
	Hitstun       int
	AirUntechable int
	// Counter-hit stun. BBCF adds a per-AttackLevel bonus on a counter hit
	// (+4/+4/+4/+5/+5/+6 grounded hitstun, +11/+12/+12/+14/+15/+16 untechable);
	// a move's CHHitstun / CHAirUntechableTime script op replaces the total.
	CounterHitstun       int
	CounterAirUntechable int
	// Counter-hit overrides for the hit reaction itself: CHStagger/CHCrumple
	// durations (0 = absent, fall back to the normal values), the CH grounded/
	// air hit reaction (Has* set when a CH reaction op was present), CH hard
	// knockdown and CH wall/ground bounce flags (Has* set when present). Only
	// the first hit of a combo can be a counter hit, so these are applied to
	// the starter copy in the verifier's counter mode.
	CounterStagger                int
	CounterCrumple                int
	CounterGroundedHitReaction    int
	HasCounterGroundedHitReaction bool
	CounterAirHitReaction         int
	HasCounterAirHitReaction      bool
	CounterHardKnockdown          bool
	HasCounterHardKnockdown       bool
	CounterWallbounce             bool
	HasCounterWallbounce          bool
	CounterGroundbounce           bool
	HasCounterGroundbounce        bool
	GroundPushback                int
	AirPushbackX                  int
	AirPushbackY                  int
	HasAirPushbackY               bool
	LastRefreshFrame              int // unconditional RefreshHit on an active body sprite
	GravityOnHit                  int
	ForwardMoveX                  int
	GroundedHitReaction           int
	AirHitReaction                int
	Wallbounce                    bool
	Groundbounce                  bool
	FreezeTime                    int
	Stagger                       int
	Crumple                       int
	HardKnockdown                 bool
	Restand                       bool
	IsLow                         bool
	IsOverhead                    bool
	IsInvuln                      bool
	InvulnMask                    uint32 // BBCF.exe CharData+0x998 startup invuln bits
	HasGuardPoint                 bool   // Op22020 GuardPoint (CharData+0x99C)
	IgnoresBurst                  bool   // Op11044 AttackIgnoresBurst (CharData+0x4F8) or Super default
	BlockstunOverride             int    // Op11028 Blockstun (CharData+0x4C0), -1 = AttackLevel default
	AirBlockstunOverride          int    // Op11029 AirBlockstun, -1 = unset
	ChipPct                       int    // Op11031 ChipPercentage (CharData+0x4CC), -1 = default
	DealsChip                     bool   // Special/Super AttackDefaults (CharData+0x661) or ChipPct > 0
	AirBlockAttr                  int    // Op11037 AttackAirAttributeLevel (CharData+0x4EC), >0 = air-unblockable
	IsGuardCrush                  bool   // Op11087 / Op17020 GuardCrush
	LeavesGround                  bool   // Grounded move that launches self airborne (SetSpeedY/AddPosY > 0)
	HasLandingUpon                bool   // Has upon(2)/upon(6) landing transition
	SpawnsDelayedHit              bool   // Body hit + delayed spawned attack object (e.g. Es Crests)
	BuffsSlot                     int    // StoreValue(2, slot, 0, >0) for character buff slot (e.g. Es Chage -> 31)
	RequiredSlot                  int    // Move_Condition SLOT_4..11 / SLOT_31..34 required by engine
	IsLauncher                    bool
	AllowsJugglePickup            bool

	// Exact BBScript cancel permissions
	HitOrBlockCancels []string
	HitCancels        []string
	WhiffCancels      []string
	LateCancels       map[string]int  // CancelEntryStart target -> sprite frames elapsed before the entry opens
	LateBuffered      map[string]bool // CancelBufferStart targets: a press made early fires on the entry frame
	CanJumpCancel     bool
	CanSpecialCancel   bool
	CanBlockSpecCancel bool
	CanSuperCancel     bool
}

// MoveDB holds all combat moves and cancel/juggle metadata parsed directly from one character's BBCF binary data.
type MoveDB struct {
	Code           string
	ComboRate      int
	JumpYVel       int
	SuperJumpYVel  int
	RunStartSpeed  int // positive only for characters with a grounded run
	AirJumpCount   int
	AirDashCount   int
	Moves          map[string]*GameMove
	MoveOrder      []string
	StylishCancels map[string][]string // fromSkill -> []toSkill from MatchInit StylishModeCancels

	// Raw bin state indexes retained for puppet-entity move extraction
	// (e.g. Carl's NirvanaAtk* states live in scr_XXea.bin, not in skills).
	eaStates   map[string]*rawState
	mainStates map[string]*rawState
	mainSubs   map[string]*rawState
	hitboxes   map[string]jonbin.Envelope
}

// ComboStep is one node in a generated combo route.
type ComboStep struct {
	Skill      string // Skill name or movement bridge ("FHighJump", "FJump", "OD")
	EdgeKind   string // "start", "chain", "special", "super", "hjc", "jc", "juggle", "stylish", "od"
	StepDamage int    // Simulated BBCF scaled damage contributed by this step
	HeatSpent  int    // Heat spent on this step (0, 25, 50)
}

// ComboRoute is a fully validated, simulated BBCF combo route synthesized purely from game data.
type ComboRoute struct {
	Starter     string
	Steps       []ComboStep
	TotalDamage int
	TotalHits   int
	HeatCost    int
	UsesOD      bool
	EndsHKD     bool
	HasAirRoute bool
	Score       float64
}

// Notation renders a readable route string like "NmlAtk5B > NmlAtk5C > NmlAtk2C > FHighJump > ...".
func (r *ComboRoute) Notation() string {
	if r == nil || len(r.Steps) == 0 {
		return "(none)"
	}
	parts := make([]string, len(r.Steps))
	for i, s := range r.Steps {
		parts[i] = s.Skill
	}
	return strings.Join(parts, " > ")
}

// CharComboPlan summarizes all game-data generated combos and BBScript edges for one character.
type CharComboPlan struct {
	Code             string
	DB               *MoveDB
	BestMeterless    *ComboRoute
	BestMeter50      *ComboRoute
	BestMeterOD      *ComboRoute
	StarterMeterless map[string]*ComboRoute
	StarterMetered   map[string]*ComboRoute
	BestLauncher     string
	BestODCancelFrom string
	TempEdges        []bbs.TempPriority
}

type rawState struct {
	Name  string
	Insns []bbtools.Instruction
}

func indexBinStates(bin *bbtools.BinScript) map[string]*rawState {
	out := make(map[string]*rawState)
	if bin == nil {
		return out
	}
	var cur *rawState
	for _, ins := range bin.Instructions {
		switch ins.Opcode {
		case bbtools.OpStartState:
			if name, ok := ins.PayloadStr32(0); ok && name != "" {
				cur = &rawState{Name: name}
				out[name] = cur
			}
		case bbtools.OpEndState:
			cur = nil
		default:
			if cur != nil {
				cur.Insns = append(cur.Insns, ins)
			}
		}
	}
	return out
}

func indexBinSubroutines(bin *bbtools.BinScript) map[string]*rawState {
	out := make(map[string]*rawState)
	if bin == nil {
		return out
	}
	var cur *rawState
	for _, ins := range bin.Instructions {
		switch ins.Opcode {
		case bbtools.OpStartSubroutine:
			if name, ok := ins.PayloadStr32(0); ok && name != "" && name != "MatchInit" && name != "PreInit" {
				cur = &rawState{Name: name}
				out[name] = cur
			}
		case bbtools.OpEndSubroutine:
			cur = nil
		default:
			if cur != nil {
				cur.Insns = append(cur.Insns, ins)
			}
		}
	}
	return out
}

// ExtractMoveDB parses scr_XX.bin + scr_XXea.bin + .jonbin directly into a complete combat MoveDB.
func ExtractMoveDB(code string, scrBin *bbtools.BinScript, eaBin *bbtools.BinScript, hbs map[string]jonbin.Envelope) *MoveDB {
	db := &MoveDB{
		Code:           code,
		ComboRate:      60,
		JumpYVel:       34000,
		SuperJumpYVel:  41000,
		AirJumpCount:   1,
		AirDashCount:   1,
		Moves:          make(map[string]*GameMove),
		StylishCancels: make(map[string][]string),
	}
	if scrBin == nil {
		return db
	}

	mainStates := indexBinStates(scrBin)
	mainSubs := indexBinSubroutines(scrBin)
	if eaBin != nil {
		for k, v := range indexBinSubroutines(eaBin) {
			if mainSubs[k] == nil {
				mainSubs[k] = v
			}
		}
	}
	eaStates := indexBinStates(eaBin)
	db.eaStates = eaStates
	db.mainStates = mainStates
	db.mainSubs = mainSubs
	db.hitboxes = hbs
	hasAirFDashState := mainStates["CmnActAirFDash"] != nil && len(mainStates["CmnActAirFDash"].Insns) > 0

	// 1. Parse MatchInit skills, ComboRate, AirDashCount, and StylishModeCancels
	inMatchInit := false
	conditionalDepth := 0
	groundDashEnabled := true
	runMaxSpeed, runAccel := 0, 0
	var cur *GameMove
	for _, ins := range scrBin.Instructions {
		switch ins.Opcode {
		case bbtools.OpStartSubroutine:
			if name, ok := ins.PayloadStr32(0); ok && (name == "MatchInit" || name == "PreInit") {
				inMatchInit = true
				conditionalDepth = 0
			}
			continue
		case bbtools.OpEndSubroutine:
			if inMatchInit {
				inMatchInit = false
				conditionalDepth = 0
				cur = nil
			}
			continue
		}
		if !inMatchInit {
			continue
		}

		if cur == nil {
			switch ins.Opcode {
			case bbtools.OpIf, bbtools.OpIfNot, bbtools.OpElse:
				conditionalDepth++
			case bbtools.OpEndIf, bbtools.OpEndIfNot, bbtools.OpEndElse:
				if conditionalDepth > 0 {
					conditionalDepth--
				}
			case 12002: // FDashInitialVelocity
				if v, ok := ins.PayloadI32(0); ok && conditionalDepth == 0 {
					db.RunStartSpeed = max(0, v)
				}
			case 12003: // FDashAccel
				if v, ok := ins.PayloadI32(0); ok && conditionalDepth == 0 {
					runAccel = v
				}
			case 12004: // FDashMaxVelocity
				if v, ok := ins.PayloadI32(0); ok && conditionalDepth == 0 {
					runMaxSpeed = v
				}
			case 12014: // EnableGroundDash
				if v, ok := ins.PayloadI32(0); ok && conditionalDepth == 0 {
					groundDashEnabled = v != 0
				}
			case 12012: // DoubleJumpCount (jumps available after leaving the ground)
				if v, ok := ins.PayloadI32(0); ok && conditionalDepth == 0 {
					db.AirJumpCount = max(0, v)
				}
			case 12013: // AirDashCount
				if v, ok := ins.PayloadI32(0); ok && conditionalDepth == 0 {
					db.AirDashCount = max(0, v)
				}
			case 12005: // JumpYVelocity (per-character jump launch speed)
				if v, ok := ins.PayloadI32(0); ok && conditionalDepth == 0 && v > 0 {
					db.JumpYVel = v
				}
			case 12006: // SuperJumpYVelocity
				if v, ok := ins.PayloadI32(0); ok && conditionalDepth == 0 && v > 0 {
					db.SuperJumpYVel = v
				}
			case bbtools.OpComboRate:
				if v, ok := ins.PayloadI32(0); ok && v > 0 {
					db.ComboRate = v
				}
			case bbtools.OpMoveRegister:
				conditionalDepth = 0
				name, _ := ins.PayloadStr32(0)
				codeVal, _ := ins.PayloadI32(8)
				cur = &GameMove{
					SkillName:      name,
					StateName:      name,
					InputCode:      codeVal,
					ConditionFlags: make(map[string]bool),
				}
				low := strings.ToLower(name)
				if strings.HasPrefix(name, "DS_") || strings.HasPrefix(name, "BurstDD") ||
					name == "NmlAtkExcite" || name == "NmlAtkDeadAngle" || name == "NmlAtkGuardCrush" ||
					strings.Contains(low, "easy") || strings.Contains(low, "story") || strings.Contains(low, "debug") ||
					strings.Contains(low, "atemi") || strings.Contains(low, "counter") || strings.Contains(low, "parry") {
					cur.IsStoryOrDebug = true
				}
				if strings.HasPrefix(name, "Wolf_") || strings.Contains(name, "NoRod") ||
					strings.HasPrefix(name, "Kakusei_") || strings.Contains(name, "Harisen") ||
					strings.HasSuffix(name, "_Cat") || strings.HasSuffix(name, "_Bat") ||
					strings.HasSuffix(name, "_Hammer") || strings.HasSuffix(name, "_Bomb") ||
					strings.HasSuffix(name, "_Missile") || strings.HasSuffix(name, "_FryingPan") {
					cur.HasSpecialCond = true
				}
				// Es Type:Enhancer (214D Crest buff) unlocks _2nd special follow-ups;
				// they do not exist in unbuffed combos and drop reliably without Crest.
				if code == "es" {
					switch name {
					case "Assault_2nd", "ShotA_2nd", "ShotB_2nd", "AirShotA_2nd", "AirShotB_2nd", "AntiAir_2nd":
						cur.HasSpecialCond = true
						cur.RequiredSlot = 31
					}
				}
				if strings.HasSuffix(name, "_OD") || strings.HasSuffix(name, "OD") || strings.Contains(name, "OverDrive") {
					cur.IsODVariant = true
					cur.RequiresOD = true
				}
			case bbtools.OpStylishModeCancels:
				from, ok1 := ins.PayloadStr32(0)
				to, ok2 := ins.PayloadStr32(32)
				if ok1 && ok2 && from != "" && to != "" && from != to {
					db.StylishCancels[from] = appendUniqueStr(db.StylishCancels[from], to)
				}
			}
			continue
		}

		switch ins.Opcode {
		case bbtools.OpIf, bbtools.OpIfNot, bbtools.OpElse:
			conditionalDepth++
		case bbtools.OpEndIf, bbtools.OpEndIfNot, bbtools.OpEndElse:
			if conditionalDepth > 0 {
				conditionalDepth--
			}
		case bbtools.OpMoveEndRegister:
			decodeExecInput(cur)
			if _, exists := db.Moves[cur.SkillName]; !exists {
				db.Moves[cur.SkillName] = cur
				db.MoveOrder = append(db.MoveOrder, cur.SkillName)
			}
			cur = nil
		case bbtools.OpMoveInput:
			if v, ok := ins.PayloadI32(0); ok {
				iname := scrBin.DB.MoveInputs[v]
				if iname != "" {
					cur.RawInputs = append(cur.RawInputs, iname)
				}
			}
		case bbtools.OpCallState:
			// Story-only actions (e.g. NanDato) aren't the normal match state.
			if st, ok := ins.PayloadStr32(0); ok && st != "" && conditionalDepth == 0 {
				cur.StateName = st
			}
		case bbtools.OpSharedGatling:
			if g, ok := ins.PayloadStr32(0); ok && g != "" {
				cur.SharedGatling = g
			}
		case bbtools.OpNeutralOnly:
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				cur.NeutralOnly = true
			}
		case bbtools.OpSkillChainOnly:
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				cur.FollowupOnly = true
			}
		case bbtools.OpMoveDisallowSame:
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				cur.DisallowSame = true
			}
		case bbtools.OpMoveMaxChain:
			if v, ok := ins.PayloadI32(0); ok && v > 0 {
				cur.MaxChain = v
			}
		case bbtools.OpMoveConditionFunc:
			if fn, ok := ins.PayloadStr32(0); ok && fn != "" {
				// Only flag stance/mode-locked condition functions on non-Super moves
				// (Distortion Drives use functions like IsDRILLReady / Func_Mugen_DD to check ready state).
				lowFn := strings.ToLower(fn)
				isSuperName := strings.Contains(cur.SkillName, "Ultimate") || strings.HasPrefix(cur.SkillName, "DD") ||
					strings.Contains(cur.SkillName, "Super") || strings.Contains(cur.SkillName, "Shin")
				if !isSuperName && !strings.Contains(lowFn, "overdrive") && !strings.Contains(lowFn, "normal") &&
					!strings.Contains(lowFn, "dd") && !strings.Contains(lowFn, "drill") {
					cur.HasSpecialCond = true
				}
			}
		case bbtools.OpHitstunCancelOnly:
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				cur.HitstunOnly = true
			}
		case bbtools.OpCPUUsable:
			if v, ok := ins.PayloadI32(0); ok && v == 0 {
				cur.IsCPUDisabled = true
			}
		case bbtools.OpMoveCondition:
			if v, ok := ins.PayloadI32(0); ok {
				cname := scrBin.DB.MoveConds[v]
				if cname == "" {
					cname = fmt.Sprintf("COND_%d", v)
				}
				cur.ConditionFlags[cname] = true
				switch cname {
				case "HEAT_25":
					if cur.HeatCost < 25 {
						cur.HeatCost = 25
					}
				case "HEAT_50":
					if cur.HeatCost < 50 {
						cur.HeatCost = 50
					}
				case "HEAT_100":
					cur.HeatCost = 100
				case "OVERDRIVE":
					cur.RequiresOD = true
					cur.IsODVariant = true
				case "ASTRAL", "UNLIMITED", "STORY_FLAG_ON", "CD_DEBUG_SKILL":
					cur.IsStoryOrDebug = true
				case "AIR_ONLY":
					if cur.Kind == KindUnknown {
						cur.Kind = KindAirSpecial
					}
				case "MAGATAMA_4":
					// Hakumen's 4-Magatama Distortion Drives act as his 50-meter Supers
					if cur.HeatCost < 50 {
						cur.HeatCost = 50
					}
				case "TOUCH_WALL", "TOUCH_SCREENEDGE", "KNOCKED_DOWN1", "KNOCKED_DOWN2":
					cur.HasSpecialCond = true
				case "SLOT_4", "SLOT_4_IS_1":
					cur.HasSpecialCond = true
					cur.RequiredSlot = 4
				case "SLOT_5":
					cur.HasSpecialCond = true
					cur.RequiredSlot = 5
				case "SLOT_6":
					cur.HasSpecialCond = true
					cur.RequiredSlot = 6
				case "SLOT_7":
					cur.HasSpecialCond = true
					cur.RequiredSlot = 7
				case "SLOT_8":
					cur.HasSpecialCond = true
					cur.RequiredSlot = 8
				case "SLOT_9":
					cur.HasSpecialCond = true
					cur.RequiredSlot = 9
				case "SLOT_10":
					cur.HasSpecialCond = true
					cur.RequiredSlot = 10
				case "SLOT_11":
					cur.HasSpecialCond = true
					cur.RequiredSlot = 11
				case "SLOT_31":
					cur.HasSpecialCond = true
					cur.RequiredSlot = 31
				case "SLOT_32":
					cur.HasSpecialCond = true
					cur.RequiredSlot = 32
				case "SLOT_33":
					cur.HasSpecialCond = true
					cur.RequiredSlot = 33
				case "SLOT_34":
					cur.HasSpecialCond = true
					cur.RequiredSlot = 34
				}
				// PreSkillCheckID0 is default stance (e.g. Litchi Staff Held); ID1+ are alternate stances
				if strings.HasPrefix(cname, "PreSkillCheckID") && cname != "PreSkillCheckID0" {
					cur.HasSpecialCond = true
				}
				if v == 12412 {
					cur.IsStoryOrDebug = true
				}
			}
		}
	}

	if !groundDashEnabled || runAccel < 0 || mainStates["CmnActFDash"] == nil {
		db.RunStartSpeed = 0
	} else {
		if runMaxSpeed > 0 {
			db.RunStartSpeed = min(db.RunStartSpeed, runMaxSpeed)
		}
		// Only use the generic run physics for animation-only runs. A
		// custom dash can hop or reset velocity inside its action script.
		for _, ins := range mainStates["CmnActFDash"].Insns {
			if ins.Opcode >= 1000 && ins.Opcode < 1100 {
				db.RunStartSpeed = 0
				break
			}
		}
	}

	// 2. Analyze every registered skill's @State (+ spawned objects + enterState follow-ups)
	for _, name := range db.MoveOrder {
		m := db.Moves[name]
		if m.IsStoryOrDebug {
			continue
		}
		st := mainStates[m.StateName]
		if st == nil {
			st = mainStates[m.SkillName]
			m.StateName = m.SkillName
		}
		if st == nil {
			if target, entry, ok := resolveDirectFollowup(db, mainStates, m); ok {
				m.StateName = target
				m.ParentEntryFrames = entry
				st = mainStates[target]
			}
		}
		if st == nil {
			continue
		}
		analyzeMoveState(m, st, mainStates, mainSubs, eaStates, hbs)
	}

	// 3. Resolve SharedGatling inheritance
	for _, name := range db.MoveOrder {
		m := db.Moves[name]
		if m.SharedGatling != "" {
			if base, ok := db.Moves[m.SharedGatling]; ok {
				for _, c := range base.HitOrBlockCancels {
					m.HitOrBlockCancels = appendUniqueStr(m.HitOrBlockCancels, c)
				}
				for _, c := range base.HitCancels {
					m.HitCancels = appendUniqueStr(m.HitCancels, c)
				}
				if base.CanJumpCancel {
					m.CanJumpCancel = true
				}
				if base.CanSpecialCancel {
					m.CanSpecialCancel = true
				}
				if base.CanBlockSpecCancel {
					m.CanBlockSpecCancel = true
				}
				if base.CanSuperCancel {
					m.CanSuperCancel = true
				}
			}
		}
	}

	// Hakumen's Magatama stocks are Heat in 1,250-unit increments; the
	// register HeatCost truncates (12/25/37/50), so ceil each stock-priced
	// move to its exact unit cost for budget proofs.
	if db.Code == "ha" {
		for _, m := range db.Moves {
			for cond := range m.ConditionFlags {
				if strings.HasPrefix(cond, "MAGATAMA_") {
					if n, err := strconv.Atoi(strings.TrimPrefix(cond, "MAGATAMA_")); err == nil && n >= 1 && n <= 4 {
						m.HeatCost = (n*1250 + 99) / 100
					}
					break
				}
			}
		}
	}

	synthesizeWeakpointVariants(db)
	synthesizeHexaEdgeDamage(db)
	synthesizePuppetMoves(db)

	if !hasAirFDashState {
		db.AirDashCount = 0
	}

	return db
}

type parsedStateMetrics struct {
	Kind            MoveKind
	Hits            []HitSpec
	AttackLevel     int
	StarterRating   int
	HeatCost        int
	StartupFrames   int
	ActiveFrames    int
	RecoveryFrames     int
	TotalFrames        int
	PrimaryTotalFrames int
	ReachMaxX          int
	ReachMinX       int
	ReachMaxY       int
	ReachMinY       int
	HasHitbox       bool
	Hitstun         int
	AirUntechable   int
	CHHitstun       int
	CHAirUntechable int
	CHStagger       int
	CHCrumple       int
	// CH hit reactions use -1 as the absent sentinel (0 is a real reaction).
	CHGroundedHitReaction int
	CHAirHitReaction      int
	CHHardKnockdown       bool
	CHHardKnockdownSet    bool
	CHWallbounce          bool
	CHWallbounceSet       bool
	CHGroundbounce        bool
	CHGroundbounceSet     bool
	GroundPushback        int
	AirPushbackX          int
	AirPushbackY          int
	HasAirPushbackY       bool
	LastRefreshFrame      int
	GravityOnHit          int
	ForwardMoveX          int
	GroundHitReaction     int
	AirHitReaction        int
	Wallbounce            bool
	Groundbounce          bool
	FreezeTime            int
	Stagger               int
	Crumple               int
	HardKnockdown         bool
	Restand               bool
	IsLow                 bool
	IsOverhead            bool
	IsInvuln              bool
	InvulnMask            uint32
	HasAttrRestrict       bool
	HasGuardPoint         bool
	IgnoresBurst          bool
	BlockstunOverride     int
	AirBlockstunOverride  int
	ChipPct               int
	DealsChip             bool
	AirBlockAttr          int
	IsGuardCrush          bool
	LeavesGround          bool
	HasLandingUpon        bool
	SpawnsDelayedHit      bool
	BuffsSlot             int
	HitOrBlockCancels     []string
	HitCancels            []string
	WhiffCancels          []string
	LateCancels           map[string]int
	LateBuffered          map[string]bool
	CanJumpCancel         bool
	SpecialCancelSet      bool
	CanSpecialCancel      bool
	OpenedSpecCancel      bool
	BlockSpecCancelSet    bool
	CanBlockSpecCancel    bool
	OpenedBlockSpecCancel bool
	CanSuperCancel        bool
}

func defaultMinDmgForKind(k MoveKind, isOD bool) int {
	switch k {
	case KindGroundSuper, KindAirSuper:
		if isOD {
			return 25
		}
		return 20
	case KindGroundSpecial, KindAirSpecial:
		return 15
	default:
		return 10
	}
}

// minervaCommandState detects Celica's Minerva command normals: a main
// state with NoAttackDuringAction and a SendSignal to the puppet entity,
// whose damaging counterpart lives on the ea MinervaAtk* state.
func minervaCommandState(m *GameMove, st *rawState, eaStates map[string]*rawState) (*rawState, bool) {
	if st == nil || eaStates == nil {
		return nil, false
	}
	noAttack := false
	signal := false
	for _, ins := range st.Insns {
		if ins.Opcode == bbtools.OpNoAttackDuringAction {
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				noAttack = true
			}
		}
		if ins.Opcode == bbtools.OpSendSignal {
			signal = true
		}
	}
	if !noAttack || !signal {
		return nil, false
	}
	suffix := strings.TrimPrefix(m.SkillName, "NmlAtk")
	eaSt := eaStates["MinervaAtk"+suffix]
	return eaSt, eaSt != nil
}

// resolveDirectFollowup maps a stateless direct-input registration onto the
// follow-up-only state its motion-only parent enters. Mai's Assault_A_nama
// (INPUT_STRICT_236 + A, no @State) only stores the button in a variable via
// MoveFunctionCall; the parent Assault (motion 236, no button) reads it and
// enterState("Assault_A") from its 7th frame. The entry delay is the parent's
// sprite frames before that enterState, summed linearly over every branch, so
// it can only overcount (conservative).
func resolveDirectFollowup(db *MoveDB, mainStates map[string]*rawState, m *GameMove) (string, int, bool) {
	if m == nil || !strings.HasSuffix(m.SkillName, "_nama") || !m.HasValidExec || m.ExecMotion == "" || m.ExecMotion == "N" {
		return "", 0, false
	}
	target := strings.TrimSuffix(m.SkillName, "_nama")
	if fm := db.Moves[target]; fm == nil || !fm.FollowupOnly || mainStates[target] == nil {
		return "", 0, false
	}
	for _, pname := range db.MoveOrder {
		pm := db.Moves[pname]
		if pm == nil || pm == m || pname == target || pm.FollowupOnly || pm.IsStoryOrDebug {
			continue
		}
		motionOnly, hasMotion := true, false
		for _, tok := range pm.RawInputs {
			if strings.Contains(tok, "PRESS_") || strings.Contains(tok, "HOLD_") {
				motionOnly = false
			}
			if strings.HasSuffix(tok, "_"+m.ExecMotion) {
				hasMotion = true
			}
		}
		if !motionOnly || !hasMotion {
			continue
		}
		ps := mainStates[pm.StateName]
		if ps == nil {
			ps = mainStates[pname]
		}
		if ps == nil {
			continue
		}
		frames := 0
		for _, ins := range ps.Insns {
			switch ins.Opcode {
			case bbtools.OpSprite:
				if d, ok := ins.PayloadI32(8); ok && d > 0 {
					frames += min(d, 60)
				}
			case bbtools.OpEnterState:
				if t, ok := ins.PayloadStr32(0); ok && t == target {
					return target, frames, true
				}
			}
		}
	}
	return "", 0, false
}

func analyzeMoveState(
	m *GameMove,
	st *rawState,
	mainStates map[string]*rawState,
	mainSubs map[string]*rawState,
	eaStates map[string]*rawState,
	hbs map[string]jonbin.Envelope,
) {
	visited := make(map[string]bool)
	pm := parseStateRecursive(st, mainStates, mainSubs, eaStates, hbs, m.IsODVariant, 0, visited)

	// Fallback kind classification from skill name/conditions if AttackDefaults_* wasn't explicit
	if pm.Kind == KindUnknown {
		isAir := m.ConditionFlags["AIR_ONLY"] || strings.HasPrefix(m.SkillName, "NmlAtkAIR") || strings.HasPrefix(m.SkillName, "Air")
		switch {
		case strings.Contains(m.SkillName, "Throw"):
			pm.Kind = KindThrow
		case strings.Contains(m.SkillName, "Astral"):
			pm.Kind = KindAstral
		case m.HeatCost >= 50 || pm.HeatCost >= 50 || strings.Contains(m.SkillName, "Ultimate") || strings.HasPrefix(m.SkillName, "DD"):
			if isAir {
				pm.Kind = KindAirSuper
			} else {
				pm.Kind = KindGroundSuper
			}
		case strings.HasPrefix(m.SkillName, "NmlAtk"):
			if isAir {
				pm.Kind = KindAirNormal
			} else {
				pm.Kind = KindGroundNormal
			}
		default:
			if isAir {
				pm.Kind = KindAirSpecial
			} else {
				pm.Kind = KindGroundSpecial
			}
		}
	}

	if m.ConditionFlags["AIR_ONLY"] && !pm.Kind.IsAir() {
		switch pm.Kind {
		case KindGroundNormal:
			pm.Kind = KindAirNormal
		case KindGroundSpecial:
			pm.Kind = KindAirSpecial
		case KindGroundSuper:
			pm.Kind = KindAirSuper
		}
	}

	m.Kind = pm.Kind
	if pm.HeatCost > m.HeatCost {
		m.HeatCost = pm.HeatCost
	}
	if m.Kind == KindAstral || m.HeatCost >= 100 {
		m.IsStoryOrDebug = true
		return
	}
	if m.Kind.IsSuper() && m.HeatCost == 0 {
		m.HeatCost = 50
	}

	// Normalize MinDmgPct on each hit
	minDef := defaultMinDmgForKind(m.Kind, m.IsODVariant)
	rawTotal := 0
	for i := range pm.Hits {
		if pm.Hits[i].MinDmgPct <= 0 {
			pm.Hits[i].MinDmgPct = minDef
		}
		if pm.Hits[i].AttackP1 <= 0 {
			pm.Hits[i].AttackP1 = 100
		}
		if pm.Hits[i].AttackP2 <= 0 {
			// Unset AttackP2 falls back to BBCF's per-AttackLevel default
			// (Dustloop Attack Level table), not 100: most normals rely on
			// it (e.g. Jin 2B/5C/2C/3C lvl2-3 -> 85/89).
			lvlP2 := []int{75, 80, 85, 89, 92, 94}
			lvl := pm.AttackLevel
			if lvl < 0 {
				lvl = 0
			}
			if lvl >= len(lvlP2) {
				lvl = len(lvlP2) - 1
			}
			pm.Hits[i].AttackP2 = lvlP2[lvl]
		}
		if pm.Hits[i].SMP <= 0 {
			pm.Hits[i].SMP = 85
		}
		rawTotal += pm.Hits[i].Damage
	}

	m.Hits = pm.Hits
	m.TotalRawDamage = rawTotal
	m.AttackLevel = pm.AttackLevel
	m.StarterRating = pm.StarterRating
	m.StartupFrames = pm.StartupFrames
	if m.StartupFrames <= 0 {
		if m.Kind.IsNormal() {
			m.StartupFrames = 8
		} else {
			m.StartupFrames = 13
		}
	}
	m.ActiveFrames = pm.ActiveFrames
	m.RecoveryFrames = pm.RecoveryFrames
	m.TotalFrames = pm.TotalFrames
	m.PrimaryTotalFrames = pm.PrimaryTotalFrames
	m.ReachMaxX = pm.ReachMaxX
	m.ReachMinX = pm.ReachMinX
	m.ReachMaxY = pm.ReachMaxY
	m.ReachMinY = pm.ReachMinY
	m.HasHitbox = pm.HasHitbox
	m.LastRefreshFrame = pm.LastRefreshFrame

	applyStunFrames(m, &pm)
	// Counter-hit reaction overrides (absent unless the script sets CH ops).
	m.CounterStagger = pm.CHStagger
	m.CounterCrumple = pm.CHCrumple
	if pm.CHGroundedHitReaction >= 0 {
		m.CounterGroundedHitReaction = pm.CHGroundedHitReaction
		m.HasCounterGroundedHitReaction = true
	}
	if pm.CHAirHitReaction >= 0 {
		m.CounterAirHitReaction = pm.CHAirHitReaction
		m.HasCounterAirHitReaction = true
	}
	m.CounterHardKnockdown = pm.CHHardKnockdown
	m.HasCounterHardKnockdown = pm.CHHardKnockdownSet
	m.CounterWallbounce = pm.CHWallbounce
	m.HasCounterWallbounce = pm.CHWallbounceSet
	m.CounterGroundbounce = pm.CHGroundbounce
	m.HasCounterGroundbounce = pm.CHGroundbounceSet
	m.GroundPushback = pm.GroundPushback
	m.AirPushbackX = pm.AirPushbackX
	m.AirPushbackY = pm.AirPushbackY
	m.HasAirPushbackY = pm.HasAirPushbackY
	m.GravityOnHit = pm.GravityOnHit
	m.ForwardMoveX = pm.ForwardMoveX
	m.GroundedHitReaction = pm.GroundHitReaction
	m.AirHitReaction = pm.AirHitReaction
	m.Wallbounce = pm.Wallbounce
	m.Groundbounce = pm.Groundbounce
	m.FreezeTime = pm.FreezeTime
	m.Stagger = pm.Stagger
	m.Crumple = pm.Crumple
	m.HardKnockdown = pm.HardKnockdown
	m.Restand = pm.Restand
	m.IsLow = pm.IsLow
	m.IsOverhead = pm.IsOverhead
	m.IsInvuln = pm.IsInvuln
	m.InvulnMask = pm.InvulnMask
	m.HasGuardPoint = pm.HasGuardPoint
	m.IgnoresBurst = pm.IgnoresBurst
	m.BlockstunOverride = pm.BlockstunOverride
	m.AirBlockstunOverride = pm.AirBlockstunOverride
	m.ChipPct = pm.ChipPct
	m.DealsChip = pm.DealsChip
	m.AirBlockAttr = pm.AirBlockAttr
	m.IsGuardCrush = pm.IsGuardCrush
	m.LeavesGround = pm.LeavesGround
	m.HasLandingUpon = pm.HasLandingUpon
	m.SpawnsDelayedHit = pm.SpawnsDelayedHit
	m.BuffsSlot = pm.BuffsSlot

	// Celica Minerva command normals: the main state only signals the
	// Minerva puppet (NoAttackDuringAction + SendSignal); all damage,
	// physics and reach live on the ea MinervaAtk* state. Merge those
	// metrics into the command move (cancels stay the main state's), with
	// startup shifted by the signal delay. The loader gates routes using
	// these moves on Minerva readiness (minerva token).
	if eaSt, ok := minervaCommandState(m, st, eaStates); ok {
		pm2 := parseStateRecursive(eaSt, mainStates, mainSubs, eaStates, hbs, m.IsODVariant, 0, make(map[string]bool))
		if len(pm2.Hits) > 0 {
			minDef := defaultMinDmgForKind(m.Kind, m.IsODVariant)
			lvlP2 := []int{75, 80, 85, 89, 92, 94}
			lvl := pm2.AttackLevel
			if lvl < 0 {
				lvl = 0
			}
			if lvl >= len(lvlP2) {
				lvl = len(lvlP2) - 1
			}
			rawTotal := 0
			for i := range pm2.Hits {
				if pm2.Hits[i].MinDmgPct <= 0 {
					pm2.Hits[i].MinDmgPct = minDef
				}
				if pm2.Hits[i].AttackP1 <= 0 {
					pm2.Hits[i].AttackP1 = 100
				}
				if pm2.Hits[i].AttackP2 <= 0 {
					pm2.Hits[i].AttackP2 = lvlP2[lvl]
				}
				if pm2.Hits[i].SMP <= 0 {
					pm2.Hits[i].SMP = 85
				}
				rawTotal += pm2.Hits[i].Damage
			}
			m.Hits = pm2.Hits
			m.TotalRawDamage = rawTotal
			if pm2.AttackLevel > 0 {
				m.AttackLevel = pm2.AttackLevel
			}
			m.StartupFrames = pm2.StartupFrames + 2
			m.ActiveFrames = pm2.ActiveFrames
			m.RecoveryFrames = pm2.RecoveryFrames
			m.TotalFrames = pm2.TotalFrames + 2
			m.ReachMaxX, m.ReachMinX, m.ReachMaxY, m.ReachMinY = pm2.ReachMaxX, pm2.ReachMinX, pm2.ReachMaxY, pm2.ReachMinY
			m.HasHitbox = pm2.HasHitbox
			m.LastRefreshFrame = 0 // Minerva hits on its own action clock
			applyStunFrames(m, &pm2)
			m.CounterStagger = pm2.CHStagger
			m.CounterCrumple = pm2.CHCrumple
			if pm2.CHGroundedHitReaction >= 0 {
				m.CounterGroundedHitReaction = pm2.CHGroundedHitReaction
				m.HasCounterGroundedHitReaction = true
			}
			if pm2.CHAirHitReaction >= 0 {
				m.CounterAirHitReaction = pm2.CHAirHitReaction
				m.HasCounterAirHitReaction = true
			}
			m.CounterHardKnockdown, m.HasCounterHardKnockdown = pm2.CHHardKnockdown, pm2.CHHardKnockdownSet
			m.CounterWallbounce, m.HasCounterWallbounce = pm2.CHWallbounce, pm2.CHWallbounceSet
			m.CounterGroundbounce, m.HasCounterGroundbounce = pm2.CHGroundbounce, pm2.CHGroundbounceSet
			m.GroundPushback = pm2.GroundPushback
			m.AirPushbackX = pm2.AirPushbackX
			m.AirPushbackY = pm2.AirPushbackY
			m.HasAirPushbackY = pm2.HasAirPushbackY
			m.GravityOnHit = pm2.GravityOnHit
			m.ForwardMoveX = pm2.ForwardMoveX
			m.GroundedHitReaction = pm2.GroundHitReaction
			m.AirHitReaction = pm2.AirHitReaction
			m.Wallbounce = pm2.Wallbounce
			m.Groundbounce = pm2.Groundbounce
			m.FreezeTime = pm2.FreezeTime
			m.Stagger = pm2.Stagger
			m.Crumple = pm2.Crumple
			m.HardKnockdown = pm2.HardKnockdown
			m.Restand = pm2.Restand
			m.IsMinervaCommand = true
		}
	}

	m.HitOrBlockCancels = pm.HitOrBlockCancels
	m.HitCancels = pm.HitCancels
	m.WhiffCancels = pm.WhiffCancels
	m.LateCancels = pm.LateCancels
	m.LateBuffered = pm.LateBuffered
	m.CanJumpCancel = pm.CanJumpCancel

	// Default Special/Super cancel rules in BBCF:
	// Normals can special/super cancel unless explicitly disabled; specials can only super cancel if enabled.
	if pm.SpecialCancelSet {
		m.CanSpecialCancel = pm.CanSpecialCancel
	} else {
		m.CanSpecialCancel = m.Kind.IsNormal()
	}
	if pm.BlockSpecCancelSet {
		m.CanBlockSpecCancel = pm.CanBlockSpecCancel
	} else if pm.SpecialCancelSet {
		m.CanBlockSpecCancel = false
	} else {
		m.CanBlockSpecCancel = m.Kind == KindGroundNormal
	}
	if m.Kind.IsNormal() {
		m.CanSuperCancel = pm.CanSuperCancel || m.CanSpecialCancel
	} else {
		m.CanSuperCancel = pm.CanSuperCancel || (pm.SpecialCancelSet && pm.CanSpecialCancel)
	}

	// Launcher detection strictly from BBCF hit_animation.json launch states & AirPushbackY!
	if !m.Kind.IsAir() && !m.HardKnockdown {
		if m.GroundHitReactionIsLaunch() || (m.CanJumpCancel && m.AirPushbackY >= 16000 && m.AirUntechable >= 22) ||
			m.Groundbounce || m.Wallbounce {
			m.IsLauncher = true
		}
	}

	// Juggle/pickup continuation window strictly from REAL BBCF engine properties:
	// Freeze (Jin Ice!), Wallbounce, Groundbounce, Stagger >= 22, Crumple >= 20, or Restand!
	if !m.HardKnockdown && !m.Kind.IsSuper() && m.TotalRawDamage > 0 {
		if m.FreezeTime >= 22 || m.Wallbounce || m.Groundbounce || m.Stagger >= 22 || m.Crumple >= 20 || m.Restand {
			m.AllowsJugglePickup = true
		}
	}
}

// Defaults from BBCF/Frame_Data#Attack_Level; per-move BBScript values take precedence.
func attackLevelIndex(level int) int {
	if level < 0 {
		return 1
	}
	return min(level, 5)
}

func applyStunFrames(m *GameMove, pm *parsedStateMetrics) {
	lvl := attackLevelIndex(m.AttackLevel)
	m.Hitstun = pm.Hitstun
	if m.Hitstun <= 0 {
		m.Hitstun = [...]int{10, 12, 14, 17, 19, 21}[lvl]
	}
	m.AirUntechable = pm.AirUntechable
	if m.AirUntechable <= 0 {
		m.AirUntechable = [...]int{12, 12, 14, 17, 19, 21}[lvl]
	}
	m.CounterHitstun = pm.CHHitstun
	if m.CounterHitstun <= 0 {
		m.CounterHitstun = m.Hitstun + [...]int{4, 4, 4, 5, 5, 6}[lvl]
	}
	m.CounterAirUntechable = pm.CHAirUntechable
	if m.CounterAirUntechable <= 0 {
		m.CounterAirUntechable = m.AirUntechable + [...]int{11, 12, 12, 14, 15, 16}[lvl]
	}
}

// GroundHitReactionIsLaunch checks BBCF hit_animation.json airborne launch states
// (excludes 0=DEFAULT, 2=STAGGER, 3=CROUCHING, 4=STANDING, 5=STANDING_LOW, 6=PIROUETTE, 7=GUARD_CRUSH).
func (m *GameMove) GroundHitReactionIsLaunch() bool {
	switch m.GroundedHitReaction {
	case 1, 9, 10, 11, 12, 13, 14, 17, 18, 19:
		return true
	}
	return false
}

// parseStateRecursive extracts hits, physics, cancels, spawned projectiles (scr_XXea.bin),
// and chained enterState follow-ups directly from raw BBCF bytecode.
func parseStateRecursive(
	st *rawState,
	mainStates map[string]*rawState,
	mainSubs map[string]*rawState,
	eaStates map[string]*rawState,
	hbs map[string]jonbin.Envelope,
	allowODBranch bool,
	depth int,
	visited map[string]bool,
) parsedStateMetrics {
	var pm parsedStateMetrics
	pm.CHGroundedHitReaction = -1
	pm.CHAirHitReaction = -1
	pm.BlockstunOverride = -1
	pm.AirBlockstunOverride = -1
	pm.ChipPct = -1
	pm.AirBlockAttr = -1
	if st == nil || depth > 3 || visited[st.Name] {
		return pm
	}
	visited[st.Name] = true
	defer delete(visited, st.Name)

	curDmg := 0
	curDmgMult := 100
	curP1 := 100
	curP2 := 0 // 0 = unset; analyzeMoveState fills the Attack-Level default
	curMinDmg := 0
	curSMP := 85
	curSinglePro := false
	noAttackAction := false
	attackOff := false
	noAttackThisSprite := false
	inRecovery := false
	seenPostRecoveryLabel := false
	seenActive := false
	seenRefresh := false
	hitConsumed := false

	// Exact BBScript control-flow tracking:
	//   If(t, v) ... endIf() [Else() ... endElse()]
	//   ifNot(t, v) ... endIfNot() [Else() ... endElse()]
	// Track slots holding Overdrive flag via StoreValue(2, dst, 2, 110) so Ragna Shot() picks
	// 408_dog (normal) vs 408_dogD (OD), NEVER both!
	odAliasSlots := map[int]bool{110: true}
	type branchFrame struct {
		isElse bool
		skip   bool
	}
	branchStack := make([]branchFrame, 0, 8)
	lastEndedIfWasTaken := false
	skipDepth := 0
	uponStack := make([]int, 0, 8)
	inEventUpon := func() bool {
		for _, u := range uponStack {
			if u != 0 {
				return true
			}
		}
		return false
	}

	// Track secondary hit damage inside upon(3) for multi-hit projectile loops (e.g., Jin UltimateSlashShotObj)
	secondaryUponDmg := 0
	loopHitLimit := 0
	hasHitLoop := false
	createdObjects := make([]string, 0, 4)
	enteredStates := make([]string, 0, 4)
	subFallbackHits := make([]HitSpec, 0, 4)
	firstSpriteSeen := false
	activeSpriteStart := 0
	seenConditionalBranch := false

	recordHit := func() {
		if noAttackAction || attackOff || curDmg <= 0 {
			return
		}
		effDmg := curDmg
		if curDmgMult > 0 && curDmgMult != 100 {
			effDmg = (effDmg * curDmgMult) / 100
		}
		if effDmg <= 0 {
			return
		}
		if len(pm.Hits) >= 12 {
			return
		}
		pm.Hits = append(pm.Hits, HitSpec{
			Damage:          effDmg,
			AttackP1:        curP1,
			AttackP2:        curP2,
			MinDmgPct:       curMinDmg,
			SMP:             curSMP,
			SingleProration: curSinglePro,
		})
	}

	for _, ins := range st.Insns {
		// Track StoreValue(2, dst, 2, 110) copying IsInOverdrive into a local slot,
		// and StoreValue(2, slot, 0, >0) setting a character buff/install slot (e.g. Es Chage -> SLOT_31).
		if ins.Opcode == bbtools.OpStoreValue && skipDepth == 0 {
			a0, _ := ins.PayloadI32(0)
			a1, _ := ins.PayloadI32(1)
			a2, _ := ins.PayloadI32(2)
			a3, _ := ins.PayloadI32(3)
			if a0 == 2 && a2 == 2 && odAliasSlots[a3] {
				odAliasSlots[a1] = true
			}
			if a0 == 2 && a2 == 0 && a3 > 0 && !inEventUpon() {
				if (a1 >= 31 && a1 <= 34) || (a1 >= 4 && a1 <= 11) {
					pm.BuffsSlot = a1
				}
			}
		}

		// Track If / EndIf / IfNot / EndIfNot / Else / EndElse
		if ins.Opcode == bbtools.OpIf {
			v0, _ := ins.PayloadI32(0)
			v1, _ := ins.PayloadI32(1)
			skip := false
			if v0 == 2 && odAliasSlots[v1] {
				skip = !allowODBranch
			} else if v0 == 2 && (v1 == 116 || v1 == 137) {
				// 116 = Boss/Unlimited, 137 = Stylish scaling check
				skip = true
			} else if len(branchStack) > 0 && seenConditionalBranch {
				// Inside multi-way conditional variant checks (charge/direction), avoid stacking duplicate variants
				skip = true
			}
			branchStack = append(branchStack, branchFrame{isElse: false, skip: skip})
			if skip {
				skipDepth++
			}
			continue
		}
		if ins.Opcode == bbtools.OpIfNot {
			v0, _ := ins.PayloadI32(0)
			v1, _ := ins.PayloadI32(1)
			skip := false
			if v0 == 2 && odAliasSlots[v1] {
				skip = allowODBranch
			}
			branchStack = append(branchStack, branchFrame{isElse: false, skip: skip})
			if skip {
				skipDepth++
			}
			continue
		}
		if ins.Opcode == bbtools.OpEndIf || ins.Opcode == bbtools.OpEndIfNot {
			if len(branchStack) > 0 {
				top := branchStack[len(branchStack)-1]
				branchStack = branchStack[:len(branchStack)-1]
				if top.skip {
					skipDepth--
					lastEndedIfWasTaken = false
				} else {
					lastEndedIfWasTaken = true
				}
			}
			continue
		}
		if ins.Opcode == bbtools.OpElse {
			// Else executes ONLY when the immediately preceding If/IfNot was NOT taken!
			skip := lastEndedIfWasTaken
			branchStack = append(branchStack, branchFrame{isElse: true, skip: skip})
			if skip {
				skipDepth++
			}
			continue
		}
		if ins.Opcode == bbtools.OpEndElse {
			if len(branchStack) > 0 {
				top := branchStack[len(branchStack)-1]
				branchStack = branchStack[:len(branchStack)-1]
				if top.skip {
					skipDepth--
				}
			}
			lastEndedIfWasTaken = false
			continue
		}

		// Late-gatling input buffer (Hakumen): CancelBufferStart lists are
		// static target names inside upon/If-Else wrappers, so collect them
		// before the upon tracking and branch skipping below.
		if ins.Opcode == bbtools.OpCancelBufferStart && depth == 0 {
			if target, ok := ins.PayloadStr32(0); ok && target != "" {
				if pm.LateBuffered == nil {
					pm.LateBuffered = map[string]bool{}
				}
				pm.LateBuffered[target] = true
			}
			continue
		}

		// Track upon / endUpon
		if ins.Opcode == bbtools.OpUpon {
			u, _ := ins.PayloadI32(0)
			uponStack = append(uponStack, u)
			continue
		}
		if ins.Opcode == bbtools.OpEndUpon {
			if len(uponStack) > 0 {
				uponStack = uponStack[:len(uponStack)-1]
			}
			continue
		}

		if skipDepth > 0 {
			continue
		}

		// Event upon handlers (e.g., upon(2/6) landing, upon(3) damage override, upon(10/11/12/61) hit/block)
		if inEventUpon() {
			topUpon := uponStack[len(uponStack)-1]
			if topUpon == 2 || topUpon == 6 {
				pm.HasLandingUpon = true
			}
			switch ins.Opcode {
			case bbtools.OpDamage:
				if d, ok := ins.PayloadI32(0); ok && d > 0 && (topUpon == 3 || topUpon == 11 || topUpon == 12) {
					secondaryUponDmg = d
				}
			case bbtools.OpOperateTwoOperands:
				// Pattern: OperateTwoOperands(12, 2, var, 0, N) -> compare hit count == N -> EndAttack/SendToLabel
				opType, _ := ins.PayloadI32(0)
				val, _ := ins.PayloadI32(4)
				if opType >= 9 && opType <= 14 && val >= 2 && val <= 16 && (topUpon == 10 || topUpon == 11 || topUpon == 12) {
					loopHitLimit = val
				}
			case bbtools.OpEnterState:
				// Follow-up state on hit/throw (upon 10/11/12/32/etc.)
				if target, ok := ins.PayloadStr32(0); ok && target != "" && target != st.Name {
					if topUpon == 10 || topUpon == 11 || topUpon == 12 || topUpon == 32 {
						enteredStates = appendUniqueStr(enteredStates, target)
					}
				}
			case bbtools.OpCreateObject:
				if obj, ok := ins.PayloadStr32(0); ok && obj != "" {
					if topUpon == 10 || topUpon == 11 || topUpon == 12 || topUpon == 61 {
						createdObjects = append(createdObjects, obj)
					}
				}
			case bbtools.OpAddChain:
				if target, ok := ins.PayloadStr32(0); ok && target != "" && (topUpon == 10 || topUpon == 11 || topUpon == 12 || topUpon == 61) {
					pm.HitOrBlockCancels = appendUniqueStr(pm.HitOrBlockCancels, target)
				}
			case bbtools.OpHitCancel:
				if target, ok := ins.PayloadStr32(0); ok && target != "" && (topUpon == 10 || topUpon == 11 || topUpon == 12) {
					pm.HitCancels = appendUniqueStr(pm.HitCancels, target)
				}
			case bbtools.OpHitOrBlockSpecCancel, bbtools.OpGroundSpecCancel:
				if v, ok := ins.PayloadI32(0); ok && v != 0 && (topUpon == 10 || topUpon == 11 || topUpon == 12 || topUpon == 61) {
					pm.SpecialCancelSet = true
					pm.CanSpecialCancel = true
					pm.OpenedSpecCancel = true
					if topUpon == 10 || topUpon == 61 {
						pm.BlockSpecCancelSet = true
						pm.CanBlockSpecCancel = true
						pm.OpenedBlockSpecCancel = true
					}
				}
			case bbtools.OpHitSpecialCancel, bbtools.OpGroundHitSpecCancel:
				if v, ok := ins.PayloadI32(0); ok && v != 0 && (topUpon == 10 || topUpon == 11 || topUpon == 12) {
					pm.SpecialCancelSet = true
					pm.CanSpecialCancel = true
					pm.OpenedSpecCancel = true
				}
			}
			continue
		}

		switch ins.Opcode {
		case bbtools.OpAtkDefStandNormal, bbtools.OpAtkDefCrouchNormal, bbtools.OpAtkDefSweep:
			if pm.Kind == KindUnknown {
				pm.Kind = KindGroundNormal
			}
			// Proven in BBCF.exe 0x5d3910 / 0x5d3280: standing/crouching normals default AirAttr=3 (air-unblockable).
			if pm.AirBlockAttr < 0 {
				pm.AirBlockAttr = 3
			}
			if ins.Opcode == bbtools.OpAtkDefSweep {
				pm.IsLow = true
			}
		case bbtools.OpAtkDefAirNormal:
			if pm.Kind == KindUnknown {
				pm.Kind = KindAirNormal
			}
		case bbtools.OpAtkDefStandSpecial, bbtools.OpAtkDefSpecProj:
			if pm.Kind == KindUnknown {
				pm.Kind = KindGroundSpecial
			}
			// Proven in BBCF.exe 0x5d3a20: sets CanChipDamage (CharData+0x661)=1, DefaultChipPct=10.
			pm.DealsChip = true
		case bbtools.OpAtkDefAirSpecial:
			if pm.Kind == KindUnknown {
				pm.Kind = KindAirSpecial
			}
			pm.DealsChip = true
		case bbtools.OpAtkDefStandSuper, bbtools.OpAtkDefSuperProj:
			pm.Kind = KindGroundSuper
			// Proven in BBCF.exe 0x5d3b10: sets AttackIgnoresBurst (CharData+0x4F8)=1, CanChipDamage=1.
			pm.DealsChip = true
			pm.IgnoresBurst = true
		case bbtools.OpAtkDefAirSuper:
			pm.Kind = KindAirSuper
			pm.DealsChip = true
			pm.IgnoresBurst = true
		case bbtools.OpAtkDefGuardCrush:
			pm.IsGuardCrush = true
			pm.DealsChip = true
		case bbtools.OpAtkDefGroundThrow, bbtools.OpAtkDefAirThrow, bbtools.OpAtkDefGrab, bbtools.OpAtkDefThrow:
			if pm.Kind == KindUnknown {
				pm.Kind = KindThrow
			}
		case bbtools.OpAtkDefAstral, bbtools.OpAtkDefAirAstral, bbtools.OpAtkDefAstralProj:
			pm.Kind = KindAstral

		case bbtools.OpAttackLevel:
			if v, ok := ins.PayloadI32(0); ok && v > pm.AttackLevel {
				pm.AttackLevel = v
			}
		case bbtools.OpDamage:
			if v, ok := ins.PayloadI32(0); ok {
				curDmg = v
			}
		case bbtools.OpResetDamage:
			curDmg = 0
		case bbtools.OpDamageMultiplier:
			if v, ok := ins.PayloadI32(0); ok && v > 0 {
				curDmgMult = v
			}
		case bbtools.OpAttackP1:
			if v, ok := ins.PayloadI32(0); ok && v > 0 {
				curP1 = v
			}
		case bbtools.OpAttackP2:
			if v, ok := ins.PayloadI32(0); ok && v > 0 {
				curP2 = v
			}
		case bbtools.OpMinimumDamage:
			if v, ok := ins.PayloadI32(0); ok && v > 0 {
				curMinDmg = v
			}
		case bbtools.OpSameMoveProration:
			if v, ok := ins.PayloadI32(0); ok && v > 0 {
				curSMP = v
			}
		case bbtools.OpSingleProration:
			if v, ok := ins.PayloadI32(0); ok {
				curSinglePro = (v != 0)
			}
		case bbtools.OpStarterRating:
			if v, ok := ins.PayloadI32(0); ok {
				pm.StarterRating = v
			}
		case bbtools.OpNoAttackDuringAction:
			if v, ok := ins.PayloadI32(0); ok {
				noAttackAction = (v != 0)
			}
		case bbtools.OpNoAttackDuringSprite:
			noAttackThisSprite = true
		case bbtools.OpRecovery:
			inRecovery = true
		case bbtools.OpLabel:
			if inRecovery {
				seenPostRecoveryLabel = true
			}
		case bbtools.OpMaxObjectHits:
			if v, ok := ins.PayloadI32(0); ok && v >= 1 && v <= 12 {
				loopHitLimit = v
			}
		case bbtools.OpGotoLabel, bbtools.OpGotoLabelIf:
			hasHitLoop = true
		case bbtools.OpRefreshHit:
			// In BBCF engine, RefreshHit() clears the "already hit" lock and re-enables hitbox so the
			// NEXT active sprite deals damage using any Damage()/AttackP2() set after RefreshHit()!
			attackOff = false
			hitConsumed = false
			seenRefresh = true
			if depth == 0 && len(branchStack) == 0 && !inRecovery && activeSpriteStart > 0 {
				pm.LastRefreshFrame = activeSpriteStart
			}
		case bbtools.OpHeatChange:
			if v, ok := ins.PayloadI32(0); ok && v < 0 {
				cost := (-v) / 100
				if cost > pm.HeatCost {
					pm.HeatCost = cost
				}
			}
		case bbtools.OpHitstun:
			if v, ok := ins.PayloadI32(0); ok && v > pm.Hitstun {
				pm.Hitstun = v
			}
		case bbtools.OpAirUntechableTime:
			if v, ok := ins.PayloadI32(0); ok && v > pm.AirUntechable {
				pm.AirUntechable = v
			}
		case bbtools.OpCHHitstun:
			if v, ok := ins.PayloadI32(0); ok && v > pm.CHHitstun {
				pm.CHHitstun = v
			}
		case bbtools.OpCHHitstunReset:
			pm.CHHitstun = 0
		case bbtools.OpCHAirUntechableTime:
			if v, ok := ins.PayloadI32(0); ok && v > pm.CHAirUntechable {
				pm.CHAirUntechable = v
			}
		case bbtools.OpCHAirUntechableReset:
			pm.CHAirUntechable = 0
		case bbtools.OpAirPushbackX:
			if v, ok := ins.PayloadI32(0); ok {
				pm.AirPushbackX = v
			}
		case bbtools.OpAirPushbackY:
			if v, ok := ins.PayloadI32(0); ok {
				pm.AirPushbackY, pm.HasAirPushbackY = v, true
			}
		case bbtools.OpResetAirPushbackY:
			pm.AirPushbackY, pm.HasAirPushbackY = 0, false
		case bbtools.OpGravityOnHit:
			if v, ok := ins.PayloadI32(0); ok && v > 0 {
				pm.GravityOnHit = v
			}
		case bbtools.OpPushback:
			if v, ok := ins.PayloadI32(0); ok && v > pm.GroundPushback {
				pm.GroundPushback = v
			}
		case bbtools.OpAddPosXRelative:
			// Count unconditional position offsets before the first hitbox.
			if v, ok := ins.PayloadI32(0); ok && len(branchStack) == 0 && !seenActive && !inRecovery {
				pm.ForwardMoveX += v
			}
		case bbtools.OpSetSpeedXRelative:
			if v, ok := ins.PayloadI32(0); ok && v > 0 && !seenActive && !inRecovery {
				pm.ForwardMoveX += v * 2
			}
		case bbtools.OpAddSpeedXRelative:
			if v, ok := ins.PayloadI32(0); ok && v > 0 && !seenActive && !inRecovery {
				pm.ForwardMoveX += v
			}
		case bbtools.OpSetPosY, bbtools.OpAddPosY, bbtools.OpSetSpeedY, bbtools.OpAddSpeedY:
			if v, ok := ins.PayloadI32(0); ok && v > 0 && !inRecovery && len(branchStack) == 0 {
				pm.LeavesGround = true
			}
		case bbtools.OpBlockstun:
			if v, ok := ins.PayloadI32(0); ok && v >= 0 && v <= 120 {
				pm.BlockstunOverride = v
			}
		case bbtools.OpAirBlockstun:
			if v, ok := ins.PayloadI32(0); ok && v >= 0 && v <= 120 {
				pm.AirBlockstunOverride = v
			}
		case bbtools.OpChipPercentage:
			if v, ok := ins.PayloadI32(0); ok && v >= 0 {
				pm.ChipPct = v
				if v > 0 {
					pm.DealsChip = true
				}
			}
		case bbtools.OpAttackAirAttr:
			if v, ok := ins.PayloadI32(0); ok && v >= 0 {
				pm.AirBlockAttr = v
			}
		case bbtools.OpAttackIgnoresBurst:
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				pm.IgnoresBurst = true
			}
		case bbtools.OpGuardCrush:
			pm.IsGuardCrush = true
		case bbtools.OpGroundedHitReaction:
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				pm.GroundHitReaction = v
			}
		case bbtools.OpCHGroundedHitReaction:
			if v, ok := ins.PayloadI32(0); ok {
				pm.CHGroundedHitReaction = v
			}
		case bbtools.OpResetCHGroundedHitReaction:
			pm.CHGroundedHitReaction = -1
		case bbtools.OpAirHitReaction:
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				pm.AirHitReaction = v
			}
		case bbtools.OpCHAirHitReaction:
			if v, ok := ins.PayloadI32(0); ok {
				pm.CHAirHitReaction = v
			}
		case bbtools.OpResetCHAirHitReaction:
			pm.CHAirHitReaction = -1
		case bbtools.OpWallbounce:
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				pm.Wallbounce = true
			}
		case bbtools.OpCHWallbounce:
			if v, ok := ins.PayloadI32(0); ok {
				pm.CHWallbounce = v != 0
				pm.CHWallbounceSet = true
			}
		case bbtools.OpResetCHWallbounce:
			pm.CHWallbounce = false
			pm.CHWallbounceSet = true
		case bbtools.OpGroundbounce:
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				pm.Groundbounce = true
			}
		case bbtools.OpCHGroundbounce:
			if v, ok := ins.PayloadI32(0); ok {
				pm.CHGroundbounce = v != 0
				pm.CHGroundbounceSet = true
			}
		case bbtools.OpResetCHGroundbounce:
			pm.CHGroundbounce = false
			pm.CHGroundbounceSet = true
		case bbtools.OpFreezeTime:
			if v, ok := ins.PayloadI32(0); ok && v > pm.FreezeTime {
				pm.FreezeTime = v
			}
		case bbtools.OpStagger:
			if v, ok := ins.PayloadI32(0); ok && v > pm.Stagger {
				pm.Stagger = v
			}
		case bbtools.OpCHStagger:
			if v, ok := ins.PayloadI32(0); ok && v > pm.CHStagger {
				pm.CHStagger = v
			}
		case bbtools.OpResetCHStagger:
			pm.CHStagger = 0
		case bbtools.OpCrumple:
			if v, ok := ins.PayloadI32(0); ok && v > pm.Crumple {
				pm.Crumple = v
			}
		case bbtools.OpCHCrumple:
			if v, ok := ins.PayloadI32(0); ok && v > pm.CHCrumple {
				pm.CHCrumple = v
			}
		case bbtools.OpResetCHCrumple:
			pm.CHCrumple = 0
		case bbtools.OpHardKnockdown:
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				pm.HardKnockdown = true
			}
		case bbtools.OpCHHardKnockdown:
			if v, ok := ins.PayloadI32(0); ok {
				pm.CHHardKnockdown = v != 0
				pm.CHHardKnockdownSet = true
			}
		case bbtools.OpResetCHHardKnockdown:
			pm.CHHardKnockdown = false
			pm.CHHardKnockdownSet = true
		case bbtools.OpRestand:
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				pm.Restand = true
			}
		case bbtools.OpAttackLowAttr:
			if v, ok := ins.PayloadI32(0); ok && v > 0 {
				pm.IsLow = true
			}
		case bbtools.OpAttackHighAttr:
			if v, ok := ins.PayloadI32(0); ok && v > 0 {
				pm.IsOverhead = true
			}
		case bbtools.OpInvincibility:
			if v, ok := ins.PayloadI32(0); ok && v != 0 && !seenActive && !inRecovery {
				pm.InvulnMask |= 0x0002
			}
		case bbtools.OpAttrInvincibility:
			// Proven in BBCF.exe 0x597030: p0=Head(0x08), p1=Body(0x10), p2=Foot(0x20), p3=Proj(0x80000), p4=Throw(0x40).
			// Check !inRecovery (not !seenActive) because head-invuln anti-airs like Es 2C activate
			// AttributeInvincibility(1,0,0,0,0) on their active anti-air swing sprite!
			if !inRecovery {
				pm.HasAttrRestrict = true
				if p0, ok := ins.PayloadI32(0); ok && p0 != 0 {
					pm.InvulnMask |= 0x0008
				}
				if p1, ok := ins.PayloadI32(1); ok && p1 != 0 {
					pm.InvulnMask |= 0x0010
				}
				if p2, ok := ins.PayloadI32(2); ok && p2 != 0 {
					pm.InvulnMask |= 0x0020
				}
				if p3, ok := ins.PayloadI32(3); ok && p3 != 0 {
					pm.InvulnMask |= 0x80000
				}
				if p4, ok := ins.PayloadI32(4); ok && p4 != 0 {
					pm.InvulnMask |= 0x0040
				}
			}
		case bbtools.OpGuardPoint:
			// Proven in BBCF.exe 0x5973c0: writes CharData+0x99C.
			if v, ok := ins.PayloadI32(0); ok && v != 0 && !inRecovery {
				pm.HasGuardPoint = true
			}
		case bbtools.OpStrikeProjInv:
			if v, ok := ins.PayloadI32(0); ok && v != 0 && !seenActive && !inRecovery {
				pm.InvulnMask |= 0x0080
			}
		case bbtools.OpProjectileInvincibility:
			if v, ok := ins.PayloadI32(0); ok && v != 0 && !inRecovery {
				pm.InvulnMask |= 0x0100
			}
		case bbtools.OpBurstInvincibility:
			if v, ok := ins.PayloadI32(0); ok && v != 0 && !inRecovery {
				pm.InvulnMask |= 0x0200
			}
		case bbtools.OpHighInvincibility:
			if v, ok := ins.PayloadI32(0); ok && v != 0 && !inRecovery {
				pm.InvulnMask |= 0x0400
			}
		case bbtools.OpMidInvincibility:
			if v, ok := ins.PayloadI32(0); ok && v != 0 && !inRecovery {
				pm.InvulnMask |= 0x0800
			}
		case bbtools.OpLowInvincibility:
			if v, ok := ins.PayloadI32(0); ok && v != 0 && !inRecovery {
				pm.InvulnMask |= 0x1000
			}
		case bbtools.OpThrowInvincibility:
			if v, ok := ins.PayloadI32(0); ok && v != 0 && !inRecovery {
				pm.InvulnMask |= 0x8000
			}
		case bbtools.OpAirAttackInvincibility:
			if v, ok := ins.PayloadI32(0); ok && v != 0 && !inRecovery {
				pm.InvulnMask |= 0x10000
			}
		case bbtools.OpAddChain:
			if target, ok := ins.PayloadStr32(0); ok && target != "" {
				pm.HitOrBlockCancels = appendUniqueStr(pm.HitOrBlockCancels, target)
			}
		case bbtools.OpHitCancel:
			if target, ok := ins.PayloadStr32(0); ok && target != "" {
				pm.HitCancels = appendUniqueStr(pm.HitCancels, target)
			}
		case bbtools.OpAddFlexChain:
			if target, ok := ins.PayloadStr32(0); ok && target != "" {
				pm.WhiffCancels = appendUniqueStr(pm.WhiffCancels, target)
			}
		case bbtools.OpCancelEntryStart:
			// Late gatling (Hakumen): the cancel into target opens only once
			// the preceding sprites have elapsed, deep in recovery.
			if target, ok := ins.PayloadStr32(0); ok && target != "" && depth == 0 {
				if pm.LateCancels == nil {
					pm.LateCancels = map[string]int{}
				}
				if _, seen := pm.LateCancels[target]; !seen {
					pm.LateCancels[target] = pm.TotalFrames
				}
			}
		case bbtools.OpHitOrBlockJumpCancel, bbtools.OpHitJumpCancel:
			if v, ok := ins.PayloadI32(0); ok && v != 0 {
				pm.CanJumpCancel = true
			}
		case bbtools.OpHitOrBlockSpecCancel, bbtools.OpGroundSpecCancel:
			if v, ok := ins.PayloadI32(0); ok {
				if v != 0 {
					pm.SpecialCancelSet = true
					pm.CanSpecialCancel = true
					pm.OpenedSpecCancel = true
					pm.BlockSpecCancelSet = true
					pm.CanBlockSpecCancel = true
					pm.OpenedBlockSpecCancel = true
				} else {
					if !pm.OpenedSpecCancel {
						pm.SpecialCancelSet = true
						pm.CanSpecialCancel = false
					}
					if !pm.OpenedBlockSpecCancel {
						pm.BlockSpecCancelSet = true
						pm.CanBlockSpecCancel = false
					}
				}
			}
		case bbtools.OpHitSpecialCancel, bbtools.OpGroundHitSpecCancel:
			if v, ok := ins.PayloadI32(0); ok {
				if v != 0 {
					pm.SpecialCancelSet = true
					pm.CanSpecialCancel = true
					pm.OpenedSpecCancel = true
				} else if !pm.OpenedSpecCancel {
					pm.SpecialCancelSet = true
					pm.CanSpecialCancel = false
				}
			}
		case bbtools.OpAttackOff:
			attackOff = true
		case bbtools.OpCallSubroutine:
			if subName, ok := ins.PayloadStr32(0); ok && subName != "" && depth < 2 {
				lowSub := strings.ToLower(subName)
				if !allowODBranch && strings.Contains(lowSub, "overdrive") {
					continue
				}
				if subSt := mainSubs[subName]; subSt != nil {
					sub := parseStateRecursive(subSt, mainStates, mainSubs, eaStates, hbs, allowODBranch, depth+1, visited)
					for _, c := range sub.HitOrBlockCancels {
						pm.HitOrBlockCancels = appendUniqueStr(pm.HitOrBlockCancels, c)
					}
					for _, c := range sub.HitCancels {
						pm.HitCancels = appendUniqueStr(pm.HitCancels, c)
					}
					for _, c := range sub.WhiffCancels {
						pm.WhiffCancels = appendUniqueStr(pm.WhiffCancels, c)
					}
					if sub.CanJumpCancel {
						pm.CanJumpCancel = true
					}
					if sub.SpecialCancelSet {
						pm.SpecialCancelSet = true
						pm.CanSpecialCancel = sub.CanSpecialCancel
					}
					if sub.BlockSpecCancelSet {
						pm.BlockSpecCancelSet = true
						pm.CanBlockSpecCancel = sub.CanBlockSpecCancel
					}
					if sub.FreezeTime > pm.FreezeTime {
						pm.FreezeTime = sub.FreezeTime
					}
					if sub.Wallbounce {
						pm.Wallbounce = true
					}
					if sub.Groundbounce {
						pm.Groundbounce = true
					}
					if sub.HardKnockdown {
						pm.HardKnockdown = true
					}
					if sub.AttackLevel > pm.AttackLevel {
						pm.AttackLevel = sub.AttackLevel
					}
					if sub.Hitstun > pm.Hitstun {
						pm.Hitstun = sub.Hitstun
					}
					if sub.AirUntechable > pm.AirUntechable {
						pm.AirUntechable = sub.AirUntechable
					}
					if sub.BlockstunOverride >= 0 && pm.BlockstunOverride < 0 {
						pm.BlockstunOverride = sub.BlockstunOverride
					}
					if sub.AirBlockstunOverride >= 0 && pm.AirBlockstunOverride < 0 {
						pm.AirBlockstunOverride = sub.AirBlockstunOverride
					}
					if sub.ChipPct >= 0 && pm.ChipPct < 0 {
						pm.ChipPct = sub.ChipPct
					}
					if sub.DealsChip {
						pm.DealsChip = true
					}
					if sub.AirBlockAttr >= 0 && pm.AirBlockAttr < 0 {
						pm.AirBlockAttr = sub.AirBlockAttr
					}
					if sub.IsGuardCrush {
						pm.IsGuardCrush = true
					}
					if sub.InvulnMask != 0 {
						pm.InvulnMask |= sub.InvulnMask
					}
					if sub.HasAttrRestrict {
						pm.HasAttrRestrict = true
					}
					if sub.IsInvuln {
						pm.IsInvuln = true
					}
					if sub.HasGuardPoint {
						pm.HasGuardPoint = true
					}
					if sub.IgnoresBurst {
						pm.IgnoresBurst = true
					}
					if sub.IsLow {
						pm.IsLow = true
					}
					if sub.IsOverhead {
						pm.IsOverhead = true
					}
					if sub.Restand {
						pm.Restand = true
					}
					if sub.Stagger > pm.Stagger {
						pm.Stagger = sub.Stagger
					}
					if sub.Crumple > pm.Crumple {
						pm.Crumple = sub.Crumple
					}
					if sub.LeavesGround {
						pm.LeavesGround = true
					}
					if sub.HasLandingUpon {
						pm.HasLandingUpon = true
					}
					if sub.SpawnsDelayedHit {
						pm.SpawnsDelayedHit = true
					}
					if sub.BuffsSlot > 0 && pm.BuffsSlot == 0 {
						pm.BuffsSlot = sub.BuffsSlot
					}
					if sub.GroundPushback > pm.GroundPushback {
						pm.GroundPushback = sub.GroundPushback
					}
					if sub.HasAirPushbackY && !pm.HasAirPushbackY {
						pm.AirPushbackY, pm.HasAirPushbackY = sub.AirPushbackY, true
					}
					if sub.GravityOnHit > pm.GravityOnHit {
						pm.GravityOnHit = sub.GravityOnHit
					}
					if len(sub.Hits) > 0 && len(subFallbackHits) == 0 {
						subFallbackHits = append(subFallbackHits, sub.Hits...)
					}
				}
			}
		case bbtools.OpCreateObject:
			if obj, ok := ins.PayloadStr32(0); ok && obj != "" {
				if len(branchStack) > 0 {
					seenConditionalBranch = true
				}
				createdObjects = append(createdObjects, obj)
			}
		case bbtools.OpEnterState:
			if target, ok := ins.PayloadStr32(0); ok && target != "" && target != st.Name {
				if len(branchStack) > 0 {
					seenConditionalBranch = true
				}
				enteredStates = appendUniqueStr(enteredStates, target)
			}
		case bbtools.OpEnterStateIfThrow:
			if target, ok := ins.PayloadStr32(0); ok && target != "" && target != st.Name {
				enteredStates = appendUniqueStr(enteredStates, target)
			}
		case bbtools.OpSprite:
			activeSpriteStart = 0
			spName, _ := ins.PayloadStr32(0)
			dur, _ := ins.PayloadI32(8) // 32 bytes string + int32 duration
			if dur < 0 {
				dur = 0
			}
			if dur > 60 {
				dur = 60
			}
			firstSpriteSeen = true
			pm.TotalFrames += dur
			if !seenPostRecoveryLabel {
				pm.PrimaryTotalFrames += dur
			}
			if inRecovery {
				pm.RecoveryFrames += dur
			} else {
				hasHB := false
				if !noAttackAction && !noAttackThisSprite && hbs != nil {
					if env, ok := hbs[spName]; ok {
						hasHB = true
						if len(branchStack) == 0 {
							activeSpriteStart = pm.TotalFrames - dur + 1
						}
						pm.HasHitbox = true
						fwdFar := int(math.Round(-env.MinX*1000.0/10000.0)) * 10000
						fwdNear := int(math.Round(-env.MaxX*1000.0/10000.0)) * 10000
						topY := int(math.Round(-env.MinY*1000.0/10000.0)) * 10000
						botY := int(math.Round(-env.MaxY*1000.0/10000.0)) * 10000
						if fwdFar > pm.ReachMaxX {
							pm.ReachMaxX = fwdFar
						}
						if pm.ReachMinX == 0 || fwdNear < pm.ReachMinX {
							pm.ReachMinX = fwdNear
						}
						if topY > pm.ReachMaxY {
							pm.ReachMaxY = topY
						}
						if pm.ReachMinY == 0 || botY < pm.ReachMinY {
							pm.ReachMinY = botY
						}
					}
				}
				if hasHB || (pm.Kind.IsSuper() && seenRefresh && !hitConsumed && !attackOff && !noAttackAction && curDmg > 0) {
					if !seenActive {
						seenActive = true
					}
					pm.ActiveFrames += dur
					if !hitConsumed && curDmg > 0 {
						recordHit()
						hitConsumed = true
					}
				} else if !seenActive {
					pm.StartupFrames += dur
				}
			}
			noAttackThisSprite = false
		}
	}

	// If Damage() was set on an attacking state without matching a .jonbin sprite key (e.g., EA projectile or throw),
	// still record its primary hit(s)!
	if !hitConsumed && !noAttackAction && curDmg > 0 && (firstSpriteSeen || depth > 0) {
		recordHit()
		hitConsumed = true
	}
	// Generic OpCallSubroutine hit fallback: if the parent state delegated its hit specs to a subroutine
	// (e.g. Jubei HexaEdge, Susanoo/Hakumen shared attack subs) and recorded no direct hits, inherit them.
	if len(pm.Hits) == 0 && len(subFallbackHits) > 0 {
		pm.Hits = append(pm.Hits, subFallbackHits...)
	}

	// Resolve full startup invulnerability from exact BBCF.exe CharData+0x998 bitmask:
	// AttributeInvincibility(1,0,0,0,0) (head-only, e.g. Es 2C/6B) and (0,0,1,0,0) (foot-only, e.g. Es 6A)
	// are NOT full strike-invulnerable reversals; only unrestricted Invincibility(1), full H+B+F, or StrikeProjInv are.
	if ((pm.InvulnMask&0x0002) != 0 && (!pm.HasAttrRestrict || (pm.InvulnMask&0x0038) == 0x0038)) ||
		(pm.InvulnMask&0x0080) != 0 {
		pm.IsInvuln = true
	}

	// Handle bounded multi-hit projectile loops (e.g., Jin UltimateSlashShotObj: hit 1 = 1600, hits 2..5 = 400!)
	if hasHitLoop && loopHitLimit > 1 && len(pm.Hits) > 0 {
		baseHit := pm.Hits[0]
		subDmg := baseHit.Damage
		if secondaryUponDmg > 0 {
			subDmg = secondaryUponDmg
		}
		targetHits := loopHitLimit
		if targetHits > 10 {
			targetHits = 10
		}
		pm.Hits = pm.Hits[:1]
		for len(pm.Hits) < targetHits {
			h := baseHit
			h.Damage = subDmg
			pm.Hits = append(pm.Hits, h)
		}
	}

	// Resolve spawned attack objects (scr_XXea.bin -> e.g. projectiles, Nu swords, Distortion beams, Es Crests)
	parentDirectHits := len(pm.Hits)
	if depth < 2 && len(createdObjects) > 0 {
		seenObjCount := make(map[string]int)
		distinctAttackObjs := 0
		maxDistinct := 1
		if pm.Kind.IsSuper() {
			maxDistinct = 2
		}
		for _, objName := range createdObjects {
			// Cap duplicate spawns of the same object in one state (e.g., 3x UltimateShotOverDrive)
			maxDup := 1
			if pm.Kind.IsSuper() {
				maxDup = 3
			}
			if seenObjCount[objName] >= maxDup {
				continue
			}
			objState := eaStates[objName]
			if objState == nil {
				objState = mainStates[objName]
			}
			if objState == nil {
				continue
			}
			sub := parseStateRecursive(objState, mainStates, mainSubs, eaStates, hbs, allowODBranch, depth+1, visited)
			if len(sub.Hits) == 0 {
				continue // Ignore VFX/particle/sound-only helper objects
			}
			if seenObjCount[objName] == 0 {
				if distinctAttackObjs >= maxDistinct {
					continue
				}
				distinctAttackObjs++
			}
			seenObjCount[objName]++
			if parentDirectHits > 0 && (sub.StartupFrames >= 6 || sub.TotalFrames >= 12) {
				pm.SpawnsDelayedHit = true
			}
			pm.Hits = append(pm.Hits, sub.Hits...)
			if sub.AttackLevel > pm.AttackLevel {
				pm.AttackLevel = sub.AttackLevel
			}
			if sub.FreezeTime > pm.FreezeTime {
				pm.FreezeTime = sub.FreezeTime
			}
			if sub.AirUntechable > pm.AirUntechable {
				pm.AirUntechable = sub.AirUntechable
			}
			if sub.CHHitstun > pm.CHHitstun {
				pm.CHHitstun = sub.CHHitstun
			}
			if sub.CHAirUntechable > pm.CHAirUntechable {
				pm.CHAirUntechable = sub.CHAirUntechable
			}
			if sub.CHStagger > pm.CHStagger {
				pm.CHStagger = sub.CHStagger
			}
			if sub.CHCrumple > pm.CHCrumple {
				pm.CHCrumple = sub.CHCrumple
			}
			if sub.CHGroundedHitReaction >= 0 {
				pm.CHGroundedHitReaction = sub.CHGroundedHitReaction
			}
			if sub.CHAirHitReaction >= 0 {
				pm.CHAirHitReaction = sub.CHAirHitReaction
			}
			if sub.CHHardKnockdownSet {
				pm.CHHardKnockdown = sub.CHHardKnockdown
				pm.CHHardKnockdownSet = true
			}
			if sub.CHWallbounceSet {
				pm.CHWallbounce = sub.CHWallbounce
				pm.CHWallbounceSet = true
			}
			if sub.CHGroundbounceSet {
				pm.CHGroundbounce = sub.CHGroundbounce
				pm.CHGroundbounceSet = true
			}
			if sub.HasAirPushbackY {
				pm.AirPushbackY, pm.HasAirPushbackY = sub.AirPushbackY, true
			}
			if sub.Wallbounce {
				pm.Wallbounce = true
			}
			if sub.Groundbounce {
				pm.Groundbounce = true
			}
			if sub.HardKnockdown {
				pm.HardKnockdown = true
			}
			if sub.Stagger > pm.Stagger {
				pm.Stagger = sub.Stagger
			}
			if sub.Crumple > pm.Crumple {
				pm.Crumple = sub.Crumple
			}
			if sub.Restand {
				pm.Restand = true
			}
		}
	}

	// Resolve enterState follow-ups (e.g., hit-confirm cinematic Distortion followups, command grab slams)
	if depth < 2 && len(enteredStates) > 0 {
		mergedEnter := false
		for _, nextName := range enteredStates {
			// Avoid recursing into common neutral/landing/recovery states
			if strings.HasPrefix(nextName, "CmnAct") || strings.Contains(nextName, "End") || strings.Contains(nextName, "Landing") {
				continue
			}
			nextSt := mainStates[nextName]
			if nextSt == nil {
				continue
			}
			// Only merge at most 1 follow-up attack state per move (prevents summing mutually exclusive branches!)
			sub := parseStateRecursive(nextSt, mainStates, mainSubs, eaStates, hbs, allowODBranch, depth+1, visited)
			if !mergedEnter && len(sub.Hits) > 0 && (len(pm.Hits) == 0 || pm.Kind.IsSuper() || pm.Kind == KindThrow) {
				mergedEnter = true
				pm.Hits = append(pm.Hits, sub.Hits...)
				if sub.HardKnockdown {
					pm.HardKnockdown = true
				}
				if sub.Wallbounce {
					pm.Wallbounce = true
				}
				if sub.Groundbounce {
					pm.Groundbounce = true
				}
				if sub.FreezeTime > pm.FreezeTime {
					pm.FreezeTime = sub.FreezeTime
				}
				if sub.AirUntechable > pm.AirUntechable {
					pm.AirUntechable = sub.AirUntechable
				}
				if sub.CHHitstun > pm.CHHitstun {
					pm.CHHitstun = sub.CHHitstun
				}
				if sub.CHAirUntechable > pm.CHAirUntechable {
					pm.CHAirUntechable = sub.CHAirUntechable
				}
				if sub.CHStagger > pm.CHStagger {
					pm.CHStagger = sub.CHStagger
				}
				if sub.CHCrumple > pm.CHCrumple {
					pm.CHCrumple = sub.CHCrumple
				}
				if sub.CHGroundedHitReaction >= 0 {
					pm.CHGroundedHitReaction = sub.CHGroundedHitReaction
				}
				if sub.CHAirHitReaction >= 0 {
					pm.CHAirHitReaction = sub.CHAirHitReaction
				}
				if sub.CHHardKnockdownSet {
					pm.CHHardKnockdown = sub.CHHardKnockdown
					pm.CHHardKnockdownSet = true
				}
				if sub.CHWallbounceSet {
					pm.CHWallbounce = sub.CHWallbounce
					pm.CHWallbounceSet = true
				}
				if sub.CHGroundbounceSet {
					pm.CHGroundbounce = sub.CHGroundbounce
					pm.CHGroundbounceSet = true
				}
				if sub.HasAirPushbackY {
					pm.AirPushbackY, pm.HasAirPushbackY = sub.AirPushbackY, true
				}
			}
			for _, c := range sub.HitOrBlockCancels {
				pm.HitOrBlockCancels = appendUniqueStr(pm.HitOrBlockCancels, c)
			}
			for _, c := range sub.HitCancels {
				pm.HitCancels = appendUniqueStr(pm.HitCancels, c)
			}
		}
	}

	if len(pm.Hits) > 16 {
		pm.Hits = pm.Hits[:16]
	}
	return pm
}

// SimulateCombo runs BBCF's documented damage formula (Dustloop
// BBCF/Damage) over a move sequence: first hit at 100%, every later hit at
// BaseDamage x ComboRate(60%) x P1(first hit) x cumulative P2 of all
// preceding hits (x SMP on same-special repeats), floored at the move's
// minimum-damage percentage, then x1.10 while Overdrive is active (OD
// supers floor at 25%). There is no per-hit step curve in BBCF; an earlier
// invented step curve overstated early follow-ups by ~1.5x (0.92 vs the
// real 0.60 combo rate) and understated very long routes.
func SimulateCombo(db *MoveDB, steps []ComboStep) *ComboRoute {
	if db == nil || len(steps) == 0 {
		return nil
	}
	out := &ComboRoute{
		Starter: steps[0].Skill,
		Steps:   make([]ComboStep, len(steps)),
	}
	copy(out.Steps, steps)

	hitCount := 0
	initP1 := 1.0
	cumP2 := 1.0
	cumSMP := 1.0
	odActive := false
	usedCount := make(map[string]int)

	for i := range out.Steps {
		s := &out.Steps[i]
		s.StepDamage = 0
		s.HeatSpent = 0

		if s.Skill == "OD" {
			odActive = true
			out.UsesOD = true
			continue
		}
		if s.Skill == "FHighJump" || s.Skill == "FJump" || s.Skill == "AirFDash" || s.Skill == "FDash" {
			if s.Skill == "FHighJump" || s.Skill == "FJump" || s.Skill == "AirFDash" {
				out.HasAirRoute = true
			}
			continue
		}

		mv := db.Moves[s.Skill]
		if mv == nil {
			continue
		}
		if mv.Kind.IsAir() {
			out.HasAirRoute = true
		}
		if mv.IsODVariant {
			odActive = true
			out.UsesOD = true
		}
		s.HeatSpent = mv.HeatCost
		out.HeatCost += mv.HeatCost

		isRepeat := usedCount[s.Skill] > 0
		usedCount[s.Skill]++

		// Same-move proration applies to specials/supers only; repeated
		// normals (across RC/jump planes) keep full damage.
		if isRepeat && (mv.Kind.IsSpecial() || mv.Kind.IsSuper()) && len(mv.Hits) > 0 {
			smp := float64(mv.Hits[0].SMP) / 100.0
			if smp <= 0 || smp > 1.0 {
				smp = 0.85
			}
			cumSMP *= smp
		}

		moveDmg := 0
		singlePro := len(mv.Hits) > 0 && mv.Hits[0].SingleProration
		for hi, h := range mv.Hits {
			hitCount++
			var scale float64
			if hitCount == 1 {
				scale = 1.0
				initP1 = float64(h.AttackP1) / 100.0
				if initP1 <= 0 || initP1 > 1.2 {
					initP1 = 1.0
				}
			} else {
				scale = 0.60 * initP1 * cumP2 * cumSMP
				floorPct := float64(h.MinDmgPct) / 100.0
				if odActive && mv.Kind.IsSuper() && floorPct < 0.25 {
					floorPct = 0.25
				}
				if scale < floorPct {
					scale = floorPct
				}
			}
			if odActive {
				scale *= 1.10
			}
			dmg := int(math.Floor(float64(h.Damage) * scale))
			if dmg < 1 && h.Damage > 0 {
				dmg = 1
			}
			moveDmg += dmg

			if !singlePro || hi == len(mv.Hits)-1 {
				if h.AttackP2 > 0 && h.AttackP2 < 100 {
					cumP2 *= float64(h.AttackP2) / 100.0
				}
			}
		}

		s.StepDamage = moveDmg
		out.TotalDamage += moveDmg
		if mv.HardKnockdown {
			out.EndsHKD = true
		}
	}
	out.TotalHits = hitCount
	return out
}

type searchEdge struct {
	To       string
	EdgeKind string
	Bridge   string // Optional intermediate movement node: "FHighJump", "FJump", "OD"
	Bonus    float64
}

func decodeExecInput(m *GameMove) {
	if m == nil {
		return
	}
	// 1. Check standard normal InputCode (btnByte << 8 | dirByte)
	// dirByte: 0..8 -> ground 1..9; 9..17 -> air j.1..j.9
	if m.InputCode >= 256 && m.InputCode < 1500 {
		btnByte := (m.InputCode >> 8) & 0xFF
		dirByte := m.InputCode & 0xFF
		btnMask := 0
		switch btnByte {
		case 1:
			btnMask = 16
		case 2:
			btnMask = 32
		case 3:
			btnMask = 64
		case 4:
			btnMask = 128
		}
		if btnMask != 0 && dirByte >= 0 && dirByte <= 17 {
			d := (dirByte % 9) + 1
			m.ExecMotion = "N"
			m.ExecDir = d
			m.ExecBtn = btnMask
			m.HasValidExec = true
			return
		}
	}

	// 2. Decode Move_Input sequence for specials, rekkas, and Distortion Drives
	motion := ""
	btnMask := 0
	dirHold := 5
	for _, inp := range m.RawInputs {
		switch inp {
		case "INPUT_4HOLD6", "INPUT_45f_4HOLD6", "INPUT_4HOLD646":
			m.IsChargeMove = true
			motion = "46"
		case "INPUT_2HOLD8", "INPUT_45f_2HOLD8", "INPUT_5f_8HOLD2", "INPUT_20f_8HOLD2":
			m.IsChargeMove = true
			motion = "28"
		case "INPUT_4HOLD128":
			m.IsChargeMove = true
			motion = "428"
		case "INPUT_4HOLD1236":
			m.IsChargeMove = true
			motion = "41236"
		case "INPUT_236", "INPUT_LENIENT_236", "INPUT_STRICT_236":
			motion = "236"
		case "INPUT_214", "INPUT_LENIENT_214", "INPUT_STRICT_214":
			motion = "214"
		case "INPUT_623", "INPUT_LENIENT_623":
			motion = "623"
		case "INPUT_421", "INPUT_LENIENT_421":
			motion = "421"
		case "INPUT_22", "INPUT_LENIENT_22", "INPUT_STRICT_22":
			motion = "22"
		case "INPUT_41236", "INPUT_LENIENT_41236":
			motion = "41236"
		case "INPUT_63214", "INPUT_LENIENT_63214":
			motion = "63214"
		case "INPUT_236236", "INPUT_STRICT_236236":
			motion = "236236"
		case "INPUT_214214":
			motion = "214214"
		case "INPUT_632146", "INPUT_632146or632143", "INPUT_1632143":
			motion = "632146"
		case "INPUT_2363214":
			motion = "2363214"
		case "INPUT_2141236", "INPUT_641236":
			motion = "2141236"
		case "INPUT_421421":
			motion = "214214"
		case "INPUT_46", "INPUT_46_2":
			motion = "46"
		case "INPUT_28":
			motion = "28"
		case "INPUT_66", "INPUT_STRICT_66":
			motion = "66"
		case "INPUT_CIRCLE":
			motion = "360"
		case "INPUT_2xCIRCLE":
			motion = "720"
		case "PRESS_A", "LENIENT_PRESS_A", "HOLD_A", "INPUT_MASH_A":
			btnMask = 16
		case "PRESS_B", "LENIENT_PRESS_B", "HOLD_B", "INPUT_MASH_B":
			btnMask = 32
		case "PRESS_C", "LENIENT_PRESS_C", "HOLD_C", "INPUT_MASH_C":
			btnMask = 64
		case "PRESS_D", "LENIENT_PRESS_D", "HOLD_D", "INPUT_MASH_D":
			btnMask = 128
		case "HOLD_2", "HOLD_2or1or3", "PRESS_2", "PRESS_2or1or3":
			dirHold = 2
		case "HOLD_3", "HOLD_3or2or6", "PRESS_3", "PRESS_3or2or6":
			dirHold = 3
		case "HOLD_4", "HOLD_4or1or7", "PRESS_4", "PRESS_4or1or7":
			dirHold = 4
		case "HOLD_6", "HOLD_6or3or9", "PRESS_6", "PRESS_6or3or9":
			dirHold = 6
		case "HOLD_8", "HOLD_8or7or9", "PRESS_8", "PRESS_8or7or9":
			dirHold = 8
		}
	}

	if btnMask != 0 {
		if motion != "" {
			m.ExecMotion = motion
			m.ExecDir = 5
			m.ExecBtn = btnMask
			m.HasValidExec = true
			return
		}
		// Simple directional button followup (e.g. Jin 214B~C, Celica 5DD, Mai com4_2nd)
		m.ExecMotion = "N"
		m.ExecDir = dirHold
		m.ExecBtn = btnMask
		m.HasValidExec = true
		return
	}

	// 3. Fallback: parse NmlAtk5A / NmlAtkAIR5C naming directly
	if strings.HasPrefix(m.SkillName, "NmlAtkAIR") {
		rest := strings.TrimPrefix(m.SkillName, "NmlAtkAIR")
		if len(rest) == 2 && rest[0] >= '1' && rest[0] <= '9' {
			if b := btnLetterToMask(rest[1]); b != 0 {
				m.ExecMotion = "N"
				m.ExecDir = int(rest[0] - '0')
				m.ExecBtn = b
				m.HasValidExec = true
				return
			}
		}
	} else if strings.HasPrefix(m.SkillName, "NmlAtk") {
		rest := strings.TrimPrefix(m.SkillName, "NmlAtk")
		if len(rest) == 2 && rest[0] >= '1' && rest[0] <= '9' {
			if b := btnLetterToMask(rest[1]); b != 0 {
				m.ExecMotion = "N"
				m.ExecDir = int(rest[0] - '0')
				m.ExecBtn = b
				m.HasValidExec = true
				return
			}
		}
	}
}

func btnLetterToMask(ch byte) int {
	switch ch {
	case 'A':
		return 16
	case 'B':
		return 32
	case 'C':
		return 64
	case 'D':
		return 128
	}
	return 0
}

func isUsableComboMove(m *GameMove, allowMeter int, allowOD bool, allowCharge bool) bool {
	if m == nil || m.IsStoryOrDebug || m.IsCPUDisabled || m.HasSpecialCond {
		return false
	}
	if !m.HasValidExec || (m.IsChargeMove && !allowCharge) {
		return false
	}
	if m.Kind == KindAstral || m.Kind == KindThrow || m.Kind == KindUnknown {
		return false
	}
	if m.TotalRawDamage <= 0 || len(m.Hits) == 0 {
		return false
	}
	if m.HeatCost > allowMeter {
		return false
	}
	if m.RequiresOD && !allowOD {
		return false
	}
	return true
}

// buildCancelNeighbors computes all game-data validated next moves from current move `cur`.
func buildCancelNeighbors(
	db *MoveDB,
	cur *GameMove,
	inAir bool,
	usedGroundJump bool,
	usedAirJump bool,
	usedJugglePickups int,
	allowJuggle bool,
	allowCharge bool,
	usedOD bool,
	remHeat int,
	allowOD bool,
) []searchEdge {
	if cur == nil {
		return nil
	}
	var edges []searchEdge
	seen := make(map[string]bool)
	add := func(to, kind, bridge string, bonus float64) {
		k := bridge + "|" + to
		if seen[k] {
			return
		}
		mv := db.Moves[to]
		if !isUsableComboMove(mv, remHeat, allowOD && (usedOD || bridge == "OD"), allowCharge) {
			return
		}
		// Never cancel into NeutralOnly moves mid-combo
		if mv.NeutralOnly {
			return
		}
		seen[k] = true
		edges = append(edges, searchEdge{To: to, EdgeKind: kind, Bridge: bridge, Bonus: bonus})
	}

	// 1. Direct BBScript chain / hit / whiff cancels
	for _, t := range cur.HitOrBlockCancels {
		if mv := db.Moves[t]; mv != nil && mv.Kind.IsAir() == inAir {
			add(t, "chain", "", 120)
		}
	}
	for _, t := range cur.HitCancels {
		if mv := db.Moves[t]; mv != nil && mv.Kind.IsAir() == inAir {
			add(t, "chain", "", 130)
		}
	}
	for _, t := range cur.WhiffCancels {
		if mv := db.Moves[t]; mv != nil && mv.Kind.IsAir() == inAir {
			add(t, "chain", "", 140)
		}
	}
	for _, t := range lateCancelTargets(cur.LateCancels) {
		if mv := db.Moves[t]; mv != nil && mv.Kind.IsAir() == inAir {
			add(t, "chain", "", 110)
		}
	}

	// 2. ArcSys StylishModeCancels from MatchInit (real in-game cancel/link transitions!)
	for _, t := range db.StylishCancels[cur.SkillName] {
		if t == "FHighJump" || t == "FJump" {
			if !inAir && !usedGroundJump {
				for _, candName := range db.MoveOrder {
					cm := db.Moves[candName]
					if cm != nil && cm.Kind == KindAirNormal && !cm.FollowupOnly && cm.StartupFrames <= 14 {
						add(candName, "hjc", t, 110)
					}
				}
			} else if inAir && !usedAirJump {
				for _, candName := range db.MoveOrder {
					cm := db.Moves[candName]
					if cm != nil && cm.Kind == KindAirNormal && !cm.FollowupOnly && cm.StartupFrames <= 13 {
						add(candName, "jc", "FJump", 100)
					}
				}
			}
			continue
		}
		if mv := db.Moves[t]; mv != nil {
			if mv.Kind.IsAir() == inAir {
				add(t, "stylish", "", 115)
			} else if !inAir && mv.Kind.IsAir() && !usedGroundJump && cur.CanJumpCancel {
				bridge := "FJump"
				if cur.IsLauncher {
					bridge = "FHighJump"
				}
				add(t, "hjc", bridge, 115)
			}
		}
	}

	// 3. Jump Cancel (Ground -> FHighJump/FJump -> AirNormal; Air -> FJump -> AirNormal)
	if cur.CanJumpCancel {
		if !inAir && !usedGroundJump {
			bridge := "FJump"
			if cur.IsLauncher || cur.AirPushbackY >= 12000 || strings.HasSuffix(cur.SkillName, "2C") || strings.HasSuffix(cur.SkillName, "6A") {
				bridge = "FHighJump"
			}
			for _, candName := range db.MoveOrder {
				cm := db.Moves[candName]
				if cm != nil && cm.Kind == KindAirNormal && !cm.FollowupOnly && cm.StartupFrames <= 14 {
					add(candName, "hjc", bridge, 105)
				}
			}
		} else if inAir && !usedAirJump {
			for _, candName := range db.MoveOrder {
				cm := db.Moves[candName]
				if cm != nil && cm.Kind == KindAirNormal && !cm.FollowupOnly && cm.StartupFrames <= 13 {
					add(candName, "jc", "FJump", 95)
				}
			}
		}
	}

	// 4. Special Cancel (Normals -> Specials in matching ground/air plane)
	if cur.CanSpecialCancel {
		for _, candName := range db.MoveOrder {
			cm := db.Moves[candName]
			if cm == nil || !cm.Kind.IsSpecial() || cm.FollowupOnly || cm.NeutralOnly {
				continue
			}
			if cm.Kind.IsAir() != inAir {
				continue
			}
			if cm.StartupFrames > 26 {
				continue
			}
			bonus := 80.0
			if cm.HardKnockdown {
				bonus += 90
			}
			if cm.HeatCost > 0 {
				bonus += 60
			}
			add(candName, "special", "", bonus)
		}
	}

	// 5. Super Cancel (Normals & Specials -> Distortion Drives in matching ground/air plane)
	// Superflash freezes the opponent, so raw cinematic sprite frames never prevent comboing!
	if cur.CanSuperCancel && remHeat >= 50 {
		for _, candName := range db.MoveOrder {
			cm := db.Moves[candName]
			if cm == nil || !cm.Kind.IsSuper() || cm.FollowupOnly || cm.NeutralOnly {
				continue
			}
			if cm.Kind.IsAir() != inAir {
				continue
			}
			bonus := 160.0
			if cm.IsODVariant {
				bonus += 120
			}
			add(candName, "super", "", bonus)
		}
	}

	// 6. Overdrive Cancel (Ground heavy normal -> OD -> ground heavy normal / OD Super!)
	if allowOD && !usedOD && !inAir && cur.Kind == KindGroundNormal && !cur.HardKnockdown &&
		(cur.AttackLevel >= 3 || cur.TotalRawDamage >= 700) {
		for _, candName := range db.MoveOrder {
			cm := db.Moves[candName]
			if cm == nil || cm.Kind.IsAir() || cm.FollowupOnly || cm.NeutralOnly {
				continue
			}
			if (cm.Kind == KindGroundNormal && cm.AttackLevel >= 2 && cm.StartupFrames <= 14) ||
				(cm.Kind == KindGroundSuper && cm.HeatCost <= remHeat) {
				add(candName, "od", "OD", 150)
			}
		}
	}

	// 7. Validated Freeze / Wallbounce / Groundbounce / Restand Pickup (ONLY when allowJuggle is enabled!)
	if allowJuggle && cur.AllowsJugglePickup && usedJugglePickups < 1 {
		for _, candName := range db.MoveOrder {
			cm := db.Moves[candName]
			if cm == nil || cm.FollowupOnly || cm.NeutralOnly {
				continue
			}
			// Ground pickup after freeze/bounce/stagger/crumple/restand
			if cm.Kind == KindGroundNormal && cm.StartupFrames <= 13 && cm.TotalRawDamage >= 450 {
				add(candName, "juggle", "", 70)
			}
			// Direct ground Super cash-out on frozen/wallbounced/staggered opponent
			if cm.Kind == KindGroundSuper && remHeat >= cm.HeatCost {
				add(candName, "juggle", "", 120)
			}
		}
	}

	return edges
}

type beamState struct {
	Steps             []ComboStep
	LastMove          string
	InAir             bool
	UsedGroundJump    bool
	UsedAirJump       bool
	UsedJugglePickups int
	UsedOD            bool
	UsedMoves         map[string]int
	UsedInString      map[string]bool // Prevents circular normal loops (5C->2C->5C) within one string; resets on jump/juggle/OD!
	HeatSpent         int
	AttackMoves       int
	UntechBudget      int
	Route             *ComboRoute
}

func runBeamSearch(
	db *MoveDB,
	starter string,
	maxHeat int,
	allowOD bool,
	allowJuggle bool,
	allowCharge bool,
	targetDmg int,
) *ComboRoute {
	stMove := db.Moves[starter]
	if !isUsableComboMove(stMove, maxHeat, allowOD, allowCharge) || stMove.Kind.IsAir() || stMove.FollowupOnly {
		return nil
	}

	initStep := []ComboStep{{Skill: starter, EdgeKind: "start"}}
	initRoute := SimulateCombo(db, initStep)
	if initRoute == nil {
		return nil
	}

	beam := []beamState{{
		Steps:        initStep,
		LastMove:     starter,
		InAir:        false,
		UsedMoves:    map[string]int{starter: 1},
		UsedInString: map[string]bool{starter: true},
		HeatSpent:    stMove.HeatCost,
		AttackMoves:  1,
		UntechBudget: 105, // Realistic BBCF hitstun-decay budget (~6-9 attack moves)
		Route:        initRoute,
	}}

	var best *ComboRoute
	if maxHeat == 0 {
		best = initRoute
	}
	const maxDepth = 8
	const beamWidth = 80

	for depth := 0; depth < maxDepth; depth++ {
		nextBeam := make([]beamState, 0, beamWidth*3)
		for _, bs := range beam {
			curMove := db.Moves[bs.LastMove]
			if curMove == nil {
				continue
			}
			// Stop extending after a HardKnockdown or Super (unless Super can chain into a followup)
			if curMove.HardKnockdown || (curMove.Kind.IsSuper() && len(curMove.HitOrBlockCancels) == 0 && len(curMove.HitCancels) == 0) {
				continue
			}
			if bs.UntechBudget <= 8 {
				continue
			}

			remHeat := maxHeat - bs.HeatSpent
			neighbors := buildCancelNeighbors(
				db, curMove, bs.InAir, bs.UsedGroundJump, bs.UsedAirJump,
				bs.UsedJugglePickups, allowJuggle, allowCharge, bs.UsedOD, remHeat, allowOD,
			)

			for _, e := range neighbors {
				nm := db.Moves[e.To]
				if nm == nil {
					continue
				}
				resetsString := e.Bridge != "" || e.EdgeKind == "juggle"
				// Never repeat the same normal inside one continuous string (unless MaxChain > 1 on self-chain like 5A>5A)
				if !resetsString && bs.UsedInString[e.To] {
					if !(nm.MaxChain > 1 && bs.LastMove == e.To && bs.UsedMoves[e.To] < 2) {
						continue
					}
				}
				// Global cap: max 2 uses of any normal across entire combo, max 1 of any special/super
				maxUses := 2
				if nm.DisallowSame || nm.Kind.IsSpecial() || nm.Kind.IsSuper() {
					maxUses = 1
				}
				if bs.UsedMoves[e.To] >= maxUses {
					continue
				}
				if bs.HeatSpent+nm.HeatCost > maxHeat {
					continue
				}

				newSteps := make([]ComboStep, len(bs.Steps), len(bs.Steps)+2)
				copy(newSteps, bs.Steps)
				newInAir := bs.InAir
				newGroundJump := bs.UsedGroundJump
				newAirJump := bs.UsedAirJump
				newJuggles := bs.UsedJugglePickups
				newOD := bs.UsedOD
				budgetCost := 13

				if e.Bridge != "" {
					newSteps = append(newSteps, ComboStep{Skill: e.Bridge, EdgeKind: e.EdgeKind})
					switch e.Bridge {
					case "FHighJump":
						newInAir = true
						newGroundJump = true
						budgetCost += 4
					case "FJump":
						if !bs.InAir {
							newInAir = true
							newGroundJump = true
						} else {
							newAirJump = true
						}
						budgetCost += 4
					case "OD":
						newOD = true
						budgetCost -= 10 // OD Cancel freezes combo decay & grants bonus hitstun!
					}
				}
				if e.EdgeKind == "juggle" {
					newInAir = nm.Kind.IsAir()
					newJuggles++
					budgetCost += 12
				} else if nm.Kind.IsAir() {
					newInAir = true
				}
				if nm.Kind.IsSuper() {
					budgetCost += 8
				}

				newSteps = append(newSteps, ComboStep{Skill: e.To, EdgeKind: e.EdgeKind})
				sim := SimulateCombo(db, newSteps)
				if sim == nil {
					continue
				}

				// Score route: primarily real BBCF scaled damage, with reliability bonuses for
				// direct cancels, Hard Knockdown enders, reaching target damage cleanly, and penalizing needless bloat.
				score := float64(sim.TotalDamage) + e.Bonus
				if sim.EndsHKD {
					score += 180
				}
				if sim.TotalDamage >= targetDmg {
					score += 250
				}
				if maxHeat > 0 && sim.HeatCost > 0 {
					score += 260 // Encourage real meter cash-out routes in metered search
				}
				if e.EdgeKind == "juggle" {
					score -= 120 // Prefer guaranteed direct cancels over tight bounce/freeze pickups when damage is close
				}
				score -= float64(bs.AttackMoves) * 32.0 // Favor tighter, higher-damage-per-hit routes
				sim.Score = score

				// For metered search, require actually spending meter (HeatCost > 0) for best selection if possible!
				qualifies := (maxHeat == 0) || (sim.HeatCost > 0)
				if qualifies && (best == nil || sim.TotalDamage > best.TotalDamage ||
					(sim.TotalDamage == best.TotalDamage && sim.Score > best.Score)) {
					best = sim
				}

				usedCopy := make(map[string]int, len(bs.UsedMoves)+1)
				for k, v := range bs.UsedMoves {
					usedCopy[k] = v
				}
				usedCopy[e.To]++

				strCopy := make(map[string]bool, len(bs.UsedInString)+1)
				if !resetsString {
					for k, v := range bs.UsedInString {
						strCopy[k] = v
					}
				}
				strCopy[e.To] = true

				nextBeam = append(nextBeam, beamState{
					Steps:             newSteps,
					LastMove:          e.To,
					InAir:             newInAir,
					UsedGroundJump:    newGroundJump,
					UsedAirJump:       newAirJump,
					UsedJugglePickups: newJuggles,
					UsedOD:            newOD,
					UsedMoves:         usedCopy,
					UsedInString:      strCopy,
					HeatSpent:         bs.HeatSpent + nm.HeatCost,
					AttackMoves:       bs.AttackMoves + 1,
					UntechBudget:      bs.UntechBudget - budgetCost,
					Route:             sim,
				})
			}
		}

		if len(nextBeam) == 0 {
			break
		}
		sort.Slice(nextBeam, func(i, j int) bool {
			return nextBeam[i].Route.Score > nextBeam[j].Route.Score
		})
		if len(nextBeam) > beamWidth {
			nextBeam = nextBeam[:beamWidth]
		}
		beam = nextBeam
	}

	if best == nil {
		return initRoute
	}
	return best
}

// GenerateCombos synthesizes optimal meterless (>=3k target) and meter-spent (4k-5k+ target)
// routes for one character directly from BBCF binary game data (ZERO Dustloop wiki combo dependency).
func GenerateCombos(db *MoveDB) *CharComboPlan {
	plan := &CharComboPlan{
		Code:             db.Code,
		DB:               db,
		StarterMeterless: make(map[string]*ComboRoute),
		StarterMetered:   make(map[string]*ComboRoute),
	}

	// Select practical grounded starters present in this character's MoveDB
	preferredStarters := []string{
		"NmlAtk5B", "NmlAtk2B", "NmlAtk5C", "NmlAtk2C", "NmlAtk6A",
		"NmlAtk5A", "NmlAtk2A", "NmlAtk3C", "NmlAtk5D", "NmlAtk6C",
	}
	var starters []string
	seenStarter := make(map[string]bool)
	for _, s := range preferredStarters {
		if mv := db.Moves[s]; isUsableComboMove(mv, 0, false, false) && !mv.Kind.IsAir() && !mv.FollowupOnly && !mv.NeutralOnly {
			starters = append(starters, s)
			seenStarter[s] = true
		}
	}
	// Fallback: any fast ground normal if a character has unusual skill names
	if len(starters) < 3 {
		for _, name := range db.MoveOrder {
			if seenStarter[name] {
				continue
			}
			mv := db.Moves[name]
			if isUsableComboMove(mv, 0, false, false) && mv.Kind == KindGroundNormal && !mv.FollowupOnly && mv.StartupFrames <= 15 {
				starters = append(starters, name)
				seenStarter[name] = true
				if len(starters) >= 8 {
					break
				}
			}
		}
	}

	for _, st := range starters {
		// Strictly prefer 100% PURE DIRECT-CANCEL non-charge executable routes FIRST (zero timing drops!).
		// Only permit Freeze/Bounce pickup or charge special fallback if pure direct cancels fall short!
		r0 := runBeamSearch(db, st, 0, false, false, false, 3000)
		if r0 == nil || r0.TotalDamage < 3000 {
			if r0j := runBeamSearch(db, st, 0, false, true, true, 3000); r0j != nil && (r0 == nil || r0j.TotalDamage > r0.TotalDamage) {
				r0 = r0j
			}
		}
		if r0 != nil {
			plan.StarterMeterless[st] = r0
			if plan.BestMeterless == nil || r0.TotalDamage > plan.BestMeterless.TotalDamage {
				plan.BestMeterless = r0
			}
		}

		r50 := runBeamSearch(db, st, 50, false, false, false, 4200)
		if r50 == nil || r50.TotalDamage < 4000 {
			if r50j := runBeamSearch(db, st, 50, false, true, true, 4200); r50j != nil && (r50 == nil || r50j.TotalDamage > r50.TotalDamage) {
				r50 = r50j
			}
		}
		if r50 != nil {
			plan.StarterMetered[st] = r50
			if plan.BestMeter50 == nil || r50.TotalDamage > plan.BestMeter50.TotalDamage {
				plan.BestMeter50 = r50
			}
		}

		rOD := runBeamSearch(db, st, 50, true, false, false, 4800)
		if rOD == nil || rOD.TotalDamage < 4500 {
			if rODj := runBeamSearch(db, st, 50, true, true, true, 4800); rODj != nil && (rOD == nil || rODj.TotalDamage > rOD.TotalDamage) {
				rOD = rODj
			}
		}
		if rOD != nil {
			if plan.BestMeterOD == nil || rOD.TotalDamage > plan.BestMeterOD.TotalDamage {
				plan.BestMeterOD = rOD
			}
		}
	}

	// Detect best launcher & best OD-cancel heavy normal directly from game-data routes
	plan.BestLauncher = detectBestLauncher(db, plan)
	plan.BestODCancelFrom = detectBestODCancelFrom(db, plan)

	// Synthesize BBScript SkillEstExTempPriority edges from the discovered game-data optimal routes!
	plan.TempEdges = buildTempEdgesFromPlan(db, plan)
	return plan
}

func detectBestLauncher(db *MoveDB, plan *CharComboPlan) string {
	// Prefer a move that actually precedes FHighJump in our optimal routes
	for _, r := range []*ComboRoute{plan.BestMeterless, plan.BestMeter50, plan.BestMeterOD} {
		if r == nil {
			continue
		}
		for i := 0; i < len(r.Steps)-1; i++ {
			if r.Steps[i+1].Skill == "FHighJump" || r.Steps[i+1].Skill == "FJump" {
				if mv := db.Moves[r.Steps[i].Skill]; mv != nil && !mv.Kind.IsAir() {
					return r.Steps[i].Skill
				}
			}
		}
	}
	// Otherwise pick highest-launch ground normal with jump cancel
	best := ""
	bestY := -1
	for _, name := range db.MoveOrder {
		mv := db.Moves[name]
		if mv != nil && mv.Kind == KindGroundNormal && mv.CanJumpCancel && mv.IsLauncher {
			if mv.AirPushbackY > bestY {
				bestY = mv.AirPushbackY
				best = name
			}
		}
	}
	if best == "" {
		if _, ok := db.Moves["NmlAtk2C"]; ok {
			return "NmlAtk2C"
		}
	}
	return best
}

func detectBestODCancelFrom(db *MoveDB, plan *CharComboPlan) string {
	if plan.BestMeterOD != nil {
		for i := 0; i < len(plan.BestMeterOD.Steps)-1; i++ {
			if plan.BestMeterOD.Steps[i+1].Skill == "OD" {
				return plan.BestMeterOD.Steps[i].Skill
			}
		}
	}
	for _, cand := range []string{"NmlAtk5C", "NmlAtk3C", "NmlAtk6C", "NmlAtk5D", "NmlAtk2C"} {
		if mv := db.Moves[cand]; mv != nil && mv.Kind == KindGroundNormal && mv.TotalRawDamage >= 650 {
			return cand
		}
	}
	return "NmlAtk5C"
}

// buildTempEdgesFromPlan converts the game-data optimal meterless (>=3k) and metered (4k-5k+)
// routes into ranked BBScript SkillEstExTempPriority edges so BBCF's native 1-frame CPU thinker
// executes metered cash-outs when Tension >= 25/50 and falls through cleanly to >=3k meterless BnBs.
func buildTempEdgesFromPlan(db *MoveDB, plan *CharComboPlan) []bbs.TempPriority {
	edgePri := make(map[string]int)
	edgeOrder := make([]string, 0, 48)
	record := func(from, to string, pri int) {
		if from == "" || to == "" || from == to || from == "OD" || to == "OD" {
			return
		}
		key := from + "->" + to
		if cur, exists := edgePri[key]; exists {
			if pri > cur {
				edgePri[key] = pri
			}
			return
		}
		edgePri[key] = pri
		edgeOrder = append(edgeOrder, key)
	}

	emitRoute := func(r *ComboRoute, basePri int) {
		if r == nil || len(r.Steps) < 2 {
			return
		}
		for i := 0; i < len(r.Steps)-1; i++ {
			a := r.Steps[i].Skill
			b := r.Steps[i+1].Skill
			if a == "OD" {
				continue
			}
			if b == "OD" {
				// Skip virtual OD marker; link pre-OD normal to post-OD move (e.g., OD Super!)
				if i+2 < len(r.Steps) {
					b = r.Steps[i+2].Skill
				} else {
					continue
				}
			}
			pri := basePri
			if mvB := db.Moves[b]; mvB != nil {
				if mvB.Kind.IsSuper() || mvB.HeatCost >= 50 {
					pri += 3500000 // Super cash-out wins whenever 50+ Heat is available
				} else if mvB.HeatCost >= 25 {
					pri += 2200000 // EX extender wins whenever 25+ Heat is available
				} else if mvB.FollowupOnly {
					pri += 2800000 // Always finish rekka/followup chains!
				}
			}
			if b == "FHighJump" {
				pri += 2500000 // Strongly prefer High Jump on launchers!
			}
			record(a, b, pri)

			// If jumping from a ground launcher -> FHighJump -> j.X, also ensure FJump fallback exists below FHighJump
			if b == "FHighJump" {
				record(a, "FJump", pri-3500000)
			}
		}
	}

	// Emit highest-priority best routes first, then per-starter routes for full coverage
	emitRoute(plan.BestMeterOD, 17800000)
	emitRoute(plan.BestMeter50, 17200000)
	emitRoute(plan.BestMeterless, 16000000)

	// Deterministic starter iteration
	starterKeys := make([]string, 0, len(plan.StarterMeterless))
	for k := range plan.StarterMeterless {
		starterKeys = append(starterKeys, k)
	}
	sort.Strings(starterKeys)
	for _, k := range starterKeys {
		emitRoute(plan.StarterMetered[k], 16200000)
		emitRoute(plan.StarterMeterless[k], 15000000)
	}

	// Ensure fast light starters (5A/2A) cleanly feed into the best mid starter (5B/2B/5C) via legal HitOrBlockCancel!
	if plan.BestMeterless != nil && len(plan.BestMeterless.Steps) > 0 {
		bestStarter := plan.BestMeterless.Starter
		for _, light := range []string{"NmlAtk5A", "NmlAtk2A"} {
			lm := db.Moves[light]
			if lm == nil {
				continue
			}
			for _, c := range lm.HitOrBlockCancels {
				if c == bestStarter {
					record(light, c, 15200000)
				} else if c == "NmlAtk5B" || c == "NmlAtk2B" || c == "NmlAtk5C" {
					record(light, c, 14200000)
				}
			}
		}
	}

	out := make([]bbs.TempPriority, 0, len(edgeOrder))
	for _, key := range edgeOrder {
		parts := strings.SplitN(key, "->", 2)
		out = append(out, bbs.TempPriority{
			From:     parts[0],
			To:       parts[1],
			Priority: edgePri[key],
		})
	}
	return out
}

func appendUniqueStr(slice []string, val string) []string {
	for _, s := range slice {
		if s == val {
			return slice
		}
	}
	return append(slice, val)
}

// ExecRule is one deterministic frame-accurate rule exported to dist/char_combos_exec.tsv
// and executed directly by bbcf_cpu_ai_loader.dll (bypassing BBCF's native sub_5c5f80 roulette!).
// Mode:
//
//	0 = Meterless >=3k combo cancel (enemyHitstun > 0)
//	1 = Metered 25/50-Heat 4k-5k+ combo cancel (enemyHitstun > 0 && selfHeat >= heatReq*100)
//	2 = Overdrive + 50-Heat 5k+ combo cancel (enemyHitstun > 0 && (selfODActive || selfOD==100%))
//	3 = Safe On-Block pressure cancel (enemyBlockstun > 0, strictly onBlock >= -4!)
//	4 = Fast Safe Neutral Poke (enemyHitstun==0 && enemyBlockstun==0, strictly <=10F & safe & in 80% hitbox!)
type ExecRule struct {
	Abbr     string
	Mode     int
	AirPhase int    // 0 = ground or 1st air string, 1 = post-double-jump air string (for Mode 4: maxReachX!)
	FromAct  string // Current CharData action name (or "FHighJump"/"FJump" while jumping, "NEUTRAL" for Mode 4)
	ToAct    string // Expected next action name
	Motion   string // "N", "HJ", "J", "OD", "236", "214", "623", "421", "22", "41236", "63214", "236236", "214214", "632146", "2363214"
	Dir      int    // Relative numpad dir 1..9
	Btn      int    // 16=A, 32=B, 64=C, 128=D, 0=movement
	MinFrame int    // Earliest action frame to fire cancel (StartupFrames or jump rise frame)
	HeatReq  int    // 0, 25, or 50
	Priority int    // Higher = preferred when multiple rules share (Mode, AirPhase, FromAct)
}

// BuildExecRules compiles a character's game-data optimal combos, safe blockstrings, and fast
// neutral pokes into deterministic C++ DLL execution rules (zero reliance on vanilla sub_5c5f80!).
func BuildExecRules(
	code string,
	plan *CharComboPlan,
	isSafeOnBlock func(skillName string) bool,
	isFastSafeNeutral func(skillName string) (ok bool, reachMaxX int, startup int),
) []ExecRule {
	if plan == nil || plan.DB == nil {
		return nil
	}
	db := plan.DB
	var rules []ExecRule
	seen := make(map[string]int) // key -> index in rules

	addRule := func(r ExecRule) {
		if r.FromAct == "" || r.ToAct == "" || r.Motion == "" {
			return
		}
		key := fmt.Sprintf("%d|%d|%s|%s", r.Mode, r.AirPhase, r.FromAct, r.ToAct)
		if r.Mode <= 3 {
			// For deterministic state machine modes 0..3, keep highest priority rule per (Mode, AirPhase, FromAct)
			key = fmt.Sprintf("%d|%d|%s", r.Mode, r.AirPhase, r.FromAct)
		}
		if idx, exists := seen[key]; exists {
			if r.Priority > rules[idx].Priority {
				rules[idx] = r
			}
			return
		}
		seen[key] = len(rules)
		rules = append(rules, r)
	}

	stepToExec := func(skill string) (motion string, dir int, btn int, heatReq int, ok bool) {
		switch skill {
		case "FHighJump":
			return "HJ", 9, 0, 0, true
		case "FJump":
			return "J", 9, 0, 0, true
		case "OD":
			return "OD", 5, 0, 0, true
		}
		mv := db.Moves[skill]
		if mv == nil || !mv.HasValidExec {
			return "", 0, 0, 0, false
		}
		return mv.ExecMotion, mv.ExecDir, mv.ExecBtn, mv.HeatCost, true
	}

	minCancelFor := func(fromSkill string) int {
		if fromSkill == "FHighJump" || fromSkill == "FJump" {
			return 4
		}
		if fromSkill == "OD" {
			return 2
		}
		mv := db.Moves[fromSkill]
		if mv == nil {
			return 7
		}
		mf := mv.StartupFrames
		if mf < 4 {
			mf = 4
		}
		if mf > 18 {
			mf = 18
		}
		return mf
	}

	emitRouteRules := func(mode int, r *ComboRoute, priBase int) {
		if r == nil || len(r.Steps) < 2 {
			return
		}
		airPhase := 0
		inAir := false
		for i := 0; i < len(r.Steps)-1; i++ {
			from := r.Steps[i].Skill
			to := r.Steps[i+1].Skill

			if from == "FHighJump" {
				inAir = true
			} else if from == "FJump" {
				if inAir {
					airPhase = 1
				} else {
					inAir = true
				}
			} else if mv := db.Moves[from]; mv != nil && !mv.Kind.IsAir() && from != "OD" {
				inAir = false
				airPhase = 0
			}

			// Skip virtual OD step as FromAct (after OD completes, self returns to idle and fires next normal/super!)
			if from == "OD" {
				continue
			}

			motion, dir, btn, heatReq, ok := stepToExec(to)
			if !ok {
				continue
			}
			// If `to` is OD, require 50 Heat on the rule so we only Cancel-OD when we can cash out 5k+!
			if to == "OD" && heatReq < 50 {
				heatReq = 50
			}
			// If this step leads into a Super later in mode 1/2, gate the branch entry on heat!
			routeHeat := heatReq
			if mode >= 1 && r.HeatCost > 0 && routeHeat == 0 {
				// Look ahead: if the next 1..2 steps spend heat, gate this branch on that heat
				for k := i + 1; k < len(r.Steps) && k <= i+2; k++ {
					if nm := db.Moves[r.Steps[k].Skill]; nm != nil && nm.HeatCost > routeHeat {
						routeHeat = nm.HeatCost
					}
				}
			}

			addRule(ExecRule{
				Abbr:     code,
				Mode:     mode,
				AirPhase: airPhase,
				FromAct:  from,
				ToAct:    to,
				Motion:   motion,
				Dir:      dir,
				Btn:      btn,
				MinFrame: minCancelFor(from),
				HeatReq:  routeHeat,
				Priority: priBase + (len(r.Steps) - i),
			})
		}
	}

	// Mode 0: Primary >=3k Meterless Route + all per-starter meterless routes!
	emitRouteRules(0, plan.BestMeterless, 1000)
	starterKeys := make([]string, 0, len(plan.StarterMeterless))
	for k := range plan.StarterMeterless {
		starterKeys = append(starterKeys, k)
	}
	sort.Strings(starterKeys)
	for _, k := range starterKeys {
		emitRouteRules(0, plan.StarterMeterless[k], 700)
	}
	// Ensure 5A/2A/2B/5B/5C ALWAYS bridge smoothly into the best starter if not already covered!
	if plan.BestMeterless != nil && len(plan.BestMeterless.Steps) > 0 {
		for _, stName := range []string{"NmlAtk5A", "NmlAtk2A", "NmlAtk2B", "NmlAtk5B", "NmlAtk5C"} {
			sm := db.Moves[stName]
			if sm == nil {
				continue
			}
			for _, target := range []string{plan.BestMeterless.Starter, "NmlAtk5B", "NmlAtk5C", "NmlAtk2C", "NmlAtk3C"} {
				if target == stName {
					continue
				}
				canChain := false
				for _, c := range sm.HitOrBlockCancels {
					if c == target {
						canChain = true
						break
					}
				}
				if canChain {
					if mot, d, b, h, ok := stepToExec(target); ok && h == 0 {
						addRule(ExecRule{
							Abbr: code, Mode: 0, AirPhase: 0,
							FromAct: stName, ToAct: target,
							Motion: mot, Dir: d, Btn: b,
							MinFrame: minCancelFor(stName), HeatReq: 0, Priority: 500,
						})
						break
					}
				}
			}
		}
	}

	// Mode 1: Primary 4k-5k+ 50-Heat Cash-Out Route + per-starter metered routes
	emitRouteRules(1, plan.BestMeter50, 1000)
	for _, k := range starterKeys {
		emitRouteRules(1, plan.StarterMetered[k], 700)
	}

	// Mode 2: Primary OD + 50-Heat 5k+ Cash-Out Route
	emitRouteRules(2, plan.BestMeterOD, 1000)

	// Mode 3: 100% Safe On-Block Pressure Chain (ONLY OnBlock >= -4 & HitOrBlockCancel legal!)
	safeStarts := []string{"NmlAtk5A", "NmlAtk2A", "NmlAtk5B", "NmlAtk2B", "NmlAtk5C", "NmlAtk6B", "NmlAtk6A"}
	for _, fromName := range safeStarts {
		fm := db.Moves[fromName]
		if fm == nil || fm.Kind != KindGroundNormal {
			continue
		}
		bestTarget := ""
		bestScore := -1
		for _, cand := range fm.HitOrBlockCancels {
			if cand == fromName {
				continue
			}
			cm := db.Moves[cand]
			if cm == nil || cm.Kind != KindGroundNormal || cm.HeatCost > 0 || !cm.HasValidExec {
				continue
			}
			if isSafeOnBlock != nil && !isSafeOnBlock(cand) {
				continue
			}
			if cm.StartupFrames > 14 {
				continue
			}
			sc := 100 - cm.StartupFrames*3 + cm.AttackLevel*15
			// Prefer natural escalation A -> B -> C/6B/6A
			if (fromName == "NmlAtk5A" || fromName == "NmlAtk2A") && (cand == "NmlAtk5B" || cand == "NmlAtk2B") {
				sc += 60
			}
			if (fromName == "NmlAtk5B" || fromName == "NmlAtk2B") && (cand == "NmlAtk5C" || cand == "NmlAtk6B" || cand == "NmlAtk6A") {
				sc += 50
			}
			if sc > bestScore {
				bestScore = sc
				bestTarget = cand
			}
		}
		if bestTarget != "" {
			if mot, d, b, _, ok := stepToExec(bestTarget); ok {
				addRule(ExecRule{
					Abbr: code, Mode: 3, AirPhase: 0,
					FromAct: fromName, ToAct: bestTarget,
					Motion: mot, Dir: d, Btn: b,
					MinFrame: minCancelFor(fromName), HeatReq: 0, Priority: 800,
				})
			}
		}
	}

	// Mode 4: Verified Fast, Safe Neutral Pokes (<= 10F startup, safe on block, strict 82% .jonbin reach!)
	type pokeCand struct {
		name    string
		reach   int
		startup int
		dir     int
		btn     int
	}
	var pokes []pokeCand
	for _, name := range db.MoveOrder {
		mv := db.Moves[name]
		if _, _, ok := normalInput(mv); !ok {
			continue
		}
		if isFastSafeNeutral != nil {
			ok, rMax, st := isFastSafeNeutral(name)
			if !ok {
				continue
			}
			pokes = append(pokes, pokeCand{name: name, reach: rMax, startup: st, dir: mv.ExecDir, btn: mv.ExecBtn})
		}
	}
	sort.SliceStable(pokes, func(i, j int) bool {
		if pokes[i].startup != pokes[j].startup {
			return pokes[i].startup < pokes[j].startup
		}
		return pokes[i].reach > pokes[j].reach
	})
	if len(pokes) > 4 {
		// Keep a long-range option alongside the fastest buttons.
		for i := 4; i < len(pokes); i++ {
			if pokes[i].reach > pokes[3].reach {
				pokes[3] = pokes[i]
			}
		}
		pokes = pokes[:4]
	}
	for i, pk := range pokes {
		addRule(ExecRule{
			Abbr: code, Mode: 4, AirPhase: pk.reach, // AirPhase carries exact 82% guaranteed reachMaxX for Mode 4!
			FromAct: "NEUTRAL", ToAct: pk.name,
			Motion: "N", Dir: pk.dir, Btn: pk.btn,
			MinFrame: pk.startup, HeatReq: 0, Priority: 100 - i*10,
		})
	}

	return rules
}

// WriteExecCombosTSV writes all 36 characters' deterministic DLL combo, safe blockstring, and neutral poke rules.
func WriteExecCombosTSV(allRules []ExecRule, outPath string) error {
	sort.Slice(allRules, func(i, j int) bool {
		if allRules[i].Abbr != allRules[j].Abbr {
			return allRules[i].Abbr < allRules[j].Abbr
		}
		if allRules[i].Mode != allRules[j].Mode {
			return allRules[i].Mode < allRules[j].Mode
		}
		if allRules[i].AirPhase != allRules[j].AirPhase {
			return allRules[i].AirPhase < allRules[j].AirPhase
		}
		return allRules[i].FromAct < allRules[j].FromAct
	})
	var b strings.Builder
	b.WriteString("# abbr\tmode\tairPhaseOrReach\tfromAct\ttoAct\tmotion\tdir\tbtn\tminFrame\theatReq\n")
	for _, r := range allRules {
		fmt.Fprintf(&b, "%s\t%d\t%d\t%s\t%s\t%s\t%d\t%d\t%d\t%d\n",
			r.Abbr, r.Mode, r.AirPhase, r.FromAct, r.ToAct, r.Motion, r.Dir, r.Btn, r.MinFrame, r.HeatReq)
	}
	return writeRosterTSV(outPath, b.String())
}

func writeFileEnsuringDir(outPath string, data []byte) error {
	if err := os.MkdirAll(filepath.Dir(outPath), 0o755); err != nil {
		return err
	}
	f, err := os.CreateTemp(filepath.Dir(outPath), ".ai-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	_, err = f.Write(data)
	closeErr := f.Close()
	if err != nil {
		return err
	}
	if closeErr != nil {
		return closeErr
	}
	return os.Rename(f.Name(), outPath)
}
