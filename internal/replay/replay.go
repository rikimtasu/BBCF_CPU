// Package replay fetches, decodes, and mines BBCF-Improvement-Mod binary replay files (.dat)
// from the replay database to cherry-pick high-win-rate openings, neutral pokes, pressure strings,
// and movement tendencies for all 36 BBCF characters.
package replay

import (
	"encoding/binary"
	"fmt"
	"strings"
)

// CharIDToCode maps BBCF's internal character ID (0..35, matching the replay database p1-toon)
// to the 2-letter BBCF script abbreviation.
var CharIDToCode = [36]string{
	0: "rg", 1: "jn", 2: "no", 3: "rc", 4: "tk", 5: "tg",
	6: "lc", 7: "ar", 8: "bn", 9: "ca", 10: "ha", 11: "ny",
	12: "tb", 13: "hz", 14: "mu", 15: "mk", 16: "vh", 17: "pt",
	18: "rl", 19: "iz", 20: "am", 21: "bl", 22: "az", 23: "kg",
	24: "kk", 25: "tm", 26: "ce", 27: "rm", 28: "hb", 29: "ph",
	30: "nt", 31: "mi", 32: "su", 33: "es", 34: "ma", 35: "jb",
}

// CodeToCharID maps 2-letter abbreviation -> BBCF character ID (0..35).
var CodeToCharID = func() map[string]int {
	m := make(map[string]int, len(CharIDToCode))
	for id, code := range CharIDToCode {
		m[code] = id
	}
	return m
}()

// Replay input bitmasks matching BBCF.exe's 16-bit packed input word.
const (
	BtnA uint16 = 0x0010
	BtnB uint16 = 0x0020
	BtnC uint16 = 0x0040
	BtnD uint16 = 0x0080
)

// RoundData holds one decoded round from a BBCF .dat replay.
type RoundData struct {
	Index    int
	Frames   int
	Winner   int // 1 = P1 won round, 2 = P2 won round, 0 = unknown/draw
	P1Inputs []uint16
	P2Inputs []uint16
}

// Replay represents a decoded 65,536-byte BBCF_IM .dat replay file.
type Replay struct {
	Date        int // YYYYMMDD, zero when the replay header has no usable date
	MatchWinner int // 1 = P1, 2 = P2
	P1CharID    int
	P2CharID    int
	P1Code      string
	P2Code      string
	RoundCount  int
	Rounds      []RoundData
}

// ParseReplayBytes decodes a BBCF .dat replay binary.
// Its input RLE follows BBCF-IM's ReplayDb decoder:
//   - 0x0010: uint32 matchWinner (1 = P1, 2 = P2)
//   - 0x0020: three uint32 values: year, month, day (BotData::ReplayDate)
//   - 0x0230: uint32 p1CharID (0..35)
//   - 0x0234: uint32 p2CharID (0..35)
//   - 0x0480 + r*0xA0: round header (+0x08 uint32 frames, +0x0C uint32 p1WonFlag), six slots
//   - 0x0840: uint32 roundCount
//   - 0x08CC+: aligned RLE pairs (uint16 inputWord, uint16 frameCount), one side at a time
func ParseReplayBytes(data []byte) (*Replay, error) {
	if len(data) < 0x08CC+12*4 {
		return nil, fmt.Errorf("replay too small (%d bytes)", len(data))
	}

	r := &Replay{
		MatchWinner: int(binary.LittleEndian.Uint32(data[0x0010:0x0014])),
		P1CharID:    int(binary.LittleEndian.Uint32(data[0x0230:0x0234])),
		P2CharID:    int(binary.LittleEndian.Uint32(data[0x0234:0x0238])),
		RoundCount:  int(binary.LittleEndian.Uint32(data[0x0840:0x0844])),
	}
	year := binary.LittleEndian.Uint32(data[0x20:])
	month := binary.LittleEndian.Uint32(data[0x24:])
	day := binary.LittleEndian.Uint32(data[0x28:])
	if year >= 2015 && year < 2100 && month >= 1 && month <= 12 && day >= 1 && day <= 31 {
		r.Date = int(year*10000 + month*100 + day)
	}
	if r.MatchWinner < 0 || r.MatchWinner > 2 {
		return nil, fmt.Errorf("invalid match winner %d", r.MatchWinner)
	}
	if r.P1CharID < 0 || r.P1CharID >= len(CharIDToCode) || r.P2CharID < 0 || r.P2CharID >= len(CharIDToCode) {
		return nil, fmt.Errorf("invalid char IDs p1=%d p2=%d", r.P1CharID, r.P2CharID)
	}
	r.P1Code = CharIDToCode[r.P1CharID]
	r.P2Code = CharIDToCode[r.P2CharID]

	if r.RoundCount <= 0 || r.RoundCount > 6 {
		return nil, fmt.Errorf("invalid roundCount %d", r.RoundCount)
	}

	// BBCF-IM always consumes a pair for each side in all six slots, including
	// zero-length rounds. Do not flatten the stream: clipping an overlong final
	// run in one side must not shift the next side's starting pair.
	off := 0x08CC
	readSide := func(frames int) ([]uint16, error) {
		if frames == 0 {
			if off+4 > len(data) {
				return nil, fmt.Errorf("truncated empty-side RLE pair")
			}
			off += 4
			return nil, nil
		}
		out := make([]uint16, 0, frames)
		for len(out) < frames {
			if off+4 > len(data) {
				return nil, fmt.Errorf("truncated RLE stream at frame %d of %d", len(out), frames)
			}
			word := binary.LittleEndian.Uint16(data[off : off+2])
			count := int(binary.LittleEndian.Uint16(data[off+2 : off+4]))
			off += 4
			if count == 0 {
				return nil, fmt.Errorf("zero-length RLE run at frame %d", len(out))
			}
			if remaining := frames - len(out); count > remaining {
				count = remaining
			}
			for i := 0; i < count; i++ {
				out = append(out, word)
			}
		}
		return out, nil
	}

	for i := 0; i < 6; i++ {
		base := 0x0480 + i*0xA0
		frameCount := binary.LittleEndian.Uint32(data[base+0x08 : base+0x0C])
		frames := int(frameCount)
		if frameCount > 0x3840 {
			frames = 0x3840
		}
		wFlag := binary.LittleEndian.Uint32(data[base+0x0C : base+0x10])
		if frames > 0 && wFlag > 1 {
			return nil, fmt.Errorf("invalid round %d winner flag %d", i, wFlag)
		}
		p1, err := readSide(frames)
		if err != nil {
			return nil, fmt.Errorf("round %d P1: %w", i, err)
		}
		p2, err := readSide(frames)
		if err != nil {
			return nil, fmt.Errorf("round %d P2: %w", i, err)
		}
		if frames > 0 {
			winner := 2
			if wFlag == 1 {
				winner = 1
			}
			r.Rounds = append(r.Rounds, RoundData{
				Index: i, Frames: frames, Winner: winner, P1Inputs: p1, P2Inputs: p2,
			})
		}
	}
	if len(r.Rounds) == 0 {
		return nil, fmt.Errorf("replay has no populated rounds")
	}
	return r, nil
}

// InputEvent is one decoded canonical BBCF move or movement tech extracted from a player's frame stream.
type InputEvent struct {
	Frame    int
	Token    string // Canonical BBCF notation: "5B", "2A", "236D", "632146C", "j.C", "B+C", "FDash", "BDash", "IAD", "FHighJump", "OD", "RC"
	Category string // "normal", "air_normal", "special", "super", "throw", "movement", "system"
}

func mirrorDir(d int) int {
	switch d {
	case 1:
		return 3
	case 3:
		return 1
	case 4:
		return 6
	case 6:
		return 4
	case 7:
		return 9
	case 9:
		return 7
	default:
		return d
	}
}

// detectMotion checks the preceding directional buffer (already facing-normalized) for BBCF special/super motions.
func detectMotion(dirs []int) string {
	n := len(dirs)
	if n < 3 {
		return ""
	}
	// Deduplicate consecutive identical directions (keeping last 14 distinct transitions)
	seq := make([]int, 0, 14)
	for _, d := range dirs {
		if d < 1 || d > 9 {
			continue
		}
		if len(seq) == 0 || seq[len(seq)-1] != d {
			seq = append(seq, d)
		}
	}
	hasSubseq := func(pat ...int) bool {
		pi := len(pat) - 1
		for i := len(seq) - 1; i >= 0 && pi >= 0; i-- {
			if seq[i] == pat[pi] {
				pi--
			}
		}
		return pi < 0
	}

	// Check Super motions first (most specific)
	if hasSubseq(6, 3, 2, 1, 4, 6) || hasSubseq(6, 2, 4, 6) {
		return "632146"
	}
	if hasSubseq(2, 3, 6, 2, 3, 6) || hasSubseq(2, 6, 2, 6) {
		return "236236"
	}
	if hasSubseq(2, 1, 4, 2, 1, 4) || hasSubseq(2, 4, 2, 4) {
		return "214214"
	}
	if hasSubseq(2, 3, 6, 3, 2, 1, 4) {
		return "2363214"
	}
	// Check Special motions
	if hasSubseq(6, 2, 3) && (seq[len(seq)-1] == 3 || seq[len(seq)-1] == 6) {
		return "623"
	}
	if hasSubseq(4, 2, 1) && (seq[len(seq)-1] == 1 || seq[len(seq)-1] == 4) {
		return "421"
	}
	if hasSubseq(4, 1, 2, 3, 6) {
		return "41236"
	}
	if hasSubseq(6, 3, 2, 1, 4) {
		return "63214"
	}
	if hasSubseq(2, 3, 6) || (len(seq) >= 2 && seq[len(seq)-2] == 2 && seq[len(seq)-1] == 6) {
		return "236"
	}
	if hasSubseq(2, 1, 4) || (len(seq) >= 2 && seq[len(seq)-2] == 2 && seq[len(seq)-1] == 4) {
		return "214"
	}
	if hasSubseq(2, 5, 2) {
		return "22"
	}
	return ""
}

// FindRoundActionStart returns the approximate frame where live round control begins
// (end of initial neutral intro hold across both players).
func FindRoundActionStart(p1, p2 []uint16) int {
	firstActive := func(frames []uint16) int {
		for i, w := range frames {
			if w != 0x0005 && w != 0x0000 {
				return i
			}
		}
		return len(frames)
	}
	a := firstActive(p1)
	b := firstActive(p2)
	if a < b {
		return a
	}
	return b
}

// ExtractEvents decodes a player's frame-by-frame input stream into canonical BBCF move & movement events.
// Because .dat inputs are screen-absolute, facingRight=true for P1 and facingRight=false for P2 at round start.
func ExtractEvents(frames []uint16, startFacingRight bool) []InputEvent {
	if len(frames) == 0 {
		return nil
	}

	normDir := func(w uint16) int {
		d := int(w & 0x0F)
		if d < 1 || d > 9 {
			d = 5
		}
		if !startFacingRight {
			return mirrorDir(d)
		}
		return d
	}

	var events []InputEvent
	var prevBtn uint16
	lastUpFrame := -999
	lastDashFrame := -999
	lastHJFrame := -999

	// Precompute normalized direction array for fast window lookups
	dirs := make([]int, len(frames))
	for i, w := range frames {
		dirs[i] = normDir(w)
	}

	for f := 1; f < len(frames); f++ {
		d := dirs[f]
		prevD := dirs[f-1]
		btn := frames[f] & 0x00F0
		rising := btn &^ prevBtn

		// Track jumps & high jumps & dashes on direction transitions
		if d != prevD {
			if d == 7 || d == 8 || d == 9 {
				// High jump check: 1/2/3 within last 8 frames -> 8/9!
				if (d == 8 || d == 9) && f-lastHJFrame > 15 {
					winStart := f - 8
					if winStart < 0 {
						winStart = 0
					}
					for k := winStart; k < f; k++ {
						if dirs[k] == 1 || dirs[k] == 2 || dirs[k] == 3 {
							events = append(events, InputEvent{Frame: f, Token: "FHighJump", Category: "movement"})
							lastHJFrame = f
							break
						}
					}
				}
				lastUpFrame = f
			}

			// Forward Dash (6-5-6) or IAD (9-5-6) or Backdash (4-5-4)
			if (d == 6 || d == 4) && f-lastDashFrame > 14 {
				winStart := f - 14
				if winStart < 0 {
					winStart = 0
				}
				sawNeutral := false
				for k := f - 1; k >= winStart; k-- {
					if dirs[k] == 5 {
						sawNeutral = true
						continue
					}
					if sawNeutral {
						if d == 6 && dirs[k] == 9 && f-lastUpFrame <= 14 {
							events = append(events, InputEvent{Frame: f, Token: "IAD", Category: "movement"})
							lastDashFrame = f
							break
						}
						if d == 6 && dirs[k] == 6 {
							events = append(events, InputEvent{Frame: f, Token: "FDash", Category: "movement"})
							lastDashFrame = f
							break
						}
						if d == 4 && dirs[k] == 4 {
							events = append(events, InputEvent{Frame: f, Token: "BDash", Category: "movement"})
							lastDashFrame = f
							break
						}
						break
					}
				}
			}
		}

		if rising != 0 {
			// Check 2-frame simultaneous chord window (players often hit B+C or A+B+C 1 frame apart)
			chord := btn
			if f+1 < len(frames) {
				chord |= (frames[f+1] & 0x00F0) &^ btn
			}
			isAir := (f - lastUpFrame) <= 28

			switch {
			case (chord & (BtnA | BtnB | BtnC | BtnD)) == (BtnA | BtnB | BtnC | BtnD):
				events = append(events, InputEvent{Frame: f, Token: "OD", Category: "system"})
			case (chord & (BtnA | BtnB | BtnC)) == (BtnA | BtnB | BtnC):
				events = append(events, InputEvent{Frame: f, Token: "RC", Category: "system"})
			case (chord&(BtnB|BtnC)) == (BtnB|BtnC) && (rising&(BtnB|BtnC)) != 0:
				tok := "B+C"
				if isAir {
					tok = "j.B+C"
				}
				events = append(events, InputEvent{Frame: f, Token: tok, Category: "throw"})
			case (chord&(BtnA|BtnB)) == (BtnA|BtnB) && (rising&(BtnA|BtnB)) != 0 && (d == 4 || d == 1):
				events = append(events, InputEvent{Frame: f, Token: "Barrier", Category: "system"})
			default:
				// Single primary attack button (prioritize D > C > B > A on rising edge)
				bLetter := ""
				switch {
				case rising&BtnD != 0:
					bLetter = "D"
				case rising&BtnC != 0:
					bLetter = "C"
				case rising&BtnB != 0:
					bLetter = "B"
				case rising&BtnA != 0:
					bLetter = "A"
				}
				if bLetter != "" {
					winStart := f - 20
					if winStart < 0 {
						winStart = 0
					}
					winEnd := f + 2
					if winEnd > len(dirs) {
						winEnd = len(dirs)
					}
					motion := detectMotion(dirs[winStart:winEnd])
					if motion != "" {
						cat := "special"
						if len(motion) >= 6 {
							cat = "super"
						}
						tok := motion + bLetter
						if isAir {
							tok = "j." + tok
						}
						events = append(events, InputEvent{Frame: f, Token: tok, Category: cat})
					} else {
						// Normal button with canonical direction (collapse 1->2, 7/8/9->j.5)
						if isAir || d >= 7 {
							nd := d
							if nd == 7 || nd == 8 || nd == 9 || nd == 5 {
								events = append(events, InputEvent{Frame: f, Token: "j." + bLetter, Category: "air_normal"})
							} else {
								if nd == 1 || nd == 3 {
									nd = 2
								}
								events = append(events, InputEvent{Frame: f, Token: fmt.Sprintf("j.%d%s", nd, bLetter), Category: "air_normal"})
							}
						} else {
							nd := d
							if nd == 1 {
								nd = 2 // Crouch-blocking + button = 2X in BBCF
							}
							tok := fmt.Sprintf("%d%s", nd, bLetter)
							events = append(events, InputEvent{Frame: f, Token: tok, Category: "normal"})
						}
					}
				}
			}
		}

		prevBtn = btn
	}

	return events
}

// NormalizeToken lowercases and strips whitespace for mapper.InputToSkill lookup.
func NormalizeToken(tok string) string {
	s := strings.ToLower(strings.TrimSpace(tok))
	s = strings.ReplaceAll(s, " ", "")
	s = strings.ReplaceAll(s, "j.5", "j.")
	return s
}
