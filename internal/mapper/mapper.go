// Package mapper links Dustloop move inputs (numpad notation) to BBCF BBScript SkillBegin
// names and computes per-skill hitbox reach envelopes from .jonbin collision data.
package mapper

import (
	"encoding/json"
	"math"
	"os"
	"path/filepath"
	"strings"

	"bbcf-ai/internal/bbs"
	"bbcf-ai/internal/dustloop"
	"bbcf-ai/internal/jonbin"
)

// SkillMapping connects one BBScript skill to its Dustloop frame data and jonbin reach.
type SkillMapping struct {
	SkillName       string           `json:"skill_name"`
	InferredInput   string           `json:"inferred_input"`
	DustloopInput   string           `json:"dustloop_input,omitempty"`
	DustloopName    string           `json:"dustloop_name,omitempty"`
	Move            *dustloop.Move   `json:"move,omitempty"`
	IsAir           bool             `json:"is_air"`
	RequiresTension int              `json:"requires_tension"` // 0, 50, or 100
	HasHitbox       bool             `json:"has_hitbox"`
	ReachMinX       int              `json:"reach_min_x,omitempty"` // BBCF SkillEstRange units (1000 = ~1 jonbin px)
	ReachMaxX       int              `json:"reach_max_x,omitempty"`
	ReachMinY       int              `json:"reach_min_y,omitempty"`
	ReachMaxY       int              `json:"reach_max_y,omitempty"`
	CancelTargets   []string         `json:"cancel_targets,omitempty"`
	VanillaRange    *[6]int          `json:"vanilla_range,omitempty"`
}

// CharacterMap holds all resolved mappings for one character.
type CharacterMap struct {
	Code           string                   `json:"code"`
	WikiName       string                   `json:"wiki_name"`
	Skills         map[string]*SkillMapping `json:"skills"`
	InputToSkill   map[string]string        `json:"input_to_skill"`
	UnmappedInputs []string                 `json:"unmapped_inputs,omitempty"`
}

var (
	dirNames = map[int]string{
		0: "1", 1: "2", 2: "3", 3: "4", 4: "5", 5: "6", 6: "7", 7: "8", 8: "9",
		9: "j.1", 10: "j.2", 11: "j.3", 12: "j.4", 13: "j.5", 14: "j.6", 15: "j.7", 16: "j.8", 17: "j.9",
	}
	btnNames = map[int]string{1: "A", 2: "B", 3: "C", 4: "D"}

	motionEnumToNumpad = map[string]string{
		"INP_HADOU":        "236",
		"INP_HADOU_EASY":   "236",
		"INP_HADOU_FAST":   "236",
		"INP_SYOURYU":      "623",
		"INP_SYOURYU_LONG": "623",
		"INP_TATSUMAKI":    "214",
		"INP_TATSUMAKI_EASY": "214",
		"INP_TATSUMAKI_FAST": "214",
		"INP_YOGA":         "41236",
		"INP_YOGA_EASY":    "41236",
		"INP_GYAKUSYOURYU": "421",
		"INP_GYAKUYOGA":    "63214",
		"INP_GYAKU_YOGA_EASY": "63214",
		"INP_HADOUX2":      "236236",
		"INP_HADOUX2_FAST": "236236",
		"INP_TATSUMAKIX2":  "214214",
		"INP_YOGAX2":       "4123641236",
		"INP_GYAKUYOGAX2":  "6321463214",
		"INP_1632143":      "632146",
		"INP_22":           "22",
		"INP_22QUICK":      "22",
		"INP_632146":       "632146",
		"INP_412364":       "412364",
		"INP_2141236":      "2141236",
		"INP_2363214":      "2363214",
		"INP_BACKTAMEFRONT": "[4]6",
		"INP_DOWNTAMEUP":   "[2]8",
		// MorphRed/BBTools-py3 named_values/move_inputs.json tokens:
		"INPUT_236":            "236",
		"INPUT_LENIENT_236":    "236",
		"INPUT_STRICT_236":     "236",
		"INPUT_214":            "214",
		"INPUT_LENIENT_214":    "214",
		"INPUT_STRICT_214":     "214",
		"INPUT_623":            "623",
		"INPUT_LENIENT_623":    "623",
		"INPUT_421":            "421",
		"INPUT_LENIENT_421":    "421",
		"INPUT_41236":          "41236",
		"INPUT_LENIENT_41236":  "41236",
		"INPUT_63214":          "63214",
		"INPUT_LENIENT_63214":  "63214",
		"INPUT_236236":         "236236",
		"INPUT_STRICT_236236":  "236236",
		"INPUT_214214":         "214214",
		"INPUT_632146":         "632146",
		"INPUT_632146or632143": "632146",
		"INPUT_641236":         "641236",
		"INPUT_2141236":        "2141236",
		"INPUT_2363214":        "2363214",
		"INPUT_22":             "22",
		"INPUT_LENIENT_22":     "22",
		"INPUT_STRICT_22":      "22",
		"INPUT_222":            "222",
		"INPUT_4HOLD6":         "[4]6",
		"INPUT_45f_4HOLD6":     "[4]6",
		"INPUT_2HOLD8":         "[2]8",
		"INPUT_45f_2HOLD8":     "[2]8",
		"INPUT_CIRCLE":         "360",
		"INPUT_2xCIRCLE":       "720",
		"INPUT_3xCIRCLE":       "1080",
	}

	btnEnumToLetter = map[string]string{
		"INP_A_EASY_ON": "A", "INP_A_ON": "A", "INP_A": "A",
		"INP_B_EASY_ON": "B", "INP_B_ON": "B", "INP_B": "B",
		"INP_C_EASY_ON": "C", "INP_C_ON": "C", "INP_C": "C",
		"INP_D_EASY_ON": "D", "INP_D_ON": "D", "INP_D": "D",
		// MorphRed/BBTools-py3 named_values/move_inputs.json tokens:
		"PRESS_A": "A", "LENIENT_PRESS_A": "A", "HOLD_A": "A",
		"PRESS_B": "B", "LENIENT_PRESS_B": "B", "HOLD_B": "B",
		"PRESS_C": "C", "LENIENT_PRESS_C": "C", "HOLD_C": "C",
		"PRESS_D": "D", "LENIENT_PRESS_D": "D", "HOLD_D": "D",
	}
)

// DecodeSkillInput infers canonical numpad notation from a SkillBegin block.
func DecodeSkillInput(sk *bbs.SkillBlock) (input string, isAir bool, tension int) {
	for _, c := range sk.Conditions {
		if c == "CD_AIR" || c == "AIR_ONLY" {
			isAir = true
		}
		if c == "CD_TENSION_25" || c == "HEAT_25" {
			tension = 25
		}
		if c == "CD_TENSION_50" || c == "HEAT_50" {
			tension = 50
		}
		if c == "CD_TENSION_100" || c == "HEAT_100" {
			tension = 100
		}
	}

	// Handle throws & system normals by name first
	switch sk.Name {
	case "NmlAtkThrow":
		return "B+C", false, 0
	case "NmlAtkAirThrow":
		return "j.B+C", true, 0
	case "NmlAtkGuardCrush":
		return "A+B", false, 0
	}

	// Normal attacks pack (buttonByte << 8 | dirByte) in SkillBegin's 2nd arg (e.g., 516 = 0x0204 -> 5B)
	if sk.InputCode >= 256 && sk.InputCode < 1500 {
		btnByte := (sk.InputCode >> 8) & 0xFF
		dirByte := sk.InputCode & 0xFF
		if b, okB := btnNames[btnByte]; okB {
			if d, okD := dirNames[dirByte]; okD {
				if strings.HasPrefix(d, "j.") {
					isAir = true
					if d == "j.5" {
						return "j." + b, true, tension
					}
					return d + b, true, tension
				}
				return d + b, isAir, tension
			}
		}
	}

	// Special / Distortion / Astral: inspect SkillAddInput sequence
	motion := ""
	btn := ""
	for _, inp := range sk.Inputs {
		if m, ok := motionEnumToNumpad[inp]; ok {
			motion = m
		}
		if b, ok := btnEnumToLetter[inp]; ok {
			btn = b
		}
		// Some supers use 632146 encoded via INP_GYAKUYOGA + INP_6_OR_3
		if inp == "INP_6_OR_3" && motion == "" && tension >= 50 {
			motion = "632146"
		}
	}
	if motion != "" && btn != "" {
		res := motion + btn
		if isAir {
			res = "j." + res
		}
		return res, isAir, tension
	}

	// Fallback: parse NmlAtk prefix directly (e.g., NmlAtkAIR5C -> j.C, NmlAtk2D -> 2D)
	if strings.HasPrefix(sk.Name, "NmlAtkAIR") {
		rest := strings.TrimPrefix(sk.Name, "NmlAtkAIR")
		rest = strings.TrimPrefix(rest, "5")
		return "j." + rest, true, tension
	}
	if strings.HasPrefix(sk.Name, "NmlAtk") {
		rest := strings.TrimPrefix(sk.Name, "NmlAtk")
		if len(rest) == 2 {
			return rest, false, tension
		}
	}
	return "", isAir, tension
}

// stripLvSuffix removes a trailing charge-level suffix ("lv1", "lv2",
// ...) from a normalized input key, returning the base input.
func stripLvSuffix(key string) string {
	i := len(key)
	for i > 0 && key[i-1] >= '0' && key[i-1] <= '9' {
		i--
	}
	if i >= 2 && i < len(key) && key[i-2:i] == "lv" && i-2 > 0 {
		return key[:i-2]
	}
	return key
}

func normalizeInput(s string) string {
	s = strings.TrimSpace(s)
	s = strings.ReplaceAll(s, " ", "")
	s = strings.ReplaceAll(s, "j.5", "j.")
	s = strings.ReplaceAll(s, "J.", "j.")
	return strings.ToLower(s)
}

// BuildCharacterMap combines BBScript skills, Dustloop moves, .jonbin hitboxes, and manual overrides.
func BuildCharacterMap(
	code string,
	scr *bbs.Script,
	dl *dustloop.CharacterData,
	hitboxes map[string]jonbin.Envelope,
	manualInputOverrides map[string]string, // skillName -> Dustloop input
) *CharacterMap {
	cm := &CharacterMap{
		Code:         code,
		WikiName:     dl.WikiName,
		Skills:       make(map[string]*SkillMapping, len(scr.Skills)),
		InputToSkill: make(map[string]string, len(scr.Skills)),
	}

	// Index Dustloop moves by normalized input
	dlByInput := make(map[string]*dustloop.Move, len(dl.Moves)*2)
	for i := range dl.Moves {
		m := &dl.Moves[i]
		key := normalizeInput(m.Input)
		if key != "" {
			if _, exists := dlByInput[key]; !exists {
				dlByInput[key] = m
			}
			// Charge-level variants ("5D Lv1", "5D Lv2", ...): register
			// the base input against the Lv1 entry (the tap-level stats
			// the loader executes).
			if base := stripLvSuffix(key); base != key {
				if cur, exists := dlByInput[base]; !exists || (!strings.Contains(cur.Input, "Lv1") && strings.Contains(m.Input, "Lv1")) {
					dlByInput[base] = m
				}
			}
		}
		// Handle "(j.)623C" style dual entries on Dustloop
		if strings.HasPrefix(key, "(j.)") {
			base := strings.TrimPrefix(key, "(j.)")
			if _, exists := dlByInput[base]; !exists {
				dlByInput[base] = m
			}
			if _, exists := dlByInput["j."+base]; !exists {
				dlByInput["j."+base] = m
			}
		}
	}

	for _, sk := range scr.Skills {
		if sk.IsDebug {
			continue
		}
		inferred, isAir, tension := DecodeSkillInput(sk)
		if ov, ok := manualInputOverrides[sk.Name]; ok && ov != "" {
			inferred = ov
			if strings.HasPrefix(strings.ToLower(ov), "j.") {
				isAir = true
			}
		}

		sm := &SkillMapping{
			SkillName:       sk.Name,
			InferredInput:   inferred,
			IsAir:           isAir,
			RequiresTension: tension,
		}
		if sk.HasRange {
			rv := sk.RangeVals
			sm.VanillaRange = &rv
		}

		// Attach Dustloop move metadata
		if inferred != "" {
			if m, ok := dlByInput[normalizeInput(inferred)]; ok {
				sm.DustloopInput = m.Input
				sm.DustloopName = m.Name
				sm.Move = m
			}
			// Register primary non-OD, non-story skill for input lookup
			normKey := normalizeInput(inferred)
			if _, exists := cm.InputToSkill[normKey]; !exists && !strings.HasSuffix(sk.Name, "_OD") && !strings.Contains(sk.Name, "Easy") {
				cm.InputToSkill[normKey] = sk.Name
			}
		}

		// Attach ActionBegin cancel chains + .jonbin hitbox envelope
		if act, ok := scr.Actions[sk.Name]; ok {
			sm.CancelTargets = act.Chains
			minX, maxX := math.Inf(1), math.Inf(-1)
			minY, maxY := math.Inf(1), math.Inf(-1)
			foundHB := false
			for _, sp := range act.Sprites {
				if env, ok := hitboxes[sp]; ok {
					foundHB = true
					// Convert jonbin left-facing pixels -> forward-positive BBCF SkillEstRange units (*1000)
					// In jonbin: min_x is furthest forward (negative), max_x is closest/behind.
					fwdFar := -env.MinX * 1000.0
					fwdNear := -env.MaxX * 1000.0
					if fwdNear < minX {
						minX = fwdNear
					}
					if fwdFar > maxX {
						maxX = fwdFar
					}
					// In jonbin: min_y is highest above floor (negative), max_y is lowest.
					hLow := -env.MaxY * 1000.0
					hHigh := -env.MinY * 1000.0
					if hLow < minY {
						minY = hLow
					}
					if hHigh > maxY {
						maxY = hHigh
					}
				}
			}
			if foundHB {
				sm.HasHitbox = true
				sm.ReachMinX = int(math.Round(minX/10000.0)) * 10000
				sm.ReachMaxX = int(math.Round(maxX/10000.0)) * 10000
				sm.ReachMinY = int(math.Round(minY/10000.0)) * 10000
				sm.ReachMaxY = int(math.Round(maxY/10000.0)) * 10000
			}
		}

		cm.Skills[sk.Name] = sm
	}

	// Report Dustloop inputs that didn't match any skill yet (useful for refining overrides)
	for _, m := range dl.Moves {
		k := normalizeInput(m.Input)
		if k == "" {
			continue
		}
		if _, ok := cm.InputToSkill[k]; !ok {
			cm.UnmappedInputs = append(cm.UnmappedInputs, m.Input)
		}
	}

	return cm
}

// SaveMap writes CharacterMap JSON to disk.
func SaveMap(cm *CharacterMap, outPath string) error {
	if err := os.MkdirAll(filepath.Dir(outPath), 0o755); err != nil {
		return err
	}
	b, err := json.MarshalIndent(cm, "", "  ")
	if err != nil {
		return err
	}
	return os.WriteFile(outPath, b, 0o644)
}
