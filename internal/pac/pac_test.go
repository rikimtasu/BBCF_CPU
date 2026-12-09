package pac

import (
	"bytes"
	"testing"
)

func TestBuildAndParseRoundTripDFAS(t *testing.T) {
	entries := []Entry{
		{Name: "scr_rg.bin", Data: bytes.Repeat([]byte{0x12, 0x34, 0x56}, 100)},
		{Name: "scr_rgea.bin", Data: []byte("EFFECT_SCRIPT_PAYLOAD")},
	}
	meta := Meta{Unk1: 1, StrSize: 16}

	fpac := BuildFPAC(entries, meta)
	dfas, err := CompressDFAS(fpac)
	if err != nil {
		t.Fatalf("CompressDFAS failed: %v", err)
	}

	arch, err := Parse(dfas)
	if err != nil {
		t.Fatalf("Parse failed: %v", err)
	}
	if !arch.DFAS {
		t.Fatalf("expected DFAS=true")
	}
	if len(arch.Entries) != 2 {
		t.Fatalf("expected 2 entries, got %d", len(arch.Entries))
	}
	for i, want := range entries {
		if arch.Entries[i].Name != want.Name {
			t.Errorf("entry %d name = %q, want %q", i, arch.Entries[i].Name, want.Name)
		}
		if !bytes.Equal(arch.Entries[i].Data, want.Data) {
			t.Errorf("entry %d data mismatch", i)
		}
	}

	rebuilt := BuildFPAC(arch.Entries, arch.Meta)
	if !bytes.Equal(fpac, rebuilt) {
		t.Errorf("FPAC round-trip is not bit-exact (%d vs %d bytes)", len(fpac), len(rebuilt))
	}
}
