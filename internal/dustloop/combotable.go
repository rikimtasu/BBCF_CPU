package dustloop

import (
	"fmt"
	"regexp"
	"sort"
	"strconv"
	"strings"
)

// ComboRow is one structured combo parsed from a Dustloop Combos page,
// either a wikitable row (Combo + Damage columns) or a combo template.
type ComboRow struct {
	Section    string  `json:"section,omitempty"`
	Title      string  `json:"title,omitempty"`
	Notation   string  `json:"notation"`
	Starter    string  `json:"starter,omitempty"`
	Position   string  `json:"position,omitempty"`
	Damage     int     `json:"damage"`
	MeterUsed  float64 `json:"meter_used"` // -1 when the page gives no value
	Metered    bool    `json:"metered"`
	CounterHit bool    `json:"counter_hit"`
	Requires   string  `json:"requires,omitempty"` // e.g. "Magnetism,SB"
	Source     string  `json:"source"`
}

var (
	reComment  = regexp.MustCompile(`(?s)<!--.*?-->`)
	reWrap     = regexp.MustCompile(`\{\{(?i:clr|color|keyword|highlight)\|[^|{}]*\|([^{}]*)\}\}`)
	reMMC      = regexp.MustCompile(`\{\{MMC\|[^{}]*?label=([^{}|]*)[^{}]*\}\}`)
	reTpl      = regexp.MustCompile(`\{\{[^{}]*\}\}`)
	reWLink    = regexp.MustCompile(`\[\[(?:[^|\]]*\|)?([^\]]*)\]\]`)
	reXLink    = regexp.MustCompile(`\[https?://\S+\s*([^\]]*)\]`)
	reTag      = regexp.MustCompile(`<[^>]+>`)
	reSpace    = regexp.MustCompile(`\s+`)
	reHeading  = regexp.MustCompile(`(?m)^(=+)\s*(.*?)\s*=+\s*$`)
	reInt      = regexp.MustCompile(`\d+`)
	reNum      = regexp.MustCompile(`\d+(?:\.\d+)?`)
	reStarter  = regexp.MustCompile(`(?i)(?:^|[^0-9a-z.\[])(j\.\[?\d*\[?[A-D]|\d+[A-D])`)
	reMeterTok = regexp.MustCompile(`(?i)(^|[^0-9a-z])(632146|2363214|RC|ODc?|CT|Mugen)([^a-z]|$)`)
	reCHTok    = regexp.MustCompile(`(^|[^A-Za-z])(CH|FCH?)([^A-Za-z]|$)`)
	reCHWord   = regexp.MustCompile(`(?i)counter|fatal`)
	reMeterSec = regexp.MustCompile(`(?i)overdrive|metered|mugen|\bOD\b|super`)
	reFreeSec  = regexp.MustCompile(`(?i)meterless|0 magatama|no meter`)
)

var (
	reSuper     = regexp.MustCompile(`632146|2363214|236236|214214`)
	reAntiAir   = regexp.MustCompile(`(?i)anti-?air`)
	reqSections = []struct {
		re       *regexp.Regexp
		tag, not string
	}{
		{regexp.MustCompile(`(?i)weak ?points?`), "Weakpoint", "without"},
		{regexp.MustCompile(`(?i)\bitems?\b|magical bomb`), "Item", ""},
		{regexp.MustCompile(`(?i)character[- ]specific`), "CharSpecific", ""},
		{regexp.MustCompile(`(?i)\bseals?\b`), "Seal", "0 seal"},
	}
)

// Clean strips Dustloop wiki markup (colour/keyword wrappers, MMC labels,
// links, tags) and returns the plain visible text.
func Clean(s string) string {
	for {
		n := reWrap.ReplaceAllString(s, "$1")
		n = reMMC.ReplaceAllString(n, "$1")
		if n == s {
			break
		}
		s = n
	}
	s = reTpl.ReplaceAllString(s, " ")
	s = reWLink.ReplaceAllString(s, "$1")
	s = reXLink.ReplaceAllString(s, "$1")
	s = strings.ReplaceAll(s, "'''", "")
	s = strings.ReplaceAll(s, "''", "")
	s = reTag.ReplaceAllString(s, " ")
	return strings.TrimSpace(reSpace.ReplaceAllString(s, " "))
}

type heading struct {
	pos, level int
	text       string
}

func headingsOf(wt string) []heading {
	var hs []heading
	for _, m := range reHeading.FindAllStringSubmatchIndex(wt, -1) {
		hs = append(hs, heading{m[0], m[3] - m[2], Clean(wt[m[4]:m[5]])})
	}
	return hs
}

func sectionAt(hs []heading, pos int) []string {
	var stack []heading
	for _, h := range hs {
		if h.pos > pos {
			break
		}
		for len(stack) > 0 && stack[len(stack)-1].level >= h.level {
			stack = stack[:len(stack)-1]
		}
		stack = append(stack, h)
	}
	out := make([]string, 0, len(stack))
	for _, h := range stack {
		if h.text != "" {
			out = append(out, h.text)
		}
	}
	return out
}

// splitTopSep splits s on sep, ignoring separators inside {{...}} or [[...]].
func splitTopSep(s, sep string) []string {
	var parts []string
	depth, start := 0, 0
	for i := 0; i < len(s); i++ {
		switch {
		case strings.HasPrefix(s[i:], "{{"), strings.HasPrefix(s[i:], "[["):
			depth++
			i++
		case strings.HasPrefix(s[i:], "}}"), strings.HasPrefix(s[i:], "]]"):
			if depth > 0 {
				depth--
			}
			i++
		case depth == 0 && strings.HasPrefix(s[i:], sep):
			parts = append(parts, s[start:i])
			start = i + len(sep)
			i += len(sep) - 1
		}
	}
	return append(parts, s[start:])
}

// cellContent drops a MediaWiki cell attribute prefix ("attrs | content").
func cellContent(c string) string {
	if p := splitTopSep(c, "|"); len(p) == 2 {
		return p[1]
	}
	return c
}

func firstInt(s string) int {
	n, _ := strconv.Atoi(reInt.FindString(s))
	return n
}

// heatSpent returns the heat a "Heat" / "Heat Gain / Loss" value spends:
// negative values ("-50%", "−25") are costs, positive ones are gains.
func heatSpent(v string) float64 {
	v = strings.TrimSpace(strings.ReplaceAll(v, "−", "-"))
	if !strings.HasPrefix(v, "-") {
		return 0
	}
	if f := firstNum(v); f > 0 {
		return f
	}
	return 0
}

func firstNum(s string) float64 {
	m := reNum.FindString(s)
	if m == "" {
		return -1
	}
	f, _ := strconv.ParseFloat(m, 64)
	return f
}

// FetchComboTable fetches only the character's Combos page and parses it,
// leaving every other cached field (frame data, starter guide) untouched.
func FetchComboTable(code string) ([]ComboRow, error) {
	wikiName, ok := CharWikiPage[code]
	if !ok {
		return nil, fmt.Errorf("unknown BBCF character code %q", code)
	}
	title := "BBCF/" + strings.ReplaceAll(wikiName, " ", "_") + "/Combos"
	pages, err := fetchWikitextsBatch([]string{title})
	if err != nil {
		return nil, err
	}
	wt := pages[title]
	if wt == "" {
		return nil, fmt.Errorf("%s: empty or missing Combos page", title)
	}
	return ParseComboTable(wt), nil
}

// IsCornerText reports whether free text places a combo in the corner,
// honoring negations such as "Not in the corner".
func IsCornerText(s string) bool {
	l := strings.ToLower(s)
	if !strings.Contains(l, "corner") {
		return false
	}
	for _, neg := range []string{"not in the corner", "not corner", "not cornered", "no corner", "non-corner", "noncorner"} {
		if strings.Contains(l, neg) {
			return false
		}
	}
	return true
}

// FairGroup reports the starter group ("A" for 5A/2A, "B" for 5B/2B) of a
// meterless, non-counter-hit, non-corner row with no resource gate. Only
// these rows are compared against generated meterless routes.
func FairGroup(r ComboRow) (string, bool) {
	if r.Metered || r.CounterHit || r.Requires != "" || r.MeterUsed > 0 {
		return "", false
	}
	if IsCornerText(r.Position + " " + r.Section + " " + r.Title) {
		return "", false
	}
	switch r.Starter {
	case "5A", "2A":
		return "A", true
	case "5B", "2B":
		return "B", true
	}
	return "", false
}

// BestFair returns the highest-damage fair row per starter group.
func BestFair(rows []ComboRow) map[string]ComboRow {
	best := map[string]ComboRow{}
	for _, r := range rows {
		if g, ok := FairGroup(r); ok && r.Damage > best[g].Damage {
			best[g] = r
		}
	}
	return best
}

// RoutesFromTable splits parsed combo notations into step lists (the legacy
// combo_routes shape), keeping at most max routes with two or more steps.
func RoutesFromTable(rows []ComboRow, max int) [][]string {
	var out [][]string
	for _, r := range rows {
		if len(out) >= max {
			break
		}
		var steps []string
		for _, s := range strings.Split(r.Notation, ">") {
			if s = strings.TrimSpace(s); s != "" {
				steps = append(steps, s)
			}
		}
		if len(steps) >= 2 {
			out = append(out, steps)
		}
	}
	return out
}

// ParseComboTable extracts structured combos from a Combos page's wikitext.
func ParseComboTable(wikitext string) []ComboRow {
	wt := reComment.ReplaceAllString(wikitext, "")
	hs := headingsOf(wt)
	rows := parseWikitables(wt, hs)
	return append(rows, parseTemplates(wt, hs)...)
}

func parseWikitables(wt string, hs []heading) []ComboRow {
	var rows []ComboRow
	var hdr, cells []string
	inTable, rowPos, pos := false, 0, 0
	flush := func() {
		if len(cells) > 0 && len(hdr) > 0 {
			if r, ok := rowFromCells(hdr, cells); ok {
				sec := sectionAt(hs, rowPos)
				r.Section = strings.Join(sec, " / ")
				finish(&r, sec)
				rows = append(rows, r)
			}
		}
		cells = nil
	}
	for _, line := range strings.Split(wt, "\n") {
		lp := pos
		pos += len(line) + 1
		t := strings.TrimSpace(line)
		switch {
		case strings.Contains(t, "{|"):
			// Tables can open mid-line inside <tabber> blocks
			// ("|-| Anywhere = {| class=..."), not only at line start.
			inTable, hdr, cells = true, nil, nil
		case !inTable:
		case strings.HasPrefix(t, "|}"):
			flush()
			inTable = false
		case strings.HasPrefix(t, "|-"):
			flush()
		case strings.HasPrefix(t, "|+"):
		case strings.HasPrefix(t, "!"):
			hdr = nil
			for _, c := range splitTopSep(t[1:], "!!") {
				hdr = append(hdr, Clean(cellContent(c)))
			}
		case strings.HasPrefix(t, "|"):
			if len(cells) == 0 {
				rowPos = lp
			}
			for _, c := range splitTopSep(t[1:], "||") {
				cells = append(cells, cellContent(c))
			}
		default:
			if n := len(cells); n > 0 {
				cells[n-1] += " " + t
			}
		}
	}
	return rows
}

func rowFromCells(hdr, cells []string) (ComboRow, bool) {
	r := ComboRow{MeterUsed: -1, Source: "wikitable"}
	ci, di := -1, -1
	for i, h := range hdr {
		l := strings.ToLower(h)
		switch {
		case di < 0 && strings.Contains(l, "damage") && !strings.Contains(l, "heat"):
			di = i
		case ci < 0 && (l == "combo" || l == "route" || l == "notation"):
			ci = i
		}
	}
	if ci < 0 || di < 0 || ci >= len(cells) || di >= len(cells) {
		return r, false
	}
	r.Notation = Clean(cells[ci])
	r.Damage = firstInt(Clean(cells[di]))
	var req []string
	spent := 0.0
	for i, h := range hdr {
		if i >= len(cells) {
			break
		}
		l, v := strings.ToLower(h), Clean(cells[i])
		switch {
		case strings.HasPrefix(l, "heat"):
			spent = heatSpent(v)
		case strings.HasPrefix(l, "meter used"), strings.HasPrefix(l, "meter required"), l == "meter":
			r.MeterUsed = firstNum(v)
		case strings.HasPrefix(l, "position"):
			r.Position = v
		case strings.HasPrefix(l, "requires"):
			if strings.HasPrefix(strings.ToLower(v), "y") {
				req = append(req, strings.TrimSpace(h[len("requires"):]))
			}
		}
	}
	if r.MeterUsed < 0 && spent > 0 {
		r.MeterUsed = spent
	}
	r.Requires = strings.Join(req, ",")
	return r, r.Notation != "" && r.Damage > 0
}

var comboTemplates = []string{"{{Cmcombo", "{{ComboCardCustom", "{{TheoryBox"}

func matchBraces(s string, start int) int {
	depth := 0
	for i := start; i+1 < len(s); i++ {
		switch s[i : i+2] {
		case "{{":
			depth++
			i++
		case "}}":
			depth--
			i++
			if depth == 0 {
				return i + 1
			}
		}
	}
	return -1
}

func parseTemplates(wt string, hs []heading) []ComboRow {
	var rows []ComboRow
	for _, name := range comboTemplates {
		for off := 0; ; {
			i := strings.Index(wt[off:], name)
			if i < 0 {
				break
			}
			start := off + i
			end := matchBraces(wt, start)
			if end < 0 {
				break
			}
			off = end
			r := ComboRow{MeterUsed: -1, Source: strings.TrimPrefix(name, "{{")}
			var req []string
			rawContent := ""
			for _, p := range splitTopSep(wt[start+2:end-2], "|")[1:] {
				kv := strings.SplitN(p, "=", 2)
				if len(kv) != 2 {
					continue
				}
				k, v := strings.ToLower(strings.TrimSpace(kv[0])), Clean(kv[1])
				switch {
				case k == "notation" || k == "combo" || k == "recipe":
					r.Notation = v
				case k == "damage":
					r.Damage = firstInt(v)
				case k == "position":
					r.Position = v
				case k == "title":
					r.Title = v
				case k == "content":
					rawContent = kv[1]
				case k == "meter" || k == "meter used" || k == "meter cost":
					r.MeterUsed = firstNum(v)
				case strings.HasPrefix(k, "heat") && r.MeterUsed < 0 && heatSpent(v) > 0:
					r.MeterUsed = heatSpent(v)
				case strings.HasPrefix(k, "requires") && strings.HasPrefix(strings.ToLower(v), "y"):
					req = append(req, strings.TrimSpace(strings.TrimPrefix(k, "requires")))
				}
			}
			sort.Strings(req)
			r.Requires = strings.Join(req, ",")
			sec := sectionAt(hs, start)
			r.Section = strings.Join(sec, " / ")
			if strings.Contains(name, "TheoryBox") {
				// TheoryBox pages (e.g. Mu-12) put the full routes in
				// content bullets ("*Label: <notation> - <damage>");
				// the Title is often only a mid-combo fragment.
				bullets := extractContentBullets(rawContent)
				for _, b := range bullets {
					br := r
					br.Notation = b.notation
					if b.damage > 0 {
						br.Damage = b.damage
					}
					finish(&br, sec)
					rows = append(rows, br)
				}
				if r.Notation == "" && len(bullets) == 0 && r.Title != "" {
					fr := r
					fr.Notation = r.Title
					finish(&fr, sec)
					rows = append(rows, fr)
				} else if r.Notation != "" {
					finish(&r, sec)
					rows = append(rows, r)
				}
				continue
			}
			if r.Notation == "" {
				continue
			}
			finish(&r, sec)
			rows = append(rows, r)
		}
	}
	return rows
}

var (
	reBulletDamage      = regexp.MustCompile(`\s+-\s*(\d{3,5})\b.*$`)
	reBulletDamageParen = regexp.MustCompile(`\s*\(\s*(\d{3,5})\s*dmg\s*\)\s*$`)
)

type contentBullet struct {
	notation string
	damage   int
}

// extractContentBullets pulls "*Label: <notation> - <damage>" example
// routes out of a TheoryBox content field (raw wikitext lines).
func extractContentBullets(raw string) []contentBullet {
	var out []contentBullet
	for _, line := range strings.Split(raw, "\n") {
		t := strings.TrimSpace(line)
		if !strings.HasPrefix(t, "*") {
			continue
		}
		t = strings.TrimLeft(t, "*")
		if i := strings.Index(t, ": "); i >= 0 {
			t = t[i+2:]
		}
		for _, part := range strings.Split(t, " or ") {
			cleaned := Clean(part)
			if cleaned == "" {
				continue
			}
			damage := 0
			if m := reBulletDamage.FindStringSubmatch(cleaned); m != nil {
				damage, _ = strconv.Atoi(m[1])
				cleaned = strings.TrimSpace(reBulletDamage.ReplaceAllString(cleaned, ""))
			} else if m := reBulletDamageParen.FindStringSubmatch(cleaned); m != nil {
				damage, _ = strconv.Atoi(m[1])
				cleaned = strings.TrimSpace(reBulletDamageParen.ReplaceAllString(cleaned, ""))
			}
			if cleaned == "" {
				continue
			}
			out = append(out, contentBullet{notation: cleaned, damage: damage})
		}
	}
	return out
}

// finish derives starter, counter-hit and metered flags. The nearest
// section heading decides metered vs meterless; a meter marker in the
// notation or a nonzero meter value always marks the row metered.
func finish(r *ComboRow, sec []string) {
	r.Starter = starterOf(r.Notation)
	ctx := r.Title + " " + r.Notation
	r.CounterHit = reCHTok.MatchString(ctx) || reCHWord.MatchString(ctx)
	for _, s := range sec {
		if reCHWord.MatchString(s) {
			r.CounterHit = true
		}
	}
	for i := len(sec) - 1; i >= 0; i-- {
		if reFreeSec.MatchString(sec[i]) {
			break
		}
		if reMeterSec.MatchString(sec[i]) {
			r.Metered = true
			break
		}
	}
	if r.MeterUsed > 0 || reMeterTok.MatchString(r.Notation) || reSuper.MatchString(r.Notation) {
		r.Metered = true
	}
	for _, s := range sec {
		if reAntiAir.MatchString(s) {
			r.Starter = "AA"
		}
	}
	// Section-level resource gates (weakpoints, items, seals, matchup-only).
	ctx = strings.ToLower(strings.Join(sec, " / ") + " / " + r.Title)
	var reqs []string
	if r.Requires != "" {
		reqs = strings.Split(r.Requires, ",")
	}
	for _, q := range reqSections {
		if q.re.MatchString(ctx) && (q.not == "" || !strings.Contains(ctx, q.not)) {
			reqs = append(reqs, q.tag)
		}
	}
	sort.Strings(reqs)
	var out []string
	for _, q := range reqs {
		if len(out) == 0 || q != out[len(out)-1] {
			out = append(out, q)
		}
	}
	r.Requires = strings.Join(out, ",")
}

func starterOf(n string) string {
	seg := strings.Trim(strings.TrimSpace(strings.SplitN(n, ">", 2)[0]), "() ")
	if l := strings.ToLower(seg); strings.HasPrefix(l, "aa ") || strings.Contains(l, "air hit") || strings.Contains(l, "anti-air") {
		return "AA"
	}
	if sm := reStarter.FindStringSubmatch(seg); sm != nil {
		m := strings.ReplaceAll(sm[1], "[", "")
		return strings.ToLower(m[:len(m)-1]) + strings.ToUpper(m[len(m)-1:])
	}
	if strings.Contains(strings.ToLower(seg), "throw") {
		return "Throw"
	}
	return seg
}
