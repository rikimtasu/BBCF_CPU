package replay

import (
	"fmt"
	"math/rand/v2"
	"strings"
	"testing"
)

// Property test for commit 9d77547 (Windows reserved device names, path traversal,
// extension & character whitelist in plainReplayFilename).
func TestPropPlainReplayFilenameSafety(t *testing.T) {
	rng := rand.New(rand.NewPCG(9, 77547))

	reserved := []string{
		"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$", "CLOCK$",
		"COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
		"LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
	}
	randCase := func(s string) string {
		var b strings.Builder
		for i := 0; i < len(s); i++ {
			c := s[i]
			if c >= 'A' && c <= 'Z' && rng.IntN(2) == 1 {
				c += 'a' - 'A'
			}
			b.WriteByte(c)
		}
		return b.String()
	}

	// 1. Every Windows reserved device name (any casing, optional extra dot-suffixes) MUST be rejected.
	for _, dev := range reserved {
		for trial := 0; trial < 10; trial++ {
			name := randCase(dev) + ".dat"
			if plainReplayFilename(name) {
				t.Fatalf("reserved device name %q was accepted", name)
			}
			multi := fmt.Sprintf("%s.extra%d.DAT", randCase(dev), trial)
			if plainReplayFilename(multi) {
				t.Fatalf("reserved device name with multi-dot %q was accepted", multi)
			}
		}
	}

	// 2. Path traversal, separators, invalid chars, wrong ext, or len > 64 MUST be rejected.
	badInputs := []string{
		"", ".dat", "../a.dat", "..\\a.dat", "dir/a.dat", "dir\\a.dat",
		"a:b.dat", "a b.dat", "a\x00.dat", "a.txt", "a.dat.exe",
		strings.Repeat("a", 61) + ".dat", // len 65 > 64
	}
	for _, bad := range badInputs {
		if plainReplayFilename(bad) {
			t.Fatalf("unsafe filename %q was accepted", bad)
		}
	}

	// 3. Valid random [A-Za-z0-9_-]{1,50}.dat names (not reserved) MUST be accepted.
	const alpha = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-"
	for trial := 0; trial < 500; trial++ {
		n := 5 + rng.IntN(40)
		var b strings.Builder
		b.WriteString("rep_")
		for i := 0; i < n; i++ {
			b.WriteByte(alpha[rng.IntN(len(alpha))])
		}
		b.WriteString(".dat")
		name := b.String()
		if !plainReplayFilename(name) {
			t.Fatalf("valid filename %q was rejected", name)
		}
	}
}
