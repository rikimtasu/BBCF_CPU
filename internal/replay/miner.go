package replay

import (
	"encoding/json"
	"math"
	"os"
	"path/filepath"
	"sort"
	"strings"
)

// ScoredOption represents one cherry-picked move or opening gambit mined from real winning replays.
type ScoredOption struct {
	Token     string  `json:"token"`
	SkillName string  `json:"skill_name,omitempty"`
	Category  string  `json:"category"`
	WinCount  int     `json:"win_count"`
	LossCount int     `json:"loss_count"`
	WinRate   float64 `json:"win_rate"`
	Score     float64 `json:"score"` // Combined win-rate lift * log(frequency)
}

// ScoredTransition represents one cherry-picked From -> To move chain mined from real winning replays.
type ScoredTransition struct {
	FromToken string  `json:"from_token"`
	ToToken   string  `json:"to_token"`
	FromSkill string  `json:"from_skill,omitempty"`
	ToSkill   string  `json:"to_skill,omitempty"`
	WinCount  int     `json:"win_count"`
	LossCount int     `json:"loss_count"`
	WinRate   float64 `json:"win_rate"`
	Score     float64 `json:"score"`
}

// PlaystyleMetrics captures winning human tendencies for one character from BBCF_IM replays.
type PlaystyleMetrics struct {
	DatedReplays    int            `json:"dated_replays"`
	Matchups        map[string]int `json:"matchups,omitempty"`
	ReplaysAnalyzed int            `json:"replays_analyzed"`
	WinRounds       int            `json:"win_rounds"`
	LossRounds      int            `json:"loss_rounds"`
	DashPerRound    float64        `json:"dash_per_round"`
	IADPerRound     float64        `json:"iad_per_round"`
	HighJumpPerRnd  float64        `json:"highjump_per_round"`
	ThrowPerRound   float64        `json:"throw_per_round"`
	BarrierPerRound float64        `json:"barrier_per_round"`
	ODPerMatch      float64        `json:"od_per_match"`
	RCPerRound      float64        `json:"rc_per_round"`
	AggressionPct   int            `json:"aggression_pct"` // 0..100
}

// CharReplayInsights holds the cherry-picked best options for one character from the replay database.
type CharReplayInsights struct {
	Code            string             `json:"code"`
	Metrics         PlaystyleMetrics   `json:"metrics"`
	BestOpeners     []ScoredOption     `json:"best_openers"`     // Top cherry-picked round-start gambits
	BestNeutral     []ScoredOption     `json:"best_neutral"`     // Top cherry-picked neutral/pressure normals
	BestSpecials    []ScoredOption     `json:"best_specials"`    // Top cherry-picked specials & supers
	BestTransitions []ScoredTransition `json:"best_transitions"` // Top cherry-picked move -> move chains
	TopOpenerToken  string             `json:"top_opener_token"` // Primary round-start option for DLL
}

// MineCharacterReplays analyzes all decoded replays involving character `code`, separates winning
// vs losing rounds, and cherry-picks the highest win-rate & highest-impact options!
func MineCharacterReplays(code string, replays []*Replay) *CharReplayInsights {
	ins := &CharReplayInsights{Code: code}
	ins.Metrics.Matchups = make(map[string]int)

	type wlCount struct {
		winAge float64
		win    int
		loss   int
		cat    string
	}
	openerCounts := make(map[string]*wlCount)
	moveCounts := make(map[string]*wlCount)
	transCounts := make(map[string]*wlCount)

	addWL := func(m map[string]*wlCount, key, cat string, won bool, age float64) {
		c, ok := m[key]
		if !ok {
			c = &wlCount{cat: cat}
			m[key] = c
		}
		if won {
			if c.win == 0 || age < c.winAge {
				c.winAge = age
			}
			c.win++
		} else {
			c.loss++
		}
	}

	var winDashes, winIADs, winHJs, winThrows, winBarriers, winODs, winRCs, winAttacks int
	replaysUsed := 0

	// BotRuntime measures age relative to the latest recording of the same
	// matchup. Undated replays get no penalty; age is capped at three years.
	newest := make(map[string]int)
	for _, rep := range replays {
		if rep == nil || rep.Date == 0 {
			continue
		}
		if rep.P1Code == code {
			newest[rep.P2Code] = max(newest[rep.P2Code], rep.Date)
		} else if rep.P2Code == code {
			newest[rep.P1Code] = max(newest[rep.P1Code], rep.Date)
		}
	}
	days := func(ymd int) float64 {
		return float64(ymd/10000)*365.25 + float64(ymd/100%100)*30.44 + float64(ymd%100)
	}

	for _, rep := range replays {
		if rep == nil {
			continue
		}
		sides := make([]int, 0, 2)
		if rep.P1Code == code {
			sides = append(sides, 1)
		}
		if rep.P2Code == code {
			sides = append(sides, 2)
		}
		if len(sides) == 0 {
			continue
		}
		replaysUsed++
		// Count a mirror once even though we learn from both players.
		opponent := rep.P2Code
		if rep.P1Code != code {
			opponent = rep.P1Code
		}
		ins.Metrics.Matchups[opponent]++
		age := 0.0
		if rep.Date != 0 {
			ins.Metrics.DatedReplays++
			age = min(3.0, max(0.0, (days(newest[opponent])-days(rep.Date))/365.25))
		}

		for _, side := range sides {
			for _, rd := range rep.Rounds {
				if len(rd.P1Inputs) == 0 || len(rd.P2Inputs) == 0 {
					continue
				}
				won := (rd.Winner == side)
				if won {
					ins.Metrics.WinRounds++
				} else {
					ins.Metrics.LossRounds++
				}

				startF := FindRoundActionStart(rd.P1Inputs, rd.P2Inputs)
				var frames []uint16
				if side == 1 {
					frames = rd.P1Inputs
				} else {
					frames = rd.P2Inputs
				}
				events := ExtractEvents(frames, side == 1)
				if len(events) == 0 {
					continue
				}

				// 1. Round-Start Opening Gambit (player's first intentional move/dash/jump once active!)
				firstEvFrame := -1
				for _, ev := range events {
					if ev.Frame < startF {
						continue
					}
					if ev.Token == "Barrier" || ev.Token == "RC" || ev.Token == "OD" {
						continue
					}
					if firstEvFrame < 0 {
						firstEvFrame = ev.Frame
					}
					if ev.Frame > firstEvFrame+18 {
						break
					}
					addWL(openerCounts, ev.Token, ev.Category, won, age)
					break
				}

				// 2. Per-round move frequencies & winning playstyle metrics
				for i, ev := range events {
					if ev.Frame < startF {
						continue
					}
					if ev.Category == "normal" || ev.Category == "air_normal" || ev.Category == "special" || ev.Category == "super" {
						addWL(moveCounts, ev.Token, ev.Category, won, age)
						if won {
							winAttacks++
						}
					}
					if won {
						switch ev.Token {
						case "FDash":
							winDashes++
						case "IAD":
							winIADs++
						case "FHighJump":
							winHJs++
						case "B+C", "j.B+C":
							winThrows++
						case "Barrier":
							winBarriers++
						case "OD":
							winODs++
						case "RC":
							winRCs++
						}
					}

					// 3. Move -> Move Transitions within 5..40 frames (real combo / pressure strings!)
					if i+1 < len(events) {
						next := events[i+1]
						dt := next.Frame - ev.Frame
						if dt >= 5 && dt <= 40 && ev.Token != next.Token {
							evOk := ev.Category == "normal" || ev.Category == "air_normal" || ev.Category == "special"
							nxOk := next.Category == "normal" || next.Category == "air_normal" || next.Category == "special" || next.Category == "super" || next.Token == "FHighJump"
							if evOk && nxOk {
								key := ev.Token + "->" + next.Token
								addWL(transCounts, key, ev.Category+">"+next.Category, won, age)
							}
						}
					}
				}
			}
		}
	}

	ins.Metrics.ReplaysAnalyzed = replaysUsed
	wrDenom := float64(ins.Metrics.WinRounds)
	if wrDenom < 1 {
		wrDenom = 1
	}
	ins.Metrics.DashPerRound = round2(float64(winDashes) / wrDenom)
	ins.Metrics.IADPerRound = round2(float64(winIADs) / wrDenom)
	ins.Metrics.HighJumpPerRnd = round2(float64(winHJs) / wrDenom)
	ins.Metrics.ThrowPerRound = round2(float64(winThrows) / wrDenom)
	ins.Metrics.BarrierPerRound = round2(float64(winBarriers) / wrDenom)
	ins.Metrics.RCPerRound = round2(float64(winRCs) / wrDenom)
	if replaysUsed > 0 {
		ins.Metrics.ODPerMatch = round2(float64(winODs) / float64(replaysUsed))
	}
	// Aggression score (0..100) from winning dash + IAD + attack tempo
	agg := int(math.Round(35.0 + ins.Metrics.DashPerRound*5.0 + ins.Metrics.IADPerRound*6.0 + (float64(winAttacks)/wrDenom)*0.35))
	if agg < 25 {
		agg = 25
	}
	if agg > 98 {
		agg = 98
	}
	ins.Metrics.AggressionPct = agg

	// Cherry-pick scoring: Bayesian smoothed win-rate * log2(1 + winCount) so fluke 1-off buttons
	// never beat genuinely dominant winning options, while high-winrate options beat mindless spam!
	scoreWL := func(win, loss int) (wr float64, score float64) {
		// Laplace prior centered at 0.50 (weight=2)
		wr = float64(win+1) / float64(win+loss+2)
		score = wr * wr * math.Log2(1.0+float64(win)) * 100.0
		return wr, score
	}

	// Equal scores at a shortlist cutoff used to depend on Go map iteration.
	// Prefer the most recent winning example, then use a stable token order.
	rank := func(counts map[string]*wlCount, a, b string, scoreA, scoreB float64) bool {
		if scoreA != scoreB {
			return scoreA > scoreB
		}
		if counts[a].winAge != counts[b].winAge {
			return counts[a].winAge < counts[b].winAge
		}
		return a < b
	}
	sortOptions := func(rows []ScoredOption, counts map[string]*wlCount) {
		sort.Slice(rows, func(i, j int) bool {
			a, b := rows[i], rows[j]
			return rank(counts, a.Token, b.Token, a.Score, b.Score)
		})
	}

	// Build ranked openers
	for tok, c := range openerCounts {
		if c.win == 0 {
			continue
		}
		wr, sc := scoreWL(c.win, c.loss)
		ins.BestOpeners = append(ins.BestOpeners, ScoredOption{
			Token: tok, Category: c.cat, WinCount: c.win, LossCount: c.loss,
			WinRate: round2(wr), Score: round2(sc),
		})
	}
	sortOptions(ins.BestOpeners, openerCounts)
	if len(ins.BestOpeners) > 6 {
		ins.BestOpeners = ins.BestOpeners[:6]
	}
	if len(ins.BestOpeners) > 0 {
		ins.TopOpenerToken = ins.BestOpeners[0].Token
	}

	// Build ranked neutral normals & specials/supers
	for tok, c := range moveCounts {
		if c.win < 2 {
			continue
		}
		wr, sc := scoreWL(c.win, c.loss)
		opt := ScoredOption{
			Token: tok, Category: c.cat, WinCount: c.win, LossCount: c.loss,
			WinRate: round2(wr), Score: round2(sc),
		}
		if c.cat == "normal" {
			ins.BestNeutral = append(ins.BestNeutral, opt)
		} else if c.cat == "special" || c.cat == "super" {
			ins.BestSpecials = append(ins.BestSpecials, opt)
		}
	}
	sortOptions(ins.BestNeutral, moveCounts)
	if len(ins.BestNeutral) > 8 {
		ins.BestNeutral = ins.BestNeutral[:8]
	}
	sortOptions(ins.BestSpecials, moveCounts)
	if len(ins.BestSpecials) > 8 {
		ins.BestSpecials = ins.BestSpecials[:8]
	}

	// Build ranked transitions (From -> To)
	for key, c := range transCounts {
		if c.win < 2 {
			continue
		}
		parts := strings.SplitN(key, "->", 2)
		if len(parts) != 2 {
			continue
		}
		wr, sc := scoreWL(c.win, c.loss)
		ins.BestTransitions = append(ins.BestTransitions, ScoredTransition{
			FromToken: parts[0], ToToken: parts[1],
			WinCount: c.win, LossCount: c.loss,
			WinRate: round2(wr), Score: round2(sc),
		})
	}
	sort.Slice(ins.BestTransitions, func(i, j int) bool {
		a, b := ins.BestTransitions[i], ins.BestTransitions[j]
		return rank(transCounts, a.FromToken+"->"+a.ToToken, b.FromToken+"->"+b.ToToken, a.Score, b.Score)
	})
	if len(ins.BestTransitions) > 16 {
		ins.BestTransitions = ins.BestTransitions[:16]
	}

	return ins
}

func round2(v float64) float64 {
	return math.Round(v*100.0) / 100.0
}

// SaveInsights persists CharReplayInsights JSON to disk.
func SaveInsights(ins *CharReplayInsights, outPath string) error {
	if err := os.MkdirAll(filepath.Dir(outPath), 0o755); err != nil {
		return err
	}
	b, err := json.MarshalIndent(ins, "", "  ")
	if err != nil {
		return err
	}
	return os.WriteFile(outPath, b, 0o644)
}

// LoadInsights loads a cached CharReplayInsights JSON from disk.
func LoadInsights(path string) (*CharReplayInsights, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var ins CharReplayInsights
	if err := json.Unmarshal(raw, &ins); err != nil {
		return nil, err
	}
	return &ins, nil
}
