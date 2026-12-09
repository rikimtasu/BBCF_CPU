package ai

import (
	"fmt"
	"sort"
	"strconv"
	"strings"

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
	StepDamage []int
}

func isSupportedMotion(motion string) bool {
	switch motion {
	case "N", "236", "214", "623", "421", "22",
		"41236", "63214", "236236", "214214", "632146", "2363214", "2141236":
		return true
	}
	return false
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
		if m == nil || m.IsStoryOrDebug || m.IsCPUDisabled || m.HasSpecialCond || m.IsChargeMove {
			continue
		}
		// Stock-gated skills cannot be proven from cancel/timing alone:
		// Kokonoe's Gravitron shots need a gauge stock, Hakumen's later Iai
		// follow-ups need 2+ Magatama. MAGATAMA_1 is kept because the
		// confirmed starter hit itself grants the first Magatama.
		stockLocked := false
		for cond := range m.ConditionFlags {
			if strings.HasSuffix(cond, "_STOCK_AVAILABLE") || cond == "MAGATAMA_2" ||
				cond == "MAGATAMA_3" || cond == "MAGATAMA_4" {
				stockLocked = true
				break
			}
		}
		if stockLocked {
			continue
		}
		if !m.HasValidExec || !isSupportedMotion(m.ExecMotion) || m.ExecBtn == 0 {
			continue
		}
		if m.Kind == KindAstral || m.Kind == KindThrow || m.Kind == KindUnknown {
			continue
		}
		if m.RequiresOD || m.HeatCost > 50 {
			continue
		}
		if strings.ContainsAny(m.StateName, ":\t\r\n") {
			continue
		}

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
			if fallbackDmg == 0 {
				continue
			}
		}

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
						if tot > startup {
							startup = tot
						}
						cancelStartup = tot
						superPost = post
					}
				}
			}
		}
		if m.Kind.IsSuper() {
			if !hasDustloopSuper && startup > 24 {
				continue
			}
			if startup > 26 {
				continue
			}
		} else if startup > 24 {
			continue
		}

		shortName := strings.ToUpper(strings.TrimPrefix(name, "NmlAtk"))
		out[name] = &reproMoveInfo{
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
		}
	}
	return out
}

func decayStun(base int, comboFrames int) int {
	pct := 100
	switch {
	case comboFrames >= 420:
		pct = 70
	case comboFrames >= 300:
		pct = 80
	case comboFrames >= 180:
		pct = 90
	}
	return (base * pct) / 100
}

func groundPushbackFor(m *GameMove) int {
	if m.GroundPushback > 0 {
		return m.GroundPushback * 2
	}
	byLvl := []int{28000, 34000, 42000, 50000, 60000, 72000}
	lvl := m.AttackLevel
	if lvl < 0 {
		lvl = 1
	}
	if lvl >= len(byLvl) {
		lvl = len(byLvl) - 1
	}
	return byLvl[lvl]
}

func hitstopFor(m *GameMove) int {
	byLvl := []int{11, 12, 13, 14, 15, 17}
	lvl := m.AttackLevel
	if lvl < 0 {
		lvl = 1
	}
	if lvl >= len(byLvl) {
		lvl = len(byLvl) - 1
	}
	return byLvl[lvl]
}

func listContains(list []string, target string) bool {
	for _, s := range list {
		if s == target {
			return true
		}
	}
	return false
}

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
	if db == nil || len(skillSeq) < 2 {
		return 0, 0, false
	}

	first := index[skillSeq[0]]
	if first == nil || first.mv.Kind != KindGroundNormal || first.mv.FollowupOnly || first.mv.ExecMotion != "N" {
		return 0, 0, false
	}
	if target == 1 && first.whiffsCrouch {
		return 0, 0, false
	}
	if target == 2 && first.reachMaxY < 120000 {
		return 0, 0, false
	}

	const gravityDefault = 2200
	const oppHurtboxHeight = 175000
	const jumpPreFrames = 4

	inAir := false
	usedGroundJump := false
	usedAirJump := false
	oppAirborne := (target == 2)
	oppY := 0
	oppVelY := 0
	if oppAirborne {
		oppY = 85000
	}
	selfY := 0
	selfVelY := 0

	// Conservative initial contact separation (mid-reach, never assuming point-blank 0).
	dist := min(first.reachMaxX*60/100, 120000)
	if dist < first.reachMinX {
		dist = first.reachMinX
	}

	comboFrames := 0
	heatSpent := first.mv.HeatCost
	if heatSpent > maxHeat {
		return 0, 0, false
	}

	usedGlobal := map[string]int{skillSeq[0]: 1}
	usedInPlane := map[string]bool{skillSeq[0]: true}
	simSteps := []ComboStep{{Skill: skillSeq[0], EdgeKind: "start"}}

	cur := first
	if cur.mv.GroundHitReactionIsLaunch() {
		oppAirborne = true
		oppY = max(oppY, 25000)
		oppVelY = max(cur.mv.AirPushbackY, 24000)
	} else if oppAirborne {
		oppVelY = max(cur.mv.AirPushbackY, 18000)
	}
	comboFrames += cur.startup + hitstopFor(cur.mv)
	attackMoves := 1

	pendingJump := ""
	for i := 1; i < len(skillSeq); i++ {
		tok := skillSeq[i]
		if tok == "FJump" || tok == "FHighJump" {
			if pendingJump != "" || cur.mv.HardKnockdown || !cur.mv.CanJumpCancel {
				return 0, 0, false
			}
			if !inAir {
				if usedGroundJump || !oppAirborne || cur.mv.AirUntechable < 22 {
					return 0, 0, false
				}
				usedGroundJump = true
			} else {
				if usedAirJump || tok != "FJump" || cur.mv.AirUntechable < 18 {
					return 0, 0, false
				}
				usedAirJump = true
			}
			pendingJump = tok
			simSteps = append(simSteps, ComboStep{Skill: tok, EdgeKind: "jc"})
			continue
		}

		next := index[tok]
		if next == nil || next.mv.NeutralOnly {
			return 0, 0, false
		}
		if cur.mv.HardKnockdown || cur.mv.Kind.IsSuper() {
			return 0, 0, false
		}

		// Disallow repeating a move inside the same string or exceeding global limits.
		if pendingJump == "" && usedInPlane[tok] {
			return 0, 0, false
		}
		maxUses := 2
		if next.mv.DisallowSame || next.mv.Kind.IsSpecial() || next.mv.Kind.IsSuper() {
			maxUses = 1
		}
		if usedGlobal[tok] >= maxUses {
			return 0, 0, false
		}
		if heatSpent+next.mv.HeatCost > maxHeat {
			return 0, 0, false
		}

		// 1. Strict BBScript cancel legality (zero whiff/stylish/guessed juggle cancels).
		edgeKind := ""
		if pendingJump != "" {
			if next.mv.Kind != KindAirNormal || next.mv.FollowupOnly || next.mv.ExecMotion != "N" {
				return 0, 0, false
			}
			edgeKind = "jc"
		} else {
			if next.mv.Kind.IsAir() != inAir {
				return 0, 0, false
			}
			explicit := listContains(cur.mv.HitOrBlockCancels, tok) || listContains(cur.mv.HitCancels, tok)
			switch {
			case explicit:
				edgeKind = "chain"
			case cur.mv.CanSpecialCancel && next.mv.Kind.IsSpecial() && !next.mv.FollowupOnly:
				edgeKind = "special"
			case cur.mv.CanSuperCancel && next.mv.Kind.IsSuper() && !next.mv.FollowupOnly:
				edgeKind = "super"
			default:
				return 0, 0, false
			}
		}

		// 2. Crouching hitbox compatibility when opponent is still grounded.
		if target == 1 && !oppAirborne && !inAir && next.whiffsCrouch {
			return 0, 0, false
		}

		// 3. Exact timing proof (hitstun / untechable with BBCF combo-time decay).
		extraFrames := 0
		if pendingJump != "" {
			extraFrames = jumpPreFrames
		}
		needStartup := next.startup
		if next.mv.Kind.IsSuper() {
			// Superflash freezes hitstun; require total active startup (excluding flash) <= stun.
			needStartup = next.startup
		}
		dt := extraFrames + needStartup

		if !oppAirborne {
			availStun := decayStun(cur.mv.Hitstun, comboFrames)
			if dt+2 > availStun {
				return 0, 0, false
			}
		} else {
			availUntech := decayStun(cur.mv.AirUntechable, comboFrames)
			if dt+2 > availUntech {
				return 0, 0, false
			}
		}

		// 4. Horizontal pushback & 80% .jonbin reach proof. BBCF pushback shoves the opponent
		// away from the attacker, so a move that crosses over (negative AirPushbackX) hands
		// sides and the separation shrinks instead of growing.
		if !oppAirborne {
			pb := groundPushbackFor(cur.mv)
			if cur.mv.GroundPushback < 0 {
				pb = -pb
			}
			dist += pb
		} else {
			airPB := cur.mv.AirPushbackX
			if airPB <= 0 {
				airPB = 7000
			}
			dist += airPB * min(dt, 10) / 3
		}
		if pendingJump != "" {
			// Forward jump/high-jump carries attacker horizontally toward the opponent.
			dist -= 30000
		}
		dist -= next.mv.ForwardMoveX
		if dist < 0 {
			dist = 0
		}
		safeReachX := next.reachMaxX * 80 / 100
		// A super terminating the sequence freezes hitstun for its superflash cinematic, so the
		// opponent is still held in place when the hitbox comes out: allow the full .jonbin reach.
		if next.mv.Kind.IsSuper() {
			safeReachX = next.reachMaxX
		}
		if dist > safeReachX || dist < next.reachMinX {
			return 0, 0, false
		}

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
		if oppAirborne || inAir {
			grav := cur.mv.GravityOnHit
			if grav <= 0 {
				grav = gravityDefault
			}
			simT := dt
			nextOppY := oppY + oppVelY*simT - grav*simT*(simT-1)/2
			if oppAirborne && nextOppY < 0 {
				return 0, 0, false
			}
			nextSelfY := selfY
			if inAir {
				airT := next.startup
				nextSelfY = selfY + selfVelY*airT - gravityDefault*airT*(airT-1)/2
				if nextSelfY <= 0 {
					return 0, 0, false
				}
				selfVelY -= gravityDefault * airT
			}
			boxLow := nextSelfY + next.reachMinY - 40000
			boxHigh := nextSelfY + next.reachMaxY + 40000
			oppLow := max(0, nextOppY)
			oppHigh := oppLow + oppHurtboxHeight
			if oppHigh < boxLow || oppLow > boxHigh {
				return 0, 0, false
			}
			oppY = nextOppY
			selfY = nextSelfY
		}

		// Advance state after confirmed contact of `next`.
		if next.mv.GroundHitReactionIsLaunch() && !oppAirborne {
			oppAirborne = true
			oppY = max(oppY, 25000)
			oppVelY = max(next.mv.AirPushbackY, 24000)
		} else if oppAirborne {
			if next.mv.AirPushbackY > 0 {
				oppVelY = next.mv.AirPushbackY
			} else {
				oppVelY = max(oppVelY-gravityDefault*dt, 14000)
			}
		}
		if next.mv.Restand && !inAir {
			oppAirborne = false
			oppY = 0
			oppVelY = 0
		}

		pendingJump = ""
		cur = next
		heatSpent += next.mv.HeatCost
		usedGlobal[tok]++
		usedInPlane[tok] = true
		comboFrames += dt + hitstopFor(next.mv)
		attackMoves++
		simSteps = append(simSteps, ComboStep{Skill: tok, EdgeKind: edgeKind})
	}

	if pendingJump != "" || attackMoves < 2 {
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
	return totalDmg, totalHits, true
}

func buildReproSteps(index map[string]*reproMoveInfo, skillSeq []string) ([]ReproStep, bool) {
	steps := make([]ReproStep, 0, len(skillSeq)-1)
	prevMinFrame := 1
	if first := index[skillSeq[0]]; first != nil {
		prevMinFrame = first.minCancelFrame
	}
	for i := 1; i < len(skillSeq); i++ {
		tok := skillSeq[i]
		if tok == "FJump" {
			steps = append(steps, ReproStep{State: "FJump", Motion: "J", Dir: 9, Button: 0, MinFrame: prevMinFrame})
			prevMinFrame = 1
			continue
		}
		if tok == "FHighJump" {
			steps = append(steps, ReproStep{State: "FHighJump", Motion: "HJ", Dir: 9, Button: 0, MinFrame: prevMinFrame})
			prevMinFrame = 1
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
		steps = append(steps, ReproStep{
			State:    info.mv.StateName,
			Motion:   info.mv.ExecMotion,
			Dir:      dir,
			Button:   btn,
			MinFrame: prevMinFrame,
		})
		prevMinFrame = info.minCancelFrame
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
// damage, the route ending in the better knockdown (okizeme) tier wins.
func GenerateReproducibleCombos(db *MoveDB, cm *mapper.CharacterMap, dl *dustloop.CharacterData) []ReproCombo {
	if db == nil {
		return nil
	}
	index := buildReproMoveIndex(db, cm, dl)

	var starters []string
	for _, name := range db.MoveOrder {
		info := index[name]
		if info == nil || info.mv.Kind != KindGroundNormal || info.mv.FollowupOnly || info.mv.ExecMotion != "N" {
			continue
		}
		if !strings.HasPrefix(name, "NmlAtk") || info.mv.StateName == "" || len(info.mv.StateName) > 32 {
			continue
		}
		starters = append(starters, name)
	}

	// Precompute legal candidate next tokens per move for fast beam expansion.
	candidateNext := func(cur *reproMoveInfo, inAir bool, maxHeat int) [][]string {
		var out [][]string
		seen := make(map[string]bool)
		add := func(seq ...string) {
			k := strings.Join(seq, ">")
			if !seen[k] {
				seen[k] = true
				out = append(out, seq)
			}
		}
		for _, t := range cur.mv.HitOrBlockCancels {
			if ni := index[t]; ni != nil && ni.mv.Kind.IsAir() == inAir && ni.mv.HeatCost <= maxHeat {
				add(t)
			}
		}
		for _, t := range cur.mv.HitCancels {
			if ni := index[t]; ni != nil && ni.mv.Kind.IsAir() == inAir && ni.mv.HeatCost <= maxHeat {
				add(t)
			}
		}
		if cur.mv.CanSpecialCancel {
			for _, name := range db.MoveOrder {
				ni := index[name]
				if ni != nil && ni.mv.Kind.IsSpecial() && ni.mv.Kind.IsAir() == inAir &&
					!ni.mv.FollowupOnly && !ni.mv.NeutralOnly && ni.mv.HeatCost <= maxHeat {
					add(name)
				}
			}
		}
		if cur.mv.CanSuperCancel && maxHeat >= 50 {
			for _, name := range db.MoveOrder {
				ni := index[name]
				if ni != nil && ni.mv.Kind.IsSuper() && ni.mv.Kind.IsAir() == inAir &&
					!ni.mv.FollowupOnly && !ni.mv.NeutralOnly && ni.mv.HeatCost <= maxHeat {
					add(name)
				}
			}
		}
		if cur.mv.CanJumpCancel {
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
		return out
	}

	searchBest := func(starter string, target int, maxHeat int) *ReproCombo {
		type node struct {
			seq   []string
			inAir bool
			dmg   int
			hits  int
			heat  int
			tier  int
			score int
		}
		beam := []node{{seq: []string{starter}, inAir: false}}
		var best, bestOki, bestMetered, bestMeteredOki *node

		const maxDepth = 10
		const beamWidth = 144
		for depth := 0; depth < maxDepth; depth++ {
			var nextBeam []node
			for _, b := range beam {
				curInfo := index[b.seq[len(b.seq)-1]]
				if curInfo == nil || curInfo.mv.HardKnockdown || curInfo.mv.Kind.IsSuper() {
					continue
				}
				remHeat := maxHeat - b.heat
				for _, ext := range candidateNext(curInfo, b.inAir, remHeat) {
					candSeq := make([]string, len(b.seq), len(b.seq)+len(ext))
					copy(candSeq, b.seq)
					candSeq = append(candSeq, ext...)

					dmg, hits, ok := VerifyReproducibleCombo(db, index, candSeq, target, maxHeat)
					if !ok {
						continue
					}
					last := index[candSeq[len(candSeq)-1]]
					newHeat := b.heat + last.mv.HeatCost
					newAir := b.inAir || last.mv.Kind.IsAir()
					tier := okiTierOf(last.mv)
					// Damage first. The tier term only keeps knockdown enders in
					// the beam; final selection below is by damage and tier.
					score := dmg + hits*8 + tier*60
					if maxHeat > 0 && newHeat > 0 {
						score += 150
					}
					n := node{seq: candSeq, inAir: newAir, dmg: dmg, hits: hits, heat: newHeat, tier: tier, score: score}
					cp := n
					better := func(cand, cur *node) bool {
						return cur == nil || cand.dmg > cur.dmg ||
							(cand.dmg == cur.dmg && (cand.tier > cur.tier ||
								(cand.tier == cur.tier && cand.score > cur.score)))
					}
					if better(&cp, best) {
						best = &cp
					}
					if tier >= 2 && better(&cp, bestOki) {
						bestOki = &cp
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
				nextBeam = nextBeam[:beamWidth]
			}
			beam = nextBeam
		}

		base, oki := best, bestOki
		if maxHeat > 0 {
			base, oki = bestMetered, bestMeteredOki
			if base == nil {
				return nil
			}
		}
		chosen := base
		if chosen != nil && oki != nil && preferOKIRoute(base.dmg, base.tier, oki.dmg, oki.tier) {
			chosen = oki
		}
		if chosen == nil {
			return nil
		}
		// Final independent verification gate before accepting.
		dmg, hits, ok := VerifyReproducibleCombo(db, index, chosen.seq, target, maxHeat)
		if !ok {
			return nil
		}
		steps, ok := buildReproSteps(index, chosen.seq)
		if !ok {
			return nil
		}
		simSteps := make([]ComboStep, 0, len(chosen.seq))
		for _, tok := range chosen.seq {
			simSteps = append(simSteps, ComboStep{Skill: tok})
		}
		var stepDamage []int
		if sim := SimulateCombo(db, simSteps); sim != nil {
			stepDamage = make([]int, len(sim.Steps))
			sum := 0
			for i := range sim.Steps {
				stepDamage[i] = sim.Steps[i].StepDamage
				sum += stepDamage[i]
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
					info := index[tok]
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
		finisher := index[chosen.seq[0]].mv.StateName
		for _, tok := range chosen.seq {
			if ni := index[tok]; ni != nil && ni.mv.TotalRawDamage > 0 {
				finisher = ni.mv.StateName
			}
		}
		return &ReproCombo{
			Starter:    index[starter].mv.StateName,
			Target:     target,
			Heat:       chosen.heat,
			Damage:     dmg,
			Hits:       hits,
			Steps:      steps,
			Finisher:   finisher,
			StepDamage: stepDamage,
		}
	}

	var results []ReproCombo
	for _, st := range starters {
		for _, target := range []int{0, 1, 2} {
			r0 := searchBest(st, target, 0)
			if r0 != nil {
				results = append(results, *r0)
			}
			r25 := searchBest(st, target, 25)
			if r25 != nil && r25.Heat > 0 && (r0 == nil || r25.Damage >= r0.Damage+180) {
				results = append(results, *r25)
			} else {
				r25 = nil
			}
			r50 := searchBest(st, target, 50)
			if r50 != nil && r50.Heat > 0 &&
				(r25 == nil || (r50.Heat > r25.Heat && r50.Damage > r25.Damage)) &&
				(r0 == nil || r50.Damage > r0.Damage) {
				results = append(results, *r50)
			}
		}
	}
	return results
}

func formatReproStep(s ReproStep) string {
	return fmt.Sprintf("%s:%s:%d:%d:%d", s.State, s.Motion, s.Dir, s.Button, s.MinFrame)
}
