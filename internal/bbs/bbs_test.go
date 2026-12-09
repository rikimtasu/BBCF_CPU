package bbs

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestMatchInitPatchPreservesOutsideCode(t *testing.T) {
	sample := strings.Join([]string{
		`FuncBegin("MatchInit");`,
		`	SkillBegin("NmlAtk5B", 516);`,
		`		SkillChainCountMax(2);`,
		`		SkillEstRange(0, 450000, -200000, 200000, 1500, 50);`,
		`	SkillEnd();`,
		`	SkillEstExTempPriority("NmlAtk5B", "NmlAtk5C", 10000000);`,
		`FuncEnd();`,
		`ActionBegin("NmlAtk5B");`,
		`	CellBegin("rg211_00", 1);`,
		`ActionEnd();`,
	}, "\n")

	tmp := filepath.Join(t.TempDir(), "test.bbs")
	if err := os.WriteFile(tmp, []byte(sample), 0o644); err != nil {
		t.Fatal(err)
	}

	scr, err := ParseFile(tmp)
	if err != nil {
		t.Fatalf("ParseFile failed: %v", err)
	}
	if len(scr.Skills) != 1 || scr.Skills[0].Name != "NmlAtk5B" {
		t.Fatalf("unexpected skills: %+v", scr.Skills)
	}

	w := 3800
	patch := &MatchInitPatch{
		SkillPatches: map[string]*SkillPatch{
			"NmlAtk5B": {SetEnemyGuardStun: &w},
		},
		ExtraTempPriority: []TempPriority{
			{From: "NmlAtk5B", To: "NmlAtk5C", Priority: 10000000}, // duplicate -> skipped
			{From: "NmlAtk5B", To: "NmlAtk5D", Priority: 12000000}, // new -> added
		},
	}

	out, modSkills, addedEdges := scr.ApplyMatchInitPatch(patch)
	if modSkills != 1 || addedEdges != 1 {
		t.Fatalf("got modSkills=%d addedEdges=%d, want 1, 1", modSkills, addedEdges)
	}
	if !strings.Contains(out, "SkillEstEnemyGuardStun(3800);") {
		t.Errorf("missing injected SkillEstEnemyGuardStun")
	}
	if !strings.Contains(out, `SkillEstExTempPriority("NmlAtk5B", "NmlAtk5D", 12000000);`) {
		t.Errorf("missing injected SkillEstExTempPriority edge")
	}
	wantTail := "FuncEnd();\nActionBegin(\"NmlAtk5B\");\n\tCellBegin(\"rg211_00\", 1);\nActionEnd();"
	if !strings.HasSuffix(out, wantTail) {
		t.Errorf("content outside MatchInit was altered:\n%s", out)
	}
}
