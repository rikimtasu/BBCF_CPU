// Package bbs wraps WistfulHopes/ASWTools BBScript.exe and provides structured,
// non-destructive parsing and patching of BBCF MatchInit CPU AI sections.
package bbs

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"

	"bbcf-ai/internal/bbtools"
)

// Tool locates ASWTools BBScript.exe and bbcf config JSON.
type Tool struct {
	ExePath    string
	ConfigPath string
}

// DefaultTool returns the project-local ASWTools paths.
func DefaultTool(projectRoot string) Tool {
	return Tool{
		ExePath:    filepath.Join(projectRoot, "tools", "external", "aswtools", "BBScript.exe"),
		ConfigPath: filepath.Join(projectRoot, "tools", "external", "aswtools", "bbcf_master.json"),
	}
}

// Decompile runs ASWTools BBScript.exe decompile on an input .bin file.
func (t Tool) Decompile(inBin, outBBS string) error {
	if err := os.MkdirAll(filepath.Dir(outBBS), 0o755); err != nil {
		return err
	}
	cmd := exec.Command(t.ExePath, "decompile", "-c", t.ConfigPath, "-i", inBin, "-o", outBBS)
	if out, err := cmd.CombinedOutput(); err != nil {
		return fmt.Errorf("BBScript decompile failed: %w\n%s", err, string(out))
	}
	return nil
}

// Compile runs ASWTools BBScript.exe compile on an input .bbs file.
func (t Tool) Compile(inBBS, outBin string) error {
	if err := os.MkdirAll(filepath.Dir(outBin), 0o755); err != nil {
		return err
	}
	cmd := exec.Command(t.ExePath, "compile", "-c", t.ConfigPath, "-i", inBBS, "-o", outBin)
	if out, err := cmd.CombinedOutput(); err != nil {
		return fmt.Errorf("BBScript compile failed: %w\n%s", err, string(out))
	}
	return nil
}

// SkillBlock represents a parsed SkillBegin..SkillEnd registration inside MatchInit.
type SkillBlock struct {
	Name       string
	InputCode  int
	StartLine  int // 0-based index in lines slice (or Bin.Instructions index when parsed from binary)
	EndLine    int // inclusive index of SkillEnd()
	Conditions []string
	Inputs     []string
	ChainOnly  bool
	IsDebug    bool
	HasRange   bool
	RangeVals  [6]int
	Existing   map[string][]string // opcode name -> raw lines
	VanillaNum map[string]int      // single-int SkillEst* opcode -> vanilla integer value
}

// TempPriority represents a SkillEstExTempPriority("From", "To", pri) edge.
type TempPriority struct {
	From     string `json:"from"`
	To       string `json:"to"`
	Priority int    `json:"priority"`
}

// ActionInfo summarizes sprites and cancel chains from an ActionBegin block.
type ActionInfo struct {
	Name    string
	Sprites []string
	Chains  []string
}

// Script holds parsed metadata from a decompiled .bbs or binary scr_XX.bin file.
type Script struct {
	Bin            *bbtools.BinScript
	Lines          []string
	MatchInitStart int
	MatchInitEnd   int
	Skills         []*SkillBlock
	SkillByName    map[string]*SkillBlock
	TempPriorities []TempPriority
	Actions        map[string]*ActionInfo
}

var (
	reSkillBegin = regexp.MustCompile(`^\s*SkillBegin\("([^"]+)",\s*(-?\d+)\);`)
	reSkillCond  = regexp.MustCompile(`^\s*SkillAddCondition\(([^)]+)\);`)
	reSkillInp   = regexp.MustCompile(`^\s*SkillAddInput\(([^)]+)\);`)
	reSkillRange = regexp.MustCompile(`^\s*SkillEstRange\((-?\d+),\s*(-?\d+),\s*(-?\d+),\s*(-?\d+),\s*(-?\d+),\s*(-?\d+)\);`)
	reTempPri    = regexp.MustCompile(`^\s*SkillEstExTempPriority\("([^"]+)",\s*"([^"]+)",\s*(-?\d+)\);`)
	reActionBeg  = regexp.MustCompile(`^\s*ActionBegin\("([^"]+)"\);`)
	reCellBeg    = regexp.MustCompile(`^\s*CellBegin\("([^"]+)",`)
	reAddChain   = regexp.MustCompile(`^\s*Add(?:Flex)?Chain\("([^"]+)"\);`)
	reOpcodeName = regexp.MustCompile(`^\s*([A-Za-z0-9_]+)\(`)
	reSingleInt  = regexp.MustCompile(`^\s*([A-Za-z0-9_]+)\((-?\d+)\);`)
)

// ParseFile parses a decompiled .bbs file.
func ParseFile(path string) (*Script, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	text := strings.ReplaceAll(string(raw), "\r\n", "\n")
	lines := strings.Split(text, "\n")

	s := &Script{
		Lines:          lines,
		MatchInitStart: -1,
		MatchInitEnd:   -1,
		SkillByName:    make(map[string]*SkillBlock),
		Actions:        make(map[string]*ActionInfo),
	}

	inMatchInit := false
	var curSkill *SkillBlock
	var curAction *ActionInfo

	for i, ln := range lines {
		trim := strings.TrimSpace(ln)

		if trim == `FuncBegin("MatchInit");` && s.MatchInitStart < 0 {
			inMatchInit = true
			s.MatchInitStart = i
			continue
		}
		if inMatchInit && trim == "FuncEnd();" {
			s.MatchInitEnd = i
			inMatchInit = false
			curSkill = nil
			continue
		}

		if inMatchInit {
			if m := reSkillBegin.FindStringSubmatch(ln); m != nil {
				code, _ := strconv.Atoi(m[2])
				curSkill = &SkillBlock{
					Name:       m[1],
					InputCode:  code,
					StartLine:  i,
					Existing:   make(map[string][]string),
					VanillaNum: make(map[string]int),
				}
				continue
			}
			if curSkill != nil {
				if trim == "SkillEnd();" {
					curSkill.EndLine = i
					s.Skills = append(s.Skills, curSkill)
					if _, exists := s.SkillByName[curSkill.Name]; !exists {
						s.SkillByName[curSkill.Name] = curSkill
					}
					curSkill = nil
					continue
				}
				if m := reSkillCond.FindStringSubmatch(ln); m != nil {
					cond := strings.TrimSpace(m[1])
					curSkill.Conditions = append(curSkill.Conditions, cond)
					if cond == "CD_DEBUG_SKILL" {
						curSkill.IsDebug = true
					}
				} else if m := reSkillInp.FindStringSubmatch(ln); m != nil {
					curSkill.Inputs = append(curSkill.Inputs, strings.TrimSpace(m[1]))
				} else if strings.HasPrefix(trim, "SkillChainOnly(true)") {
					curSkill.ChainOnly = true
				} else if m := reSkillRange.FindStringSubmatch(ln); m != nil {
					curSkill.HasRange = true
					for k := 0; k < 6; k++ {
						curSkill.RangeVals[k], _ = strconv.Atoi(m[k+1])
					}
				}
				if om := reOpcodeName.FindStringSubmatch(ln); om != nil {
					curSkill.Existing[om[1]] = append(curSkill.Existing[om[1]], trim)
				}
				if sm := reSingleInt.FindStringSubmatch(ln); sm != nil {
					if v, err := strconv.Atoi(sm[2]); err == nil {
						curSkill.VanillaNum[sm[1]] = v
					}
				}
				continue
			}

			if m := reTempPri.FindStringSubmatch(ln); m != nil {
				pri, _ := strconv.Atoi(m[3])
				s.TempPriorities = append(s.TempPriorities, TempPriority{
					From:     m[1],
					To:       m[2],
					Priority: pri,
				})
			}
			continue
		}

		// Outside MatchInit: inspect ActionBegin blocks for sprite calls and AddChain cancel lists
		if m := reActionBeg.FindStringSubmatch(ln); m != nil {
			curAction = &ActionInfo{Name: m[1]}
			s.Actions[curAction.Name] = curAction
			continue
		}
		if curAction != nil {
			if trim == "ActionEnd();" {
				curAction = nil
				continue
			}
			if m := reCellBeg.FindStringSubmatch(ln); m != nil {
				curAction.Sprites = append(curAction.Sprites, m[1])
			} else if m := reAddChain.FindStringSubmatch(ln); m != nil {
				curAction.Chains = append(curAction.Chains, m[1])
			}
		}
	}

	if s.MatchInitStart < 0 || s.MatchInitEnd < 0 {
		return nil, fmt.Errorf("MatchInit subroutine not found in %s", path)
	}
	return s, nil
}

// SkillPatch specifies CPU-only MatchInit directives to apply inside one SkillBegin..SkillEnd block.
// Any nil field leaves existing vanilla lines untouched.
type SkillPatch struct {
	SetCPUAvailable      *bool
	SetBasePriority      *int
	SetComboPriority     *int
	SetChudan            bool
	SetGedan             bool
	SetThrow             bool
	SetJumpAvoidPriority *int
	SetEnemyGuardStun    *int
	SetEnemyDamageStun   *int
	SetEnemyAttack       *int
	SetEnemyAir          *int
	SetCancelWait        *[2]int
	SetInterval          *[2]int
	SetCPULevelRate      *[4]int
	SetTensionValueRate  *[4]int
	SetRange             *[6]int
}

// MatchInitPatch describes all CPU AI edits to apply strictly within MatchInit.
type MatchInitPatch struct {
	SkillPatches      map[string]*SkillPatch
	ExtraTempPriority []TempPriority
	ReplaceTempPri    bool // If false, merges with vanilla SkillEstExTempPriority entries
}

// ApplyMatchInitPatch produces a patched .bbs source string.
// INVARIANT: Zero lines outside MatchInit are ever modified, preserving 100% of frame data,
// hitboxes, hurtboxes, damage, and BBCF-Improvement-Mod ScrStateReader compatibility.
func (s *Script) ApplyMatchInitPatch(patch *MatchInitPatch) (string, int, int) {
	// Track which CPU opcodes a SkillPatch overrides so we don't emit duplicates
	skillBlockByStart := make(map[int]*SkillBlock, len(s.Skills))
	for _, sk := range s.Skills {
		skillBlockByStart[sk.StartLine] = sk
	}

	// Find where existing SkillEstExTempPriority lines end (or right after last SkillEnd in MatchInit)
	insertTempLine := -1
	existingTemp := make(map[string]bool)
	for i := s.MatchInitStart; i < s.MatchInitEnd; i++ {
		if m := reTempPri.FindStringSubmatch(s.Lines[i]); m != nil {
			insertTempLine = i
			existingTemp[m[1]+"->"+m[2]] = true
		}
	}
	if insertTempLine < 0 && len(s.Skills) > 0 {
		insertTempLine = s.Skills[len(s.Skills)-1].EndLine
	}

	var out []string
	skillsModified := 0
	edgesAdded := 0

	i := 0
	for i < len(s.Lines) {
		if i > s.MatchInitStart && i < s.MatchInitEnd {
			if sk, ok := skillBlockByStart[i]; ok {
				sp := patch.SkillPatches[sk.Name]
				if sp != nil && !sk.IsDebug {
					patchedBlock := patchSkillBlock(s.Lines[sk.StartLine:sk.EndLine+1], sp)
					out = append(out, patchedBlock...)
					skillsModified++
					i = sk.EndLine + 1
					continue
				}
			}

			if patch.ReplaceTempPri && reTempPri.MatchString(s.Lines[i]) {
				if i == insertTempLine {
					for _, tp := range patch.ExtraTempPriority {
						out = append(out, fmt.Sprintf("\tSkillEstExTempPriority(%q, %q, %d);", tp.From, tp.To, tp.Priority))
						edgesAdded++
					}
				}
				i++
				continue
			}
		}

		out = append(out, s.Lines[i])

		if !patch.ReplaceTempPri && i == insertTempLine && len(patch.ExtraTempPriority) > 0 {
			for _, tp := range patch.ExtraTempPriority {
				key := tp.From + "->" + tp.To
				if existingTemp[key] {
					continue
				}
				existingTemp[key] = true
				out = append(out, fmt.Sprintf("\tSkillEstExTempPriority(%q, %q, %d);", tp.From, tp.To, tp.Priority))
				edgesAdded++
			}
		}
		i++
	}

	return strings.Join(out, "\n"), skillsModified, edgesAdded
}

func patchSkillBlock(block []string, sp *SkillPatch) []string {
	drop := make(map[string]bool)
	if sp.SetCPUAvailable != nil {
		drop["SkillCPU_Available"] = true
	}
	if sp.SetBasePriority != nil {
		drop["SkillEstBasePriority"] = true
	}
	if sp.SetComboPriority != nil {
		drop["SkillEstComboPriority"] = true
	}
	if sp.SetChudan {
		drop["SkillEstChudan"] = true
	}
	if sp.SetGedan {
		drop["SkillEstGedan"] = true
	}
	if sp.SetThrow {
		drop["SkillEstThrow"] = true
	}
	if sp.SetJumpAvoidPriority != nil {
		drop["SkillEstJumpAvoidePriority"] = true
	}
	if sp.SetEnemyGuardStun != nil {
		drop["SkillEstEnemyGuardStun"] = true
	}
	if sp.SetEnemyDamageStun != nil {
		drop["SkillEstEnemyDamageStun"] = true
	}
	if sp.SetEnemyAttack != nil {
		drop["SkillEstEnemyAtack"] = true
	}
	if sp.SetEnemyAir != nil {
		drop["SkillEstEnemyAir"] = true
	}
	if sp.SetCancelWait != nil {
		drop["SkillEstCancelWait"] = true
	}
	if sp.SetInterval != nil {
		drop["SkillEstInterval"] = true
	}
	if sp.SetCPULevelRate != nil {
		drop["SkillEstCPULevelRate"] = true
	}
	if sp.SetTensionValueRate != nil {
		drop["SkillEstTensionValueRate"] = true
	}
	if sp.SetRange != nil {
		drop["SkillEstRange"] = true
	}

	// Keep SkillBegin and all non-overridden lines, insert patched lines immediately before SkillEnd()
	out := make([]string, 0, len(block)+12)
	for idx, ln := range block {
		if idx == 0 {
			out = append(out, ln)
			continue
		}
		if idx == len(block)-1 {
			// Emit patched directives right before SkillEnd()
			if sp.SetCPUAvailable != nil {
				out = append(out, fmt.Sprintf("\t\tSkillCPU_Available(%t);", *sp.SetCPUAvailable))
			}
			if sp.SetBasePriority != nil {
				out = append(out, fmt.Sprintf("\t\tSkillEstBasePriority(%d);", *sp.SetBasePriority))
			}
			if sp.SetComboPriority != nil {
				out = append(out, fmt.Sprintf("\t\tSkillEstComboPriority(%d);", *sp.SetComboPriority))
			}
			if sp.SetChudan {
				out = append(out, "\t\tSkillEstChudan();")
			}
			if sp.SetGedan {
				out = append(out, "\t\tSkillEstGedan();")
			}
			if sp.SetThrow {
				out = append(out, "\t\tSkillEstThrow();")
			}
			if sp.SetJumpAvoidPriority != nil {
				out = append(out, fmt.Sprintf("\t\tSkillEstJumpAvoidePriority(%d);", *sp.SetJumpAvoidPriority))
			}
			if sp.SetEnemyGuardStun != nil {
				out = append(out, fmt.Sprintf("\t\tSkillEstEnemyGuardStun(%d);", *sp.SetEnemyGuardStun))
			}
			if sp.SetEnemyDamageStun != nil {
				out = append(out, fmt.Sprintf("\t\tSkillEstEnemyDamageStun(%d);", *sp.SetEnemyDamageStun))
			}
			if sp.SetEnemyAttack != nil {
				out = append(out, fmt.Sprintf("\t\tSkillEstEnemyAtack(%d);", *sp.SetEnemyAttack))
			}
			if sp.SetEnemyAir != nil {
				out = append(out, fmt.Sprintf("\t\tSkillEstEnemyAir(%d);", *sp.SetEnemyAir))
			}
			if sp.SetCancelWait != nil {
				out = append(out, fmt.Sprintf("\t\tSkillEstCancelWait(%d, %d);", sp.SetCancelWait[0], sp.SetCancelWait[1]))
			}
			if sp.SetInterval != nil {
				out = append(out, fmt.Sprintf("\t\tSkillEstInterval(%d, %d);", sp.SetInterval[0], sp.SetInterval[1]))
			}
			if sp.SetCPULevelRate != nil {
				out = append(out, fmt.Sprintf("\t\tSkillEstCPULevelRate(%d, %d, %d, %d);",
					sp.SetCPULevelRate[0], sp.SetCPULevelRate[1], sp.SetCPULevelRate[2], sp.SetCPULevelRate[3]))
			}
			if sp.SetTensionValueRate != nil {
				out = append(out, fmt.Sprintf("\t\tSkillEstTensionValueRate(%d, %d, %d, %d);",
					sp.SetTensionValueRate[0], sp.SetTensionValueRate[1], sp.SetTensionValueRate[2], sp.SetTensionValueRate[3]))
			}
			if sp.SetRange != nil {
				out = append(out, fmt.Sprintf("\t\tSkillEstRange(%d, %d, %d, %d, %d, %d);",
					sp.SetRange[0], sp.SetRange[1], sp.SetRange[2], sp.SetRange[3], sp.SetRange[4], sp.SetRange[5]))
			}
			out = append(out, ln) // SkillEnd();
			continue
		}
		if om := reOpcodeName.FindStringSubmatch(ln); om != nil && drop[om[1]] {
			continue
		}
		out = append(out, ln)
	}
	return out
}
