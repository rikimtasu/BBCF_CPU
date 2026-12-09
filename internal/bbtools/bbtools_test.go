package bbtools

import (
	"bytes"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"bbcf-ai/internal/pac"
)

func TestAllSteamCharScriptsBitExactRoundtrip(t *testing.T) {
	gameDir := os.Getenv("BBCF_GAME_DIR")
	if gameDir == "" {
		t.Skip("set BBCF_GAME_DIR to test against the Steam game files")
	}
	charDir := filepath.Join(gameDir, "data", "Char")
	entries, err := os.ReadDir(charDir)
	if err != nil {
		t.Skipf("BBCF Steam directory not present: %v", err)
	}

	tested := 0
	for _, e := range entries {
		name := e.Name()
		if !strings.HasPrefix(name, "char_") || !strings.HasSuffix(name, "_scr.pac") {
			continue
		}
		// Skip ea/boss/special sub-archives unless standard char_XX_scr.pac
		mid := strings.TrimSuffix(strings.TrimPrefix(name, "char_"), "_scr.pac")
		if len(mid) != 2 {
			continue
		}

		pacPath := filepath.Join(charDir, name)
		arc, err := pac.ParseFile(pacPath)
		if err != nil {
			t.Fatalf("%s: pac.ParseFile: %v", name, err)
		}
		scrName := "scr_" + mid + ".bin"
		ent, ok := arc.FindEntry(scrName)
		if !ok {
			t.Fatalf("%s: missing %s", name, scrName)
		}
		rawBin := ent.Data

		parsed, err := ParseBinary(rawBin)
		if err != nil {
			t.Fatalf("%s (%s): ParseBinary failed: %v", name, scrName, err)
		}

		rebuilt, err := RebuildBinary(parsed)
		if err != nil {
			t.Fatalf("%s (%s): RebuildBinary failed: %v", name, scrName, err)
		}

		if !bytes.Equal(rawBin, rebuilt) {
			t.Fatalf("%s (%s): roundtrip mismatch! orig=%d bytes, rebuilt=%d bytes",
				name, scrName, len(rawBin), len(rebuilt))
		}
		tested++
	}

	if tested < 30 {
		t.Fatalf("expected at least 30 playable char scripts, tested %d", tested)
	}
	t.Logf("100%% BIT-EXACT ParseBinary -> RebuildBinary roundtrip PASSED on %d/%d Steam BBCF character scripts!", tested, tested)
}
