package bbs

import (
	"bytes"
	"fmt"
	"os"
	"strconv"

	"bbcf-ai/internal/bbtools"
)

// ParseBinaryFile parses a BBCF scr_XX.bin file directly using pure-Go internal/bbtools
// (zero external .NET/Python executables required).
func ParseBinaryFile(path string) (*Script, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	return ParseBinary(raw)
}

// ParseBinary decodes raw BBCF scr_XX.bin bytes into a structured *Script
// containing MatchInit skills, TempPriorities, and ActionBegin sprite/chain metadata.
func ParseBinary(raw []byte) (*Script, error) {
	bin, err := bbtools.ParseBinary(raw)
	if err != nil {
		return nil, err
	}

	s := &Script{
		Bin:            bin,
		MatchInitStart: -1,
		MatchInitEnd:   -1,
		SkillByName:    make(map[string]*SkillBlock),
		Actions:        make(map[string]*ActionInfo),
	}

	inMatchInit := false
	var curSkill *SkillBlock
	var curAction *ActionInfo

	for i, ins := range bin.Instructions {
		switch ins.Opcode {
		case bbtools.OpStartSubroutine:
			if name, ok := ins.PayloadStr32(0); ok && name == "MatchInit" && s.MatchInitStart < 0 {
				inMatchInit = true
				s.MatchInitStart = i
			}
			continue
		case bbtools.OpEndSubroutine:
			if inMatchInit {
				s.MatchInitEnd = i
				inMatchInit = false
				curSkill = nil
			}
			continue
		}

		if inMatchInit {
			if ins.Opcode == bbtools.OpMoveRegister {
				name, _ := ins.PayloadStr32(0)
				code, _ := ins.PayloadI32(8) // 32 bytes string = 8 int32s, inputCode is at offset 32
				curSkill = &SkillBlock{
					Name:       name,
					InputCode:  code,
					StartLine:  i,
					Existing:   make(map[string][]string),
					VanillaNum: make(map[string]int),
				}
				continue
			}
			if curSkill != nil {
				if ins.Opcode == bbtools.OpMoveEndRegister {
					curSkill.EndLine = i
					s.Skills = append(s.Skills, curSkill)
					if _, exists := s.SkillByName[curSkill.Name]; !exists {
						s.SkillByName[curSkill.Name] = curSkill
					}
					curSkill = nil
					continue
				}
				switch ins.Opcode {
				case bbtools.OpMoveCondition:
					if v, ok := ins.PayloadI32(0); ok {
						cname := bin.DB.MoveConds[v]
						if cname == "" {
							cname = strconv.Itoa(v)
						}
						curSkill.Conditions = append(curSkill.Conditions, cname)
						if cname == "CD_DEBUG_SKILL" || v == 12412 {
							curSkill.IsDebug = true
						}
					}
				case bbtools.OpMoveInput:
					if v, ok := ins.PayloadI32(0); ok {
						iname := bin.DB.MoveInputs[v]
						if iname == "" {
							iname = strconv.Itoa(v)
						}
						curSkill.Inputs = append(curSkill.Inputs, iname)
					}
				case bbtools.OpSkillChainOnly:
					if v, ok := ins.PayloadI32(0); ok && v != 0 {
						curSkill.ChainOnly = true
					}
				case bbtools.OpSkillEstRange:
					if len(ins.Payload) >= 24 {
						curSkill.HasRange = true
						for k := 0; k < 6; k++ {
							curSkill.RangeVals[k], _ = ins.PayloadI32(k)
						}
					}
				case bbtools.OpMovePriority:
					if v, ok := ins.PayloadI32(0); ok {
						curSkill.VanillaNum["SkillEstBasePriority"] = v
					}
				case bbtools.OpMoveComboPriority:
					if v, ok := ins.PayloadI32(0); ok {
						curSkill.VanillaNum["SkillEstComboPriority"] = v
					}
				case bbtools.OpJumpAvoidPriority:
					if v, ok := ins.PayloadI32(0); ok {
						curSkill.VanillaNum["SkillEstJumpAvoidePriority"] = v
					}
				case bbtools.OpEnemyGuardStunPri:
					if v, ok := ins.PayloadI32(0); ok {
						curSkill.VanillaNum["SkillEstEnemyGuardStun"] = v
					}
				case bbtools.OpEnemyDamageStunPri:
					if v, ok := ins.PayloadI32(0); ok {
						curSkill.VanillaNum["SkillEstEnemyDamageStun"] = v
					}
				case bbtools.OpEnemyAttackPri:
					if v, ok := ins.PayloadI32(0); ok {
						curSkill.VanillaNum["SkillEstEnemyAtack"] = v
					}
				case bbtools.OpEnemyAirbornePri:
					if v, ok := ins.PayloadI32(0); ok {
						curSkill.VanillaNum["SkillEstEnemyAir"] = v
					}
				}
				if spec := bin.DB.Commands[ins.Opcode]; spec != nil {
					curSkill.Existing[spec.Name] = append(curSkill.Existing[spec.Name], spec.Name)
				}
				continue
			}

			if ins.Opcode == bbtools.OpTempPriMultiplier {
				from, ok1 := ins.PayloadStr32(0)
				to, ok2 := ins.PayloadStr32(32)
				pri, ok3 := ins.PayloadI32(16) // byte offset 64 = 16*4
				if ok1 && ok2 && ok3 {
					s.TempPriorities = append(s.TempPriorities, TempPriority{
						From:     from,
						To:       to,
						Priority: pri,
					})
				}
			}
			continue
		}

		// Outside MatchInit: extract ActionBegin sprites and AddChain cancel routes
		switch ins.Opcode {
		case bbtools.OpStartState:
			if name, ok := ins.PayloadStr32(0); ok {
				curAction = &ActionInfo{Name: name}
				s.Actions[name] = curAction
			}
		case bbtools.OpEndState:
			curAction = nil
		case bbtools.OpSprite:
			if curAction != nil {
				if sprite, ok := ins.PayloadStr32(0); ok && sprite != "" {
					curAction.Sprites = append(curAction.Sprites, sprite)
				}
			}
		case bbtools.OpAddChain, bbtools.OpAddFlexChain:
			if curAction != nil {
				if chain, ok := ins.PayloadStr32(0); ok && chain != "" {
					curAction.Chains = append(curAction.Chains, chain)
				}
			}
		}
	}

	if s.MatchInitStart < 0 || s.MatchInitEnd < 0 {
		return nil, fmt.Errorf("MatchInit subroutine not found in binary script")
	}
	return s, nil
}

// ApplyMatchInitPatchBinary patches ONLY instructions inside MatchInit and rebuilds
// a valid scr_XX.bin byte slice directly in pure Go.
// INVARIANT: Every single instruction outside MatchInit keeps its EXACT original bytes!
func (s *Script) ApplyMatchInitPatchBinary(patch *MatchInitPatch) ([]byte, int, int, error) {
	if s.Bin == nil {
		return nil, 0, 0, fmt.Errorf("Script was not parsed from binary; call ParseBinary first")
	}

	skillBlockByStart := make(map[int]*SkillBlock, len(s.Skills))
	for _, sk := range s.Skills {
		skillBlockByStart[sk.StartLine] = sk
	}

	insertTempIdx := -1
	existingTemp := make(map[string]bool)
	for i := s.MatchInitStart; i < s.MatchInitEnd; i++ {
		ins := s.Bin.Instructions[i]
		if ins.Opcode == bbtools.OpTempPriMultiplier {
			from, _ := ins.PayloadStr32(0)
			to, _ := ins.PayloadStr32(32)
			insertTempIdx = i
			existingTemp[from+"->"+to] = true
		}
	}
	if insertTempIdx < 0 && len(s.Skills) > 0 {
		insertTempIdx = s.Skills[len(s.Skills)-1].EndLine
	}

	outInsns := make([]bbtools.Instruction, 0, len(s.Bin.Instructions)+256)
	skillsModified := 0
	edgesAdded := 0

	i := 0
	for i < len(s.Bin.Instructions) {
		if i > s.MatchInitStart && i < s.MatchInitEnd {
			if sk, ok := skillBlockByStart[i]; ok {
				sp := patch.SkillPatches[sk.Name]
				if sp != nil && !sk.IsDebug {
					patched := patchSkillBlockBinary(s.Bin.Instructions[sk.StartLine:sk.EndLine+1], sp)
					outInsns = append(outInsns, patched...)
					skillsModified++
					i = sk.EndLine + 1
					continue
				}
			}

			if patch.ReplaceTempPri && s.Bin.Instructions[i].Opcode == bbtools.OpTempPriMultiplier {
				if i == insertTempIdx {
					for _, tp := range patch.ExtraTempPriority {
						outInsns = append(outInsns, bbtools.EncodeTempPriority(tp.From, tp.To, tp.Priority))
						edgesAdded++
					}
				}
				i++
				continue
			}
		}

		outInsns = append(outInsns, s.Bin.Instructions[i])

		if !patch.ReplaceTempPri && i == insertTempIdx && len(patch.ExtraTempPriority) > 0 {
			for _, tp := range patch.ExtraTempPriority {
				key := tp.From + "->" + tp.To
				if existingTemp[key] {
					continue
				}
				existingTemp[key] = true
				outInsns = append(outInsns, bbtools.EncodeTempPriority(tp.From, tp.To, tp.Priority))
				edgesAdded++
			}
		}
		i++
	}

	rebuilt, err := bbtools.RebuildBinary(&bbtools.BinScript{
		DB:           s.Bin.DB,
		Instructions: outInsns,
	})
	if err != nil {
		return nil, 0, 0, err
	}
	return rebuilt, skillsModified, edgesAdded, nil
}

func patchSkillBlockBinary(block []bbtools.Instruction, sp *SkillPatch) []bbtools.Instruction {
	drop := make(map[uint32]bool)
	if sp.SetCPUAvailable != nil {
		drop[bbtools.OpCPUUsable] = true
	}
	if sp.SetBasePriority != nil {
		drop[bbtools.OpMovePriority] = true
	}
	if sp.SetComboPriority != nil {
		drop[bbtools.OpMoveComboPriority] = true
	}
	if sp.SetChudan {
		drop[bbtools.OpMoveHigh] = true
	}
	if sp.SetGedan {
		drop[bbtools.OpMoveLow] = true
	}
	if sp.SetThrow {
		drop[bbtools.OpMoveThrow] = true
	}
	if sp.SetJumpAvoidPriority != nil {
		drop[bbtools.OpJumpAvoidPriority] = true
	}
	if sp.SetEnemyGuardStun != nil {
		drop[bbtools.OpEnemyGuardStunPri] = true
	}
	if sp.SetEnemyDamageStun != nil {
		drop[bbtools.OpEnemyDamageStunPri] = true
	}
	if sp.SetEnemyAttack != nil {
		drop[bbtools.OpEnemyAttackPri] = true
	}
	if sp.SetEnemyAir != nil {
		drop[bbtools.OpEnemyAirbornePri] = true
	}
	if sp.SetCancelWait != nil {
		drop[bbtools.OpMoveCancellableFrame] = true
	}
	if sp.SetInterval != nil {
		drop[bbtools.OpMoveEstInterval] = true
	}
	if sp.SetCPULevelRate != nil {
		drop[bbtools.OpCPULevel] = true
	}
	if sp.SetTensionValueRate != nil {
		drop[bbtools.OpHeatValuePri] = true
	}
	if sp.SetRange != nil {
		drop[bbtools.OpSkillEstRange] = true
	}

	out := make([]bbtools.Instruction, 0, len(block)+12)
	for idx, ins := range block {
		if idx == 0 {
			out = append(out, ins)
			continue
		}
		if idx == len(block)-1 {
			if sp.SetCPUAvailable != nil {
				v := 0
				if *sp.SetCPUAvailable {
					v = 1
				}
				out = append(out, bbtools.EncodeI32s(bbtools.OpCPUUsable, v))
			}
			if sp.SetBasePriority != nil {
				out = append(out, bbtools.EncodeI32s(bbtools.OpMovePriority, *sp.SetBasePriority))
			}
			if sp.SetComboPriority != nil {
				out = append(out, bbtools.EncodeI32s(bbtools.OpMoveComboPriority, *sp.SetComboPriority))
			}
			if sp.SetChudan {
				out = append(out, bbtools.Instruction{Opcode: bbtools.OpMoveHigh})
			}
			if sp.SetGedan {
				out = append(out, bbtools.Instruction{Opcode: bbtools.OpMoveLow})
			}
			if sp.SetThrow {
				out = append(out, bbtools.Instruction{Opcode: bbtools.OpMoveThrow})
			}
			if sp.SetJumpAvoidPriority != nil {
				out = append(out, bbtools.EncodeI32s(bbtools.OpJumpAvoidPriority, *sp.SetJumpAvoidPriority))
			}
			if sp.SetEnemyGuardStun != nil {
				out = append(out, bbtools.EncodeI32s(bbtools.OpEnemyGuardStunPri, *sp.SetEnemyGuardStun))
			}
			if sp.SetEnemyDamageStun != nil {
				out = append(out, bbtools.EncodeI32s(bbtools.OpEnemyDamageStunPri, *sp.SetEnemyDamageStun))
			}
			if sp.SetEnemyAttack != nil {
				out = append(out, bbtools.EncodeI32s(bbtools.OpEnemyAttackPri, *sp.SetEnemyAttack))
			}
			if sp.SetEnemyAir != nil {
				out = append(out, bbtools.EncodeI32s(bbtools.OpEnemyAirbornePri, *sp.SetEnemyAir))
			}
			if sp.SetCancelWait != nil {
				out = append(out, bbtools.EncodeI32s(bbtools.OpMoveCancellableFrame, sp.SetCancelWait[0], sp.SetCancelWait[1]))
			}
			if sp.SetInterval != nil {
				out = append(out, bbtools.EncodeI32s(bbtools.OpMoveEstInterval, sp.SetInterval[0], sp.SetInterval[1]))
			}
			if sp.SetCPULevelRate != nil {
				out = append(out, bbtools.EncodeI32s(bbtools.OpCPULevel,
					sp.SetCPULevelRate[0], sp.SetCPULevelRate[1], sp.SetCPULevelRate[2], sp.SetCPULevelRate[3]))
			}
			if sp.SetTensionValueRate != nil {
				out = append(out, bbtools.EncodeI32s(bbtools.OpHeatValuePri,
					sp.SetTensionValueRate[0], sp.SetTensionValueRate[1], sp.SetTensionValueRate[2], sp.SetTensionValueRate[3]))
			}
			if sp.SetRange != nil {
				out = append(out, bbtools.EncodeI32s(bbtools.OpSkillEstRange,
					sp.SetRange[0], sp.SetRange[1], sp.SetRange[2], sp.SetRange[3], sp.SetRange[4], sp.SetRange[5]))
			}
			out = append(out, ins) // OpMoveEndRegister
			continue
		}
		if drop[ins.Opcode] {
			continue
		}
		out = append(out, ins)
	}
	return out
}

// VerifyOutsideMatchInitIdenticalBinary proves byte-for-byte that every instruction
// outside MatchInit and every @State name in builtBin matches vanillaBin identically.
func VerifyOutsideMatchInitIdenticalBinary(vanillaScr, builtScr *Script) (bool, int) {
	if vanillaScr.Bin == nil || builtScr.Bin == nil {
		return false, 0
	}
	if len(vanillaScr.Bin.States) != len(builtScr.Bin.States) {
		return false, len(builtScr.Bin.States)
	}
	for i := range vanillaScr.Bin.States {
		if vanillaScr.Bin.States[i].Name != builtScr.Bin.States[i].Name {
			return false, len(builtScr.Bin.States)
		}
	}

	vPre := vanillaScr.Bin.Instructions[:vanillaScr.MatchInitStart]
	bPre := builtScr.Bin.Instructions[:builtScr.MatchInitStart]
	if !insnsEqual(vPre, bPre) {
		return false, len(builtScr.Bin.States)
	}

	vPost := vanillaScr.Bin.Instructions[vanillaScr.MatchInitEnd+1:]
	bPost := builtScr.Bin.Instructions[builtScr.MatchInitEnd+1:]
	if !insnsEqual(vPost, bPost) {
		return false, len(builtScr.Bin.States)
	}
	return true, len(builtScr.Bin.States)
}

func insnsEqual(a, b []bbtools.Instruction) bool {
	if len(a) != len(b) {
		return false
	}
	for i := range a {
		if a[i].Opcode != b[i].Opcode || !bytes.Equal(a[i].Payload, b[i].Payload) {
			return false
		}
	}
	return true
}
