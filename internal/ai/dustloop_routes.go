package ai

import (
	"regexp"
	"sort"
	"strings"

	"bbcf-ai/internal/dustloop"
	"bbcf-ai/internal/mapper"
)

// Dustloop-sourced route generation: the shipped combo routes are the
// wiki-documented combos (data/dustloop combo tables), translated to
// skill sequences and re-proven by the same strict verifier the search
// used. Anything that does not map or does not verify is dropped.

// dlSkipTokens are annotation/prose subtokens inside notations that
// carry no move (counter markers, stance labels, section words).
var dlSkipTokens = map[string]bool{
	"ch": true, "fch": true, "fc": true, "aa": true,
	"starter": true, "starter:": true, "route": true, "long": true,
	"ground": true, "grounded": true, "close": true, "air": true,
	"forward": true, "midscreen": true, "midscreen:": true,
	"normals": true, "normal": true, "anything": true, "to": true,
	"with": true, "hit": true, "crouching": true, "standing": true,
	"lw": true, "hw": true, "hit)": true, "okizeme)": true,
	"cr.": true, "cr": true, "dash": true, "dl": true, "md": true,
}

var (
	reDlNormal    = regexp.MustCompile(`^([1-9])([A-D])$`)
	reDlNormalVar = regexp.MustCompile(`^([1-9])([A-D])(\d)$`)
	reDlSpecial   = regexp.MustCompile(`^(\d+)([A-D])$`)
	reDlThrow     = regexp.MustCompile(`^(j\.)?[1-9]T$`)
)

// dlMapper resolves Dustloop notation tokens to skill names using the
// move DB and the previous move's BBScript cancel lists.
type dlMapper struct {
	db       *MoveDB
	index    map[string]*reproMoveInfo
	byMotion map[string][]string // "motion/btn" -> skill names
	metered  bool
	fail     string // last subtoken that failed to map (diagnostics)
}

func (m *dlMapper) failWith(tok string) (dlSeq, bool) {
	m.fail = tok
	return dlSeq{}, false
}

func newDlMapper(db *MoveDB, index map[string]*reproMoveInfo, metered bool) *dlMapper {
	m := &dlMapper{db: db, index: index, metered: metered, byMotion: map[string][]string{}}
	for _, name := range db.MoveOrder {
		info := index[name]
		if info == nil || !info.mv.HasValidExec || info.mv.ExecBtn == 0 {
			continue
		}
		if info.mv.ExecMotion == "" || info.mv.ExecMotion == "N" {
			continue
		}
		key := info.mv.ExecMotion + "/" + itoa(info.mv.ExecBtn)
		m.byMotion[key] = append(m.byMotion[key], name)
	}
	return m
}

func itoa(v int) string {
	if v == 0 {
		return "0"
	}
	neg := v < 0
	if neg {
		v = -v
	}
	var b []byte
	for v > 0 {
		b = append([]byte{byte('0' + v%10)}, b...)
		v /= 10
	}
	if neg {
		b = append([]byte{'-'}, b...)
	}
	return string(b)
}

type dlSeq struct {
	seq      []string
	optional []bool
}

// mapNotation translates one Dustloop notation into a skill sequence.
// ok=false means the notation uses something the verifier/loader cannot
// express (throws, Crush Trigger, instant air dashes, ambiguous inputs).
func (m *dlMapper) mapNotation(notation string) (dlSeq, bool) {
	seq := []string{}
	opt := []bool{}
	appendTok := func(tok string, optional bool) {
		seq = append(seq, tok)
		opt = append(opt, optional)
	}
	prevMove := "" // last move skill appended (bridges skipped)
	afterOD := false
	truncated := false

	appendMove := func(skill string, optional bool) {
		appendTok(skill, optional)
		prevMove = skill
		afterOD = false
	}

	for _, seg := range strings.Split(notation, ">") {
		if truncated {
			break
		}
		seg = strings.TrimSpace(seg)
		if seg == "" {
			continue
		}
		lowerSeg := strings.ToLower(seg)
		seg = strings.NewReplacer(
			"super jump cancel", "hjc",
			"high jump cancel", "hjc",
			"jump cancel", "jc",
			"dash cancel", "dc",
			"air dash", "iad",
		).Replace(seg)
		_ = lowerSeg
		subs := strings.FieldsFunc(seg, func(r rune) bool {
			return r == '~' || r == ' ' || r == '\t' || r == '-'
		})
		// Follow-up shorthand ("j236A.B", "236A.B"): a dot after a move
		// token separates a button-only follow-up press.
		{
			var expanded []string
			for _, sub := range subs {
				if i := strings.Index(sub, "."); i > 0 && !strings.HasPrefix(sub, "j.") && !strings.HasPrefix(sub, "dl.") {
					hasDigit := false
					for _, ch := range sub[:i] {
						if ch >= '0' && ch <= '9' {
							hasDigit = true
						}
					}
					if hasDigit {
						for pi, part := range strings.Split(sub, ".") {
							if pi > 0 {
								part = strings.TrimPrefix(strings.TrimPrefix(part, "dl"), "d")
							}
							expanded = append(expanded, part)
						}
						continue
					}
				}
				expanded = append(expanded, sub)
			}
			subs = expanded
		}
		parenSkip := false
		for si, raw := range subs {
			if truncated {
				break
			}
			s := strings.Trim(strings.TrimSpace(raw), ",")
			s = strings.TrimLeft(s, "*")
			optional := false
			if parenSkip {
				// Inside a multi-word parenthetical annotation that
				// spans subtokens ("(Crouching Hit 5A 5AA) 5B ...").
				if i := strings.Index(s, ")"); i >= 0 {
					parenSkip = false
					s = s[i+1:]
					if s == "" {
						continue
					}
				} else {
					continue
				}
			} else if strings.HasPrefix(s, "(") && !strings.HasSuffix(s, ")") {
				if i := strings.Index(s, ")"); i >= 0 {
					s = s[i+1:] // annotation prefix like "(s)jc", "(dl.)j.B"
					if s == "" {
						continue
					}
				} else {
					parenSkip = true
					continue
				}
			}
			if strings.HasPrefix(s, "(") && strings.HasSuffix(s, ")") && len(s) > 2 {
				inner := s[1 : len(s)-1]
				if inner == "whiff" {
					continue
				}
				optional = true
				s = inner
			}
			if i := strings.Index(s, "("); i >= 0 {
				s = s[:i] // "(1)" hit-count / "(whiff)" suffix annotations
			}
			if i := strings.Index(s, "/"); i >= 0 {
				s = s[:i] // alternatives ("5A/2A"): first form, verifier decides
			}
			s = strings.ReplaceAll(strings.ReplaceAll(s, "[", ""), "]", "")
			if s == "" || s == "delay" {
				continue
			}
			s = strings.TrimPrefix(s, "dl.")
			if s == "..." {
				truncated = true
				break
			}
			low := strings.ToLower(s)
			if dlSkipTokens[low] {
				continue
			}
			if strings.Contains(s, "+") {
				return m.failWith(s)
			}
			// Per-page Combo Notation abbreviations (Mu-12): SOD is
			// 63214C, Tachi is 63214B, YnK/Omo are the two Distortions;
			// "...w" suffixes are whiffed enders that terminate the route.
			switch low {
			case "tachiw", "sodw":
				truncated = true
			case "sod", "sod2":
				s = "63214C"
			case "tachi":
				s = "63214B"
			case "ynk":
				s = "632146D"
			case "omo":
				s = "632146C"
			}
			if truncated {
				break
			}
			low = strings.ToLower(s)
			blow := strings.TrimRight(low, "0123456789")
			switch blow {
			case "jc":
				if blow == low || len(low) > len(blow) {
					appendTok("FJump", optional)
					continue
				}
			case "hjc", "sjc", "hj":
				appendTok("FHighJump", optional)
				continue
			case "rc":
				appendTok("RC", optional)
				afterOD = false
				continue
			case "od", "odc":
				appendTok("OD", optional)
				afterOD = true
				continue
			case "dc", "microdash":
				appendTok("ShortDash", optional)
				continue
			case "iad", "ct":
				return m.failWith(s)
			case "throw":
				return m.failWith(s)
			}
			if low == "ea" {
				truncated = true
				break
			}
			if reDlThrow.MatchString(s) || s == "j.T" || s == "T" {
				return m.failWith(s)
			}
			air := false
			tok := s
			if len(tok) > 2 && tok[1] == '.' && tok[0] >= 'a' && tok[0] <= 'z' && tok[0] != 'j' {
				tok = tok[2:] // condition prefix (c.=close, d.=crouching, f.=far)
			}
			if strings.HasPrefix(tok, "j.") {
				air = true
				tok = tok[2:]
			} else if len(tok) > 1 && tok[0] == 'j' && (tok[1] >= '0' && tok[1] <= '9' || tok[1] >= 'A' && tok[1] <= 'D') {
				air = true
				tok = tok[1:]
			}
			// Dash-cancel prefix: "665C" = ShortDash then 5C.
			if !air && strings.HasPrefix(tok, "66") && len(tok) > 2 {
				appendTok("ShortDash", optional)
				tok = tok[2:]
			}
			if tok == "66" {
				appendTok("ShortDash", optional)
				continue
			}
			// Air chain shorthand: "j.CD" is two air normals.
			if air && len(tok) == 2 && tok[0] >= 'A' && tok[0] <= 'D' && tok[1] >= 'A' && tok[1] <= 'D' {
				ok1 := m.appendNormal(&seq, &opt, "NmlAtkAIR5"+string(tok[0]), optional)
				ok2 := m.appendNormal(&seq, &opt, "NmlAtkAIR5"+string(tok[1]), optional)
				if !ok1 || !ok2 {
					return m.failWith(s)
				}
				prevMove = seq[len(seq)-1]
				afterOD = false
				continue
			}
			// Mash normals ("5AA", "5CC") read as the single move.
			if len(tok) >= 3 && tok[0] >= '1' && tok[0] <= '9' && tok[1] >= 'A' && tok[1] <= 'D' {
				same := true
				for i := 2; i < len(tok); i++ {
					if tok[i] != tok[1] {
						same = false
						break
					}
				}
				if same {
					tok = tok[:2]
				}
			}
			if nm := reDlNormalVar.FindStringSubmatch(tok); nm != nil {
				// Multi-hit drive notation ("6B2" = second hit of 6B).
				base := "NmlAtk" + nm[1] + nm[2]
				if air {
					base = "NmlAtkAIR" + nm[1] + nm[2]
				}
				skill, okSkill := m.appendNormalVariant(&seq, &opt, base, nm[3], optional)
				if !okSkill {
					return m.failWith(s)
				}
				prevMove = skill
				afterOD = false
				continue
			}
			if len(tok) == 2 && tok[0] >= 'A' && tok[0] <= 'D' && tok[1] >= '0' && tok[1] <= '9' {
				// Dash-cancel shorthand remainder ("66B1" -> dash, 5B1).
				base := "NmlAtk5" + string(tok[0])
				if air {
					base = "NmlAtkAIR5" + string(tok[0])
				}
				skill, okSkill := m.appendNormalVariant(&seq, &opt, base, string(tok[1]), optional)
				if !okSkill {
					return m.failWith(s)
				}
				prevMove = skill
				afterOD = false
				continue
			}
			if nm := reDlNormal.FindStringSubmatch(tok); nm != nil {
				skill := "NmlAtk" + nm[1] + nm[2]
				if air {
					skill = "NmlAtkAIR" + nm[1] + nm[2]
				}
				if !m.appendNormal(&seq, &opt, skill, optional) {
					return m.failWith(s)
				}
				prevMove = skill
				afterOD = false
				continue
			}
			if len(tok) == 2 && tok[0] >= 'A' && tok[0] <= 'D' && tok[1] >= 'A' && tok[1] <= 'D' {
				// Button-only follow-up chain ("63214A-AB" -> A then B).
				for li := 0; li < 2; li++ {
					letter := tok[li : li+1]
					if !air && prevMove != "" {
						btn := map[byte]int{'A': 16, 'B': 32, 'C': 64, 'D': 128}[letter[0]]
						if skill, okPick := m.pickFollowupByBtn(prevMove, btn); okPick {
							appendMove(skill, optional)
							continue
						}
					}
					skill := "NmlAtk5" + letter
					if air {
						skill = "NmlAtkAIR5" + letter
					}
					if !m.appendNormal(&seq, &opt, skill, optional) {
						return m.failWith(s)
					}
					prevMove = skill
					afterOD = false
				}
				continue
			}
			if air && len(tok) == 1 && tok[0] >= 'A' && tok[0] <= 'D' {
				skill := "NmlAtkAIR5" + tok
				if !m.appendNormal(&seq, &opt, skill, optional) {
					return m.failWith(s)
				}
				prevMove = skill
				afterOD = false
				continue
			}
			if !air && len(tok) == 1 && tok[0] >= 'A' && tok[0] <= 'D' {
				// Button-only follow-up after '~' ("214A~D"): the
				// follow-up move is the previous move's explicit
				// cancel pressed with that button, not a 5X normal.
				if prevMove != "" {
					btn := map[byte]int{'A': 16, 'B': 32, 'C': 64, 'D': 128}[tok[0]]
					if skill, okPick := m.pickFollowupByBtn(prevMove, btn); okPick {
						appendMove(skill, optional)
						continue
					}
				}
				skill := "NmlAtk5" + tok
				if !m.appendNormal(&seq, &opt, skill, optional) {
					return m.failWith(s)
				}
				prevMove = skill
				afterOD = false
				continue
			}
			// Special / super by motion+button, with repeated-button mash
			// suffixes ("22CCCC") read as the single move.
			for len(tok) > 2 && !reDlSpecial.MatchString(tok) {
				tok = tok[:len(tok)-1]
			}
			sm := reDlSpecial.FindStringSubmatch(tok)
			if sm == nil {
				return m.failWith(s)
			}
			motion, btnLetter := sm[1], sm[2]
			btn := map[byte]int{'A': 16, 'B': 32, 'C': 64, 'D': 128}[btnLetter[0]]
			skill, ok := m.pickSpecial(motion, btn, air, si > 0, prevMove, afterOD)
			if !ok {
				return m.failWith(s)
			}
			appendMove(skill, optional)
		}
	}
	if len(seq) < 2 {
		return m.failWith("<short>")
	}
	return dlSeq{seq: seq, optional: opt}, true
}

func (m *dlMapper) appendNormalVariant(seq *[]string, opt *[]bool, base, digit string, optional bool) (string, bool) {
	var tries []string
	if digit >= "2" {
		tries = []string{base + digit, base + "_" + digit + "nd", base + "_2nd", base + "_2"}
	}
	tries = append(tries, base)
	for _, name := range tries {
		if m.index[name] != nil {
			*seq = append(*seq, name)
			*opt = append(*opt, optional)
			return name, true
		}
	}
	return "", false
}

func (m *dlMapper) appendNormal(seq *[]string, opt *[]bool, skill string, optional bool) bool {
	if m.index[skill] == nil {
		return false
	}
	*seq = append(*seq, skill)
	*opt = append(*opt, optional)
	return true
}

// pickFollowupByBtn finds the previous move's explicit cancel pressed
// with the given button (notation shorthand "214A~D").
func (m *dlMapper) pickFollowupByBtn(prevMove string, btn int) (string, bool) {
	prev := m.index[prevMove]
	if prev == nil {
		return "", false
	}
	var pool []string
	seen := map[string]bool{}
	for _, list := range [][]string{prev.mv.HitOrBlockCancels, prev.mv.HitCancels} {
		for _, name := range list {
			if seen[name] {
				continue
			}
			seen[name] = true
			if info := m.index[name]; info != nil && info.mv.ExecBtn == btn {
				pool = append(pool, name)
			}
		}
	}
	for name := range prev.mv.LateCancels {
		if seen[name] {
			continue
		}
		seen[name] = true
		if info := m.index[name]; info != nil && info.mv.ExecBtn == btn {
			pool = append(pool, name)
		}
	}
	if len(pool) == 1 {
		return pool[0], true
	}
	return "", false
}

// pickSpecial chooses the skill for a motion+button token. Explicit
// BBScript cancels from the previous move win first (including plane
// crossings); otherwise the air/ground prefix and follow-up position
// disambiguate. Ambiguity is a mapping failure, not a guess.
func (m *dlMapper) pickSpecial(motion string, btn int, air bool, followupPos bool, prevMove string, afterOD bool) (string, bool) {
	cands := m.byMotion[motion+"/"+itoa(btn)]
	if len(cands) == 0 {
		return "", false
	}
	usable := cands[:0]
	for _, name := range cands {
		info := m.index[name]
		if info == nil || info.mv.StateName == "" || len(info.mv.StateName) > 32 {
			continue
		}
		usable = append(usable, name)
	}
	if len(usable) == 0 {
		return "", false
	}
	pool := usable
	if prevMove != "" {
		if prev := m.index[prevMove]; prev != nil {
			var explicit []string
			for _, name := range usable {
				mv := m.index[name].mv
				if listContains(prev.mv.HitOrBlockCancels, name) || listContains(prev.mv.HitCancels, name) ||
					listContains(prev.mv.HitOrBlockCancels, mv.StateName) || listContains(prev.mv.HitCancels, mv.StateName) {
					explicit = append(explicit, name)
					continue
				}
				if _, ok := prev.mv.LateCancels[name]; ok {
					explicit = append(explicit, name)
					continue
				}
				if _, ok := prev.mv.LateCancels[mv.StateName]; ok {
					explicit = append(explicit, name)
				}
			}
			if len(explicit) > 0 {
				pool = explicit
			}
		}
	}
	if len(pool) > 1 {
		var filtered []string
		for _, name := range pool {
			if m.index[name].mv.Kind.IsAir() == air {
				filtered = append(filtered, name)
			}
		}
		// An explicit-cancel pool may legitimately cross planes; only
		// apply the air filter when no explicit candidate exists.
		if len(filtered) > 0 && len(pool) == len(usable) {
			pool = filtered
		}
	}
	if afterOD && len(pool) > 1 {
		var od []string
		for _, name := range pool {
			if strings.HasSuffix(m.index[name].mv.StateName, "_OD") {
				od = append(od, name)
			}
		}
		if len(od) > 0 {
			pool = od
		}
	}
	if !m.metered && len(pool) > 1 {
		var free []string
		for _, name := range pool {
			if m.index[name].mv.HeatCost == 0 {
				free = append(free, name)
			}
		}
		if len(free) > 0 {
			pool = free
		}
	}
	if len(pool) > 1 {
		var pref []string
		for _, name := range pool {
			if m.index[name].mv.FollowupOnly == followupPos {
				pref = append(pref, name)
			}
		}
		if len(pref) > 0 {
			pool = pref
		}
	}
	if len(pool) != 1 {
		return "", false
	}
	return pool[0], true
}

// dlRowSource returns the Dustloop rows to build routes from: the parsed
// combo table, falling back to the legacy frame-page route lists when
// the table is thin (a few characters have no usable wikitable).
func dlRowSource(dl *dustloop.CharacterData) []dustloop.ComboRow {
	if dl == nil {
		return nil
	}
	rows := dl.ComboTable
	if len(rows) >= 10 {
		return rows
	}
	out := append([]dustloop.ComboRow{}, rows...)
	for _, route := range dl.ComboRoutes {
		if len(route) == 0 {
			continue
		}
		out = append(out, dustloop.ComboRow{
			Notation:  strings.Join(route, " > "),
			MeterUsed: -1,
			Source:    "legacy_routes",
		})
	}
	return out
}

func dlRowMetered(row dustloop.ComboRow) bool {
	if row.Metered || row.MeterUsed > 0 {
		return true
	}
	return dustloopHasMeterToken(row.Notation)
}

func dustloopHasMeterToken(notation string) bool {
	up := strings.ToUpper(notation)
	for _, t := range []string{"RC", "ODC", "632146", "2363214", "236236", "214214", "2141236"} {
		if strings.Contains(up, t) {
			return true
		}
	}
	return false
}

func dlTargets(row dustloop.ComboRow) (targets []int, cornerVariants []bool) {
	ctx := strings.ToLower(row.Section + " " + row.Title + " " + row.Position)
	isCorner := dustloop.IsCornerText(ctx)
	if row.Starter == "AA" || strings.Contains(ctx, "anti-air") || strings.Contains(ctx, "antiair") ||
		strings.Contains(ctx, "airborne") || strings.Contains(ctx, "air hit") {
		return []int{2}, []bool{isCorner}
	}
	if strings.Contains(ctx, "crouch") {
		return []int{1}, []bool{isCorner}
	}
	if isCorner {
		return []int{0, 1}, []bool{true, false}
	}
	return []int{0, 1}, []bool{false}
}

type dlCandidate struct {
	combo  *ReproCombo
	seqKey string
	puppet bool
	od     bool
}

// buildReproComboFromSeq re-verifies a skill sequence and materializes
// its exported route (steps, per-step damage, contact interval).
func buildReproComboFromSeq(db *MoveDB, index map[string]*reproMoveInfo, seq []string, target, maxHeat int, counter, corner bool) *ReproCombo {
	var end reproEnd
	dmg, hits, ok := verifyReproducibleCombo(db, index, seq, target, maxHeat, &end, counter, corner)
	if !ok {
		return nil
	}
	steps, ok := buildReproSteps(index, seq)
	if !ok {
		return nil
	}
	heat := 0
	for _, tok := range seq {
		switch tok {
		case "RC":
			heat += 50
		default:
			if info := index[tok]; info != nil {
				heat += info.mv.HeatCost
			}
		}
	}
	if heat > 50 {
		return nil
	}
	simSteps := make([]ComboStep, 0, len(seq))
	for _, tok := range seq {
		if tok == "RC" || tok == "ShortDash" || tok == "Link" || tok == "OD" {
			continue
		}
		simSteps = append(simSteps, ComboStep{Skill: tok})
	}
	var stepDamage []int
	if sim := SimulateCombo(db, simSteps); sim != nil {
		raw := make([]int, len(sim.Steps))
		for i := range sim.Steps {
			raw[i] = sim.Steps[i].StepDamage
		}
		stepDamage = make([]int, 0, len(raw)+2)
		si := 0
		for _, tok := range seq {
			if tok == "RC" || tok == "ShortDash" || tok == "Link" || tok == "OD" {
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
		if sum < dmg {
			scale := 1.0
			for i, tok := range seq {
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
	finisher := index[seq[0]].mv.StateName
	routeMinerva := false
	for _, tok := range seq {
		if ni := index[tok]; ni != nil {
			if ni.mv.IsMinervaCommand {
				routeMinerva = true
			}
			if ni.mv.TotalRawDamage > 0 {
				finisher = ni.mv.StateName
			}
		}
	}
	return &ReproCombo{
		Starter:     index[seq[0]].mv.StateName,
		Target:      target,
		Heat:        heat,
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

func dlPickBest(cands []*dlCandidate, index map[string]*reproMoveInfo) *dlCandidate {
	if len(cands) == 0 {
		return nil
	}
	best := cands[0]
	for _, c := range cands[1:] {
		bestTier := okiTierOf(index[best.combo.Finisher].mv)
		candTier := okiTierOf(index[c.combo.Finisher].mv)
		switch {
		case c.combo.Damage > best.combo.Damage && !preferOKIRoute(best.combo.Damage, bestTier, c.combo.Damage, candTier):
			best = c
		case preferOKIRoute(best.combo.Damage, bestTier, c.combo.Damage, candTier):
			best = c
		case c.combo.Damage == best.combo.Damage && candTier >= bestTier && c.combo.Carry > best.combo.Carry:
			best = c
		}
	}
	return best
}

// dlLadder applies the same acceptance rules as the old search ladder
// over the verified Dustloop candidate pool.
func dlLadder(cands []*dlCandidate, index map[string]*reproMoveInfo) []ReproCombo {
	groups := map[string][]*dlCandidate{}
	var groupKeys []string
	for _, c := range cands {
		k := c.combo.Starter + "|" + itoa(c.combo.Target)
		if _, seen := groups[k]; !seen {
			groupKeys = append(groupKeys, k)
		}
		groups[k] = append(groups[k], c)
	}
	sort.Strings(groupKeys)
	var results []ReproCombo
	for _, gk := range groupKeys {
		pool := groups[gk]
		pick := func(f func(*dlCandidate) bool) *dlCandidate {
			var sub []*dlCandidate
			for _, c := range pool {
				if f(c) {
					sub = append(sub, c)
				}
			}
			return dlPickBest(sub, index)
		}
		emit := func(c *dlCandidate) {
			if c != nil {
				results = append(results, *c.combo)
			}
		}
		freeMain := pick(func(c *dlCandidate) bool {
			return c.combo.Heat == 0 && !c.combo.Counter && !c.combo.Corner && !c.puppet
		})
		bestFree, carlFree := 0, 0
		if freeMain != nil {
			emit(freeMain)
			bestFree = freeMain.combo.Damage
			carlFree = freeMain.combo.Damage
		}
		if freePup := pick(func(c *dlCandidate) bool {
			return c.combo.Heat == 0 && !c.combo.Counter && !c.combo.Corner && c.puppet
		}); freePup != nil && freePup.combo.Damage > bestFree {
			emit(freePup)
			bestFree = freePup.combo.Damage
		}
		r25 := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && c.combo.Heat <= 25 && !c.combo.Counter && !c.combo.Corner && !c.puppet
		})
		if r25 != nil && (carlFree == 0 || r25.combo.Damage >= carlFree+180) {
			emit(r25)
		} else {
			r25 = nil
		}
		accept50 := func(c *dlCandidate, freeDmg int) bool {
			return c != nil && c.combo.Heat > 0 &&
				(r25 == nil || (c.combo.Heat > r25.combo.Heat && c.combo.Damage > r25.combo.Damage)) &&
				(freeDmg == 0 || c.combo.Damage > freeDmg)
		}
		best50 := 0
		r50 := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && !c.combo.Counter && !c.combo.Corner && !c.puppet && !c.od
		})
		if accept50(r50, carlFree) {
			emit(r50)
			best50 = r50.combo.Damage
		}
		if r50p := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && !c.combo.Counter && !c.combo.Corner && c.puppet && !c.od
		}); accept50(r50p, bestFree) && (r50 == nil || r50p.combo.Damage > r50.combo.Damage) {
			emit(r50p)
			best50 = max(best50, r50p.combo.Damage)
		}
		if r50od := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && !c.combo.Counter && !c.combo.Corner && !c.puppet && c.od
		}); accept50(r50od, bestFree) && (r50 == nil || r50od.combo.Damage > r50.combo.Damage) {
			emit(r50od)
			best50 = max(best50, r50od.combo.Damage)
		}
		if r50odp := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && !c.combo.Counter && !c.combo.Corner && c.puppet && c.od
		}); accept50(r50odp, bestFree) && r50odp.combo.Damage > best50 {
			emit(r50odp)
			best50 = r50odp.combo.Damage
		}
		if chFree := pick(func(c *dlCandidate) bool {
			return c.combo.Heat == 0 && c.combo.Counter && !c.combo.Corner
		}); chFree != nil && chFree.combo.Damage > bestFree {
			emit(chFree)
		}
		if ch25 := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && c.combo.Heat <= 25 && c.combo.Counter && !c.combo.Corner
		}); ch25 != nil && ch25.combo.Damage > bestFree &&
			(r25 == nil || (ch25.combo.Heat >= r25.combo.Heat && ch25.combo.Damage > r25.combo.Damage)) {
			emit(ch25)
		}
		if ch50 := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && c.combo.Counter && !c.combo.Corner && !c.puppet && !c.od
		}); ch50 != nil && ch50.combo.Damage > best50 && ch50.combo.Damage > bestFree {
			emit(ch50)
			best50 = ch50.combo.Damage
		}
		if ch50p := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && c.combo.Counter && !c.combo.Corner && c.puppet && !c.od
		}); ch50p != nil && ch50p.combo.Damage > best50 && ch50p.combo.Damage > bestFree {
			emit(ch50p)
			best50 = ch50p.combo.Damage
		}
		if ch50od := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && c.combo.Counter && !c.combo.Corner && !c.puppet && c.od
		}); ch50od != nil && ch50od.combo.Damage > best50 && ch50od.combo.Damage > bestFree {
			emit(ch50od)
			best50 = ch50od.combo.Damage
		}
		wallFree, wall25, wall50 := 0, 0, 0
		for i := range results {
			r := &results[i]
			if r.Starter != pool[0].combo.Starter || r.Target != pool[0].combo.Target || r.Counter || r.MinWallRoom > 0 {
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
		if coFree := pick(func(c *dlCandidate) bool {
			return c.combo.Heat == 0 && !c.combo.Counter && c.combo.Corner
		}); coFree != nil && coFree.combo.Damage > wallFree {
			emit(coFree)
			wallFree = coFree.combo.Damage
		}
		if co25 := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && c.combo.Heat <= 25 && !c.combo.Counter && c.combo.Corner
		}); co25 != nil && co25.combo.Damage > max(wallFree, wall25) {
			emit(co25)
			wall25 = co25.combo.Damage
		}
		wall50 = max(wallFree, wall25, wall50)
		if co50 := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && !c.combo.Counter && c.combo.Corner && !c.puppet && !c.od
		}); co50 != nil && co50.combo.Damage > wall50 {
			emit(co50)
			wall50 = co50.combo.Damage
		}
		if co50p := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && !c.combo.Counter && c.combo.Corner && c.puppet && !c.od
		}); co50p != nil && co50p.combo.Damage > wall50 {
			emit(co50p)
			wall50 = co50p.combo.Damage
		}
		if co50od := pick(func(c *dlCandidate) bool {
			return c.combo.Heat > 0 && !c.combo.Counter && c.combo.Corner && !c.puppet && c.od
		}); co50od != nil && co50od.combo.Damage > wall50 {
			emit(co50od)
		}
	}
	return results
}

// GenerateReproducibleCombos returns the shipped route set: per
// starter/target/heat-tier/flag class, the higher-damage verified route
// wins (Dustloop routes win ties), so wiki-documented combos replace
// beam-search routes wherever they actually out-damage them; beam
// routes remain only where no verified Dustloop route beats them (the
// wiki notation uses mechanics the verifier cannot model yet, such as
// projectile specials, or the documented route is a truncated prefix).
func GenerateReproducibleCombos(db *MoveDB, cm *mapper.CharacterMap, dl *dustloop.CharacterData) []ReproCombo {
	if db == nil {
		return nil
	}
	index := buildReproMoveIndex(db, cm, dl)
	dlRoutes := generateDustloopCombos(db, index, dl)
	beamRoutes := generateBeamCombos(db, cm, dl)
	return mergeDustloopFirst(dlRoutes, beamRoutes)
}

func dlStepIsPuppet(state string) bool {
	return strings.HasPrefix(state, "NirvanaAtk") || strings.HasPrefix(state, "IGAct_") || strings.HasPrefix(state, "AN_")
}

func dlSlotKey(r *ReproCombo) string {
	bucket := 2
	if r.Heat == 0 {
		bucket = 0
	} else if r.Heat <= 25 {
		bucket = 1
	}
	puppet, od := false, false
	for _, s := range r.Steps {
		if dlStepIsPuppet(s.State) {
			puppet = true
		}
		if s.Motion == "OD" {
			od = true
		}
	}
	return r.Starter + "|" + itoa(r.Target) + "|" + itoa(bucket) + "|" + itoa(boolToInt(r.Counter)) + "|" +
		itoa(boolToInt(r.Corner)) + "|" + itoa(boolToInt(puppet)) + "|" + itoa(boolToInt(od))
}

func mergeDustloopFirst(dlRoutes, beamRoutes []ReproCombo) []ReproCombo {
	best := map[string]*ReproCombo{}
	var order []string
	consider := func(r *ReproCombo, preferOnTie bool) {
		k := dlSlotKey(r)
		if _, ok := best[k]; !ok {
			best[k] = r
			order = append(order, k)
			return
		}
		if r.Damage > best[k].Damage || (preferOnTie && r.Damage == best[k].Damage) {
			best[k] = r
		}
	}
	for i := range dlRoutes {
		consider(&dlRoutes[i], true)
	}
	for i := range beamRoutes {
		consider(&beamRoutes[i], false)
	}
	sort.Strings(order)
	out := make([]ReproCombo, 0, len(order))
	for _, k := range order {
		out = append(out, *best[k])
	}
	return out
}

// generateDustloopCombos builds Dustloop-derived routes, each re-proven
// by the strict verifier.
func generateDustloopCombos(db *MoveDB, index map[string]*reproMoveInfo, dl *dustloop.CharacterData) []ReproCombo {
	rows := dlRowSource(dl)
	seen := map[string]bool{}
	var cands []*dlCandidate
	for _, row := range rows {
		metered := dlRowMetered(row)
		mp := newDlMapper(db, index, metered)
		parsed, ok := mp.mapNotation(row.Notation)
		if !ok {
			continue
		}
		variants := [][]string{parsed.seq}
		hasOpt := false
		for _, o := range parsed.optional {
			if o {
				hasOpt = true
				break
			}
		}
		if hasOpt {
			var without []string
			for i, tok := range parsed.seq {
				if !parsed.optional[i] {
					without = append(without, tok)
				}
			}
			if len(without) >= 2 {
				variants = append(variants, without)
			}
		}
		targets, cornerVars := dlTargets(row)
		for _, seq := range variants {
			seqKey := strings.Join(seq, ">")
			for _, target := range targets {
				for _, corner := range cornerVars {
					combo := buildReproComboFromSeq(db, index, seq, target, 100, row.CounterHit, corner)
					if combo == nil {
						continue
					}
					ckey := seqKey + "|" + itoa(target) + "|" + itoa(boolToInt(combo.Counter)) + "|" + itoa(boolToInt(combo.Corner))
					if seen[ckey] {
						continue
					}
					seen[ckey] = true
					puppet, od := false, false
					for _, tok := range seq {
						if tok == "OD" {
							od = true
						}
						if info := index[tok]; info != nil && info.puppet {
							puppet = true
						}
					}
					cands = append(cands, &dlCandidate{combo: combo, seqKey: seqKey, puppet: puppet, od: od})
				}
			}
		}
	}
	return dlLadder(cands, index)
}
