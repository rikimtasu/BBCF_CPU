package replay

import (
	"fmt"
	"os"
	"path/filepath"
	"sort"
)

// WriteGhostProfiles exports the replay-mined choices in a compact format the
// native loader can read without a JSON dependency.  The profile deliberately
// contains aggregate choices rather than raw replay inputs.  This keeps the
// runtime deterministic and lets the verified move/route engine reject a
// replay preference whenever it is unsafe or out of range.
//
// M rows are move preferences:
//   M <character> <token> <score> <win-rate> <win-count> <category>
// T rows are transition preferences:
//   T <character> <from-token> <to-token> <score> <win-rate> <win-count>
func WriteGhostProfiles(minedDir, outPath string, codes []string) (int, error) {
	if err := os.MkdirAll(filepath.Dir(outPath), 0o755); err != nil {
		return 0, err
	}
	seenCodes := make(map[string]bool, len(codes))
	sortedCodes := append([]string(nil), codes...)
	sort.Strings(sortedCodes)
	var out []byte
	out = append(out, []byte("# Replay-conditioned Ghost style profile\n")...)
	out = append(out, []byte("# H char replays dated [opponent count]...\n")...)
	out = append(out, []byte("# M char token score winRate winCount category\n")...)
	out = append(out, []byte("# T char fromToken toToken score winRate winCount\n")...)
	written := 0
	for _, code := range sortedCodes {
		if len(code) != 2 || seenCodes[code] {
			continue
		}
		seenCodes[code] = true
		ins, err := LoadInsights(filepath.Join(minedDir, code+".json"))
		if err != nil || ins == nil || ins.Metrics.ReplaysAnalyzed < 4 {
			continue
		}
		written++
		// Older cached insights have no coverage data. Keep them usable without
		// misrepresenting missing metadata as zero dated replays.
		if len(ins.Metrics.Matchups) > 0 {
			out = fmt.Appendf(out, "H\t%s\t%d\t%d", code, ins.Metrics.ReplaysAnalyzed, ins.Metrics.DatedReplays)
			for _, opponent := range CharIDToCode {
				if n := ins.Metrics.Matchups[opponent]; n > 0 {
					out = fmt.Appendf(out, "\t%s\t%d", opponent, n)
				}
			}
			out = append(out, '\n')
		}
		moveRows := make(map[string]ScoredOption)
		addMove := func(row ScoredOption) {
			if row.Token == "" || row.Score <= 0 || row.WinCount <= 0 {
				return
			}
			if old, ok := moveRows[row.Token]; !ok || row.Score > old.Score {
				moveRows[row.Token] = row
			}
		}
		for _, row := range ins.BestNeutral {
			addMove(row)
		}
		for _, row := range ins.BestSpecials {
			addMove(row)
		}
		moveTokens := make([]string, 0, len(moveRows))
		for token := range moveRows {
			moveTokens = append(moveTokens, token)
		}
		sort.Strings(moveTokens)
		for _, token := range moveTokens {
			row := moveRows[token]
			out = append(out, []byte(fmt.Sprintf("M\t%s\t%s\t%d\t%.4f\t%d\t%s\n",
				code, token, int(row.Score+0.5), row.WinRate, row.WinCount, row.Category))...)
		}
		trans := append([]ScoredTransition(nil), ins.BestTransitions...)
		sort.Slice(trans, func(i, j int) bool {
			if trans[i].FromToken != trans[j].FromToken {
				return trans[i].FromToken < trans[j].FromToken
			}
			return trans[i].ToToken < trans[j].ToToken
		})
		for _, row := range trans {
			if row.FromToken == "" || row.ToToken == "" || row.Score <= 0 || row.WinCount <= 0 {
				continue
			}
			out = append(out, []byte(fmt.Sprintf("T\t%s\t%s\t%s\t%d\t%.4f\t%d\n",
				code, row.FromToken, row.ToToken, int(row.Score+0.5), row.WinRate, row.WinCount))...)
		}
	}
	if err := os.WriteFile(outPath, out, 0o644); err != nil {
		return 0, err
	}
	return written, nil
}
