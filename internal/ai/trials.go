package ai

import (
	"encoding/binary"
	"fmt"
	"path/filepath"
	"strings"

	"bbcf-ai/internal/pac"
)

// A lesson's success conditions describe the move credited with the hit.
// This can be a child entity (e.g. Celica's MinervaAtk5B), not the player state.
type trial struct {
	sample, starter, credit string
	target                  int // standing, crouching, or airborne opponent
	heat, hits              int
	inputs                  []uint16 // relative to the side where the recording starts
}

func eventSection(data []byte, off, stride int) ([]byte, error) {
	start := uint64(binary.LittleEndian.Uint32(data[off:]))
	size := uint64(binary.LittleEndian.Uint32(data[off+4:])) * uint64(stride)
	if start+size > uint64(len(data)) {
		return nil, fmt.Errorf("challenge EVT section at %d extends past EOF", off)
	}
	return data[start : start+size], nil
}

// EVT has a table of 16-word instructions and a table of (offset,length)
// string descriptors. Interpret string indices only for string operands.
func lessonTrials(data []byte) ([]trial, error) {
	if len(data) < 64 || string(data[:4]) != "EVT\x00" || binary.LittleEndian.Uint32(data[4:]) != 1000 {
		return nil, fmt.Errorf("unsupported challenge EVT header")
	}
	commands, err := eventSection(data, 16, 64)
	if err != nil {
		return nil, err
	}
	descriptors, err := eventSection(data, 32, 16)
	if err != nil {
		return nil, err
	}
	pool, err := eventSection(data, 48, 1)
	if err != nil {
		return nil, err
	}
	names := make([]string, 0, len(descriptors)/16)
	for len(descriptors) > 0 {
		s := uint64(binary.LittleEndian.Uint32(descriptors))
		n := uint64(binary.LittleEndian.Uint32(descriptors[4:]))
		if s+n > uint64(len(pool)) {
			return nil, fmt.Errorf("invalid challenge EVT string")
		}
		names = append(names, string(pool[s:s+n]))
		descriptors = descriptors[16:]
	}
	var result []trial
	var t trial
	var eligible, first bool
	for len(commands) > 0 {
		command := commands[:64]
		commands = commands[64:]
		arg := func(i int) uint32 { return binary.LittleEndian.Uint32(command[4*i:]) }
		text := func(i int) string {
			if uint64(arg(i)) >= uint64(len(names)) {
				return ""
			}
			return names[arg(i)]
		}
		switch text(0) {
		case "EventHead":
			t = trial{heat: -1, target: -1}
			first = true
			eligible = strings.HasSuffix(text(1), "_00") || strings.HasSuffix(text(1), "_01")
		case "Btl_SuccessComboSet":
			if first {
				t.starter = trialStarter(text(2), text(3))
				t.credit = text(3)
				eligible = eligible && text(1) == "HIT" && t.starter != "" && t.credit != "" && len(t.credit) <= 32
				first = false
			}
			if text(1) == "HIT" {
				t.hits++
			}
			if text(2) == "CLG0032_CMN" { // Overdrive availability is independent of Heat.
				eligible = false
			}
		case "Btl_SetPlayerSample":
			t.sample = text(1)
		case "Btl_HeatSet":
			t.heat = int(arg(1))
		case "Btl_EnemyStatus":
			switch text(1) {
			case "STAND":
				t.target = 0
			case "CROUCH":
				t.target = 1
			case "JUMP":
				t.target = 2
			default:
				t.target = -1
			}
		case "Btl_EnemyEnable":
			eligible = eligible && text(1) == "ON" && text(2) == "OFF"
		case "Btl_AllClearFigure", "Btl_SetLessonType", "Btl_TitleText", "Btl_HpSet", "Btl_WaitCamMove", "Wait":
		case "EventEnd":
			if eligible && t.target >= 0 && t.hits >= 2 && t.sample != "" && t.heat >= 0 && t.heat <= 100 {
				result = append(result, t)
			}
			eligible = false
		default:
			// Corner, forced counterhit, special stocks, coach recordings, etc.
			eligible = false
		}
	}
	return result, nil
}

func trialStarter(label, hit string) string {
	const prefix = "NmlAtk"
	if len(hit) == len(prefix)+2 && strings.HasPrefix(hit, prefix) {
		if _, _, ok := parseNormalDirBtn(hit[len(prefix):]); ok {
			return hit
		}
	}
	// The command-list labels identify the player's button for puppet and projectile hits.
	const buttons = "ABCD"
	for row, dir := range []string{"5", "2", "6", "4"} {
		for col := range buttons {
			if label == fmt.Sprintf("CLG%04d_CMN", 3+row*4+col) {
				return prefix + dir + buttons[col:col+1]
			}
		}
	}
	if label == "CLG0019_CMN" {
		return "NmlAtk3C"
	}
	return ""
}

// Player samples are one little-endian packed pad word per frame, plus a
// trailing zero byte. Strip the approach and end-of-demonstration idle time.
func trialInputs(data []byte, dir, button int) ([]uint16, error) {
	if len(data) < 5 || len(data)%4 != 1 || data[len(data)-1] != 0 {
		return nil, fmt.Errorf("invalid sample size")
	}
	var result []uint16
	lastAttack := 0
	for i := 0; i+4 <= len(data); i += 4 {
		word := binary.LittleEndian.Uint32(data[i:])
		d := int(word & 15)
		if word > 255 || d < 1 || d > 9 { // non-battle/system input
			return nil, nil
		}
		if len(result) == 0 {
			if d >= 7 { // requires an airborne approach
				return nil, nil
			}
			if word&240 == 0 {
				continue
			}
			if int(word&240) != button || !(d == dir || dir == 2 && (d == 1 || d == 3) || dir == 5 && (d == 4 || d == 6)) {
				return nil, nil
			}
		}
		result = append(result, uint16(word))
		if word&240 != 0 {
			lastAttack = len(result)
		}
	}
	if lastAttack < 2 {
		return nil, nil
	}
	return result[:min(len(result), lastAttack+1)], nil
}

func loadTrials(gameDir, code string) ([]trial, error) {
	root := filepath.Join(gameDir, "data", "Challenge")
	events, err := pac.ParseFile(filepath.Join(root, "Event", "ChaScr_"+code+".pac"))
	if err != nil {
		return nil, err
	}
	samples, err := pac.ParseFile(filepath.Join(root, "Sample", "ChaSam_"+code+"_pl.pac"))
	if err != nil {
		return nil, err
	}
	var result []trial
	for _, lesson := range events.Entries {
		trials, err := lessonTrials(lesson.Data)
		if err != nil {
			return nil, fmt.Errorf("%s: %w", lesson.Name, err)
		}
		for _, t := range trials {
			sample, ok := samples.FindEntry(t.sample)
			if !ok {
				return nil, fmt.Errorf("%s: missing sample %s", lesson.Name, t.sample)
			}
			dir, btn, _ := parseNormalDirBtn(strings.TrimPrefix(t.starter, "NmlAtk"))
			t.inputs, err = trialInputs(sample.Data, dir, btn)
			if err != nil {
				return nil, fmt.Errorf("%s: %w", t.sample, err)
			}
			if len(t.inputs) > 0 {
				result = append(result, t)
			}
		}
	}
	return result, nil
}
