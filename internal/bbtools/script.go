package bbtools

import (
	"bytes"
	"encoding/binary"
	"encoding/hex"
	"fmt"
	"math"
	"strconv"
	"strings"
)

// Opcode constants verified against MorphRed/BBTools-py3 command_db.json and BBCF.exe via zword.
const (
	OpStartState                 uint32 = 0
	OpEndState                   uint32 = 1
	OpSprite                     uint32 = 2
	OpIf                         uint32 = 4
	OpEndIf                      uint32 = 5
	OpLabel                      uint32 = 6
	OpGotoLabel                  uint32 = 7
	OpStartSubroutine            uint32 = 8
	OpEndSubroutine              uint32 = 9
	OpCallSubroutine             uint32 = 10
	OpUpon                       uint32 = 15
	OpEndUpon                    uint32 = 16
	OpGotoLabelIf                uint32 = 18
	OpEnterState                 uint32 = 21
	OpOperateTwoOperands         uint32 = 40
	OpStoreValue                 uint32 = 41
	OpIfNot                      uint32 = 54
	OpEndIfNot                   uint32 = 55
	OpElse                       uint32 = 56
	OpEndElse                    uint32 = 57
	OpAddPosXRelative            uint32 = 1002
	OpSetPosY                    uint32 = 1006
	OpAddPosY                    uint32 = 1007
	OpSetSpeedXRelative          uint32 = 1013
	OpAddSpeedXRelative          uint32 = 1015
	OpSetSpeedY                  uint32 = 1020
	OpAddSpeedY                  uint32 = 1021
	OpSetGravity                 uint32 = 1035
	OpAddGravity                 uint32 = 1036
	OpRefreshHit                 uint32 = 2000
	OpEndAttack                  uint32 = 2001
	OpNoAttackDuringSprite       uint32 = 2002
	OpNoAttackDuringAction       uint32 = 2003
	OpAtkDefSpecProj             uint32 = 2010
	OpAtkDefSuperProj            uint32 = 2011
	OpAtkDefAstralProj           uint32 = 2012
	OpMaxObjectHits              uint32 = 2056
	OpHeatChange                 uint32 = 2058
	OpRecovery                   uint32 = 2060
	OpCreateObject               uint32 = 4000
	OpAttackType                 uint32 = 9001
	OpAttackLevel                uint32 = 9002
	OpDamage                     uint32 = 9003
	OpResetDamage                uint32 = 9004
	OpAirPushbackX               uint32 = 9070
	OpAirPushbackY               uint32 = 9082
	OpResetAirPushbackY          uint32 = 9083
	OpGravityOnHit               uint32 = 9094
	OpResetGravityOnHit          uint32 = 9095
	OpStagger                    uint32 = 9130
	OpResetStagger               uint32 = 9131
	OpCHStagger                  uint32 = 9132 // CHStagger(i): counter-hit stagger duration override
	OpResetCHStagger             uint32 = 9133
	OpCrumple                    uint32 = 9142
	OpResetCrumple               uint32 = 9143
	OpCHCrumple                  uint32 = 9144 // CHCrumple(i): counter-hit crumple duration override
	OpResetCHCrumple             uint32 = 9145
	OpHitstun                    uint32 = 9154
	OpCHHitstun                  uint32 = 9156 // CHHitstun(i): counter-hit hitstun override
	OpCHHitstunReset             uint32 = 9157
	OpAirUntechableTime          uint32 = 9166
	OpCHAirUntechableTime        uint32 = 9168 // CHAirUntechableTime(i): counter-hit untechable override
	OpCHAirUntechableReset       uint32 = 9169
	OpWallbounce                 uint32 = 9178
	OpResetWallbounce            uint32 = 9179
	OpCHWallbounce               uint32 = 9180 // CHWallbounce(i): counter-hit wallbounce override
	OpResetCHWallbounce          uint32 = 9181
	OpGroundbounce               uint32 = 9190
	OpResetGroundbounce          uint32 = 9191
	OpCHGroundbounce             uint32 = 9192 // CHGroundbounce(i): counter-hit groundbounce override
	OpResetCHGroundbounce        uint32 = 9193
	OpPushback                   uint32 = 9214
	OpFreezeTime                 uint32 = 9262
	OpAttackP1                   uint32 = 9274
	OpAttackP2                   uint32 = 9286
	OpHardKnockdown              uint32 = 9310
	OpResetHardKnockdown         uint32 = 9311
	OpCHHardKnockdown            uint32 = 9312 // CHHardKnockdown(i): counter-hit hard-knockdown override
	OpResetCHHardKnockdown       uint32 = 9313
	OpGroundedHitReaction        uint32 = 9322
	OpResetGroundedHitReaction   uint32 = 9323
	OpCHGroundedHitReaction      uint32 = 9324 // CHGroundedHitReaction(i): counter-hit grounded reaction override
	OpResetCHGroundedHitReaction uint32 = 9325
	OpAirHitReaction             uint32 = 9334
	OpResetAirHitReaction        uint32 = 9335
	OpCHAirHitReaction           uint32 = 9336 // CHAirHitReaction(i): counter-hit air reaction override
	OpResetCHAirHitReaction      uint32 = 9337
	OpDamageMultiplier           uint32 = 10000
	OpBlockstun                  uint32 = 11028 // CharData+0x4C0 override (vtab+0x828 = 0x58e6e0)
	OpAirBlockstun               uint32 = 11029 // vtab+0x82C = 0x58de80
	OpGuardCrushTime             uint32 = 11030 // CharData+0x4C8 override (vtab+0x830 = 0x58e6a0)
	OpChipPercentage             uint32 = 11031 // CharData+0x4CC override (vtab+0x834 = 0x58e8c0)
	OpAttackLowAttr              uint32 = 11035 // CharData+0x4EA
	OpAttackHighAttr             uint32 = 11036 // CharData+0x4EB
	OpAttackAirAttr              uint32 = 11037 // CharData+0x4EC (0 = air-blockable, >0 = air-unblockable)
	OpAttackIgnoresBurst         uint32 = 11044 // CharData+0x4F8 (vtab+0x864 = 0x58e820)
	OpEnterStateIfThrow          uint32 = 11047
	OpGuardCrush                 uint32 = 11087
	OpSameMoveProration          uint32 = 11089
	OpMinimumDamage              uint32 = 11091
	OpSingleProration            uint32 = 11092
	OpRestand                    uint32 = 11094
	OpComboRate                  uint32 = 12017
	OpStarterRating              uint32 = 12051
	OpMoveRegister               uint32 = 14001 // SkillBegin(name[32], inputCode)
	OpMoveEndRegister            uint32 = 14002 // SkillEnd()
	OpMoveCondition              uint32 = 14003 // SkillAddCondition(cond)
	OpNeutralOnly                uint32 = 14004 // NeutralOnly(bool)
	OpSkillChainOnly             uint32 = 14005 // SkillChainOnly(bool) / FollowupOnly
	OpMoveType                   uint32 = 14009 // MoveType(t)
	OpMoveInput                  uint32 = 14012 // SkillAddInput(input)
	OpCallState                  uint32 = 14013 // CallState(name[32])
	OpSkillEstRange              uint32 = 14015 // SkillEstRange(xmin, xmax, ymin, ymax, inRate, outRate)
	OpMoveDisallowSame           uint32 = 14020 // MoveDisallowSameSkill(bool)
	OpMoveMaxChain               uint32 = 14022 // MoveMaxChain(n)
	OpMoveConditionFunc          uint32 = 14024 // MoveConditionFunction(name[32])
	OpSharedGatling              uint32 = 14027 // SharedGatling(name[32])
	OpHitstunCancelOnly          uint32 = 14030 // HitstunCancelOnly(bool)
	OpStylishModeCancels         uint32 = 14049 // StylishModeCancels(from[32], to[32], cond, val)
	OpAddFlexChain               uint32 = 14068 // WhiffCancel / AddFlexChain(name[32])
	OpAddChain                   uint32 = 14069 // HitOrBlockCancel / AddChain(name[32])
	OpCancelBufferStart          uint32 = 14070 // CancelBufferStart(name[32]) — late gatling input buffer
	OpCancelEntryStart           uint32 = 14072 // CancelEntryStart(name[32]) — late gatling entry
	OpHitOrBlockJumpCancel       uint32 = 14078 // HitOrBlockJumpCancel(bool)
	OpHitOrBlockSpecCancel       uint32 = 14079 // HitOrBlockSpecialCancel(bool)
	OpHitCancel                  uint32 = 14080 // HitCancel(name[32])
	OpHitJumpCancel              uint32 = 14081 // HitJumpCancel(bool)
	OpHitSpecialCancel           uint32 = 14082 // HitSpecialCancel(bool)
	OpGroundSpecCancel           uint32 = 14086 // GroundHitOrBlockSpecialCancel(bool)
	OpGroundHitSpecCancel        uint32 = 14087 // GroundHitSpecialCancel(bool)
	OpCPUUsable                  uint32 = 15000 // SkillSetCPUAvailable(bool)
	OpCPUAddFlag                 uint32 = 15001 // CPUAddFlag(a, b, c)
	OpPlayerUsable               uint32 = 15002 // SkillSetPlayerAvailable(bool)
	OpMovePriority               uint32 = 15005 // SkillEstBasePriority(pri)
	OpMoveComboPriority          uint32 = 15006 // SkillEstComboPriority(pri)
	OpMoveAttackFrame            uint32 = 15007 // SkillEstAtackFrame(frame)
	OpMoveHigh                   uint32 = 15008 // SkillEstChudan()
	OpMoveLow                    uint32 = 15009 // SkillEstGedan()
	OpMoveThrow                  uint32 = 15010 // SkillEstThrow()
	OpJumpAvoidPriority          uint32 = 15011 // SkillEstJumpAvoidePriority(pri)
	OpEnemyGuardStunPri          uint32 = 15012 // SkillEstEnemyGuardStun(pri)
	OpEnemyDamageStunPri         uint32 = 15013 // SkillEstEnemyDamageStun(pri)
	OpEnemyAttackPri             uint32 = 15014 // SkillEstEnemyAtack(pri)
	OpMoveCancellableFrame       uint32 = 15015 // SkillEstCancelWait(min, max)
	OpMoveHoldTime               uint32 = 15016 // SkillEstHoldWait(a, b, c)
	OpMoveEstInterval            uint32 = 15017 // SkillEstInterval(min, max)
	OpCPULevel                   uint32 = 15020 // SkillEstCPULevelRate(a, b, c, d)
	OpEnemyAirbornePri           uint32 = 15021 // SkillEstEnemyAir(pri)
	OpHeatValuePri               uint32 = 15022 // SkillEstTensionValueRate(a, b, c, d)
	OpMoveTarget                 uint32 = 15023 // SkillEstTarget(t)
	OpTempPriMultiplier          uint32 = 15024 // SkillEstExTempPriority(from[32], to[32], pri)
	OpTempPriMultInterval        uint32 = 15025 // SkillEstExInterval(5 ints)
	OpAtkDefStandNormal          uint32 = 17000
	OpAtkDefAirNormal            uint32 = 17001
	OpAtkDefStandSpecial         uint32 = 17002
	OpAtkDefAirSpecial           uint32 = 17003
	OpAtkDefStandSuper           uint32 = 17004
	OpAtkDefAirSuper             uint32 = 17005
	OpAtkDefCrouchNormal         uint32 = 17006
	OpAtkDefGroundThrow          uint32 = 17007
	OpAtkDefAirThrow             uint32 = 17008
	OpAtkDefGrab                 uint32 = 17011
	OpAtkDefThrow                uint32 = 17012
	OpAtkDefSweep                uint32 = 17016
	OpAtkDefAstral               uint32 = 17017
	OpAtkDefAirAstral            uint32 = 17018
	OpAtkDefGuardCrush           uint32 = 17020
	OpInvincibility              uint32 = 22007 // CharData+0x998 bit 0x0002 (0x597010)
	OpAttrInvincibility          uint32 = 22019 // CharData+0x998 bits 0x08/0x10/0x20/0x80000/0x40 (0x597030)
	OpGuardPoint                 uint32 = 22020 // CharData+0x99C (0x5973c0)
	OpStrikeProjInv              uint32 = 22022 // CharData+0x998 bit 0x0080 (0x5972c0)
	OpProjectileInvincibility    uint32 = 22023 // CharData+0x998 bit 0x0100 (0x597350)
	OpBurstInvincibility         uint32 = 22026 // CharData+0x998 bit 0x0200 (0x5970e0)
	OpHighInvincibility          uint32 = 22027 // CharData+0x998 bit 0x0400 (0x597250)
	OpMidInvincibility           uint32 = 22028 // CharData+0x998 bit 0x0800 (0x597150)
	OpLowInvincibility           uint32 = 22029 // CharData+0x998 bit 0x1000 (0x5971c0)
	OpThrowInvincibility         uint32 = 22033 // CharData+0x998 bit 0x8000 (0x597290)
	OpAirAttackInvincibility     uint32 = 22034 // CharData+0x998 bit 0x10000 (0x5970b0)
	OpAttackOff                  uint32 = 23027
	OpSendSignal                 uint32 = 23029
)

// StateHeaderEntry is one 0x24-byte header table record for a top-level @State (opcode 0).
type StateHeaderEntry struct {
	Name   string
	Offset uint32
}

// Instruction is a single BBCF bytecode command with its exact original payload bytes.
// Storing exact Payload preserves 100% bit-exact fidelity for every untouched instruction.
type Instruction struct {
	Opcode  uint32
	Payload []byte
}

// BinScript is a fully parsed BBCF scr_XX.bin bytecode script.
type BinScript struct {
	DB           *DB
	States       []StateHeaderEntry
	Instructions []Instruction
}

// ParseBinary decodes a BBCF scr_XX.bin byte slice using the embedded command_db.json.
func ParseBinary(data []byte) (*BinScript, error) {
	db, err := DefaultDB()
	if err != nil {
		return nil, err
	}
	if len(data) < 4 {
		return nil, fmt.Errorf("script too small (%d bytes)", len(data))
	}

	stateCount := binary.LittleEndian.Uint32(data[0:4])
	headerEnd := 4 + int(stateCount)*0x24
	if headerEnd > len(data) {
		return nil, fmt.Errorf("invalid stateCount %d (headerEnd %d > len %d)", stateCount, headerEnd, len(data))
	}

	states := make([]StateHeaderEntry, stateCount)
	for i := 0; i < int(stateCount); i++ {
		off := 4 + i*0x24
		states[i] = StateHeaderEntry{
			Name:   ReadFixedString(data[off : off+32]),
			Offset: binary.LittleEndian.Uint32(data[off+32 : off+36]),
		}
	}

	var insns []Instruction
	pos := headerEnd
	for pos < len(data) {
		if pos+4 > len(data) {
			return nil, fmt.Errorf("truncated opcode at offset 0x%X (remaining %d bytes)", pos, len(data)-pos)
		}
		op := binary.LittleEndian.Uint32(data[pos : pos+4])
		pos += 4

		spec, ok := db.Commands[op]
		if !ok {
			return nil, fmt.Errorf("unknown BBScript opcode %d (0x%X) at offset 0x%X", op, op, pos-4)
		}
		if pos+spec.PayloadSize > len(data) {
			return nil, fmt.Errorf("truncated payload for opcode %d (%s) at offset 0x%X: need %d, have %d",
				op, spec.Name, pos-4, spec.PayloadSize, len(data)-pos)
		}
		var payload []byte
		if spec.PayloadSize > 0 {
			payload = make([]byte, spec.PayloadSize)
			copy(payload, data[pos:pos+spec.PayloadSize])
			pos += spec.PayloadSize
		}
		insns = append(insns, Instruction{Opcode: op, Payload: payload})
	}

	return &BinScript{
		DB:           db,
		States:       states,
		Instructions: insns,
	}, nil
}

// RebuildBinary serializes BinScript back into a valid BBCF scr_XX.bin byte slice,
// recalculating every @State (opcode 0) offset in the header table cleanly.
func RebuildBinary(s *BinScript) ([]byte, error) {
	// First pass: collect all @State entries and their byte offsets from dataStart.
	var stateEntries []StateHeaderEntry
	var body bytes.Buffer
	for _, ins := range s.Instructions {
		if ins.Opcode == OpStartState {
			if len(ins.Payload) < 32 {
				return nil, fmt.Errorf("opcode 0 (startState) payload too short (%d bytes)", len(ins.Payload))
			}
			stateEntries = append(stateEntries, StateHeaderEntry{
				Name:   ReadFixedString(ins.Payload[:32]),
				Offset: uint32(body.Len()),
			})
		}
		var opBuf [4]byte
		binary.LittleEndian.PutUint32(opBuf[:], ins.Opcode)
		body.Write(opBuf[:])
		if len(ins.Payload) > 0 {
			body.Write(ins.Payload)
		}
	}

	out := bytes.NewBuffer(make([]byte, 0, 4+len(stateEntries)*0x24+body.Len()))
	var cntBuf [4]byte
	binary.LittleEndian.PutUint32(cntBuf[:], uint32(len(stateEntries)))
	out.Write(cntBuf[:])

	for _, st := range stateEntries {
		out.Write(WriteFixedString(st.Name, 32))
		var offBuf [4]byte
		binary.LittleEndian.PutUint32(offBuf[:], st.Offset)
		out.Write(offBuf[:])
	}
	out.Write(body.Bytes())
	return out.Bytes(), nil
}

// ReadFixedString reads a null-terminated ASCII/UTF-8 string from a fixed-size byte slice.
func ReadFixedString(b []byte) string {
	if idx := bytes.IndexByte(b, 0); idx >= 0 {
		return string(b[:idx])
	}
	return string(b)
}

// WriteFixedString encodes s into a fixed-length zero-padded byte slice.
func WriteFixedString(s string, size int) []byte {
	buf := make([]byte, size)
	copy(buf, []byte(s))
	return buf
}

// EncodeI32s constructs an Instruction with N little-endian int32 arguments.
func EncodeI32s(opcode uint32, vals ...int) Instruction {
	buf := make([]byte, len(vals)*4)
	for i, v := range vals {
		binary.LittleEndian.PutUint32(buf[i*4:], uint32(int32(v)))
	}
	return Instruction{Opcode: opcode, Payload: buf}
}

// EncodeTempPriority constructs opcode 15024 (SkillEstExTempPriority: 32s, 32s, i32).
func EncodeTempPriority(from, to string, priority int) Instruction {
	buf := make([]byte, 68)
	copy(buf[0:32], WriteFixedString(from, 32))
	copy(buf[32:64], WriteFixedString(to, 32))
	binary.LittleEndian.PutUint32(buf[64:68], uint32(int32(priority)))
	return Instruction{Opcode: OpTempPriMultiplier, Payload: buf}
}

// PayloadI32 reads the k-th int32 from an instruction payload.
func (ins Instruction) PayloadI32(k int) (int, bool) {
	off := k * 4
	if off+4 > len(ins.Payload) {
		return 0, false
	}
	return int(int32(binary.LittleEndian.Uint32(ins.Payload[off : off+4]))), true
}

// PayloadStr32 reads a 32-byte string starting at byte offset off.
func (ins Instruction) PayloadStr32(off int) (string, bool) {
	if off+32 > len(ins.Payload) {
		return "", false
	}
	return ReadFixedString(ins.Payload[off : off+32]), true
}

// FormatReadable formats BinScript into human-readable BBTools-style text
// (Go equivalent of MorphRed/BBTools-py3 BBCF_Script_Parser.py output).
func FormatReadable(s *BinScript) string {
	var b strings.Builder
	indent := 0
	writeIndent := func(n int) {
		for i := 0; i < n; i++ {
			b.WriteString("    ")
		}
	}

	for _, ins := range s.Instructions {
		spec := s.DB.Commands[ins.Opcode]
		name := fmt.Sprintf("Unknown%d", ins.Opcode)
		if spec != nil {
			name = spec.Name
		}

		// Dedent on block closers
		switch ins.Opcode {
		case OpEndState, OpEndSubroutine, OpMoveEndRegister, 5, 18, 57: // endState, endSubroutine, endRegister, endIf, endUpon, endElse
			if indent > 0 {
				indent--
			}
		}

		switch ins.Opcode {
		case OpStartState:
			stName, _ := ins.PayloadStr32(0)
			fmt.Fprintf(&b, "@State\ndef %s():\n", stName)
			indent = 1
			continue
		case OpEndState:
			b.WriteString("\n")
			indent = 0
			continue
		case OpStartSubroutine:
			subName, _ := ins.PayloadStr32(0)
			fmt.Fprintf(&b, "@Subroutine\ndef %s():\n", subName)
			indent = 1
			continue
		case OpEndSubroutine:
			b.WriteString("\n")
			indent = 0
			continue
		}

		writeIndent(indent)
		args := formatArgs(s.DB, ins, spec)
		fmt.Fprintf(&b, "%s(%s)\n", name, strings.Join(args, ", "))

		// Indent on block openers
		switch ins.Opcode {
		case OpMoveRegister, 4, 17, 54, 56: // Move_Register, If, Upon, IfNot, Else
			indent++
		}
	}
	return b.String()
}

func formatArgs(db *DB, ins Instruction, spec *CommandSpec) []string {
	if spec == nil || len(spec.Fields) == 0 {
		if len(ins.Payload) == 0 {
			return nil
		}
		return []string{fmt.Sprintf("hex:%s", hex.EncodeToString(ins.Payload))}
	}
	args := make([]string, 0, len(spec.Fields))
	off := 0
	for idx, f := range spec.Fields {
		if off+f.Size > len(ins.Payload) {
			break
		}
		chunk := ins.Payload[off : off+f.Size]
		off += f.Size
		switch f.Kind {
		case FieldStr:
			args = append(args, strconv.Quote(ReadFixedString(chunk)))
		case FieldI32:
			v := int(int32(binary.LittleEndian.Uint32(chunk)))
			if ins.Opcode == OpMoveCondition {
				if cname, ok := db.MoveConds[v]; ok {
					args = append(args, cname)
					continue
				}
			}
			if (ins.Opcode == OpMoveInput || (ins.Opcode == OpMoveRegister && idx == 1)) && db.MoveInputs[v] != "" {
				args = append(args, db.MoveInputs[v])
				continue
			}
			if spec.Hex {
				args = append(args, fmt.Sprintf("0x%X", uint32(int32(v))))
			} else {
				args = append(args, strconv.Itoa(v))
			}
		case FieldU32:
			v := binary.LittleEndian.Uint32(chunk)
			if spec.Hex {
				args = append(args, fmt.Sprintf("0x%X", v))
			} else {
				args = append(args, strconv.FormatUint(uint64(v), 10))
			}
		case FieldI16:
			v := int(int16(binary.LittleEndian.Uint16(chunk)))
			args = append(args, strconv.Itoa(v))
		case FieldU16:
			v := binary.LittleEndian.Uint16(chunk)
			args = append(args, strconv.FormatUint(uint64(v), 10))
		case FieldI8:
			args = append(args, strconv.Itoa(int(int8(chunk[0]))))
		case FieldU8:
			args = append(args, strconv.Itoa(int(chunk[0])))
		case FieldF32:
			fv := math.Float32frombits(binary.LittleEndian.Uint32(chunk))
			args = append(args, strconv.FormatFloat(float64(fv), 'g', -1, 32))
		case FieldRaw:
			args = append(args, fmt.Sprintf("hex:%s", hex.EncodeToString(chunk)))
		}
	}
	return args
}
