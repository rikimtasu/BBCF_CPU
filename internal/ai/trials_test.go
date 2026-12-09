package ai

import (
	"encoding/binary"
	"os"
	"path/filepath"
	"slices"
	"testing"
)

func TestTrialInputsKeepHoldsAndReleases(t *testing.T) {
	pack := func(words ...uint32) []byte {
		b := make([]byte, 4*len(words)+1)
		for i, w := range words {
			binary.LittleEndian.PutUint32(b[4*i:], w)
		}
		return b
	}
	b := pack(5, 6, 5, 6, 37, 37, 5, 37, 2, 1, 20, 5, 5, 5)
	got, err := trialInputs(b, 5, 32)
	if err != nil || !slices.Equal(got, []uint16{37, 37, 5, 37, 2, 1, 20, 5}) {
		t.Fatalf("recorded inputs: %v (%v)", got, err)
	}
	if got, err := trialInputs(pack(5, 9, 37, 69), 5, 32); err != nil || got != nil {
		t.Fatal("jump-in accepted as grounded starter")
	}
	if _, err := trialInputs(b[:len(b)-1], 5, 32); err == nil {
		t.Fatal("truncated recording accepted")
	}
	if trialStarter("CLG0004_CMN", "MinervaAtk5B") != "NmlAtk5B" {
		t.Fatal("lost puppet starter")
	}
}

func TestFighterFrameWindows(t *testing.T) {
	if got := fixedActiveSpan("4(11)5"); got != 20 {
		t.Fatalf("included recovery inside Susano'o 6B: %d", got)
	}
	for _, unknown := range []string{"until landing", "4~11", "2(900)3"} {
		if fixedActiveSpan(unknown) != 0 {
			t.Errorf("assumed fixed recovery for %q", unknown)
		}
	}
}

func TestPilotBuildKeepsOtherFighters(t *testing.T) {
	p := filepath.Join(t.TempDir(), "fighters.tsv")
	for _, rows := range []string{"# header\naz\told\nrg\tkeep\n", "# header\naz\tnew1\naz\tnew2\n"} {
		if err := writeRosterTSV(p, rows); err != nil {
			t.Fatal(err)
		}
	}
	got, err := os.ReadFile(p)
	if err != nil || string(got) != "# header\naz\tnew1\naz\tnew2\nrg\tkeep\n" {
		t.Fatalf("after pilot build: %q (%v)", got, err)
	}
}
