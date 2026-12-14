package ai

import (
	"os"
	"path/filepath"
	"testing"
)

// TestBBScriptBlindSpotClosures verifies all 7 BBScript parser blind-spot closures
// against real BBCF game scripts in work/vanilla/.
func TestBBScriptBlindSpotClosures(t *testing.T) {
	esScr := filepath.Join("..", "..", "work", "vanilla", "es", "scr_es.bin")
	if _, err := os.Stat(esScr); err != nil {
		t.Skip("vanilla game scripts not present")
	}
	db, _, _ := loadReproTestData(t, "es")

	// #1 Attribute Invulnerability: Es 2C/6B are Head-only (0x08), 6A is Foot-only (0x20), NOT full IsInvuln.
	for _, nm := range []string{"NmlAtk2C", "NmlAtk6B"} {
		m := db.Moves[nm]
		if m == nil {
			t.Fatalf("missing es %s", nm)
		}
		if (m.InvulnMask & 0x0008) == 0 {
			t.Errorf("es %s missing head invuln bit 0x08 (mask=0x%X)", nm, m.InvulnMask)
		}
		if m.IsInvuln {
			t.Errorf("es %s misclassified head-only invuln as full IsInvuln", nm)
		}
	}
	if m := db.Moves["NmlAtk6A"]; m == nil || (m.InvulnMask&0x0020) == 0 || m.IsInvuln {
		t.Errorf("es NmlAtk6A expected foot-only invuln (0x20) & !IsInvuln, got %+v", m)
	}

	// #1 GuardPoint: Tager has Op22020 GuardPoint moves.
	if _, err := os.Stat(filepath.Join("..", "..", "work", "vanilla", "tg", "scr_tg.bin")); err == nil {
		tgDB, _, _ := loadReproTestData(t, "tg")
		gpCount := 0
		for _, m := range tgDB.Moves {
			if m.HasGuardPoint {
				gpCount++
			}
		}
		if gpCount == 0 {
			t.Errorf("expected Tager to have >=1 Op22020 GuardPoint move")
		}
	}

	// #2 Vertical movement / LeavesGround: Es 6D & MidAssault leave the ground.
	for _, nm := range []string{"NmlAtk6D", "MidAssault"} {
		if m := db.Moves[nm]; m == nil || !m.LeavesGround {
			t.Errorf("es %s expected LeavesGround=true", nm)
		}
	}

	// #3 Delayed EA child objects + #6 scr_XXea.bin subroutine merging (Monsho_AtkData):
	// Es 5D / 2D / 6D spawn delayed Crest hitboxes; UltimateShot_LandA resolves EA subroutine damage.
	for _, nm := range []string{"NmlAtk5D", "NmlAtk2D", "NmlAtk6D"} {
		if m := db.Moves[nm]; m == nil || !m.SpawnsDelayedHit {
			t.Errorf("es %s expected SpawnsDelayedHit=true (via scr_esea.bin Monsho_AtkData)", nm)
		}
	}
	if ult := db.Moves["UltimateShot_LandA"]; ult == nil || ult.TotalRawDamage <= 0 {
		t.Errorf("es UltimateShot_LandA expected >0 damage via scr_esea.bin subroutine, got %+v", ult)
	}

	// #4 Character buff/install slots & Move_Condition SLOT_31:
	if ch := db.Moves["Chage"]; ch == nil || ch.BuffsSlot != 31 {
		t.Errorf("es Chage expected BuffsSlot=31, got %+v", ch)
	}
	if a2 := db.Moves["Assault_2nd"]; a2 == nil || a2.RequiredSlot != 31 {
		t.Errorf("es Assault_2nd expected RequiredSlot=31, got %+v", a2)
	}

	// #5 BBScript Blockstun (PrimaryTotalFrames), AirBlockAttr, Chip & IgnoresBurst:
	if m2a := db.Moves["NmlAtk2A"]; m2a == nil || m2a.PrimaryTotalFrames != 18 || m2a.AirBlockAttr != 0 {
		t.Errorf("es NmlAtk2A expected PrimaryTotalFrames=18 and AirBlockAttr=0, got %+v", m2a)
	}
	if m5b := db.Moves["NmlAtk5B"]; m5b == nil || m5b.AirBlockAttr != 3 {
		t.Errorf("es NmlAtk5B expected default AirBlockAttr=3, got %+v", m5b)
	}
	if ua := db.Moves["UltimateAssault"]; ua == nil || !ua.DealsChip || !ua.IgnoresBurst {
		t.Errorf("es UltimateAssault expected DealsChip=true and IgnoresBurst=true, got %+v", ua)
	}
}
