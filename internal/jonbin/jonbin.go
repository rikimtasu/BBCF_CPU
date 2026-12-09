// Package jonbin parses BBCF .jonbin collision/hitbox files inside char_XX_col.pac.
// Ported from dantarion/bbtools/jonbin_parser.py and verified against Steam BBCF binaries.
package jonbin

import (
	"encoding/binary"
	"fmt"
	"math"
	"strings"

	"bbcf-ai/internal/pac"
)

// Box is a single hitbox or hurtbox in BBCF jonbin pixel coordinates.
// Note: BBCF sprites face left in jonbin space (negative X = forward reach; negative Y = upward).
type Box struct {
	ID uint32  `json:"id"`
	X  float32 `json:"x"`
	Y  float32 `json:"y"`
	W  float32 `json:"w"`
	H  float32 `json:"h"`
}

// Envelope summarizes all active hitboxes on a single sprite frame.
type Envelope struct {
	MinX  float64 `json:"min_x"`
	MaxX  float64 `json:"max_x"`
	MinY  float64 `json:"min_y"`
	MaxY  float64 `json:"max_y"`
	Count int     `json:"count"`
}

// Parsed is the decoded contents of one .jonbin file.
type Parsed struct {
	Images    []string
	Hurtboxes []Box
	Hitboxes  []Box
}

// Parse decodes a BBCF Steam .jonbin buffer.
func Parse(data []byte) (*Parsed, error) {
	if len(data) < 6 || string(data[:4]) != "JONB" {
		return nil, fmt.Errorf("invalid jonbin magic")
	}
	imgCount := int(binary.LittleEndian.Uint16(data[4:6]))
	pos := 6
	if pos+imgCount*32+3+12+78 > len(data) {
		return nil, fmt.Errorf("jonbin header truncated (len=%d, imgCount=%d)", len(data), imgCount)
	}
	images := make([]string, 0, imgCount)
	for i := 0; i < imgCount; i++ {
		raw := data[pos : pos+32]
		if idx := strings.IndexByte(string(raw), 0); idx >= 0 {
			images = append(images, string(raw[:idx]))
		} else {
			images = append(images, string(raw))
		}
		pos += 32
	}

	// Verified Steam BBCF layout: 3 bytes + uint32 chunkCount + 4 int16 counts + 39 uint16
	pos += 3
	chunkCount := int(binary.LittleEndian.Uint32(data[pos : pos+4]))
	hurtCount := int(int16(binary.LittleEndian.Uint16(data[pos+4 : pos+6])))
	hitCount := int(int16(binary.LittleEndian.Uint16(data[pos+6 : pos+8])))
	pos += 12 + 39*2

	if chunkCount < 0 || chunkCount > 10000 || hurtCount < 0 || hitCount < 0 {
		return nil, fmt.Errorf("invalid jonbin counts: chunks=%d hurt=%d hit=%d", chunkCount, hurtCount, hitCount)
	}
	pos += chunkCount * 80
	needed := (hurtCount + hitCount) * 20
	if pos+needed > len(data) {
		return nil, fmt.Errorf("jonbin box table out of bounds: pos=%d need=%d len=%d", pos, needed, len(data))
	}

	readBoxes := func(n int) []Box {
		out := make([]Box, 0, n)
		for i := 0; i < n; i++ {
			id := binary.LittleEndian.Uint32(data[pos : pos+4])
			x := math.Float32frombits(binary.LittleEndian.Uint32(data[pos+4 : pos+8]))
			y := math.Float32frombits(binary.LittleEndian.Uint32(data[pos+8 : pos+12]))
			w := math.Float32frombits(binary.LittleEndian.Uint32(data[pos+12 : pos+16]))
			h := math.Float32frombits(binary.LittleEndian.Uint32(data[pos+16 : pos+20]))
			pos += 20
			out = append(out, Box{ID: id, X: x, Y: y, W: w, H: h})
		}
		return out
	}

	return &Parsed{
		Images:    images,
		Hurtboxes: readBoxes(hurtCount),
		Hitboxes:  readBoxes(hitCount),
	}, nil
}

// ExtractFromColPac parses all .jonbin files in char_XX_col.pac and returns active hitbox envelopes
// keyed by sprite name (without the .jonbin suffix).
func ExtractFromColPac(colPacPath string) (map[string]Envelope, error) {
	arch, err := pac.ParseFile(colPacPath)
	if err != nil {
		return nil, err
	}
	out := make(map[string]Envelope, 256)
	for _, entry := range arch.Entries {
		if !strings.HasSuffix(strings.ToLower(entry.Name), ".jonbin") {
			continue
		}
		parsed, err := Parse(entry.Data)
		if err != nil {
			return nil, fmt.Errorf("%s: %w", entry.Name, err)
		}
		if len(parsed.Hitboxes) == 0 {
			continue
		}
		minX, maxX := math.Inf(1), math.Inf(-1)
		minY, maxY := math.Inf(1), math.Inf(-1)
		for _, b := range parsed.Hitboxes {
			x0, x1 := float64(b.X), float64(b.X+b.W)
			y0, y1 := float64(b.Y), float64(b.Y+b.H)
			if x0 < minX {
				minX = x0
			}
			if x1 > maxX {
				maxX = x1
			}
			if y0 < minY {
				minY = y0
			}
			if y1 > maxY {
				maxY = y1
			}
		}
		key := entry.Name[:len(entry.Name)-len(".jonbin")]
		out[key] = Envelope{
			MinX:  math.Round(minX*100) / 100,
			MaxX:  math.Round(maxX*100) / 100,
			MinY:  math.Round(minY*100) / 100,
			MaxY:  math.Round(maxY*100) / 100,
			Count: len(parsed.Hitboxes),
		}
	}
	return out, nil
}
