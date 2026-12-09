package replay

import (
	"os"
	"path/filepath"
	"testing"
)

func TestParseRealReplaySample(t *testing.T) {
	p := filepath.Join("..", "..", "work", "replays", "sample1.dat")
	raw, err := os.ReadFile(p)
	if err != nil {
		t.Skipf("sample replay not present: %v", err)
	}
	rep, err := ParseReplayBytes(raw)
	if err != nil {
		t.Fatalf("ParseReplayBytes failed: %v", err)
	}
	if rep.P1Code != "su" || rep.P2Code != "ha" || rep.MatchWinner != 1 || rep.RoundCount != 3 {
		t.Fatalf("unexpected header: p1=%s p2=%s winner=%d rounds=%d", rep.P1Code, rep.P2Code, rep.MatchWinner, rep.RoundCount)
	}
	for i, rd := range rep.Rounds {
		if len(rd.P1Inputs) != rd.Frames || len(rd.P2Inputs) != rd.Frames {
			t.Fatalf("round %d frame mismatch: got p1=%d p2=%d want %d", i, len(rd.P1Inputs), len(rd.P2Inputs), rd.Frames)
		}
	}

	ins := MineCharacterReplays("su", []*Replay{rep})
	if ins.Metrics.WinRounds != 2 || ins.Metrics.LossRounds != 1 {
		t.Fatalf("expected su 2W-1L rounds, got %dW-%dL", ins.Metrics.WinRounds, ins.Metrics.LossRounds)
	}
	t.Logf("su sample mined: opener=%s neutral=%v specials=%v trans=%d agg=%d%%",
		ins.TopOpenerToken, ins.BestNeutral, ins.BestSpecials, len(ins.BestTransitions), ins.Metrics.AggressionPct)
}
