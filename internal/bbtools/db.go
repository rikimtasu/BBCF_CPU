// Package bbtools is a unified pure-Go rewrite of MorphRed/BBTools-py3
// (BBCF_Script_Parser.py + BBCF_Script_Rebuilder.py + static_db/BBCF)
// for parsing, inspecting, patching, and bit-exact rebuilding of BBCF
// binary character scripts (scr_XX.bin) with zero Python or .NET dependencies.
package bbtools

import (
	"embed"
	"encoding/json"
	"fmt"
	"strconv"
	"strings"
	"sync"
)

//go:embed static_db/command_db.json static_db/named_values/*.json static_db/slot_db/global.json static_db/upon_db/global.json
var staticDBFS embed.FS

// FieldKind describes a single field in a BBScript instruction payload.
type FieldKind int

const (
	FieldI32    FieldKind = iota // 'i'
	FieldU32                     // 'I'
	FieldI16                     // 'h'
	FieldU16                     // 'H'
	FieldI8                      // 'b'
	FieldU8                      // 'B'
	FieldF32                     // 'f'
	FieldStr                     // '<N>s' fixed null-padded string
	FieldRaw                     // opaque raw bytes (when format is omitted and size is specified)
)

// FieldSpec describes one struct field in a command's binary payload.
type FieldSpec struct {
	Kind FieldKind
	Size int // byte size of this field
}

// CommandSpec is a parsed command_db.json entry.
type CommandSpec struct {
	ID          uint32
	Name        string
	Format      string
	PayloadSize int // byte length excluding the 4-byte opcode ID
	Fields      []FieldSpec
	Hex         bool
	TypeCheck   []int
}

// DB holds all embedded MorphRed/BBTools-py3 BBCF metadata tables.
type DB struct {
	Commands       map[uint32]*CommandSpec
	CommandByName  map[string]*CommandSpec // lowercase name -> spec
	MoveInputs     map[int]string
	MoveInputByStr map[string]int
	MoveConds      map[int]string
	MoveCondByStr  map[string]int
	Slots          map[int]string
	SlotByStr      map[string]int
	Upons          map[int]string
	UponByStr      map[string]int
	HitAnims       map[int]string
}

var (
	defaultDBOnce sync.Once
	defaultDB     *DB
	defaultDBErr  error
)

// DefaultDB returns the singleton embedded BBCF BBTools database.
func DefaultDB() (*DB, error) {
	defaultDBOnce.Do(func() {
		defaultDB, defaultDBErr = loadEmbeddedDB()
	})
	return defaultDB, defaultDBErr
}

type rawCmdEntry struct {
	Format    *string `json:"format"`
	Size      *int    `json:"size"`
	Name      string  `json:"name"`
	Hex       any     `json:"hex"`
	TypeCheck []int   `json:"type_check"`
}

// ParseStructFormat parses a Python struct format string (little-endian, no alignment padding)
// such as "", "i", "32s", "32si", "4i", "32s32si", "2h2i", "f".
func ParseStructFormat(fmtStr string) ([]FieldSpec, int, error) {
	var fields []FieldSpec
	total := 0
	i := 0
	for i < len(fmtStr) {
		count := 0
		hasCount := false
		for i < len(fmtStr) && fmtStr[i] >= '0' && fmtStr[i] <= '9' {
			count = count*10 + int(fmtStr[i]-'0')
			hasCount = true
			i++
		}
		if i >= len(fmtStr) {
			return nil, 0, fmt.Errorf("dangling count in struct format %q", fmtStr)
		}
		ch := fmtStr[i]
		i++
		if !hasCount {
			count = 1
		}
		if ch == 's' {
			fields = append(fields, FieldSpec{Kind: FieldStr, Size: count})
			total += count
			continue
		}
		var kind FieldKind
		var sz int
		switch ch {
		case 'i', 'l':
			kind, sz = FieldI32, 4
		case 'I', 'L':
			kind, sz = FieldU32, 4
		case 'h':
			kind, sz = FieldI16, 2
		case 'H':
			kind, sz = FieldU16, 2
		case 'b':
			kind, sz = FieldI8, 1
		case 'B', 'c':
			kind, sz = FieldU8, 1
		case 'f':
			kind, sz = FieldF32, 4
		case 'x':
			fields = append(fields, FieldSpec{Kind: FieldRaw, Size: count})
			total += count
			continue
		default:
			return nil, 0, fmt.Errorf("unsupported struct format char %q in %q", ch, fmtStr)
		}
		for k := 0; k < count; k++ {
			fields = append(fields, FieldSpec{Kind: kind, Size: sz})
			total += sz
		}
	}
	return fields, total, nil
}

func loadEmbeddedDB() (*DB, error) {
	rawCmdBytes, err := staticDBFS.ReadFile("static_db/command_db.json")
	if err != nil {
		return nil, err
	}
	var rawCmds map[string]rawCmdEntry
	if err := json.Unmarshal(rawCmdBytes, &rawCmds); err != nil {
		return nil, fmt.Errorf("command_db.json: %w", err)
	}

	db := &DB{
		Commands:       make(map[uint32]*CommandSpec, len(rawCmds)+16),
		CommandByName:  make(map[string]*CommandSpec, len(rawCmds)+16),
		MoveInputs:     make(map[int]string),
		MoveInputByStr: make(map[string]int),
		MoveConds:      make(map[int]string),
		MoveCondByStr:  make(map[string]int),
		Slots:          make(map[int]string),
		SlotByStr:      make(map[string]int),
		Upons:          make(map[int]string),
		UponByStr:      make(map[string]int),
		HitAnims:       make(map[int]string),
	}

	for idStr, entry := range rawCmds {
		id64, err := strconv.ParseUint(idStr, 10, 32)
		if err != nil {
			continue
		}
		id := uint32(id64)
		name := entry.Name
		if name == "" {
			name = fmt.Sprintf("Unknown%d", id)
		}
		isHex := false
		if b, ok := entry.Hex.(bool); ok && b {
			isHex = true
		}
		spec := &CommandSpec{
			ID:        id,
			Name:      name,
			Hex:       isHex,
			TypeCheck: entry.TypeCheck,
		}
		if entry.Format != nil {
			spec.Format = *entry.Format
			fields, sz, err := ParseStructFormat(*entry.Format)
			if err != nil {
				return nil, fmt.Errorf("cmd %d (%s): %w", id, name, err)
			}
			spec.Fields = fields
			spec.PayloadSize = sz
		} else if entry.Size != nil {
			payloadSz := *entry.Size - 4
			if payloadSz < 0 {
				payloadSz = 0
			}
			spec.PayloadSize = payloadSz
			if payloadSz > 0 {
				spec.Fields = []FieldSpec{{Kind: FieldRaw, Size: payloadSz}}
			}
		}
		db.Commands[id] = spec
		db.CommandByName[strings.ToLower(name)] = spec
	}

	// Ensure op 15002 (verified via zword at OBJ_CCharBase vt+0xC04 -> 0x59DAA0, takes 1 int32)
	if _, ok := db.Commands[15002]; !ok {
		spec := &CommandSpec{
			ID:          15002,
			Name:        "SkillSetPlayerAvailable",
			Format:      "i",
			PayloadSize: 4,
			Fields:      []FieldSpec{{Kind: FieldI32, Size: 4}},
		}
		db.Commands[15002] = spec
		db.CommandByName[strings.ToLower(spec.Name)] = spec
	}

	// Register ASWTools aliases for ergonomic lookup alongside MorphRed/BBTools-py3 names
	aswAliases := map[string]uint32{
		"actionbegin":               0,
		"actionend":                 1,
		"cellbegin":                 2,
		"funcbegin":                 8,
		"funcend":                   9,
		"skillbegin":                14001,
		"skillend":                  14002,
		"skilladdcondition":         14003,
		"skillchainonly":            14005,
		"skilladdinput":             14012,
		"skillestrange":             14015,
		"skillestdistancerate":      14017,
		"addflexchain":              14068,
		"addchain":                  14069,
		"skillsetcpuavailable":      15000,
		"skillestbasepriority":      15005,
		"skillestcombopriority":     15006,
		"skillestatackframe":        15007,
		"skillestchudan":            15008,
		"skillestgedan":             15009,
		"skillestthrow":             15010,
		"skillestjumpavoidepriority": 15011,
		"skillestenemyguardstun":    15012,
		"skillestenemydamagestun":   15013,
		"skillestenemyatack":        15014,
		"skillestcancelwait":        15015,
		"skillestholdwait":          15016,
		"skillestinterval":          15017,
		"skillestcpulevelrate":      15020,
		"skillestenemyair":          15021,
		"skillesttensionvaluerate":  15022,
		"skillesttarget":            15023,
		"skillestextemppriority":    15024,
		"skillestexinterval":        15025,
	}
	for alias, id := range aswAliases {
		if spec, ok := db.Commands[id]; ok {
			if _, exists := db.CommandByName[alias]; !exists {
				db.CommandByName[alias] = spec
			}
		}
	}

	// Load named_values / slot_db / upon_db (best-effort)
	loadStringMap("static_db/named_values/move_condition.json", db.MoveConds, db.MoveCondByStr)
	loadStringMap("static_db/slot_db/global.json", db.Slots, db.SlotByStr)
	loadStringMap("static_db/upon_db/global.json", db.Upons, db.UponByStr)
	loadStringMap("static_db/named_values/hit_animation.json", db.HitAnims, nil)
	loadMoveInputs("static_db/named_values/move_inputs.json", db.MoveInputs, db.MoveInputByStr)

	return db, nil
}

func loadStringMap(path string, out map[int]string, rev map[string]int) {
	b, err := staticDBFS.ReadFile(path)
	if err != nil {
		return
	}
	var m map[string]string
	if err := json.Unmarshal(b, &m); err != nil {
		return
	}
	for k, v := range m {
		if n, err := strconv.Atoi(k); err == nil {
			out[n] = v
			if rev != nil {
				rev[strings.ToLower(v)] = n
			}
		}
	}
}

func loadMoveInputs(path string, out map[int]string, rev map[string]int) {
	b, err := staticDBFS.ReadFile(path)
	if err != nil {
		return
	}
	var m map[string]any
	if err := json.Unmarshal(b, &m); err != nil {
		return
	}
	for k, raw := range m {
		s, ok := raw.(string)
		if !ok {
			continue
		}
		if n, err := strconv.Atoi(k); err == nil {
			out[n] = s
			rev[strings.ToLower(s)] = n
		}
	}
}
