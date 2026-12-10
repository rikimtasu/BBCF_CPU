// Package dustloop fetches and caches BlazBlue: Centralfiction character frame data
// (via Dustloop's live MediaWiki Cargo API) and Combos/Strategy wikitext.
package dustloop

import (
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"time"
)

// CharWikiPage maps 2-letter BBCF character codes to their Dustloop Wiki page title.
var CharWikiPage = map[string]string{
	"am": "Amane Nishiki",
	"ar": "Arakune",
	"az": "Azrael",
	"bl": "Bullet",
	"bn": "Bang Shishigami",
	"ca": "Carl Clover",
	"ce": "Celica A. Mercury",
	"es": "Es",
	"ha": "Hakumen",
	"hb": "Hibiki Kohaku",
	"hz": "Hazama",
	"iz": "Izayoi",
	"jb": "Jubei",
	"jn": "Jin Kisaragi",
	"kg": "Kagura Mutsuki",
	"kk": "Kokonoe",
	"lc": "Litchi Faye Ling",
	"ma": "Mai Natsume",
	"mi": "Izanami",
	"mk": "Makoto Nanaya",
	"mu": "Mu-12",
	"no": "Noel Vermillion",
	"nt": "Naoto Kurogane",
	"ny": "Nu-13",
	"ph": "Nine the Phantom",
	"pt": "Platinum the Trinity",
	"rc": "Rachel Alucard",
	"rg": "Ragna the Bloodedge",
	"rl": "Relius Clover",
	"rm": "Lambda-11",
	"su": "Susano'o",
	"tb": "Tsubaki Yayoi",
	"tg": "Iron Tager",
	"tk": "Taokaka",
	"tm": "Yuuki Terumi",
	"vh": "Valkenhayn R. Hellsing",
}

// Move holds structured frame data for one move from Dustloop MoveData_BBCF.
type Move struct {
	Chara        string `json:"chara"`
	Input        string `json:"input"`
	Name         string `json:"name"`
	Damage       string `json:"damage"`
	Guard        string `json:"guard"`
	Startup      string `json:"startup"`
	Active       string `json:"active"`
	Recovery     string `json:"recovery"`
	OnBlock      string `json:"onBlock"`
	Invuln       string `json:"invuln"`
	Attribute    string `json:"attribute"`
	Cancel       string `json:"cancel"`
	Proration    string `json:"proration"`
	StartupNum   int    `json:"startup_num"`
	RecoveryNum  int    `json:"recovery_num"`
	OnBlockNum   int    `json:"on_block_num"`
	HasOnBlock   bool   `json:"has_on_block"`
	IsLow        bool   `json:"is_low"`
	IsOverhead   bool   `json:"is_overhead"`
	IsThrow      bool   `json:"is_throw"`
	IsReversal   bool   `json:"is_reversal"`
	IsAntiAir    bool   `json:"is_anti_air"`
	IsAirMove    bool   `json:"is_air_move"`
	IsDistortion bool   `json:"is_distortion"`
	IsAstral     bool   `json:"is_astral"`
}

// CharacterData caches all fetched Dustloop info for a single BBCF character.
// Fetched in order: Starter guide -> Overview -> Cargo Frame Data -> Combos -> Strategy.
type CharacterData struct {
	Code                    string     `json:"code"`
	WikiName                string     `json:"wiki_name"`
	FetchedAt               string     `json:"fetched_at"`
	StarterHasGuide         bool       `json:"starter_has_guide"`
	StarterKeyMoves         []string   `json:"starter_key_moves,omitempty"`
	StarterAntiAirs         []string   `json:"starter_anti_airs,omitempty"`
	StarterPokes            []string   `json:"starter_pokes,omitempty"`
	StarterCombos           [][]string `json:"starter_combos,omitempty"`
	OverviewHealth          int        `json:"overview_health,omitempty"`
	OverviewArchetype       string     `json:"overview_archetype,omitempty"`
	OverviewFastest         []string   `json:"overview_fastest,omitempty"`
	OverviewReversals       []string   `json:"overview_reversals,omitempty"`
	OverviewWhiffsCrouchers []string   `json:"overview_whiffs_crouchers,omitempty"`
	Moves                   []Move     `json:"moves"`
	ComboRoutes             [][]string `json:"combo_routes"`
	Blockstrings            [][]string `json:"blockstrings"`
	ComboTable              []ComboRow `json:"combo_table,omitempty"`
}

var (
	reFirstInt = regexp.MustCompile(`-?\d+`)
	reRouteSep = regexp.MustCompile(`\s*(?:>|&gt;|→|->)\s*`)
)

func httpGet(rawURL string) ([]byte, error) {
	client := &http.Client{Timeout: 30 * time.Second}
	var lastErr error
	for attempt := 0; attempt < 5; attempt++ {
		if attempt > 0 {
			time.Sleep(time.Duration(attempt*attempt) * 1200 * time.Millisecond)
		}
		req, err := http.NewRequest("GET", rawURL, nil)
		if err != nil {
			return nil, err
		}
		req.Header.Set("User-Agent", "BBCF-CPU-AI-Mod/2.0 (unified-go)")
		resp, err := client.Do(req)
		if err != nil {
			lastErr = err
			continue
		}
		body, readErr := io.ReadAll(resp.Body)
		resp.Body.Close()
		if resp.StatusCode == 429 || resp.StatusCode >= 500 {
			lastErr = fmt.Errorf("HTTP %d for %s", resp.StatusCode, rawURL)
			continue
		}
		if resp.StatusCode != 200 {
			return nil, fmt.Errorf("HTTP %d for %s", resp.StatusCode, rawURL)
		}
		return body, readErr
	}
	return nil, lastErr
}

type cargoResponse struct {
	CargoQuery []struct {
		Title map[string]string `json:"title"`
	} `json:"cargoquery"`
}

func fetchMoveData(wikiName string) ([]Move, error) {
	q := url.Values{}
	q.Set("action", "cargoquery")
	q.Set("tables", "MoveData_BBCF")
	q.Set("fields", "chara,input,name,damage,guard,startup,active,recovery,onBlock,invuln,attribute,cancel,p1")
	q.Set("where", fmt.Sprintf(`chara="%s"`, wikiName))
	q.Set("limit", "250")
	q.Set("format", "json")

	body, err := httpGet("https://www.dustloop.com/wiki/api.php?" + q.Encode())
	if err != nil {
		return nil, err
	}
	var cr cargoResponse
	if err := json.Unmarshal(body, &cr); err != nil {
		return nil, err
	}
	moves := make([]Move, 0, len(cr.CargoQuery))
	for _, row := range cr.CargoQuery {
		t := row.Title
		m := Move{
			Chara:     t["chara"],
			Input:     strings.TrimSpace(t["input"]),
			Name:      strings.TrimSpace(t["name"]),
			Damage:    strings.TrimSpace(t["damage"]),
			Guard:     strings.TrimSpace(t["guard"]),
			Startup:   strings.TrimSpace(t["startup"]),
			Active:    strings.TrimSpace(t["active"]),
			Recovery:  strings.TrimSpace(t["recovery"]),
			OnBlock:   strings.TrimSpace(t["onBlock"]),
			Invuln:    strings.TrimSpace(t["invuln"]),
			Attribute: strings.TrimSpace(t["attribute"]),
			Cancel:    strings.TrimSpace(t["cancel"]),
			Proration: strings.TrimSpace(t["p1"]),
		}
		classifyMove(&m)
		moves = append(moves, m)
	}
	return moves, nil
}

func classifyMove(m *Move) {
	if s := reFirstInt.FindString(m.Startup); s != "" {
		if v, err := strconv.Atoi(s); err == nil {
			m.StartupNum = v
		}
	}
	if s := reFirstInt.FindString(m.Recovery); s != "" {
		if v, err := strconv.Atoi(s); err == nil {
			m.RecoveryNum = v
		}
	}
	if s := reFirstInt.FindString(m.OnBlock); s != "" {
		if v, err := strconv.Atoi(s); err == nil {
			m.OnBlockNum = v
			m.HasOnBlock = true
		}
	}

	g := strings.ToLower(m.Guard)
	inv := strings.ToLower(m.Invuln)
	inp := strings.TrimSpace(m.Input)
	lowInp := strings.ToLower(inp)

	m.IsLow = strings.Contains(g, "low") && !strings.Contains(g, "all")
	m.IsOverhead = strings.Contains(g, "high") && !strings.Contains(g, "all") && !strings.Contains(g, "low")
	m.IsThrow = strings.Contains(g, "throw") || strings.Contains(strings.ToLower(m.Attribute), "t") ||
		strings.Contains(lowInp, "b+c") || strings.Contains(lowInp, "bc")
	m.IsAirMove = strings.HasPrefix(lowInp, "j.") || strings.Contains(lowInp, "(j.)") || strings.Contains(lowInp, "air")

	// Invulnerability starting on frame 1 against All / Strike / Body -> Reversal
	if inv != "" && (strings.HasPrefix(inv, "1~") || strings.HasPrefix(inv, "1-") || strings.Contains(inv, "1~")) {
		if strings.Contains(inv, "all") || strings.Contains(inv, "strike") || strings.Contains(inv, "body") {
			m.IsReversal = true
		}
		if strings.Contains(inv, "head") {
			m.IsAntiAir = true
		}
	}
	// True anti-air properties only: head-invulnerability ("Head" or Cargo shorthand "H", e.g. "9~19 H")
	// or ground-only (air-unblockable) moves. Never blindly tag 6A (e.g. Jin's 6A is a grounded overhead).
	hasHeadInvuln := strings.Contains(inv, "head") ||
		strings.HasSuffix(inv, " h") ||
		strings.Contains(inv, " h ") ||
		strings.Contains(inv, " h,") ||
		strings.Contains(inv, " h<")
	if hasHeadInvuln || strings.Contains(g, "ground") {
		m.IsAntiAir = true
	}

	// Super / Astral heuristics
	if strings.Contains(m.Startup, "Flash") || strings.Contains(inp, "632146") ||
		strings.Contains(inp, "236236") || strings.Contains(inp, "214214") ||
		strings.Contains(inp, "2141236") || strings.Contains(inp, "2363214") {
		if strings.Contains(strings.ToLower(m.Damage), "instant") || strings.Contains(inp, "2141236") || strings.Contains(inp, "2363214") {
			m.IsAstral = true
		} else {
			m.IsDistortion = true
		}
	}
}

type wikiQueryResp struct {
	Query struct {
		Pages map[string]struct {
			Title     string `json:"title"`
			Missing   string `json:"missing"`
			Revisions []struct {
				Slots struct {
					Main struct {
						Content string `json:"*"`
					} `json:"main"`
				} `json:"slots"`
			} `json:"revisions"`
		} `json:"pages"`
	} `json:"query"`
}

// fetchWikitextsBatch fetches up to 4 Dustloop wiki pages in ONE MediaWiki API HTTP call.
func fetchWikitextsBatch(titles []string) (map[string]string, error) {
	q := url.Values{}
	q.Set("action", "query")
	q.Set("prop", "revisions")
	q.Set("rvprop", "content")
	q.Set("rvslots", "main")
	q.Set("titles", strings.Join(titles, "|"))
	q.Set("format", "json")

	body, err := httpGet("https://www.dustloop.com/wiki/api.php?" + q.Encode())
	if err != nil {
		return nil, err
	}
	var resp wikiQueryResp
	if err := json.Unmarshal(body, &resp); err != nil {
		return nil, err
	}
	out := make(map[string]string, len(titles))
	for _, p := range resp.Query.Pages {
		if len(p.Revisions) > 0 {
			normTitle := strings.ReplaceAll(p.Title, " ", "_")
			out[normTitle] = p.Revisions[0].Slots.Main.Content
		}
	}
	return out, nil
}

var (
	reWikiLink     = regexp.MustCompile(`\[\[[^\]]+\]\]`)
	reTemplate     = regexp.MustCompile(`\{\{[^}]+\}\}`)
	reHTMLTag      = regexp.MustCompile(`<[^>]+>`)
	reComboLine    = regexp.MustCompile(`(?:combo\s*=\s*|^\s*[*#]+\s*|^\|\s*)([^|\n\r]+>[^|\n\r]+)`)
	reCleanTok     = regexp.MustCompile(`^[^A-Za-z0-9()]+|[^A-Za-z0-9()]+$`)
	reMMCInput     = regexp.MustCompile(`\{\{MMC\|[^}]*input\s*=\s*([^|}\n]+)`)
	reClrMove      = regexp.MustCompile(`\{\{clr\|[ABCD]\|([^|}\n]+)\}\}`)
	reHeadingMove  = regexp.MustCompile(`^\s*={2,4}\s*([^=\n]+?)\s*={2,4}\s*$`)
	reMoveToken    = regexp.MustCompile(`\b(?:j\.)?(?:[1-9]{1,6}[ABCD]|\[[24]\][68][ABCD]|[1-9][ABCD]~[ABCD]|[1-9][ABCD])\b`)
	reFieldFastest = regexp.MustCompile(`(?i)\|\s*fastestAttack\s*=\s*([^\n]+)`)
	reFieldRev     = regexp.MustCompile(`(?i)\|\s*reversals\s*=\s*([^\n]+)`)
	reFieldHealth  = regexp.MustCompile(`(?i)\|\s*health\s*=\s*([0-9,]+)`)
)

func dedupStrings(in []string) []string {
	seen := make(map[string]bool, len(in))
	out := make([]string, 0, len(in))
	for _, s := range in {
		s = strings.TrimSpace(s)
		if s == "" || seen[s] {
			continue
		}
		seen[s] = true
		out = append(out, s)
	}
	return out
}

func parseStarterGuide(wt string) (keyMoves, antiAirs, pokes []string, combos [][]string) {
	if wt == "" {
		return nil, nil, nil, nil
	}
	inKeySection := false
	for _, line := range strings.Split(wt, "\n") {
		low := strings.ToLower(line)
		if hm := reHeadingMove.FindStringSubmatch(line); len(hm) > 1 {
			hlow := strings.ToLower(hm[1])
			inKeySection = strings.Contains(hlow, "key") || strings.Contains(hlow, "normal") ||
				strings.Contains(hlow, "poke") || strings.Contains(hlow, "neutral") ||
				strings.Contains(hlow, "button") || strings.Contains(hlow, "move")
		}

		var found []string
		for _, m := range reMMCInput.FindAllStringSubmatch(line, -1) {
			found = append(found, strings.TrimSpace(m[1]))
		}
		if len(found) == 0 && inKeySection {
			for _, m := range reClrMove.FindAllStringSubmatch(line, -1) {
				found = append(found, strings.TrimSpace(m[1]))
			}
		}
		if len(found) == 0 && inKeySection && strings.HasPrefix(strings.TrimSpace(line), "*") {
			toks := reMoveToken.FindAllString(line, 2)
			found = append(found, toks...)
		}

		for _, mv := range found {
			if mv == "" || len(mv) > 20 {
				continue
			}
			keyMoves = append(keyMoves, mv)
			if strings.Contains(low, "anti-air") || strings.Contains(low, "anti air") || strings.Contains(low, "antiair") {
				antiAirs = append(antiAirs, mv)
			}
			if strings.Contains(low, "poke") || strings.Contains(low, "neutral") ||
				strings.Contains(low, "pressure") || strings.Contains(low, "meaty") ||
				strings.Contains(low, "stagger") || strings.Contains(low, "footsie") {
				pokes = append(pokes, mv)
			}
		}
	}
	combos = extractRoutesFromWikitext(wt, 40)
	return dedupStrings(keyMoves), dedupStrings(antiAirs), dedupStrings(pokes), combos
}

func parseOverviewGuide(wt string) (health int, archetype string, fastest, reversals, whiffsCrouchers []string) {
	if wt == "" {
		return 0, "all-rounder", nil, nil, nil
	}
	if m := reFieldHealth.FindStringSubmatch(wt); len(m) > 1 {
		clean := strings.ReplaceAll(m[1], ",", "")
		health, _ = strconv.Atoi(clean)
	}
	if m := reFieldFastest.FindStringSubmatch(wt); len(m) > 1 {
		fastest = dedupStrings(reMoveToken.FindAllString(m[1], -1))
		if strings.Contains(strings.ToLower(m[1]), "whiff") && strings.Contains(strings.ToLower(m[1]), "crouch") {
			if len(fastest) > 0 {
				whiffsCrouchers = append(whiffsCrouchers, fastest[0])
			}
		}
	}
	if m := reFieldRev.FindStringSubmatch(wt); len(m) > 1 {
		reversals = dedupStrings(reMoveToken.FindAllString(m[1], -1))
	}

	// Scan Overview prose for archetype & croucher-whiff warnings
	low := strings.ToLower(wt)
	intro := low
	if len(intro) > 4000 {
		intro = intro[:4000]
	}
	switch {
	case strings.Contains(intro, "grappler"):
		archetype = "grappler"
	case strings.Contains(intro, "puppet"):
		archetype = "puppet"
	case strings.Contains(intro, "zoner") || strings.Contains(intro, "zoning") || strings.Contains(intro, "keepaway"):
		archetype = "zoner"
	case strings.Contains(intro, "setplay") || strings.Contains(intro, "okizeme-focused") || strings.Contains(intro, "trap"):
		archetype = "setplay"
	case strings.Contains(intro, "rushdown") || strings.Contains(intro, "mixup") || strings.Contains(intro, "high speed"):
		archetype = "rushdown"
	case strings.Contains(intro, "shoto") || strings.Contains(intro, "all-rounder") || strings.Contains(intro, "all-arounder"):
		archetype = "all-rounder"
	default:
		archetype = "all-rounder"
	}

	for _, line := range strings.Split(wt, "\n") {
		ll := strings.ToLower(line)
		if strings.Contains(ll, "whiff") && strings.Contains(ll, "crouch") {
			for _, tok := range reMoveToken.FindAllString(line, -1) {
				if tok == "5A" || tok == "5B" || tok == "5C" || tok == "6A" {
					whiffsCrouchers = append(whiffsCrouchers, tok)
				}
			}
		}
	}
	return health, archetype, dedupStrings(fastest), dedupStrings(reversals), dedupStrings(whiffsCrouchers)
}

func extractRoutesFromWikitext(wt string, maxRoutes int) [][]string {
	if wt == "" {
		return nil
	}
	seen := make(map[string]bool)
	var routes [][]string
	for _, line := range strings.Split(wt, "\n") {
		if !strings.Contains(line, ">") && !strings.Contains(line, "→") {
			continue
		}
		m := reComboLine.FindStringSubmatch(line)
		raw := line
		if len(m) > 1 {
			raw = m[1]
		}
		raw = reTemplate.ReplaceAllString(raw, " ")
		raw = reWikiLink.ReplaceAllString(raw, " ")
		raw = reHTMLTag.ReplaceAllString(raw, " ")
		raw = strings.ReplaceAll(raw, "'''", "")
		raw = strings.ReplaceAll(raw, "''", "")
		parts := reRouteSep.Split(raw, -1)
		if len(parts) < 2 {
			continue
		}
		var tokens []string
		for _, p := range parts {
			tok := strings.TrimSpace(p)
			// Strip parenthetical hit counts like "(2)" or notes after spaces if long
			if idx := strings.Index(tok, "("); idx > 0 && !strings.HasPrefix(tok, "(") {
				tok = strings.TrimSpace(tok[:idx])
			}
			if fields := strings.Fields(tok); len(fields) > 0 && len(fields) <= 2 {
				tok = strings.Join(fields, " ")
			} else if len(fields) > 2 {
				tok = fields[0]
			}
			tok = reCleanTok.ReplaceAllString(tok, "")
			if tok == "" || len(tok) > 18 {
				continue
			}
			tokens = append(tokens, tok)
		}
		if len(tokens) < 2 {
			continue
		}
		sig := strings.Join(tokens, ">")
		if seen[sig] {
			continue
		}
		seen[sig] = true
		routes = append(routes, tokens)
		if len(routes) >= maxRoutes {
			break
		}
	}
	return routes
}

// FetchCharacter downloads Dustloop Starter guide first, then Overview, then MoveData_BBCF,
// Combos, and Strategy for a 2-letter code.
func FetchCharacter(code string) (*CharacterData, error) {
	wikiName, ok := CharWikiPage[code]
	if !ok {
		return nil, fmt.Errorf("unknown BBCF character code %q", code)
	}
	wikiSlug := strings.ReplaceAll(wikiName, " ", "_")
	starterTitle := "BBCF/" + wikiSlug + "/Starter"
	overviewTitle := "BBCF/" + wikiSlug
	combosTitle := "BBCF/" + wikiSlug + "/Combos"
	stratTitle := "BBCF/" + wikiSlug + "/Strategy"

	// Fetch Starter + Overview + Combos + Strategy in ONE batched MediaWiki API call
	pages, _ := fetchWikitextsBatch([]string{starterTitle, overviewTitle, combosTitle, stratTitle})
	starterWT := pages[starterTitle]
	overviewWT := pages[overviewTitle]
	combosWT := pages[combosTitle]
	stratWT := pages[stratTitle]

	// 1. Starter Guide FIRST (curated Key Moves, Starter BnBs, Anti-Airs, Neutral Pokes)
	starterKeyMoves, starterAA, starterPokes, starterCombos := parseStarterGuide(starterWT)

	// 2. Character Overview SECOND (Health, Archetype, Fastest, Reversals, Croucher-Whiff notes)
	health, archetype, fastest, reversals, whiffsCrouchers := parseOverviewGuide(overviewWT)

	// 3. Cargo Frame Data (MoveData_BBCF)
	moves, err := fetchMoveData(wikiName)
	if err != nil {
		return nil, fmt.Errorf("MoveData_BBCF(%s): %w", wikiName, err)
	}

	// Prepend Starter combos (highest reliability) ahead of general Combos page routes
	comboTable := ParseComboTable(combosWT)
	routes := RoutesFromTable(comboTable, 60)
	if len(routes) == 0 {
		routes = extractRoutesFromWikitext(combosWT, 60)
	}
	allCombos := append(starterCombos, routes...)

	return &CharacterData{
		Code:                    code,
		WikiName:                wikiName,
		FetchedAt:               time.Now().UTC().Format(time.RFC3339),
		StarterHasGuide:         starterWT != "",
		StarterKeyMoves:         starterKeyMoves,
		StarterAntiAirs:         starterAA,
		StarterPokes:            starterPokes,
		StarterCombos:           starterCombos,
		OverviewHealth:          health,
		OverviewArchetype:       archetype,
		OverviewFastest:         fastest,
		OverviewReversals:       reversals,
		OverviewWhiffsCrouchers: whiffsCrouchers,
		Moves:                   moves,
		ComboRoutes:             allCombos,
		Blockstrings:            extractRoutesFromWikitext(stratWT, 30),
		ComboTable:              comboTable,
	}, nil
}

// SaveCache writes CharacterData as pretty JSON.
func SaveCache(data *CharacterData, outPath string) error {
	if err := os.MkdirAll(filepath.Dir(outPath), 0o755); err != nil {
		return err
	}
	b, err := json.MarshalIndent(data, "", "  ")
	if err != nil {
		return err
	}
	return os.WriteFile(outPath, b, 0o644)
}

// LoadCache reads cached CharacterData from disk.
func LoadCache(path string) (*CharacterData, error) {
	b, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var d CharacterData
	if err := json.Unmarshal(b, &d); err != nil {
		return nil, err
	}
	return &d, nil
}
