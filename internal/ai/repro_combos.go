package ai

import (
	"fmt"
	"sort"
	"strconv"
	"strings"

	"bbcf-ai/internal/bbtools"
	"bbcf-ai/internal/dustloop"
	"bbcf-ai/internal/mapper"
)

// ReproStep is one executable step in a strictly verified original combo route.
type ReproStep struct {
	State    string // Action state name (or "FJump" / "FHighJump")
	Motion   string // "N", "J", "HJ", "236", "214", "623", "421", "22", "41236", "63214", "236236", "214214", "632146", "2363214", "2141236"
	Dir      int    // Relative numpad dir 1..9
	Button   int    // Packed button mask (0 for J/HJ, else 16/32/64/128)
	MinFrame int    // Minimum action frame of the preceding move before cancelling
}

// ReproCombo is an original game-data combo proven reproducible by BBScript cancel,
// frame-advantage/hitstun, untechable-decay, pushback, and .jonbin hitbox simulation.
type ReproCombo struct {
	Starter string
	Target  int // 0=standing, 1=crouching, 2=airborne
	Heat    int // 0 or 50
	Damage  int
	Hits    int
	Steps   []ReproStep
	// Finisher is the last damaging state of the route. The loader matches the move the AI is
	// currently in against Dedicated/Additional starter chains, so that table (which does not
	// know about Heat or hits in route yet at conversion time) stays unambiguous.
	Finisher string
	// StepDamage holds the exact simulated damage of the starter and of every step (+jumps and
	// OD carry 0), letting the loader sum what it has already dealt and only finish a route
	// that pays off within the opponent's remaining HP.
	StepDamage                         []int
	ContactMinX, ContactX, ContactMaxX int // safe starter separations around the simulated contact
	MinWallRoom                        int // space for midscreen pushback before a later hit would be too close
	// Carry is the total opponent displacement (internal units) the route
	// forces toward the attacker's facing side: grounded pushback plus the
	// airborne push component the verifier already charges to separation.
	// Higher carry ends the opponent closer to the corner.
	Carry int
	// Counter is set when the route relies on the starter landing as a
	// counter hit (extra starter stun). The loader only plays these when its
	// counter-hit latch saw the opponent attacking at the confirm frame.
	Counter bool
	// Corner is set when the route was proven with the opponent clamped at
	// the stage wall (cornerBoundUnits). The loader only plays these when
	// the opponent is near the wall at confirm.
	Corner bool
	// Minerva is set when any step is a Celica Minerva command normal. The
	// loader only plays these when Minerva is alive and near the opponent.
	Minerva bool
}

// cornerBoundUnits is the stage wall clamp in internal position units,
// measured in game via the WALL PROBE telemetry (opponent |posX| pinned at
// exactly this value across sessions on the training stage).
const cornerBoundUnits = 1865000

func isSupportedMotion(motion string) bool {
	switch motion {
	case "N", "236", "214", "623", "421", "22",
		"41236", "63214", "236236", "214214", "632146", "2363214", "2141236":
		return true
	}
	return false
}

// reproChargeFrames returns the stated down-charge length of a grounded
// 2[8]X charge move (INPUT_<n>f_2HOLD8), or 0 when the move is not such a
// charge move or its charge length is not stated in the input name.
func reproChargeFrames(m *GameMove) int {
	if m == nil || !m.IsChargeMove || m.ExecMotion != "28" || m.Kind.IsAir() {
		return 0
	}
	for _, inp := range m.RawInputs {
		if !strings.HasPrefix(inp, "INPUT_") || !strings.HasSuffix(inp, "f_2HOLD8") {
			continue
		}
		n, err := strconv.Atoi(strings.TrimSuffix(strings.TrimPrefix(inp, "INPUT_"), "f_2HOLD8"))
		if err == nil && n > 0 {
			return n
		}
	}
	return 0
}

// holdsDownNormal reports whether a grounded normal is pressed with a down
// direction (1/2/3), so a held down-charge keeps accumulating through it.
func holdsDownNormal(info *reproMoveInfo) bool {
	if info == nil || info.puppet || info.mv.ExecMotion != "N" || info.mv.Kind.IsAir() {
		return false
	}
	dir := info.mv.ExecDir
	if d, _, ok := parseNormalDirBtn(strings.TrimPrefix(info.mv.StateName, "NmlAtk")); ok {
		dir = d
	}
	return dir >= 1 && dir <= 3
}

// parseDustloopStartup parses Dustloop startup strings like "11", "6+4", "9+(40 Flash)+4~12",
// "7+(122 Flash)+4<br/>[7+(149 Flash)+4]", or "1+(42 Flash)+7 / 4 / 4".
// Superflash freeze frames inside "(...)" pause the opponent's hitstun timer in BBCF, so they
// are excluded from active startup. Returns (totalActiveStartup, postFlashStartup, ok).
func parseDustloopStartup(raw string) (int, int, bool) {
	s := strings.TrimSpace(raw)
	if s == "" {
		return 0, 0, false
	}
	// Keep the primary (uncharged / base) variant before HTML breaks, brackets, or slash variants.
	for _, sep := range []string{"<br", "<BR", "[", "/"} {
		if pre, _, ok := strings.Cut(s, sep); ok {
			s = strings.TrimSpace(pre)
		}
	}
	// Strip parenthesized flash durations like "(40 Flash)".
	var cleaned strings.Builder
	depth := 0
	for i := 0; i < len(s); i++ {
		switch s[i] {
		case '(':
			depth++
		case ')':
			if depth > 0 {
				depth--
			}
		default:
			if depth == 0 {
				cleaned.WriteByte(s[i])
			}
		}
	}
	parts := strings.Split(cleaned.String(), "+")
	total := 0
	last := 0
	count := 0
	for _, p := range parts {
		p = strings.TrimSpace(p)
		if p == "" {
			continue
		}
		// For ranges like "4~12", take the earliest active hit frame (4).
		if lo, _, ok := strings.Cut(p, "~"); ok {
			p = strings.TrimSpace(lo)
		}
		// Labeled values ("Ground: 19" of "Ground: 19<br/>Air: 15"): the
		// label was cut at <br> but the text before the colon remains.
		if i := strings.LastIndex(p, ":"); i >= 0 {
			p = strings.TrimSpace(p[i+1:])
		}
		n, err := strconv.Atoi(p)
		if err != nil || n < 0 || n > 120 {
			return 0, 0, false
		}
		total += n
		last = n
		count++
	}
	if count == 0 || total <= 0 || total > 120 {
		return 0, 0, false
	}
	return total, max(1, last), true
}

type reproMoveInfo struct {
	mv             *GameMove
	startup        int // conservative worst-case startup frames
	superPostFlash int // post-flash startup for Distortion Drives
	fallbackDamage int // Dustloop damage when move hits via puppet entity (e.g., Celica Minerva)
	reachMaxX      int
	reachMinX      int
	reachMaxY      int
	reachMinY      int
	whiffsCrouch   bool
	minCancelFrame int
	puppet         bool // attack belongs to the puppet entity, not the main character
	entry          bool // non-damaging stance/movement entry (e.g. Amane Kamae) whose follow-ups carry the damage
	chargeFrames   int  // >0: grounded 2[8]X down-charge move needing this many held frames
}

// puppetSpec maps a puppet entity attack state (scr_XXea.bin) to the input
// that commands it and its Dustloop startup total. Puppet attacks are not
// registered skills; they are synthesized into the MoveDB so damage
// simulation, plan export and route playback treat them like other moves.
type puppetSpec struct {
	state       string
	motion      string
	dir, btn    int
	dustStartup int
}

var puppetSpecs = map[string][]puppetSpec{
	"ca": {
		{"NirvanaAtk6D", "N", 6, 128, 29},
		{"NirvanaAtk2D", "N", 2, 128, 33},
		{"NirvanaAtk4D", "N", 4, 128, 26},
		{"NirvanaAtk236D", "41236", 5, 128, 52},
		{"NirvanaAtk623D", "623", 5, 128, 25},
	},
	"rl": {
		{"IGAct_Attack01", "N", 6, 128, 17},
		{"IGAct_Attack02", "N", 2, 128, 25},
		{"IGAct_Attack03", "N", 4, 128, 16},
	},
}

func puppetDustStartup(code, state string) int {
	for _, sp := range puppetSpecs[code] {
		if sp.state == state {
			return sp.dustStartup
		}
	}
	return 0
}

// synthesizePuppetMoves registers puppet entity attacks as GameMoves by
// analyzing their scr_XXea.bin states with the same parser used for skills.
// weakpointOverrides are the property overrides inside a drive move's
// upon(12) weakpoint-consumed branch (If(2,31) upper / If(2,32) lower).
type weakpointOverrides struct {
	typ                                                                 int // 1 upper, 2 lower
	damage                                                              int
	hasDamage                                                           bool
	hitstun                                                             int
	airUnt                                                              int
	stagger                                                             int
	crumple                                                             int
	gReact                                                              int
	aReact                                                              int
	airPushX                                                            int
	airPushY                                                            int
	gravity                                                             int
	pushback                                                            int
	groundB                                                             bool
	wallB                                                               bool
	hardKD                                                              bool
	restand                                                             bool
	hasHitstun, hasAirUnt, hasStagger, hasCrumple, hasGReact, hasAReact bool
	hasAirPushX, hasAirPushY, hasGravity, hasPushback                   bool
}

func scanWeakpointBranch(st *rawState) (weakpointOverrides, bool) {
	var ov weakpointOverrides
	if st == nil {
		return ov, false
	}
	inUpon12 := false
	depth := 0
	collect := false
	for _, ins := range st.Insns {
		switch ins.Opcode {
		case bbtools.OpUpon:
			v, _ := ins.PayloadI32(0)
			inUpon12 = v == 12
			continue
		case bbtools.OpEndUpon:
			inUpon12 = false
			collect = false
			depth = 0
			continue
		}
		if !inUpon12 {
			continue
		}
		if ins.Opcode == bbtools.OpIf || ins.Opcode == bbtools.OpIfNot {
			if depth == 0 && !collect {
				v0, _ := ins.PayloadI32(0)
				v1, _ := ins.PayloadI32(1)
				if ins.Opcode == bbtools.OpIf && v0 == 2 && (v1 == 31 || v1 == 32) {
					collect = true
					depth = 1
					if v1 == 31 {
						ov.typ = 1
					} else {
						ov.typ = 2
					}
					continue
				}
			}
			depth++
			continue
		}
		if ins.Opcode == bbtools.OpEndIf || ins.Opcode == bbtools.OpEndIfNot {
			depth--
			if depth <= 0 {
				collect = false
				depth = 0
			}
			continue
		}
		if !collect {
			continue
		}
		v, ok := ins.PayloadI32(0)
		if !ok {
			continue
		}
		switch ins.Opcode {
		case bbtools.OpDamage:
			ov.damage, ov.hasDamage = v, true
		case bbtools.OpHitstun:
			ov.hitstun, ov.hasHitstun = v, true
		case bbtools.OpAirUntechableTime:
			ov.airUnt, ov.hasAirUnt = v, true
		case bbtools.OpStagger:
			ov.stagger, ov.hasStagger = v, true
		case bbtools.OpCrumple:
			ov.crumple, ov.hasCrumple = v, true
		case bbtools.OpGroundedHitReaction:
			ov.gReact, ov.hasGReact = v, true
		case bbtools.OpAirHitReaction:
			ov.aReact, ov.hasAReact = v, true
		case bbtools.OpAirPushbackX:
			ov.airPushX, ov.hasAirPushX = v, true
		case bbtools.OpAirPushbackY:
			ov.airPushY, ov.hasAirPushY = v, true
		case bbtools.OpGravityOnHit:
			ov.gravity, ov.hasGravity = v, true
		case bbtools.OpResetGravityOnHit:
			ov.gravity, ov.hasGravity = 0, true
		case bbtools.OpPushback:
			ov.pushback, ov.hasPushback = v, true
		case bbtools.OpGroundbounce:
			ov.groundB = v != 0
		case bbtools.OpWallbounce:
			ov.wallB = v != 0
		case bbtools.OpHardKnockdown:
			ov.hardKD = v != 0
		case bbtools.OpRestand:
			ov.restand = v != 0
		}
	}
	return ov, ov.typ > 0
}

// synthesizeWeakpointVariants registers, for each Azrael drive move with an
// upon(12) weakpoint branch, a "<skill>#WP" variant sharing the base move's
// state/input but carrying the consumed-branch property overrides. The
// verifier/search track upper/lower weakpoint flags across the route.
func synthesizeWeakpointVariants(db *MoveDB) {
	if db.Code != "az" {
		return
	}
	var order []string
	for _, name := range db.MoveOrder {
		m := db.Moves[name]
		if m == nil || m.TotalRawDamage <= 0 || m.Kind.IsSuper() || m.Kind == KindAstral || m.Kind == KindThrow {
			continue
		}
		ov, ok := scanWeakpointBranch(db.mainStates[m.StateName])
		if !ok {
			continue
		}
		m.WeakpointApply = ov.typ
		cp := *m
		cp.SkillName = name + "#WP"
		cp.WeakpointApply = 0
		cp.WeakpointConsume = ov.typ
		if ov.hasDamage && len(cp.Hits) > 0 {
			hits := make([]HitSpec, len(cp.Hits))
			copy(hits, cp.Hits)
			hits[0].Damage = ov.damage
			cp.Hits = hits
			tot := 0
			for _, h := range hits {
				tot += h.Damage
			}
			cp.TotalRawDamage = tot
		}
		if ov.hasHitstun {
			cp.Hitstun = ov.hitstun
		}
		if ov.hasAirUnt {
			cp.AirUntechable = ov.airUnt
		}
		if ov.hasStagger {
			cp.Stagger = ov.stagger
		}
		if ov.hasCrumple {
			cp.Crumple = ov.crumple
		}
		if ov.hasGReact {
			cp.GroundedHitReaction = ov.gReact
		}
		if ov.hasAReact {
			cp.AirHitReaction = ov.aReact
		}
		if ov.hasAirPushX {
			cp.AirPushbackX = ov.airPushX
		}
		if ov.hasAirPushY {
			cp.AirPushbackY, cp.HasAirPushbackY = ov.airPushY, true
		}
		if ov.hasGravity {
			cp.GravityOnHit = ov.gravity
		}
		if ov.hasPushback {
			cp.GroundPushback = ov.pushback
		}
		if ov.groundB {
			cp.Groundbounce = true
		}
		if ov.wallB {
			cp.Wallbounce = true
		}
		if ov.hardKD {
			cp.HardKnockdown = true
		}
		if ov.restand {
			cp.Restand = true
		}
		db.Moves[cp.SkillName] = &cp
		order = append(order, cp.SkillName)
	}
	db.MoveOrder = append(db.MoveOrder, order...)
}

// baseTokenOf strips the weakpoint variant suffix for plane/global use
// accounting and BBScript cancel matching (the physical move is the same).
func baseTokenOf(tok string) string {
	if i := len(tok) - 3; i > 0 && tok[i:] == "#WP" {
		return tok[:i]
	}
	return tok
}

// synthesizeHexaEdgeDamage fills in damage/physics for Jubei HexaEdge
// follow-ups whose main states only call an attack-init subroutine (e.g.
// HexaEdge_Atk sets Damage/Hitstun) and spawn ea slash objects (hitboxes).
// The generic parser does not merge subroutine damage, leaving these moves
// at 0 damage and excluded from the index.
func synthesizeHexaEdgeDamage(db *MoveDB) {
	if db.Code != "jb" {
		return
	}
	for _, name := range db.MoveOrder {
		m := db.Moves[name]
		if m == nil || !strings.HasPrefix(name, "HexaEdge") || m.TotalRawDamage > 0 {
			continue
		}
		st := db.mainStates[m.StateName]
		if st == nil {
			st = db.mainStates[name]
		}
		if st == nil {
			continue
		}
		var subPM *parsedStateMetrics
		var reachMaxX, reachMaxY int
		hasBox := false
		for _, ins := range st.Insns {
			switch ins.Opcode {
			case bbtools.OpCallSubroutine:
				if subName, ok := ins.PayloadStr32(0); ok && subPM == nil {
					if subSt := db.mainSubs[subName]; subSt != nil {
						// Depth 1: subroutine states have no sprites, so the
						// end-of-state hit record requires depth>0.
						pm := parseStateRecursive(subSt, db.mainStates, db.mainSubs, db.eaStates, db.hitboxes, m.IsODVariant, 1, make(map[string]bool))
						if len(pm.Hits) > 0 {
							pmCopy := pm
							subPM = &pmCopy
						}
					}
				}
			case bbtools.OpCreateObject:
				if objName, ok := ins.PayloadStr32(0); ok {
					objSt := db.eaStates[objName]
					if objSt == nil {
						objSt = db.mainStates[objName]
					}
					if objSt != nil {
						pm := parseStateRecursive(objSt, db.mainStates, db.mainSubs, db.eaStates, db.hitboxes, m.IsODVariant, 0, make(map[string]bool))
						if pm.ReachMaxX > reachMaxX {
							reachMaxX = pm.ReachMaxX
						}
						if pm.ReachMaxY > reachMaxY {
							reachMaxY = pm.ReachMaxY
						}
						if pm.HasHitbox {
							hasBox = true
						}
					}
				}
			}
		}
		if subPM == nil {
			continue
		}
		minDef := defaultMinDmgForKind(m.Kind, m.IsODVariant)
		lvlP2 := []int{75, 80, 85, 89, 92, 94}
		lvl := subPM.AttackLevel
		if lvl < 0 {
			lvl = 0
		}
		if lvl >= len(lvlP2) {
			lvl = len(lvlP2) - 1
		}
		rawTotal := 0
		for i := range subPM.Hits {
			if subPM.Hits[i].MinDmgPct <= 0 {
				subPM.Hits[i].MinDmgPct = minDef
			}
			if subPM.Hits[i].AttackP1 <= 0 {
				subPM.Hits[i].AttackP1 = 100
			}
			if subPM.Hits[i].AttackP2 <= 0 {
				subPM.Hits[i].AttackP2 = lvlP2[lvl]
			}
			if subPM.Hits[i].SMP <= 0 {
				subPM.Hits[i].SMP = 85
			}
			rawTotal += subPM.Hits[i].Damage
		}
		m.Hits = subPM.Hits
		m.TotalRawDamage = rawTotal
		if subPM.AttackLevel > 0 {
			m.AttackLevel = subPM.AttackLevel
		}
		applyStunFrames(m, subPM)
		m.GroundedHitReaction = subPM.GroundHitReaction
		m.AirHitReaction = subPM.AirHitReaction
		m.Wallbounce = subPM.Wallbounce
		m.Groundbounce = subPM.Groundbounce
		m.HardKnockdown = subPM.HardKnockdown
		m.Restand = subPM.Restand
		m.Stagger = subPM.Stagger
		m.Crumple = subPM.Crumple
		m.FreezeTime = subPM.FreezeTime
		m.GroundPushback = subPM.GroundPushback
		m.AirPushbackX = subPM.AirPushbackX
		m.AirPushbackY = subPM.AirPushbackY
		m.HasAirPushbackY = subPM.HasAirPushbackY
		m.GravityOnHit = subPM.GravityOnHit
		if reachMaxX > 0 {
			m.ReachMaxX = reachMaxX
			m.ReachMaxY = reachMaxY
			m.HasHitbox = hasBox
		}
		// Rekka derive follow-ups are selected by input during the move
		// (HE_Derive* subroutines), not BBScript cancels; register them as
		// explicit hit-cancel edges so search/verifier can chain them.
		switch name {
		case "HexaEdge_1", "HexaEdge_2", "HexaEdge_3", "HexaEdge_4":
			for _, tgt := range []string{"HexaEdge_2", "HexaEdge_3", "HexaEdge_4", "HexaEdge_Blow", "HexaEdge_Upper", "HexaEdge_Low", "HexaEdge_Mid", "HexaEdge_Multi", "HexaEdge_Chage"} {
				m.HitOrBlockCancels = appendUniqueStr(m.HitOrBlockCancels, tgt)
			}
		}
	}
}

func synthesizePuppetMoves(db *MoveDB) {
	specs := puppetSpecs[db.Code]
	if len(specs) == 0 || db.eaStates == nil {
		return
	}
	for _, sp := range specs {
		if _, exists := db.Moves[sp.state]; exists {
			continue
		}
		st := db.eaStates[sp.state]
		if st == nil {
			continue
		}
		m := &GameMove{
			SkillName: sp.state, StateName: sp.state,
			ExecMotion: sp.motion, ExecDir: sp.dir, ExecBtn: sp.btn,
			HasValidExec: true, IsPuppet: true,
		}
		analyzeMoveState(m, st, db.mainStates, db.mainSubs, db.eaStates, db.hitboxes)
		m.Kind = KindGroundSpecial
		m.IsPuppet = true
		m.ExecMotion, m.ExecDir, m.ExecBtn, m.HasValidExec = sp.motion, sp.dir, sp.btn, true
		if m.TotalRawDamage <= 0 || !m.HasHitbox || m.ReachMaxX <= 0 {
			continue
		}
		db.Moves[sp.state] = m
		db.MoveOrder = append(db.MoveOrder, sp.state)
	}
}

func buildReproMoveIndex(db *MoveDB, cm *mapper.CharacterMap, dl *dustloop.CharacterData) map[string]*reproMoveInfo {
	whiffs := make(map[string]bool)
	if dl != nil {
		for _, w := range dl.OverviewWhiffsCrouchers {
			whiffs[strings.ToUpper(strings.TrimSpace(w))] = true
		}
	}
	out := make(map[string]*reproMoveInfo, len(db.Moves))
	for _, name := range db.MoveOrder {
		m := db.Moves[name]
		if m == nil || m.IsStoryOrDebug || m.IsCPUDisabled || (m.IsChargeMove && reproChargeFrames(m) == 0) ||
			(m.HasSpecialCond && !(db.Code == "jb" && strings.HasPrefix(name, "HexaEdge"))) {
			continue
		}
		// Gauge-stock-gated skills (Kokonoe's Gravitron shots) cannot be
		// proven from cancel/timing alone. Hakumen's MAGATAMA_n moves are
		// exempt: Magatama are Heat in 1,250-unit stocks and their HeatCost
		// encodes the stock price (ceiled in ExtractMoveDB), so the normal
		// Heat-budget proof covers them.
		stockLocked := false
		for cond := range m.ConditionFlags {
			if strings.HasSuffix(cond, "_STOCK_AVAILABLE") {
				stockLocked = true
				break
			}
		}
		// Jubei HexaEdge follow-ups require >=1 of 3 stocks; the verifier
		// carries an explicit stock count (starting full) instead of
		// excluding them sight-unseen.
		if db.Code == "jb" && strings.HasPrefix(name, "HexaEdge") {
			stockLocked = false
		}
		if stockLocked {
			continue
		}
		if !m.HasValidExec || (!isSupportedMotion(m.ExecMotion) && reproChargeFrames(m) == 0) || m.ExecBtn == 0 {
			continue
		}
		if m.Kind == KindAstral || m.Kind == KindThrow || m.Kind == KindUnknown {
			continue
		}
		// OD-only supers are admitted: the verifier requires an explicit OD
		// activation token before any RequiresOD move.
		if (m.RequiresOD && !m.Kind.IsSuper()) || m.HeatCost > 50 {
			continue
		}
		if strings.ContainsAny(m.StateName, ":\t\r\n") {
			continue
		}
		// Celica's AN_ Minerva states are follow-up continuations of her
		// D-button skills (already modeled as same-actor moves); marking
		// them puppet-actor measured zero route change, so they stay plain.
		isPup := m.IsPuppet

		// Stance/movement entries (Amane's Kamae 236D, Naoto's Dodge
		// 214A, Makoto's Bunshin steps) deal no damage themselves;
		// their follow-up attacks do. Admitting them lets wiki
		// sequences map and ship through the damage-gated wiki path
		// (the strict verifier cannot prove them: the entry refreshes
		// no hitstun). Post-filtered below to entries with at least
		// one admitted follow-up target. A move whose damage comes
		// from the Dustloop fallback below (e.g. Bullet's 5A, whose
		// db hits are empty) is a damaging normal, not an entry.
		isEntryCandidate := m.TotalRawDamage <= 0 && len(m.Hits) == 0 && !m.FollowupOnly && !m.Kind.IsSuper() &&
			(len(m.LateCancels) > 0 || len(m.HitOrBlockCancels)+len(m.HitCancels) > 0)

		fallbackDmg := 0
		if m.TotalRawDamage <= 0 || len(m.Hits) == 0 {
			// Puppet normals (e.g., Celica's Minerva normals) store damage on the child entity.
			if cm != nil && m.Kind.IsNormal() {
				if sm := cm.Skills[name]; sm != nil && sm.Move != nil {
					if d, err := strconv.Atoi(strings.TrimSpace(sm.Move.Damage)); err == nil && d > 0 {
						fallbackDmg = d
					}
				}
			}
			if fallbackDmg == 0 && !isEntryCandidate {
				continue
			}
		}
		isEntry := isEntryCandidate && fallbackDmg == 0

		// Require a verified .jonbin hitbox on normals/specials; allow mapped vanilla range on supers/puppet normals.
		reachMaxX := m.ReachMaxX
		reachMinX := m.ReachMinX
		reachMaxY := m.ReachMaxY
		reachMinY := m.ReachMinY
		hasBox := m.HasHitbox && reachMaxX > 0
		if cm != nil {
			if sm := cm.Skills[name]; sm != nil {
				if sm.HasHitbox && sm.ReachMaxX > 0 {
					if reachMaxX == 0 || sm.ReachMaxX < reachMaxX {
						reachMaxX = sm.ReachMaxX
					}
					if sm.ReachMaxY > reachMaxY {
						reachMaxY = sm.ReachMaxY
					}
					hasBox = true
				}
				if (m.Kind.IsSuper() || fallbackDmg > 0) && sm.VanillaRange != nil && sm.VanillaRange[1] > 0 {
					if m.Kind.IsSuper() {
						// Advancing / projectile Distortion Drives (e.g. Sturm Wolf, Kokonoe Fireball) move or
						// spawn hitboxes beyond their frame-1 body box; cap conservatively at 450000.
						vReach := min(sm.VanillaRange[1], 450000)
						if vReach > reachMaxX {
							reachMaxX = vReach
						}
						if reachMinX > 0 {
							reachMinX = 0
						}
					} else if !hasBox {
						reachMaxX = sm.VanillaRange[1]
						reachMinX = max(0, sm.VanillaRange[0])
					}
					if reachMaxY == 0 {
						reachMaxY = 240000
					}
					hasBox = true
				}
			}
		}
		if !hasBox && isEntry {
			// Entries have no hitbox of their own; the follow-up
			// carries the reach. Use the mapped vanilla range when
			// present so the entry's nominal spacing stays sane.
			if cm != nil {
				if sm := cm.Skills[name]; sm != nil && sm.VanillaRange != nil && sm.VanillaRange[1] > 0 {
					reachMaxX = min(sm.VanillaRange[1], 450000)
					reachMinX = 0
				}
			}
			if reachMaxX <= 0 {
				reachMaxX = 200000
			}
			hasBox = true
		}
		if !hasBox || reachMaxX <= 0 {
			continue
		}
		if reachMaxY <= 0 {
			reachMaxY = 200000
		}

		startup := max(1, m.StartupFrames+1)
		if m.Kind.IsSuper() && m.FreezeTime > 0 && startup > m.FreezeTime {
			startup = max(1, startup-m.FreezeTime)
		}
		superPost := startup
		hasDustloopSuper := false
		fromDustloopStartup := false
		// The cancel-press frame must land inside the real active window.
		// Sprite-timeline startup can overshoot Dustloop's first active
		// frame, which would make the loader press after the window closed.
		cancelStartup := startup
		if cm != nil {
			if sm := cm.Skills[name]; sm != nil && sm.Move != nil {
				if tot, post, ok := parseDustloopStartup(sm.Move.Startup); ok {
					if m.Kind.IsSuper() {
						// Use Dustloop active startup (excluding frozen superflash cinematic frames).
						startup = tot
						superPost = post
						hasDustloopSuper = true
					} else {
						spriteStartup := startup
						if tot > startup {
							startup = tot
						} else if startup > 24 && tot < startup {
							// Charge-level sprite timelines run to max
							// charge (Makoto drives); the loader taps, so
							// Dustloop's base-level startup is operative.
							startup = tot
							fromDustloopStartup = true
						}
						// Sprite and Dustloop startups agree but sit just
						// over the 24f cap (e.g. Noel 2D at 26f, Lambda
						// AssaultC at 30f): two sources measuring the
						// same first-active frame is enough to trust it.
						if tot <= 30 && spriteStartup-tot <= 4 && tot-spriteStartup <= 4 {
							startup = tot
							fromDustloopStartup = true
						}
						cancelStartup = tot
						superPost = post
					}
				}
			}
		}
		// Direct-input entry through a motion-only parent (Mai 236X): the hit
		// lands ParentEntryFrames later than the follow-up's own startup. The
		// cancel-press frame stays relative to the follow-up state, whose action
		// time restarts when the parent enters it.
		startup += m.ParentEntryFrames

		if isPup {
			// Puppet commands are timed from the D-input press during the main
			// character's move (see verifier), so their longer startups are
			// usable; use the worse of sprite-timeline and Dustloop startup.
			if ds := puppetDustStartup(db.Code, name); ds > startup {
				startup = ds
			}
			cancelStartup = startup
			if reachMinX < 0 {
				reachMinX = 0
			}
			if startup > 60 {
				continue
			}
		} else if m.Kind.IsSuper() {
			if !hasDustloopSuper && startup > 24 {
				continue
			}
			if startup > 26 {
				continue
			}
		} else if isEntry {
			// Entries are held stances/steps; their timelines run to
			// the follow-up window, not a first active frame.
			if startup > 90 {
				continue
			}
		} else if startup > 24 && !(fromDustloopStartup && startup <= 40) {
			continue
		}

		shortName := strings.ToUpper(strings.TrimPrefix(name, "NmlAtk"))
		info := &reproMoveInfo{
			mv:             m,
			startup:        startup,
			superPostFlash: superPost,
			fallbackDamage: fallbackDmg,
			reachMaxX:      reachMaxX,
			reachMinX:      reachMinX,
			reachMaxY:      reachMaxY,
			reachMinY:      reachMinY,
			whiffsCrouch:   whiffs[shortName],
			minCancelFrame: max(1, cancelStartup-1),
			puppet:         isPup,
			entry:          isEntry,
			chargeFrames:   reproChargeFrames(m),
		}
		if isPup {
			// The main character's follow-up after a puppet hit is pressed as
			// soon as the puppet connects; no cancel-window frame applies.
			info.minCancelFrame = 1
		}
		out[name] = info
	}
	// Drop entries with no admitted follow-up target: without one the
	// stance leads nowhere the verifier/loader can prove.
	byState := map[string]string{}
	for name, info := range out {
		byState[info.mv.StateName] = name
	}
	for name, info := range out {
		if !info.entry {
			continue
		}
		targets := append(append([]string{}, info.mv.HitOrBlockCancels...), info.mv.HitCancels...)
		for t := range info.mv.LateCancels {
			targets = append(targets, t)
		}
		ok := false
		for _, t := range targets {
			// A late-cancel into the dash bridge counts: the entry's
			// follow-up is a dash-cancelled attack (Naoto 214A~dc).
			if t == "ShortDash" {
				ok = true
				break
			}
			if _, exists := out[t]; exists {
				ok = true
				break
			}
			if skill, exists := byState[t]; exists && skill != name {
				ok = true
				break
			}
		}
		if !ok {
			delete(out, name)
		}
	}
	return out
}

// totalFramesOf is a move's full duration (startup+active+recovery) from
// its start, used for cross-actor availability timing.
func totalFramesOf(info *reproMoveInfo) int {
	m := info.mv
	t := m.TotalFrames
	if t <= 0 {
		t = m.StartupFrames + m.ActiveFrames + m.RecoveryFrames
	}
	if t < info.startup {
		t = info.startup
	}
	return t
}

// groundWindow is the grounded opponent's vulnerable window after a hit:
// normally its hitstun, but a STAGGER-reaction hit (GroundedHitReaction 2)
// instead crumples them. Dustloop calibrates the script ops: Crumple(i) is the
// crumple duration (time until crumple recovery becomes available, e.g.
// Arakune 4B Crumple(29) = "Crumple Duration 29F", Hakumen 6A Crumple(29) =
// 29F), and Stagger(i) is the stagger duration when no Crumple op is set
// ("Stagger 74" style ground-hit entries). The follow-up must land inside the
// crumple duration, so when both ops are present the conservative Crumple
// value governs; hitstun decay applies to the window the same way.
func groundWindow(mv *GameMove) int {
	w := mv.Hitstun
	if mv.GroundedHitReaction == 2 {
		if mv.Crumple > w {
			w = mv.Crumple
		}
		if mv.Crumple == 0 && mv.Stagger > w {
			w = mv.Stagger
		}
	}
	return w
}

func comboStunWindow(mv *GameMove, oppAirborne, crouching bool) int {
	if oppAirborne {
		return mv.AirUntechable
	}
	if crouching && mv.GroundedHitReaction != 2 {
		return mv.Hitstun + 2
	}
	return groundWindow(mv)
}

func crouchingAfterHit(mv *GameMove, wasCrouching, airborne bool) bool {
	if airborne || mv.Restand {
		return false
	}
	switch mv.GroundedHitReaction {
	case 3:
		return true
	case 4, 5:
		return false
	}
	return wasCrouching
}

// applyCounterOverrides returns a copy of mv with the move's counter-hit
// reaction overrides applied (CH stun, CH hit reactions, CH stagger/crumple
// durations, CH hard knockdown and CH bounce flags). Only the starter hit of
// a route can be a counter hit, so this is applied to the starter only.
func applyCounterOverrides(mv *GameMove) *GameMove {
	cp := *mv
	cp.Hitstun = max(cp.Hitstun, cp.CounterHitstun)
	cp.AirUntechable = max(cp.AirUntechable, cp.CounterAirUntechable)
	if cp.HasCounterGroundedHitReaction {
		cp.GroundedHitReaction = cp.CounterGroundedHitReaction
	}
	if cp.HasCounterAirHitReaction {
		cp.AirHitReaction = cp.CounterAirHitReaction
	}
	if cp.CounterStagger > 0 {
		cp.Stagger = cp.CounterStagger
	}
	if cp.CounterCrumple > 0 {
		cp.Crumple = cp.CounterCrumple
	}
	if cp.HasCounterHardKnockdown {
		cp.HardKnockdown = cp.CounterHardKnockdown
	}
	if cp.HasCounterWallbounce {
		cp.Wallbounce = cp.CounterWallbounce
	}
	if cp.HasCounterGroundbounce {
		cp.Groundbounce = cp.CounterGroundbounce
	}
	return &cp
}

// decayStun applies BBCF's documented hitstun/untechable decay (Dustloop
// BBCF/Damage): flat frame deductions once the combo-time clock passes
// 120F/300F/480F, collapsing to 1F at 660F. The caller folds the starter's
// rating consumption (Long 0 / Normal 60 / Short 120 / Very Short 240) into
// the clock. This replaces the previous percentage curve, which was more
// lenient late in long combos than the real engine (e.g. 20f stun at 500F
// of combo time keeps 14f under the old curve, 10f under the real one).
func decayStun(base int, comboFrames int) int {
	// Decay keeps one frame of existing stun, but cannot create stun.
	if base <= 0 {
		return 0
	}
	switch {
	case comboFrames >= 660:
		return 1
	case comboFrames >= 480:
		return max(1, base-10)
	case comboFrames >= 300:
		return max(1, base-5)
	case comboFrames >= 120:
		return max(1, base-2)
	}
	return base
}

// starterConsumed maps the script StarterRating enum to the combo-time
// frames instantly consumed when that move starts a combo (Dustloop:
// Long 0F, Normal 60F, Short 120F, Very Short 240F). Calibrated against
// Dustloop frame data: raw 2 = Normal (Hakumen 5A), raw 1 = Short
// (Tager 5A), raw 0 = Long (the unrated default).
func starterConsumed(rating int) int {
	switch rating {
	case 2:
		return 60
	case 1:
		return 120
	case 3:
		return 240
	}
	return 0
}

func groundPushbackFor(m *GameMove) int {
	byLvl := []int{28000, 34000, 42000, 50000, 60000, 72000}
	lvl := m.AttackLevel
	if lvl < 0 {
		lvl = 1
	}
	if lvl >= len(byLvl) {
		lvl = len(byLvl) - 1
	}
	base := byLvl[lvl]
	if m.GroundPushback > 0 {
		return max(m.GroundPushback*2, base)
	}
	return base
}

func hitstopFor(m *GameMove) int {
	return 8 + attackLevelIndex(m.AttackLevel)
}

func launchVelocityY(m *GameMove, fallback int) int {
	if m.HasAirPushbackY || m.AirPushbackY != 0 {
		return m.AirPushbackY
	}
	return fallback
}

// initialLaunchVelocityY is the opponent's upward velocity when a
// grounded hit first launches them. Some moves script a negative
// AirPushbackY (a downward slam later in the move, e.g. sweeps); that
// cannot be the initial launch velocity from the floor.
func initialLaunchVelocityY(m *GameMove, fallback int) int {
	if v := launchVelocityY(m, fallback); v > 0 {
		return v
	}
	return fallback
}

func boolToInt(b bool) int {
	if b {
		return 1
	}
	return 0
}

func listContains(list []string, target string) bool {
	for _, s := range list {
		if s == target {
			return true
		}
	}
	return false
}

func canDashCancel(mv *GameMove) bool {
	return listContains(mv.HitOrBlockCancels, "ShortDash") || listContains(mv.HitCancels, "ShortDash") ||
		listContains(mv.HitOrBlockCancels, "FDashCancel") || listContains(mv.HitCancels, "FDashCancel")
}

const (
	dashAttackFrame = 8 // loader waits for this frame of CmnActFDash
	runInputFrames  = 3 // forward, release, forward from neutral
	linkMargin      = 4
)

// VerifyReproducibleCombo strictly simulates BBScript cancel legality, frame-exact hitstun/untechable
// decay, cumulative horizontal pushback, and vertical launch/jump .jonbin hitbox overlap.
// Returns (damage, hits, true) ONLY if every transition is proven reproducible.
func VerifyReproducibleCombo(
	db *MoveDB,
	index map[string]*reproMoveInfo,
	skillSeq []string,
	target int,
	maxHeat int,
) (int, int, bool) {
	return verifyReproducibleCombo(db, index, skillSeq, target, maxHeat, nil, false, false)
}

type reproEnd struct {
	oppAirborne          bool
	carry                int
	minX, contactX, maxX int
	minWallRoom          int
}

// verifyReproducibleCombo also reports the opponent's pose and displacement
// at the last hit when end is non-nil.
func verifyReproducibleCombo(
	db *MoveDB,
	index map[string]*reproMoveInfo,
	skillSeq []string,
	target int,
	maxHeat int,
	end *reproEnd,
	counter bool,
	corner bool,
) (int, int, bool) {
	if db == nil || len(skillSeq) < 2 {
		return 0, 0, false
	}

	first := index[skillSeq[0]]
	// Starters are grounded moves the CPU can confirm off: normals with a
	// numpad input (the usual case) and grounded specials (DPs, overhead
	// specials). The starter list in GenerateReproducibleCombos additionally
	// restricts specials to meterless, non-projectile ones, because the
	// verifier's contact model assumes a melee body hitbox at nominal range.
	isNormalStart := first != nil && first.mv.Kind == KindGroundNormal && first.mv.ExecMotion == "N"
	isSpecialStart := first != nil && first.mv.Kind == KindGroundSpecial
	if first == nil || first.puppet || first.entry || first.mv.FollowupOnly || first.mv.NeutralOnly || first.mv.ParentEntryFrames > 0 || (!isNormalStart && !isSpecialStart) {
		return 0, 0, false
	}
	// A weakpoint-consumed variant cannot open a route (no weakpoint is
	// active yet); a drive starter applies its weakpoint on hit.
	if first.mv.WeakpointConsume > 0 {
		return 0, 0, false
	}
	if target == 1 && first.whiffsCrouch {
		return 0, 0, false
	}
	if target == 2 && first.reachMaxY < 120000 {
		return 0, 0, false
	}
	if counter {
		// Counter hit: the starter lands on an opponent in startup/active, so
		// only this hit gets BBCF's CH properties (CH stun bonus, CH hit
		// reaction, CH stagger/crumple durations, CH knockdown/bounce flags).
		// Follow-ups are normal hits.
		info := *first
		info.mv = applyCounterOverrides(first.mv)
		first = &info
	}

	const gravityDefault = 2200 // attacker fall: conservative vs per-character gravity (1150-2200)
	const oppGravity = 2000     // Dustloop Frame Data: universal hit/guardstun gravity
	const oppHurtboxHeight = 175000
	// Defender hurtbox front reaches this far toward the attacker from its
	// center (median hurtbox width 122k-129k in the collision PACs, probed
	// 2026-12-12; 60000 stays below the median half-widths so near-edge
	// proofs remain conservative). Starters connected at confirmDx=110057
	// against a 140000 nominal near edge, and 109999 against 230000.
	const oppHurtboxHalfWidth = 60000
	const jumpPreFrames = 4

	inAir := false
	usedGroundJump := false
	usedAirJumps := 0
	oppAirborne := (target == 2)
	oppY := 0
	oppVelY := 0
	if oppAirborne {
		oppY = 85000
	}
	selfY := 0
	selfVelY := 0

	// Conservative initial contact separation (60% of reach: openers are
	// pressed inside exported reach, but the opponent closes during startup
	// and the starter itself steps forward, neither of which the model
	// charges; proving from 80% breaks nearly every gatling because the
	// starter's own pushback then exceeds the follow-up's safe reach).
	// Tracked as absolute signed positions so a puppet actor can be modeled:
	// distX = oppAbs - actorAbs.
	initDist := min(first.reachMaxX*60/100, 120000)
	nearMin0 := max(0, first.reachMinX-oppHurtboxHalfWidth)
	if initDist < nearMin0 {
		initDist = nearMin0
	}
	minContact, maxContact := nearMin0, first.reachMaxX*80/100
	peakCarry, roomAtNominal := 0, -initDist
	if initDist > maxContact {
		return 0, 0, false
	}
	// Corner mode starts from the same nominal separation, but with the
	// opponent already backed against the stage wall.
	posOffset := 0
	if corner {
		posOffset = cornerBoundUnits - initDist
	}
	oppAbs := initDist + posOffset
	carlAbs := posOffset
	pupAbs := 0
	pupInit := false
	pupCount := 0
	elapsed := 0 // frames since the starter connected (starter connect = 0)
	totalOf := totalFramesOf
	// Frame (relative to starter connect) when the main character becomes
	// actionable again after its latest move; puppet follow-ups must respect it.
	carlFreeAt := totalOf(first) - first.startup

	comboFrames := 0
	// Decay clock offset: the starter's rating consumption counts from the
	// first hit; comboFrames itself starts at the starter's startup, which
	// precedes the hit and must not count.
	decayOffset := starterConsumed(first.mv.StarterRating) - first.startup
	oppCarry := 0 // opponent displacement toward the facing side (corner carry)
	heatSpent := first.mv.HeatCost
	if heatSpent > maxHeat {
		return 0, 0, false
	}

	usedGlobal := map[string]int{baseTokenOf(skillSeq[0]): 1}
	usedInPlane := map[string]bool{baseTokenOf(skillSeq[0]): true}
	wpUpper := first.mv.WeakpointApply == 1
	wpLower := first.mv.WeakpointApply == 2
	// Jubei HexaEdge stocks: 3 at round start, each HexaEdge use consumes 1.
	jbStocks := 3
	if strings.HasPrefix(baseTokenOf(skillSeq[0]), "HexaEdge") {
		jbStocks--
	}
	// Down-charge (2[8]X): counted from the starter's hit confirm (the
	// loader holds neutral before it), accumulated hit-to-hit through
	// consecutive down-direction normals only; hitstop earns no credit.
	chargeAlive := holdsDownNormal(first)
	chargeHeld := 0
	simSteps := []ComboStep{{Skill: skillSeq[0], EdgeKind: "start"}}

	cur := first
	if cur.mv.GroundHitReactionIsLaunch() {
		oppAirborne = true
		oppVelY = initialLaunchVelocityY(cur.mv, 24000)
	} else if oppAirborne {
		oppVelY = launchVelocityY(cur.mv, 18000)
	}
	oppCrouching := crouchingAfterHit(cur.mv, target == 1, oppAirborne)
	comboFrames += cur.startup + hitstopFor(cur.mv)
	if counter {
		comboFrames += [...]int{0, 0, 1, 2, 5, 8}[attackLevelIndex(cur.mv.AttackLevel)]
	}
	attackMoves := 1

	pendingJump := ""
	rcPending := false
	rcCount := 0
	dashPending := false
	linkPending := false
	odPending := false
	odConsumed := false
	for i := 1; i < len(skillSeq); i++ {
		tok := skillSeq[i]
		if tok == "OD" || tok == "ShortDash" || tok == "Link" || tok == "RC" || tok == "FJump" || tok == "FHighJump" {
			chargeAlive = false // system actions leave the down direction
		}
		if tok == "OD" {
			// Overdrive activation cancelled out of a grounded normal. In BBCF,
			// specials (e.g. Es AntiAir 623C, Ragna Assault 214A) and air moves
			// cannot be Overdrive-cancelled, so restrict OD bridges strictly to
			// grounded normals.
			if pendingJump != "" || rcPending || dashPending || linkPending || odPending || odConsumed || cur.puppet ||
				inAir || cur.mv.Kind != KindGroundNormal || cur.mv.HardKnockdown || cur.mv.Kind.IsSuper() {
				return 0, 0, false
			}
			odPending = true
			comboFrames += 8
			elapsed += 8
			simSteps = append(simSteps, ComboStep{Skill: "OD", EdgeKind: "od"})
			continue
		}
		if tok == "ShortDash" {
			// Dash-cancel directly, or run from neutral after a recovery link.
			if pendingJump != "" || rcPending || dashPending || odPending || inAir || cur.puppet ||
				cur.mv.HardKnockdown || cur.mv.Kind.IsSuper() {
				return 0, 0, false
			}
			if linkPending {
				if db.RunStartSpeed <= 0 || cur.mv.TotalFrames <= cur.startup {
					return 0, 0, false
				}
			} else if !canDashCancel(cur.mv) {
				return 0, 0, false
			} else {
				comboFrames += 5 // dash-cancel gap before the run begins
			}
			dashPending = true
			continue
		}
		if tok == "Link" {
			// Wait out recovery for a new attack in the current plane. An
			// air link must finish before either fighter touches down.
			if pendingJump != "" || rcPending || dashPending || odPending || linkPending || cur.puppet ||
				cur.mv.HardKnockdown || cur.mv.Kind.IsSuper() {
				return 0, 0, false
			}
			linkPending = true
			// Full recovery starts a new string; the per-combo repeat limits
			// still apply.
			clear(usedInPlane)
			continue
		}
		if tok == "RC" {
			// Rapid Cancel: spend 50 Heat to cancel the current move's recovery
			// into neutral while the opponent stays in hitstun/untechable. The
			// next attack must still connect afterwards, so its startup plus
			// the RC freeze is charged against the remaining stun below with
			// a wider safety margin than a normal cancel.
			if pendingJump != "" || rcPending || dashPending || linkPending || odPending || rcCount >= 2 || cur.puppet ||
				cur.mv.HardKnockdown || cur.mv.Kind.IsSuper() || (cur.mv.IsInvuln && cur.mv.Kind.IsSpecial()) || heatSpent+50 > maxHeat {
				return 0, 0, false
			}
			rcPending = true
			rcCount++
			heatSpent += 50
			comboFrames += 6 // RC freeze frames elapse for decay purposes
			usedInPlane = make(map[string]bool)
			continue
		}
		if tok == "FJump" || tok == "FHighJump" {
			if pendingJump != "" || rcPending || dashPending || linkPending || odPending || cur.puppet || cur.mv.HardKnockdown || !cur.mv.CanJumpCancel {
				return 0, 0, false
			}
			if !inAir {
				if usedGroundJump || !oppAirborne {
					return 0, 0, false
				}
				usedGroundJump = true
			} else {
				if usedAirJumps >= db.AirJumpCount || tok != "FJump" {
					return 0, 0, false
				}
				usedAirJumps++
			}
			pendingJump = tok
			simSteps = append(simSteps, ComboStep{Skill: tok, EdgeKind: "jc"})
			continue
		}

		next := index[tok]
		if next == nil || next.mv.NeutralOnly {
			return 0, 0, false
		}
		// Weakpoint state gates: a consumed variant needs its weakpoint
		// active; a drive hit while its weakpoint is already active would
		// consume it, so the base variant is then illegal (use #WP).
		if next.mv.WeakpointConsume == 1 && !wpUpper {
			return 0, 0, false
		}
		if next.mv.WeakpointConsume == 2 && !wpLower {
			return 0, 0, false
		}
		if next.mv.WeakpointApply == 1 && wpUpper {
			return 0, 0, false
		}
		if next.mv.WeakpointApply == 2 && wpLower {
			return 0, 0, false
		}
		// A hard-knockdown move can still be cancelled during its active
		// frames (special-cancelling a sweep into a DP), so only supers
		// terminate a route here. Bridge tokens (RC/OD/dash/link/jump)
		// keep their own HKD rejections above; puppet and landing
		// continuations below keep theirs.
		if cur.mv.Kind.IsSuper() {
			return 0, 0, false
		}

		// Disallow repeating a move inside the same string or exceeding global limits.
		// Weakpoint variants share the base move's physical identity.
		baseTok := baseTokenOf(tok)
		if strings.HasPrefix(baseTok, "HexaEdge") && jbStocks <= 0 {
			return 0, 0, false
		}
		if pendingJump == "" && usedInPlane[baseTok] {
			return 0, 0, false
		}
		maxUses := 2
		if next.mv.DisallowSame || next.mv.Kind.IsSpecial() || next.mv.Kind.IsSuper() {
			maxUses = 1
		}
		if usedGlobal[baseTok] >= maxUses {
			return 0, 0, false
		}
		if heatSpent+next.mv.HeatCost > maxHeat {
			return 0, 0, false
		}
		if next.mv.RequiresOD && !odPending && !odConsumed {
			return 0, 0, false
		}

		// 1. Strict BBScript cancel legality (zero whiff/stylish/guessed juggle cancels).
		edgeKind := ""
		landing := false
		crossed := false // explicit cancel crossing the air/ground plane
		var late lateCancel
		isLate := false
		if next.puppet {
			// Main character commands the puppet with a D-input buffered
			// during the current move, or the puppet re-commands itself
			// after its previous attack. At most two puppet attacks per
			// route (v1); the puppet acts grounded while the main
			// character is grounded.
			if pendingJump != "" || rcPending || dashPending || linkPending || odPending || inAir ||
				cur.mv.HardKnockdown || next.mv.FollowupOnly {
				return 0, 0, false
			}
			if cur.puppet {
				if pupCount >= 2 {
					return 0, 0, false
				}
				edgeKind = "pupchain"
			} else if pupCount >= 2 {
				return 0, 0, false
			} else {
				edgeKind = "pup"
			}
		} else if cur.puppet {
			// Main character follow-up after a puppet hit: the two actors are
			// independent, so any non-followup move of the main character's
			// current plane is legal if timing and reach fit (checked below).
			if next.mv.Kind.IsAir() != inAir || next.mv.FollowupOnly || cur.mv.HardKnockdown {
				return 0, 0, false
			}
			edgeKind = "pupdown"
		} else if odPending {
			if next.mv.Kind.IsAir() != inAir || next.mv.FollowupOnly {
				return 0, 0, false
			}
			edgeKind = "od"
		} else if pendingJump != "" {
			if next.mv.Kind != KindAirNormal || next.mv.FollowupOnly || next.mv.ExecMotion != "N" {
				return 0, 0, false
			}
			edgeKind = "jc"
		} else if rcPending {
			// After Rapid Cancel the attacker is actionable from neutral, so
			// any non-followup move of the current plane is legal if its
			// startup fits the remaining stun (checked below).
			if next.mv.Kind.IsAir() != inAir || next.mv.FollowupOnly {
				return 0, 0, false
			}
			edgeKind = "rc"
		} else if dashPending {
			// Coming out of a micro-dash: any grounded non-followup move
			// can follow a dash cancel. A run link uses a one-press normal.
			if next.mv.Kind.IsAir() || next.mv.FollowupOnly ||
				(linkPending && (next.mv.Kind != KindGroundNormal || next.mv.ExecMotion != "N")) {
				return 0, 0, false
			}
			edgeKind = "dash"
		} else if linkPending {
			// Air links use a one-press normal and a known recovery length.
			if next.mv.Kind.IsAir() != inAir || next.mv.FollowupOnly ||
				(inAir && (!oppAirborne || cur.mv.TotalFrames <= cur.startup ||
					next.mv.Kind != KindAirNormal || next.mv.ExecMotion != "N")) {
				return 0, 0, false
			}
			edgeKind = "link"
		} else if inAir && !next.mv.Kind.IsAir() {
			// Landing transition: the attacker falls out of its air move,
			// lands, and continues grounded. Not a cancel — any grounded
			// non-followup move is legal once actionable; the fall time
			// plus the previous move's remaining recovery is charged
			// against the opponent's stun in the timing proof below.
			// Exception: an explicit BBScript follow-up cancel into a
			// grounded-classified state (e.g. j.214C~214D) is a direct
			// cancel, not a landing; the attacker touches down during
			// the follow-up (modeled in the advance step below).
			explicit := listContains(cur.mv.HitOrBlockCancels, tok) || listContains(cur.mv.HitCancels, tok) ||
				listContains(cur.mv.HitOrBlockCancels, baseTok) || listContains(cur.mv.HitCancels, baseTok)
			if lc, ok := lateCancelOf(cur.mv, tok, baseTok); ok && !explicit {
				explicit, late, isLate = true, lc, true
			}
			if explicit {
				edgeKind = "chain"
				crossed = true
			} else {
				if next.mv.FollowupOnly || cur.mv.HardKnockdown {
					return 0, 0, false
				}
				landing = true
				edgeKind = "land"
			}
		} else {
			explicit := listContains(cur.mv.HitOrBlockCancels, tok) || listContains(cur.mv.HitCancels, tok) ||
				listContains(cur.mv.HitOrBlockCancels, baseTok) || listContains(cur.mv.HitCancels, baseTok)
			if lc, ok := lateCancelOf(cur.mv, tok, baseTok); ok && !explicit {
				// Late gatling (CancelEntryStart): legal, but the follow-up
				// fires only once the entry opens; timed in the stun proof.
				explicit, late, isLate = true, lc, true
			}
			switch {
			case explicit:
				// BBScript's own cancel table is the legality proof, so a
				// grounded special can chain into its air-classified
				// follow-up (623D~236C, 214B~214D) even though the planes
				// differ; the advance step below switches the plane.
				edgeKind = "chain"
				crossed = next.mv.Kind.IsAir() != inAir
			case next.mv.Kind.IsAir() != inAir:
				return 0, 0, false
			case cur.mv.CanSpecialCancel && next.mv.Kind.IsSpecial() && !next.mv.FollowupOnly:
				edgeKind = "special"
			case cur.mv.CanSuperCancel && next.mv.Kind.IsSuper() && !next.mv.FollowupOnly:
				edgeKind = "super"
			default:
				return 0, 0, false
			}
		}

		// 2. Crouching hitbox compatibility when opponent is still grounded.
		if oppCrouching && !inAir && next.whiffsCrouch {
			return 0, 0, false
		}

		// 3. Exact timing proof (hitstun / untechable with BBCF combo-time decay).
		extraFrames := 0
		margin := 2
		if pendingJump != "" {
			extraFrames = jumpPreFrames
		}
		if rcPending {
			// RC freeze plus a wider execution margin than a buffered cancel:
			// the RC press and the follow-up press are two separate inputs.
			extraFrames += 6
			margin = 4
		}
		if dashPending {
			extraFrames += dashAttackFrame
			margin = 3
			if linkPending {
				extraFrames += runInputFrames
			}
		}
		if odPending {
			// OD activation freeze plus margin (two-step input like RC).
			extraFrames += 8
			margin = 4
		}
		if linkPending {
			// The current move's remaining recovery elapses before the linked
			// press (same accounting as landing); two-phase execution, so the
			// wider margin.
			extraFrames += max(0, totalOf(cur)-cur.startup)
			// A motion from neutral cannot be buffered during recovery.
			if next.mv.ExecMotion != "N" {
				extraFrames += max(0, len(next.mv.ExecMotion)-1)
			}
			margin = linkMargin
		}
		if landing {
			// Frames until the attacker lands from the previous hit's
			// trajectory (same gravity model as the airborne proof), but
			// never before the previous move's recovery has elapsed:
			// remaining recovery continues on the ground. Wider margin
			// than a buffered cancel, like RC (two-phase execution).
			fall := 1
			for fall < 240 && selfY+selfVelY*fall-gravityDefault*fall*(fall-1)/2 > 0 {
				fall++
			}
			if rec := max(0, totalOf(cur)-cur.startup); rec > fall {
				fall = rec
			}
			extraFrames += fall
			margin = 4
		}
		needStartup := next.startup
		if next.mv.Kind.IsSuper() {
			// Superflash freezes hitstun; require total active startup (excluding flash) <= stun.
			needStartup = next.startup
		}
		dt := extraFrames + needStartup
		if isLate && extraFrames == 0 {
			delay, need := lateStunNeed(late, cur.startup, needStartup, margin)
			dt = delay + needStartup
			margin = need - dt
		}
		if next.puppet && cur.puppet {
			// Puppet re-command: the next command can be buffered up to 4f
			// before the puppet's previous attack ends.
			dt = max(0, totalOf(cur)-cur.startup-4) + next.startup + 2
			margin = 3
		} else if next.puppet {
			// D-input buffered early in the current move: the puppet connects
			// (puppet startup - current startup + 1) frames after the current
			// hit, plus press buffer. Wider margin than a same-actor cancel.
			dt = max(4, next.startup-cur.startup+1) + 2
			margin = 3
		} else if cur.puppet {
			dt = needStartup
			margin = 3
			// The main character must be actionable (within input buffer)
			// when the puppet's hit lands.
			if elapsed+4 < carlFreeAt {
				return 0, 0, false
			}
		}
		// Charge move: down must have been held continuously (from the
		// starter confirm) for the stated length plus a 3F safety margin
		// by the time the release-up press is made at the current hit.
		if next.chargeFrames > 0 &&
			(!chargeAlive || inAir || next.puppet || cur.puppet || chargeHeld < next.chargeFrames+3) {
			return 0, 0, false
		}

		// Airborne edges have little slack in practice: the loader presses
		// only as hitstop drains to <=2F, which ate the old 2F margin and
		// dropped mid-juggles (e.g. Ragna j.5B > j.5C).
		if oppAirborne && !isLate && !cur.puppet && !next.puppet {
			margin = max(margin, 4)
			if rcPending {
				margin = max(margin, 6)
			}
		}
		availStun := decayStun(comboStunWindow(cur.mv, oppAirborne, oppCrouching), max(0, comboFrames+decayOffset))
		if dt+margin > availStun {
			return 0, 0, false
		}

		// 4. Horizontal pushback & 80% .jonbin reach proof, tracked as absolute
		// positions (opponent displacement is shared by both actors). BBCF
		// pushback shoves the opponent away from the hitter, so a move that
		// crosses over (negative AirPushbackX) hands sides and the separation
		// shrinks instead of growing.
		if !oppAirborne {
			pb := groundPushbackFor(cur.mv)
			if cur.mv.GroundPushback < 0 {
				pb = -pb
			}
			prevOppAbs := oppAbs
			oppAbs += pb
			if corner && oppAbs > cornerBoundUnits {
				oppAbs = cornerBoundUnits
			}
			oppCarry += oppAbs - prevOppAbs
		} else {
			airPB := cur.mv.AirPushbackX
			if airPB <= 0 {
				airPB = 7000
			}
			inc := airPB * min(dt, 10) / 3
			prevOppAbs := oppAbs
			oppAbs += inc
			if corner && oppAbs > cornerBoundUnits {
				oppAbs = cornerBoundUnits
			}
			oppCarry += oppAbs - prevOppAbs
		}
		var actorDist int
		if next.puppet {
			if !pupInit {
				// Puppet starts 120k from the opponent's combo-start position;
				// the loader only selects puppet routes when the live puppet
				// is within its gate of the opponent.
				pupAbs = initDist - 120000 + posOffset
				pupInit = true
			}
			pupAbs += next.mv.ForwardMoveX
			if corner && pupAbs > cornerBoundUnits {
				pupAbs = cornerBoundUnits
			}
			actorDist = oppAbs - pupAbs
		} else {
			if pendingJump == "FHighJump" {
				// Forward super-jump covers much more horizontal ground than a
				// regular jump; at close range it crosses over the opponent and
				// forces CmnActAirTurn, dropping the air combo.
				if initDist < 95000 || oppAbs-carlAbs < 90000 || carlAbs+75000 > oppAbs+10000 {
					return 0, 0, false
				}
				minContact = max(minContact, 95000)
				carlAbs += 75000
			} else if pendingJump != "" {
				// Forward jump carries attacker horizontally toward the opponent.
				carlAbs += 30000
			}
			if dashPending {
				if linkPending {
					// Credit six held run frames at initial speed. Leave out the
					// first two frames and any acceleration or attack momentum.
					carlAbs += db.RunStartSpeed * (dashAttackFrame - 2)
				} else {
					carlAbs += 45000
				}
			}
			carlAbs += next.mv.ForwardMoveX
			actorDist = oppAbs - carlAbs
		}
		if actorDist < 0 {
			// Separation cannot go negative: clamp (and forgive the overshoot,
			// matching the historical single-distance model exactly).
			actorDist = 0
			if next.puppet {
				pupAbs = oppAbs
			} else {
				carlAbs = oppAbs
			}
		}
		safeReachX := next.reachMaxX * 80 / 100
		// A super terminating the sequence freezes hitstun for its superflash cinematic, so the
		// opponent is still held in place when the hitbox comes out: allow the full .jonbin reach.
		if next.mv.Kind.IsSuper() {
			safeReachX = next.reachMaxX
		}
		nearMin := max(0, next.reachMinX-oppHurtboxHalfWidth)
		if actorDist > safeReachX || actorDist < nearMin {
			return 0, 0, false
		}
		peakCarry = max(peakCarry, oppCarry)
		// A change in starter separation shifts later contacts by at most
		// that distance (clamps can only reduce it). Intersect each attack's
		// remaining reach with the starter's, including any close dead zone.
		if next.reachMinX > oppHurtboxHalfWidth {
			minContact = max(minContact, initDist-(actorDist-nearMin))
			// In a midscreen proof the wall can absorb at most peakCarry
			// minus the gap behind the defender. Leave enough separation
			// to clear this hitbox's near edge even at the lower endpoint.
			roomAtNominal = max(roomAtNominal, peakCarry-(actorDist-nearMin))
		}
		maxContact = min(maxContact, initDist+safeReachX-actorDist)

		// 5. Vertical trajectory & .jonbin Y-overlap proof whenever airborne.
		if pendingJump != "" {
			inAir = true
			usedInPlane = make(map[string]bool)
			if pendingJump == "FHighJump" {
				selfVelY = db.SuperJumpYVel
			} else {
				selfVelY = db.JumpYVel
			}
			if selfY == 0 {
				selfY = 10000
			}
		}
		if landing {
			// The attacker touched down before this grounded follow-up:
			// fresh ground string, jump allowances restored.
			inAir = false
			selfY = 0
			selfVelY = 0
			usedGroundJump = false
			usedAirJumps = 0
			usedInPlane = make(map[string]bool)
		}
		if oppAirborne || inAir {
			grav := cur.mv.GravityOnHit
			if grav <= 0 {
				grav = oppGravity
			}
			simT := dt
			nextOppY := oppY + oppVelY*simT - grav*simT*(simT-1)/2
			if oppAirborne && nextOppY < 0 {
				return 0, 0, false
			}
			nextSelfY := selfY
			if inAir && !next.puppet {
				airT := next.startup
				if linkPending || isLate {
					airT = dt
				}
				nextSelfY = selfY + selfVelY*airT - gravityDefault*airT*(airT-1)/2
				if nextSelfY <= 0 {
					return 0, 0, false
				}
				selfVelY -= gravityDefault * airT
			}
			if inAir && next.mv.Kind.IsAir() && nextOppY < 20000 {
				// Opponent is already scraping the ground; air-only follow-ups
				// drop into CmnActBDownDown before they can connect.
				return 0, 0, false
			}
			if !inAir && oppAirborne && next.mv.Kind.IsSuper() && next.mv.ForwardMoveX >= 25000 && nextOppY >= 90000 {
				// Grounded lunging supers (e.g. Es 632146C after 2C) dash
				// underneath a vertically launched opponent and whiff past them.
				return 0, 0, false
			}
			actorY := nextSelfY
			if next.puppet {
				actorY = 0 // grounded puppet attacks (v1)
			}
			boxLow := actorY + next.reachMinY - 18000
			boxHigh := actorY + next.reachMaxY + 18000
			oppLow := max(0, nextOppY)
			oppHigh := oppLow + oppHurtboxHeight
			if oppHigh < boxLow || oppLow > boxHigh {
				return 0, 0, false
			}
			oppY = nextOppY
			if !next.puppet {
				selfY = nextSelfY
			}
		}

		// Advance state after confirmed contact of `next`.
		if next.mv.GroundHitReactionIsLaunch() && !oppAirborne {
			oppAirborne = true
			oppVelY = initialLaunchVelocityY(next.mv, 24000)
		} else if oppAirborne {
			// Only a scripted AirPushbackY relaunches. Without one the target
			// keeps falling under gravity; an invented upward floor kept
			// air strings alive past the floor in Training (BDownDown drops).
			oppVelY = launchVelocityY(next.mv, oppVelY-oppGravity*dt)
		}
		if next.mv.Restand && !inAir {
			oppAirborne = false
			oppY = 0
			oppVelY = 0
		}
		oppCrouching = crouchingAfterHit(next.mv, oppCrouching, oppAirborne)
		if crossed {
			// Plane switch takes effect after the follow-up connects:
			// to air via the special's own rise, modeled like a jump
			// segment from the crossing contact (the crossing step's
			// own Y proof above still used the grounded reference);
			// or back to ground with the attacker touched down during
			// the follow-up.
			if next.mv.Kind.IsAir() {
				inAir = true
				selfY = 0
				selfVelY = db.JumpYVel
			} else {
				inAir = false
				selfY = 0
				selfVelY = 0
			}
		}
		// Weakpoint transitions on confirmed contact. During Overdrive
		// weakpoints are triggered but not consumed (Dustloop Azrael).
		if next.mv.WeakpointConsume == 1 && !odConsumed {
			wpUpper = false
		}
		if next.mv.WeakpointConsume == 2 && !odConsumed {
			wpLower = false
		}
		if next.mv.WeakpointApply == 1 {
			wpUpper = true
		}
		if next.mv.WeakpointApply == 2 {
			wpLower = true
		}
		if strings.HasPrefix(baseTok, "HexaEdge") {
			jbStocks--
		}

		pendingJump = ""
		rcPending = false
		dashPending = false
		linkPending = false
		if odPending {
			odPending = false
			odConsumed = true
		}
		elapsed += dt
		if chargeAlive && next.chargeFrames == 0 && holdsDownNormal(next) {
			chargeHeld += dt
		} else {
			chargeAlive = false
		}
		if next.puppet {
			pupCount++
		} else {
			carlFreeAt = elapsed + max(0, totalOf(next)-next.startup)
		}
		cur = next
		heatSpent += next.mv.HeatCost
		usedGlobal[baseTok]++
		usedInPlane[baseTok] = true
		comboFrames += dt + hitstopFor(next.mv)
		attackMoves++
		simSteps = append(simSteps, ComboStep{Skill: tok, EdgeKind: edgeKind})
	}

	if pendingJump != "" || rcPending || dashPending || linkPending || odPending || attackMoves < 2 {
		return 0, 0, false
	}
	sim := SimulateCombo(db, simSteps)
	if sim == nil {
		return 0, 0, false
	}
	totalDmg := sim.TotalDamage
	totalHits := sim.TotalHits
	if totalDmg == 0 || totalHits < attackMoves {
		// Account for puppet-entity normals (e.g. Celica Minerva) whose damage is in fallbackDamage.
		scale := 1.0
		for _, tok := range skillSeq {
			if info := index[tok]; info != nil && info.fallbackDamage > 0 {
				totalDmg += int(float64(info.fallbackDamage) * scale)
				totalHits++
				scale *= 0.85
			}
		}
	}
	if totalDmg <= 0 || totalHits < 2 {
		return 0, 0, false
	}
	if maxContact < minContact || maxContact < initDist || (!corner && maxContact-minContact < 20000) {
		return 0, 0, false
	}
	if end != nil {
		*end = reproEnd{oppAirborne: oppAirborne, carry: oppCarry, minX: minContact, contactX: initDist, maxX: maxContact}
		if !corner {
			end.minWallRoom = max(0, roomAtNominal+initDist-minContact)
		}
	}
	return totalDmg, totalHits, true
}

func buildReproSteps(index map[string]*reproMoveInfo, skillSeq []string) ([]ReproStep, bool) {
	steps := make([]ReproStep, 0, len(skillSeq)-1)
	prevMinFrame := 1
	prevInfo := index[skillSeq[0]]
	if prevInfo != nil {
		prevMinFrame = prevInfo.minCancelFrame
	}
	for i := 1; i < len(skillSeq); i++ {
		tok := skillSeq[i]
		if tok == "RC" {
			// Rapid Cancel press (A+B+C) fired from the previous move; the
			// follow-up press happens from neutral, so its minFrame resets.
			steps = append(steps, ReproStep{State: "RapidCancel", Motion: "RC", Dir: 5, Button: 16 | 32 | 64, MinFrame: prevMinFrame})
			prevMinFrame = 1
			prevInfo = nil
			continue
		}
		if tok == "OD" {
			// Overdrive activation press (A+B+C+D) fired from the previous move.
			steps = append(steps, ReproStep{State: "Overdrive", Motion: "OD", Dir: 5, Button: 240, MinFrame: prevMinFrame})
			prevMinFrame = 1
			prevInfo = nil
			continue
		}
		if tok == "ShortDash" {
			// Micro-dash (66) out of the previous move's dash cancel; the
			// follow-up button is pressed during the dash, so minFrame resets.
			steps = append(steps, ReproStep{State: "ShortDash", Motion: "66", Dir: 6, Button: 0, MinFrame: prevMinFrame})
			prevMinFrame = 1
			prevInfo = nil
			continue
		}
		if tok == "Link" {
			// Link wait (no press): the loader holds neutral until the
			// previous move recovers, then presses the next step.
			steps = append(steps, ReproStep{State: "Link", Motion: "LK", Dir: 5, Button: 0, MinFrame: prevMinFrame})
			prevMinFrame = 1
			prevInfo = nil
			continue
		}
		if tok == "FJump" {
			steps = append(steps, ReproStep{State: "FJump", Motion: "J", Dir: 9, Button: 0, MinFrame: prevMinFrame})
			prevMinFrame = 1
			prevInfo = nil
			continue
		}
		if tok == "FHighJump" {
			steps = append(steps, ReproStep{State: "FHighJump", Motion: "HJ", Dir: 9, Button: 0, MinFrame: prevMinFrame})
			prevMinFrame = 1
			prevInfo = nil
			continue
		}
		info := index[tok]
		if info == nil || info.mv.StateName == "" || len(info.mv.StateName) > 32 {
			return nil, false
		}
		dir := info.mv.ExecDir
		btn := info.mv.ExecBtn
		if info.mv.ExecMotion == "N" {
			// Alias skills can CallState a normal whose registered input differs
			// from their own. The executing state name is authoritative for
			// numpad normals (e.g. an alias into NmlAtk6B must press 6, not 5).
			name := info.mv.StateName
			rest := strings.TrimPrefix(name, "NmlAtkAIR")
			if rest == name {
				rest = strings.TrimPrefix(name, "NmlAtk")
			}
			if d, b, ok := parseNormalDirBtn(rest); ok {
				dir, btn = d, b
			}
		}
		if dir < 1 || dir > 9 {
			dir = 5
		}
		minF := prevMinFrame
		if prevInfo != nil {
			if lc, ok := lateCancelOf(prevInfo.mv, tok, baseTokenOf(tok)); ok {
				// Late gatling: press into the buffer just before the entry opens.
				minF = max(minF, lateMinFrame(lc))
			}
		}
		steps = append(steps, ReproStep{
			State:    info.mv.StateName,
			Motion:   info.mv.ExecMotion,
			Dir:      dir,
			Button:   btn,
			MinFrame: minF,
		})
		prevMinFrame = info.minCancelFrame
		prevInfo = info
	}
	return steps, len(steps) > 0
}

// okiTierOf rates how much follow-up pressure a route's last damaging move
// leaves behind: hard knockdown (3) > bounce/restand/super ender (2) >
// grounded ender that leaves the opponent standing (1) > air ender (0).
func okiTierOf(mv *GameMove) int {
	switch {
	case mv == nil:
		return 0
	case mv.HardKnockdown:
		return 3
	case mv.Wallbounce || mv.Groundbounce || mv.Restand:
		return 2
	case mv.Kind.IsSuper():
		return 2
	case mv.Kind.IsAir():
		return 0
	default:
		return 1
	}
}

// okiTolerance is how much raw damage a knockdown route may give up against
// the absolute maximum-damage route: 5% of that damage, at least 120.
func okiTolerance(dmg int) int {
	if t := dmg / 20; t > 120 {
		return t
	}
	return 120
}

// preferOKIRoute reports whether a lower-tiered maximum route should lose to
// a near-maximum route with the better okizeme tier.
func preferOKIRoute(bestDmg, bestTier, okiDmg, okiTier int) bool {
	return okiTier > bestTier && okiDmg >= bestDmg-okiTolerance(bestDmg)
}

// GenerateReproducibleCombos searches directly over verified BBScript cancels and returns ONLY
// original combos that pass VerifyReproducibleCombo for each grounded starter, target, and Heat tier.
// Selection is damage-first; among routes within okiTolerance of the maximum
// damage, the route ending in the better knockdown (okizeme) tier wins, and a
// same-tier route that carries the opponent at least 150k units further
// (corner carry) wins over both.
// generateBeamCombos is the original beam-search route generator. It now
// only fills starter/heat/flag classes that no Dustloop-documented route
// verifies for (see GenerateReproducibleCombos).
func generateBeamCombos(db *MoveDB, cm *mapper.CharacterMap, dl *dustloop.CharacterData) []ReproCombo {
	if db == nil {
		return nil
	}
	index := buildReproMoveIndex(db, cm, dl)

	var starters []string
	for _, name := range db.MoveOrder {
		info := index[name]
		if info == nil || info.puppet || info.mv.FollowupOnly || info.mv.NeutralOnly || info.mv.ParentEntryFrames > 0 ||
			strings.Contains(name, "#WP") ||
			info.mv.StateName == "" || len(info.mv.StateName) > 32 {
			continue
		}
		isNormal := info.mv.Kind == KindGroundNormal && info.mv.ExecMotion == "N" &&
			strings.HasPrefix(name, "NmlAtk")
		// Meterless grounded specials the CPU can confirm off (anti-air DPs,
		// overhead specials). Projectile specials are excluded: their contact
		// distance is not the verifier's nominal melee range.
		isProjectile := false
		if cm != nil {
			if sm := cm.Skills[name]; sm != nil && sm.Move != nil && strings.Contains(sm.Move.Attribute, "P") {
				isProjectile = true
			}
		}
		isSpecial := info.mv.Kind == KindGroundSpecial && info.mv.HeatCost == 0 && !isProjectile
		if isNormal || isSpecial {
			starters = append(starters, name)
		}
	}

	// Precompute legal candidate next tokens per move for fast beam expansion.
	candidateNext := func(cur *reproMoveInfo, inAir, oppAirborne bool, maxHeat int, pupCount int, allowPuppet bool, allowOD bool, wpU, wpL bool, jbStocks int) [][]string {
		var out [][]string
		seen := make(map[string]bool)
		add := func(seq ...string) {
			// Weakpoint gating: consumed variants need their weakpoint
			// active; base drive moves are illegal while theirs is active
			// (the hit would consume it - the #WP variant must be used).
			// Jubei HexaEdge moves need a stock available.
			for _, t := range seq {
				if strings.HasPrefix(baseTokenOf(t), "HexaEdge") && jbStocks <= 0 {
					return
				}
				if ti := index[t]; ti != nil {
					if ti.mv.WeakpointConsume == 1 && !wpU {
						return
					}
					if ti.mv.WeakpointConsume == 2 && !wpL {
						return
					}
					if ti.mv.WeakpointApply == 1 && wpU {
						return
					}
					if ti.mv.WeakpointApply == 2 && wpL {
						return
					}
				}
			}
			k := strings.Join(seq, ">")
			if !seen[k] {
				seen[k] = true
				out = append(out, seq)
			}
		}
		if cur.puppet {
			// After a puppet hit the main character follows up, or the puppet
			// re-commands itself (second puppet attack). Independent actor:
			// any move of its current plane whose startup fits the stun.
			stun := groundWindow(cur.mv)
			if cur.mv.GroundHitReactionIsLaunch() {
				stun = max(stun, cur.mv.AirUntechable)
			}
			for _, name := range db.MoveOrder {
				ni := index[name]
				if ni != nil && !ni.puppet && ni.mv.Kind.IsAir() == inAir && !ni.mv.FollowupOnly && !ni.mv.NeutralOnly &&
					ni.mv.HeatCost <= maxHeat && ni.startup+3 <= stun {
					add(name)
				}
			}
			if pupCount < 2 {
				for _, name := range db.MoveOrder {
					ni := index[name]
					if ni != nil && ni.puppet && !ni.mv.FollowupOnly && ni.mv.HeatCost <= maxHeat {
						dt := max(0, totalFramesOf(cur)-cur.startup-4) + ni.startup + 2
						if dt+3 <= stun {
							add(name)
						}
					}
				}
			}
			return out
		}
		// Explicit BBScript cancels may cross the air/ground plane (a
		// grounded special's own follow-up is air-classified, and vice
		// versa); the cancel table itself is the legality proof, and
		// the verifier's crossing handling checks timing/reach/Y.
		for _, t := range cur.mv.HitOrBlockCancels {
			if ni := index[t]; ni != nil && !ni.puppet && ni.mv.HeatCost <= maxHeat {
				add(t)
				if index[t+"#WP"] != nil {
					add(t + "#WP")
				}
			}
		}
		for _, t := range lateCancelTargets(cur.mv.LateCancels) {
			if ni := index[t]; ni != nil && !ni.puppet && ni.mv.HeatCost <= maxHeat {
				add(t)
			}
		}
		for _, t := range cur.mv.HitCancels {
			if ni := index[t]; ni != nil && !ni.puppet && ni.mv.HeatCost <= maxHeat {
				add(t)
				if index[t+"#WP"] != nil {
					add(t + "#WP")
				}
			}
		}
		if cur.mv.CanSpecialCancel {
			for _, name := range db.MoveOrder {
				ni := index[name]
				if ni != nil && !ni.puppet && ni.mv.Kind.IsSpecial() && ni.mv.Kind.IsAir() == inAir &&
					!ni.mv.FollowupOnly && !ni.mv.NeutralOnly && ni.mv.HeatCost <= maxHeat {
					add(name)
				}
			}
		}
		if cur.mv.CanSuperCancel && maxHeat >= 50 {
			for _, name := range db.MoveOrder {
				ni := index[name]
				if ni != nil && !ni.puppet && !ni.mv.RequiresOD && ni.mv.Kind.IsSuper() && ni.mv.Kind.IsAir() == inAir &&
					!ni.mv.FollowupOnly && !ni.mv.NeutralOnly && ni.mv.HeatCost <= maxHeat {
					add(name)
				}
			}
		}
		// OD bridges: activate Overdrive out of a grounded normal, then a
		// Distortion Drive (including OD-only variants) at boosted damage.
		if allowOD && maxHeat >= 50 && !inAir && cur.mv.Kind == KindGroundNormal && !cur.mv.HardKnockdown && !cur.mv.Kind.IsSuper() {
			for _, name := range db.MoveOrder {
				ni := index[name]
				if ni != nil && !ni.puppet && ni.mv.Kind.IsSuper() && ni.mv.Kind.IsAir() == inAir &&
					!ni.mv.FollowupOnly && !ni.mv.NeutralOnly && ni.mv.HeatCost <= maxHeat {
					add("OD", name)
				}
			}
		}
		if cur.mv.CanJumpCancel && (!inAir || db.AirJumpCount > 0) {
			bridges := []string{"FJump"}
			if !inAir {
				bridges = []string{"FHighJump", "FJump"}
			}
			for _, br := range bridges {
				for _, name := range db.MoveOrder {
					ni := index[name]
					if ni != nil && ni.mv.Kind == KindAirNormal && !ni.mv.FollowupOnly && ni.mv.ExecMotion == "N" {
						add(br, name)
					}
				}
			}
		}
		// Dash cancels and runs after full recovery both need enough stun
		// for movement before the follow-up can connect.
		if !inAir && !cur.puppet && !cur.mv.HardKnockdown && !cur.mv.Kind.IsSuper() {
			stun := comboStunWindow(cur.mv, oppAirborne, true) // upper bound; verifier checks actual posture
			dashCancel := canDashCancel(cur.mv)
			runLink := db.RunStartSpeed > 0 && cur.mv.TotalFrames > cur.startup
			runLinkTime := max(0, totalFramesOf(cur)-cur.startup) + runInputFrames + dashAttackFrame + linkMargin
			for _, name := range db.MoveOrder {
				ni := index[name]
				if ni == nil || ni.puppet || ni.mv.Kind.IsAir() || ni.mv.FollowupOnly || ni.mv.NeutralOnly || ni.mv.HeatCost > maxHeat {
					continue
				}
				if dashCancel && ni.startup+dashAttackFrame+3 <= stun {
					add("ShortDash", name)
				}
				if runLink && ni.mv.Kind == KindGroundNormal && ni.mv.ExecMotion == "N" && ni.startup+runLinkTime <= stun {
					add("Link", "ShortDash", name)
				}
			}
		}
		// Recovery links: the next move fits the current stun window even
		// after waiting out recovery. The verifier also checks reach and fall.
		if !cur.puppet && !cur.mv.HardKnockdown && !cur.mv.Kind.IsSuper() &&
			(!inAir || (oppAirborne && cur.mv.TotalFrames > cur.startup)) {
			stun := comboStunWindow(cur.mv, oppAirborne, true)
			rec := max(0, totalFramesOf(cur)-cur.startup)
			for _, name := range db.MoveOrder {
				ni := index[name]
				if ni == nil || ni.puppet || ni.mv.Kind.IsAir() != inAir || ni.mv.FollowupOnly || ni.mv.NeutralOnly || ni.mv.HeatCost > maxHeat ||
					rec+ni.startup+linkMargin > stun {
					continue
				}
				if inAir && (ni.mv.Kind != KindAirNormal || ni.mv.ExecMotion != "N") {
					continue
				}
				if listContains(cur.mv.HitOrBlockCancels, name) || listContains(cur.mv.HitCancels, name) ||
					(cur.mv.CanSpecialCancel && ni.mv.Kind.IsSpecial()) || (cur.mv.CanSuperCancel && ni.mv.Kind.IsSuper()) {
					continue
				}
				add("Link", name)
			}
		}
		// Puppet bridges: command the puppet with a D-input buffered during
		// this move (one puppet segment per route, v1).
		if allowPuppet && pupCount < 2 && !inAir && !cur.mv.HardKnockdown && !cur.mv.Kind.IsSuper() {
			stun := groundWindow(cur.mv)
			if cur.mv.GroundHitReactionIsLaunch() {
				stun = max(stun, cur.mv.AirUntechable)
			}
			for _, name := range db.MoveOrder {
				ni := index[name]
				if ni != nil && ni.puppet && ni.mv.HeatCost <= maxHeat {
					dt := max(4, ni.startup-cur.startup+1) + 2
					if dt+3 <= stun {
						add(name)
					}
				}
			}
		}
		// Rapid Cancel bridges: cancel this move's recovery into neutral and
		// continue with any move of the current plane. Pre-filtered on raw
		// stun so the startup+freeze can plausibly fit (the verifier's decay
		// and margin checks make the final call).
		if maxHeat >= 50 && !cur.mv.HardKnockdown && !cur.mv.Kind.IsSuper() &&
			!(cur.mv.IsInvuln && cur.mv.Kind.IsSpecial()) {
			stun := groundWindow(cur.mv)
			if inAir || cur.mv.GroundHitReactionIsLaunch() {
				stun = max(stun, cur.mv.AirUntechable)
			}
			for _, name := range db.MoveOrder {
				ni := index[name]
				if ni != nil && !ni.puppet && ni.mv.Kind.IsAir() == inAir && !ni.mv.FollowupOnly && !ni.mv.NeutralOnly &&
					ni.mv.HeatCost <= maxHeat-50 && ni.startup+10 <= stun {
					add("RC", name)
				}
			}
		}
		// Landing transitions: from an air move, fall to the ground and
		// continue with any grounded move. The verifier charges the fall
		// time (plus the air move's remaining recovery); this prefilter
		// only keeps startups that could plausibly fit either window.
		if inAir && !cur.mv.HardKnockdown && !cur.mv.Kind.IsSuper() {
			stun := max(groundWindow(cur.mv), cur.mv.AirUntechable)
			for _, name := range db.MoveOrder {
				ni := index[name]
				if ni != nil && !ni.puppet && !ni.mv.Kind.IsAir() && !ni.mv.FollowupOnly && !ni.mv.NeutralOnly &&
					ni.mv.HeatCost <= maxHeat && ni.startup+10 <= stun {
					add(name)
				}
			}
		}
		return out
	}

	searchBest := func(starter string, target int, maxHeat int, allowPuppet bool, allowOD bool, counter bool, corner bool) *ReproCombo {
		// Counter searches swap the starter entry for its CH-overridden copy
		// so candidate prefilters (RC/puppet/dash bridges) see the boosted
		// starter window; every other entry is shared with the plain index.
		idx := index
		if counter {
			if si := index[starter]; si != nil {
				idx = make(map[string]*reproMoveInfo, len(index))
				for k, v := range index {
					idx[k] = v
				}
				cp := *si
				cp.mv = applyCounterOverrides(si.mv)
				idx[starter] = &cp
			}
		}
		type node struct {
			seq         []string
			inAir       bool
			oppAirborne bool
			pupCount    int
			wpU, wpL    bool
			jbStocks    int
			dmg         int
			hits        int
			heat        int
			tier        int
			carry       int
			score       int
		}
		initStocks := 3
		if strings.HasPrefix(starter, "HexaEdge") {
			initStocks--
		}
		beam := []node{{seq: []string{starter}, oppAirborne: target == 2 || idx[starter].mv.GroundHitReactionIsLaunch(),
			heat: idx[starter].mv.HeatCost, jbStocks: initStocks,
			wpU: idx[starter].mv.WeakpointApply == 1, wpL: idx[starter].mv.WeakpointApply == 2}}
		var best, bestOki, bestMetered, bestMeteredOki *node
		var bestCarry, bestMeteredCarry *node

		// Cache candidates across nodes with the same move, poses and resources.
		type candKey struct {
			cur         *reproMoveInfo
			inAir       bool
			oppAirborne bool
			heat        int
			pupCount    int
			wpU, wpL    bool
			jbStocks    int
		}
		candCache := make(map[candKey][][]string)
		cachedNext := func(cur *reproMoveInfo, inAir, oppAirborne bool, remHeat int, pupCount int, wpU, wpL bool, jbStocks int) [][]string {
			k := candKey{cur, inAir, oppAirborne, remHeat, pupCount, wpU, wpL, jbStocks}
			if v, ok := candCache[k]; ok {
				return v
			}
			v := candidateNext(cur, inAir, oppAirborne, remHeat, pupCount, allowPuppet, allowOD, wpU, wpL, jbStocks)
			candCache[k] = v
			return v
		}

		// Keep combos crisp and tournament-stable (at most 8 expansions):
		// longer chains accumulate spacing/height drift in live matches.
		const maxDepth = 8
		const beamWidth = 512
		for depth := 0; depth < maxDepth; depth++ {
			var nextBeam []node
			for _, b := range beam {
				curInfo := idx[b.seq[len(b.seq)-1]]
				if curInfo == nil || curInfo.mv.Kind.IsSuper() {
					continue
				}
				// Grounded normals with HardKnockdown (e.g. Es 6A overhead, 3C sweeps)
				// can still cancel on hit into explicit BBScript chains/specials before
				// the knockdown resolves; only non-cancellable HKD enders stop expansion.
				if curInfo.mv.HardKnockdown {
					canHKDCancel := curInfo.mv.Kind == KindGroundNormal &&
						(len(curInfo.mv.HitOrBlockCancels) > 0 || len(curInfo.mv.HitCancels) > 0 || curInfo.mv.CanSpecialCancel)
					if !canHKDCancel {
						continue
					}
				}
				remHeat := maxHeat - b.heat
				for _, ext := range cachedNext(curInfo, b.inAir, b.oppAirborne, remHeat, b.pupCount, b.wpU, b.wpL, b.jbStocks) {
					candSeq := make([]string, len(b.seq), len(b.seq)+len(ext))
					copy(candSeq, b.seq)
					candSeq = append(candSeq, ext...)

					var end reproEnd
					dmg, hits, ok := verifyReproducibleCombo(db, idx, candSeq, target, maxHeat, &end, counter, corner)
					if !ok {
						continue
					}
					last := idx[candSeq[len(candSeq)-1]]
					extHeat := 0
					for _, t := range ext {
						if t == "RC" {
							extHeat += 50
						} else if ti := idx[t]; ti != nil {
							extHeat += ti.mv.HeatCost
						}
					}
					newHeat := b.heat + extHeat
					// Track the attacker's plane at the node end: an air
					// move leaves it airborne, a grounded move after an
					// air segment means it landed on the way.
					newAir := last.mv.Kind.IsAir()
					tier := okiTierOf(last.mv)
					// Damage first. The tier and carry terms only keep knockdown
					// enders and long-carry lines in the beam; final selection
					// below is by damage, tier, then carry.
					score := dmg + hits*8 + tier*60 + end.carry/8000
					if maxHeat > 0 && newHeat > 0 {
						score += 150
					}
					nwpU, nwpL := b.wpU, b.wpL
					if last.mv.WeakpointConsume == 1 {
						nwpU = false
					} else if last.mv.WeakpointApply == 1 {
						nwpU = true
					}
					if last.mv.WeakpointConsume == 2 {
						nwpL = false
					} else if last.mv.WeakpointApply == 2 {
						nwpL = true
					}
					nStocks := b.jbStocks
					if strings.HasPrefix(baseTokenOf(candSeq[len(candSeq)-1]), "HexaEdge") {
						nStocks--
					}
					n := node{seq: candSeq, inAir: newAir, oppAirborne: end.oppAirborne, pupCount: b.pupCount + boolToInt(last.puppet), wpU: nwpU, wpL: nwpL, jbStocks: nStocks, dmg: dmg, hits: hits, heat: newHeat, tier: tier, carry: end.carry, score: score}
					cp := n
					// Prefer shorter, rock-solid routes on near-ties (within 100
					// damage): long chains accumulate spacing/height drift in live
					// matches and drop far more often than crisp high-damage routes.
					better := func(cand, cur *node) bool {
						if cur == nil {
							return true
						}
						if cand.dmg > cur.dmg+100 {
							return true
						}
						if cur.dmg > cand.dmg+100 {
							return false
						}
						if cand.tier != cur.tier {
							return cand.tier > cur.tier
						}
						if len(cand.seq) != len(cur.seq) {
							return len(cand.seq) < len(cur.seq)
						}
						return cand.score > cur.score
					}
					// Highest-carry knockdown line (damage used only as tiebreak
					// here; the final choice re-checks the damage tolerance).
					betterCarry := func(cand, cur *node) bool {
						return cur == nil || cand.carry > cur.carry ||
							(cand.carry == cur.carry && cand.dmg > cur.dmg)
					}
					if better(&cp, best) {
						best = &cp
					}
					if tier >= 2 && better(&cp, bestOki) {
						bestOki = &cp
					}
					if tier >= 2 && betterCarry(&cp, bestCarry) {
						bestCarry = &cp
					}
					// A meter route must actually spend meter. Its own best-oki
					// variant is tracked separately for the final choice.
					if maxHeat > 0 && newHeat > 0 {
						if better(&cp, bestMetered) {
							bestMetered = &cp
						}
						if tier >= 2 && better(&cp, bestMeteredOki) {
							bestMeteredOki = &cp
						}
						if tier >= 2 && betterCarry(&cp, bestMeteredCarry) {
							bestMeteredCarry = &cp
						}
					}
					nextBeam = append(nextBeam, n)
				}
			}
			if len(nextBeam) == 0 {
				break
			}
			sort.Slice(nextBeam, func(i, j int) bool {
				if nextBeam[i].score != nextBeam[j].score {
					return nextBeam[i].score > nextBeam[j].score
				}
				return nextBeam[i].dmg > nextBeam[j].dmg
			})
			if len(nextBeam) > beamWidth {
				// Diversity pruning: cap near-duplicates ending in the same move
				// and plane first, then backfill by score. Pure top-N pruning
				// lets one high-damage line crowd out distinct enders whose
				// continuations win at greater depth.
				const perLineCap = 10
				kept := make([]node, 0, beamWidth)
				usedIdx := make([]bool, len(nextBeam))
				perLine := make(map[string]int)
				for i, nd := range nextBeam {
					key := nd.seq[len(nd.seq)-1]
					if nd.inAir {
						key += "|air"
					}
					if perLine[key] < perLineCap {
						perLine[key]++
						kept = append(kept, nd)
						usedIdx[i] = true
						if len(kept) >= beamWidth {
							break
						}
					}
				}
				for i, nd := range nextBeam {
					if len(kept) >= beamWidth {
						break
					}
					if !usedIdx[i] {
						kept = append(kept, nd)
					}
				}
				nextBeam = kept
			}
			beam = nextBeam
		}

		base, oki, carryBest := best, bestOki, bestCarry
		if maxHeat > 0 {
			base, oki, carryBest = bestMetered, bestMeteredOki, bestMeteredCarry
			if base == nil {
				return nil
			}
		}
		chosen := base
		if chosen != nil && oki != nil && preferOKIRoute(base.dmg, base.tier, oki.dmg, oki.tier) {
			chosen = oki
		}
		// Corner carry: a knockdown route within the same damage tolerance
		// that forces the opponent at least 150k units further (about a
		// character-width and a half) wins over the current choice, provided
		// its okizeme tier is no worse. Damage stays within okiTolerance of
		// the class maximum either way.
		if chosen != nil && carryBest != nil && carryBest != chosen &&
			carryBest.tier >= chosen.tier &&
			carryBest.dmg >= base.dmg-okiTolerance(base.dmg) &&
			carryBest.carry >= chosen.carry+150000 {
			chosen = carryBest
		}
		if chosen == nil {
			return nil
		}
		// Final independent verification gate before accepting.
		var end reproEnd
		dmg, hits, ok := verifyReproducibleCombo(db, idx, chosen.seq, target, maxHeat, &end, counter, corner)
		if !ok {
			return nil
		}
		steps, ok := buildReproSteps(idx, chosen.seq)
		if !ok {
			return nil
		}
		simSteps := make([]ComboStep, 0, len(chosen.seq))
		for _, tok := range chosen.seq {
			if tok == "RC" || tok == "ShortDash" || tok == "Link" {
				continue // bridges deal no damage and are not simulated moves
			}
			simSteps = append(simSteps, ComboStep{Skill: tok})
		}
		var stepDamage []int
		if sim := SimulateCombo(db, simSteps); sim != nil {
			// Re-align simulated per-step damage with the exported step list,
			// which includes bridge steps (damage 0).
			raw := make([]int, len(sim.Steps))
			for i := range sim.Steps {
				raw[i] = sim.Steps[i].StepDamage
			}
			stepDamage = make([]int, 0, len(raw)+2)
			si := 0
			for _, tok := range chosen.seq {
				if tok == "RC" || tok == "ShortDash" || tok == "Link" {
					stepDamage = append(stepDamage, 0)
					continue
				}
				if si < len(raw) {
					stepDamage = append(stepDamage, raw[si])
					si++
				}
			}
			sum := 0
			for _, d := range stepDamage {
				sum += d
			}
			// Moves whose damage lives on a child entity (puppets) carry
			// fallback damage in the verified total but not in sim steps.
			// Reconcile onto those steps so per-step sums match the route.
			if sum < dmg {
				scale := 1.0
				for i, tok := range chosen.seq {
					if sum >= dmg {
						break
					}
					info := idx[tok]
					if info == nil || info.fallbackDamage == 0 || stepDamage[i] > 0 {
						continue
					}
					add := int(float64(info.fallbackDamage) * scale)
					if add <= 0 {
						add = 1
					}
					if sum+add > dmg {
						add = dmg - sum
					}
					stepDamage[i] += add
					sum += add
					scale *= 0.85
				}
				if sum < dmg && len(stepDamage) > 0 {
					stepDamage[0] += dmg - sum
				}
			}
		}
		finisher := idx[chosen.seq[0]].mv.StateName
		routeMinerva := false
		for _, tok := range chosen.seq {
			if ni := idx[tok]; ni != nil {
				if ni.mv.IsMinervaCommand {
					routeMinerva = true
				}
				if ni.mv.TotalRawDamage > 0 {
					finisher = ni.mv.StateName
				}
			}
		}
		return &ReproCombo{
			Starter:     idx[starter].mv.StateName,
			Target:      target,
			Heat:        chosen.heat,
			Damage:      dmg,
			Hits:        hits,
			Steps:       steps,
			Finisher:    finisher,
			StepDamage:  stepDamage,
			ContactMinX: end.minX, ContactX: end.contactX, ContactMaxX: end.maxX,
			MinWallRoom: end.minWallRoom,
			Carry:       end.carry,
			Counter:     counter,
			Corner:      corner,
			Minerva:     routeMinerva,
		}
	}

	hasPuppet := false
	for _, info := range index {
		if info.puppet {
			hasPuppet = true
			break
		}
	}

	var results []ReproCombo
	for _, st := range starters {
		for _, target := range []int{0, 1, 2} {
			groupStart := len(results)
			// Puppet-capable characters get a second, puppet-segment variant
			// per Heat class when it out-damages the main-character-only
			// route; the loader falls back to the plain route whenever the
			// puppet is not in position.
			r0 := searchBest(st, target, 0, false, false, false, false)
			var r0p *ReproCombo
			if hasPuppet {
				r0p = searchBest(st, target, 0, true, false, false, false)
			}
			bestFree := 0
			if r0 != nil {
				results = append(results, *r0)
				bestFree = r0.Damage
			}
			if r0p != nil && r0p.Damage > bestFree {
				results = append(results, *r0p)
				bestFree = r0p.Damage
			}
			// Ladder acceptance is per family: main-character routes must beat
			// the main-character free route (they are the loader's fallback
			// when the puppet is out of position), puppet routes must beat
			// the best route of any kind.
			carlFree := 0
			if r0 != nil {
				carlFree = r0.Damage
			}
			r25 := searchBest(st, target, 25, false, false, false, false)
			if r25 != nil && r25.Heat > 0 && (carlFree == 0 || r25.Damage >= carlFree+180) {
				results = append(results, *r25)
			} else {
				r25 = nil
			}
			accept50 := func(r *ReproCombo, freeDmg int) bool {
				return r != nil && r.Heat > 0 &&
					(r25 == nil || (r.Heat > r25.Heat && r.Damage > r25.Damage)) &&
					(freeDmg == 0 || r.Damage > freeDmg)
			}
			r50 := searchBest(st, target, 50, false, false, false, false)
			best50 := 0
			if accept50(r50, carlFree) {
				results = append(results, *r50)
				best50 = r50.Damage
			}
			if hasPuppet {
				r50p := searchBest(st, target, 50, true, false, false, false)
				if accept50(r50p, bestFree) && (r50 == nil || r50p.Damage > r50.Damage) {
					results = append(results, *r50p)
					best50 = max(best50, r50p.Damage)
				}
			}
			// OD variant: Overdrive activation into a (possibly OD-only)
			// Distortion Drive at boosted damage. The loader selects it only
			// with a sufficiently full OD gauge.
			r50od := searchBest(st, target, 50, false, true, false, false)
			if accept50(r50od, bestFree) && (r50 == nil || r50od.Damage > r50.Damage) {
				results = append(results, *r50od)
				best50 = max(best50, r50od.Damage)
			}
			// Puppet + OD variant: a puppet segment followed by the OD
			// Distortion Drive, for puppet characters whose best paid line
			// combines both families.
			if hasPuppet {
				r50odp := searchBest(st, target, 50, true, true, false, false)
				if accept50(r50odp, bestFree) && r50odp.Damage > best50 {
					results = append(results, *r50odp)
					best50 = r50odp.Damage
				}
			}
			// Counter-hit variants: the same search with the starter's CH
			// properties (CH stun, and where the script sets them, CH hit
			// reaction / stagger / crumple / knockdown). Emitted only when
			// the CH starter buys a strictly stronger route than the best
			// normal-hit route of its Heat class, so the block stays a real
			// gain. The loader plays them only when its counter-hit latch
			// saw the opponent attacking at confirm.
			chFree := searchBest(st, target, 0, false, false, true, false)
			if hasPuppet {
				if chp := searchBest(st, target, 0, true, false, true, false); chp != nil &&
					(chFree == nil || chp.Damage > chFree.Damage) {
					chFree = chp
				}
			}
			if chFree != nil && chFree.Damage > bestFree {
				results = append(results, *chFree)
			}
			// 25-Heat CH class (Hakumen stock routes and 25-cost specials):
			// mirrors the free class, but must also beat the normal 25-Heat
			// route so the loader's heat-tier pick cannot shadow it.
			ch25 := searchBest(st, target, 25, false, false, true, false)
			if hasPuppet {
				if chp := searchBest(st, target, 25, true, false, true, false); chp != nil &&
					(ch25 == nil || chp.Damage > ch25.Damage) {
					ch25 = chp
				}
			}
			if ch25 != nil && ch25.Heat > 0 && ch25.Damage > bestFree &&
				(r25 == nil || (ch25.Heat >= r25.Heat && ch25.Damage > r25.Damage)) {
				results = append(results, *ch25)
			}
			if ch50 := searchBest(st, target, 50, false, false, true, false); ch50 != nil &&
				ch50.Damage > best50 && ch50.Damage > bestFree {
				results = append(results, *ch50)
				best50 = ch50.Damage
			}
			if hasPuppet {
				if ch50p := searchBest(st, target, 50, true, false, true, false); ch50p != nil &&
					ch50p.Damage > best50 && ch50p.Damage > bestFree {
					results = append(results, *ch50p)
					best50 = ch50p.Damage
				}
			}
			if ch50od := searchBest(st, target, 50, false, true, true, false); ch50od != nil &&
				ch50od.Damage > best50 && ch50od.Damage > bestFree {
				results = append(results, *ch50od)
				best50 = ch50od.Damage
			}
			// Compare against routes that can actually be played at the wall.
			// A higher-damage midscreen route that needs pushback room cannot
			// replace the corner conversion.
			wallFree, wall25, wall50 := 0, 0, 0
			for _, r := range results[groupStart:] {
				if r.Counter || r.MinWallRoom > 0 {
					continue
				}
				switch {
				case r.Heat == 0:
					wallFree = max(wallFree, r.Damage)
				case r.Heat <= 25:
					wall25 = max(wall25, r.Damage)
				default:
					wall50 = max(wall50, r.Damage)
				}
			}
			coFree := searchBest(st, target, 0, false, false, false, true)
			if hasPuppet {
				if cop := searchBest(st, target, 0, true, false, false, true); cop != nil &&
					(coFree == nil || cop.Damage > coFree.Damage) {
					coFree = cop
				}
			}
			if coFree != nil && coFree.Damage > wallFree {
				results = append(results, *coFree)
				wallFree = coFree.Damage
			}
			co25 := searchBest(st, target, 25, false, false, false, true)
			if hasPuppet {
				if cop := searchBest(st, target, 25, true, false, false, true); cop != nil &&
					(co25 == nil || cop.Damage > co25.Damage) {
					co25 = cop
				}
			}
			if co25 != nil && co25.Heat > 0 && co25.Damage > max(wallFree, wall25) {
				results = append(results, *co25)
				wall25 = co25.Damage
			}
			wall50 = max(wallFree, wall25, wall50)
			if co50 := searchBest(st, target, 50, false, false, false, true); co50 != nil &&
				co50.Damage > wall50 {
				results = append(results, *co50)
				wall50 = co50.Damage
			}
			if hasPuppet {
				if co50p := searchBest(st, target, 50, true, false, false, true); co50p != nil &&
					co50p.Damage > wall50 {
					results = append(results, *co50p)
					wall50 = co50p.Damage
				}
			}
			if co50od := searchBest(st, target, 50, false, true, false, true); co50od != nil &&
				co50od.Damage > wall50 {
				results = append(results, *co50od)
			}
		}
	}
	return results
}

func formatReproStep(s ReproStep) string {
	return fmt.Sprintf("%s:%s:%d:%d:%d", s.State, s.Motion, s.Dir, s.Button, s.MinFrame)
}
