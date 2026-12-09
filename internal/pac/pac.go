// Package pac implements BlazBlue: Centralfiction DFAS (zlib) + FPAC archive
// unpacking and repacking, modernized in Go from dantarion/bbtools/pac.py.
package pac

import (
	"bytes"
	"compress/zlib"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
)

// Entry represents a single file inside an FPAC archive.
type Entry struct {
	Name   string
	FileID uint32
	Offset uint32
	Size   uint32
	Unk    uint32
	Data   []byte
}

// Meta captures FPAC header parameters so repacks preserve exact binary layout.
type Meta struct {
	Unk1      uint32 `json:"unk1"`
	StrSize   uint32 `json:"str_size"`
	Unk3      uint32 `json:"unk3"`
	Unk4      uint32 `json:"unk4"`
	EntrySize uint32 `json:"entry_size,omitempty"`
}

// Archive is a parsed BBCF .pac file.
type Archive struct {
	DFAS    bool
	Meta    Meta
	Entries []Entry
}

// Manifest is written alongside unpacked files for reproducible repacking.
type Manifest struct {
	Source string   `json:"source"`
	DFAS   bool     `json:"dfas"`
	Meta   Meta     `json:"meta"`
	Files  []string `json:"files"`
}

func align16(v uint32) uint32 {
	return (v + 15) &^ 15
}

func align4(v uint32) uint32 {
	return (v + 3) &^ 3
}

// Decompress strips a BBCF DFAS zlib wrapper if present and returns raw FPAC bytes.
func Decompress(raw []byte) ([]byte, bool, error) {
	if len(raw) < 16 {
		return nil, false, fmt.Errorf("pac too short: %d bytes", len(raw))
	}
	magic := string(raw[:4])
	if magic == "FPAC" {
		return raw, false, nil
	}
	if magic != "DFAS" {
		return nil, false, fmt.Errorf("unsupported PAC magic %q", magic)
	}
	innerMagic := string(raw[4:8])
	decSize := binary.LittleEndian.Uint32(raw[8:12])
	cmpSize := binary.LittleEndian.Uint32(raw[12:16])

	payload := raw[16:]
	if int(cmpSize) <= len(payload) {
		payload = payload[:cmpSize]
	}
	zr, err := zlib.NewReader(bytes.NewReader(payload))
	if err != nil {
		return nil, true, fmt.Errorf("zlib header error: %w", err)
	}
	defer zr.Close()

	dec, err := io.ReadAll(zr)
	if err != nil {
		return nil, true, fmt.Errorf("zlib decompress error: %w", err)
	}
	if uint32(len(dec)) != decSize {
		return nil, true, fmt.Errorf("DFAS decompressed size mismatch: got %d, want %d", len(dec), decSize)
	}
	if len(dec) < 4 || string(dec[:4]) != innerMagic {
		return nil, true, fmt.Errorf("DFAS inner magic mismatch: got %q, want %q", string(dec[:4]), innerMagic)
	}
	return dec, true, nil
}

// CompressDFAS wraps raw FPAC bytes in a BBCF DFAS zlib container.
func CompressDFAS(fpacBytes []byte) ([]byte, error) {
	if len(fpacBytes) < 4 || string(fpacBytes[:4]) != "FPAC" {
		return nil, errors.New("CompressDFAS requires FPAC bytes")
	}
	var zbuf bytes.Buffer
	zw := zlib.NewWriter(&zbuf)
	if _, err := zw.Write(fpacBytes); err != nil {
		return nil, err
	}
	if err := zw.Close(); err != nil {
		return nil, err
	}
	cmp := zbuf.Bytes()
	out := make([]byte, 16+len(cmp))
	copy(out[0:4], "DFAS")
	copy(out[4:8], "FPAC")
	binary.LittleEndian.PutUint32(out[8:12], uint32(len(fpacBytes)))
	binary.LittleEndian.PutUint32(out[12:16], uint32(len(cmp)))
	copy(out[16:], cmp)
	return out, nil
}

// Parse decodes a DFAS or FPAC buffer into an Archive.
func Parse(raw []byte) (*Archive, error) {
	fpacBytes, wasDFAS, err := Decompress(raw)
	if err != nil {
		return nil, err
	}
	if len(fpacBytes) < 32 || string(fpacBytes[:4]) != "FPAC" {
		return nil, errors.New("invalid FPAC header")
	}
	dataStart := binary.LittleEndian.Uint32(fpacBytes[4:8])
	fileCount := binary.LittleEndian.Uint32(fpacBytes[12:16])
	unk1 := binary.LittleEndian.Uint32(fpacBytes[16:20])
	strSize := binary.LittleEndian.Uint32(fpacBytes[20:24])
	unk3 := binary.LittleEndian.Uint32(fpacBytes[24:28])
	unk4 := binary.LittleEndian.Uint32(fpacBytes[28:32])

	arch := &Archive{
		DFAS: wasDFAS,
		Meta: Meta{Unk1: unk1, StrSize: strSize, Unk3: unk3, Unk4: unk4},
	}
	if fileCount == 0 {
		return arch, nil
	}

	entrySize := (dataStart - 0x20) / fileCount
	arch.Meta.EntrySize = entrySize
	arch.Entries = make([]Entry, 0, fileCount)

	for i := uint32(0); i < fileCount; i++ {
		base := 0x20 + i*entrySize
		if base+strSize+16 > uint32(len(fpacBytes)) {
			return nil, fmt.Errorf("FPAC entry %d exceeds archive bounds", i)
		}
		nameRaw := fpacBytes[base : base+strSize]
		if nul := bytes.IndexByte(nameRaw, 0); nul >= 0 {
			nameRaw = nameRaw[:nul]
		}
		fid := binary.LittleEndian.Uint32(fpacBytes[base+strSize : base+strSize+4])
		foff := binary.LittleEndian.Uint32(fpacBytes[base+strSize+4 : base+strSize+8])
		fsz := binary.LittleEndian.Uint32(fpacBytes[base+strSize+8 : base+strSize+12])
		funk := binary.LittleEndian.Uint32(fpacBytes[base+strSize+12 : base+strSize+16])

		start := dataStart + foff
		end := start + fsz
		if end > uint32(len(fpacBytes)) {
			return nil, fmt.Errorf("FPAC payload %q [%d:%d] out of bounds (%d)", string(nameRaw), start, end, len(fpacBytes))
		}
		payload := make([]byte, fsz)
		copy(payload, fpacBytes[start:end])

		arch.Entries = append(arch.Entries, Entry{
			Name:   string(nameRaw),
			FileID: fid,
			Offset: foff,
			Size:   fsz,
			Unk:    funk,
			Data:   payload,
		})
	}
	return arch, nil
}

// ParseFile reads and parses a .pac file from disk.
func ParseFile(path string) (*Archive, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	return Parse(raw)
}

// BuildFPAC constructs a 16-byte-aligned little-endian FPAC archive.
func BuildFPAC(entries []Entry, meta Meta) []byte {
	if len(entries) == 0 {
		out := make([]byte, 0x20)
		copy(out[0:4], "FPAC")
		binary.LittleEndian.PutUint32(out[4:8], 0x20)
		binary.LittleEndian.PutUint32(out[8:12], 0x20)
		binary.LittleEndian.PutUint32(out[16:20], meta.Unk1)
		strSz := meta.StrSize
		if strSz == 0 {
			strSz = 16
		}
		binary.LittleEndian.PutUint32(out[20:24], strSz)
		binary.LittleEndian.PutUint32(out[24:28], meta.Unk3)
		binary.LittleEndian.PutUint32(out[28:32], meta.Unk4)
		return out
	}

	maxName := uint32(0)
	for _, e := range entries {
		if n := uint32(len(e.Name)) + 1; n > maxName {
			maxName = n
		}
	}
	strSize := meta.StrSize
	if strSize == 0 {
		strSize = max(uint32(16), align4(maxName))
	} else if strSize < maxName {
		strSize = align4(maxName)
	}
	entrySize := align16(strSize + 16)
	dataStart := align16(0x20 + uint32(len(entries))*entrySize)

	var totalData uint32
	for _, e := range entries {
		totalData += align16(uint32(len(e.Data)))
	}
	totalSize := dataStart + totalData
	out := make([]byte, totalSize)

	copy(out[0:4], "FPAC")
	binary.LittleEndian.PutUint32(out[4:8], dataStart)
	binary.LittleEndian.PutUint32(out[8:12], totalSize)
	binary.LittleEndian.PutUint32(out[12:16], uint32(len(entries)))
	unk1 := meta.Unk1
	if unk1 == 0 {
		unk1 = 1
	}
	binary.LittleEndian.PutUint32(out[16:20], unk1)
	binary.LittleEndian.PutUint32(out[20:24], strSize)
	binary.LittleEndian.PutUint32(out[24:28], meta.Unk3)
	binary.LittleEndian.PutUint32(out[28:32], meta.Unk4)

	curOffset := uint32(0)
	for i, e := range entries {
		base := 0x20 + uint32(i)*entrySize
		copy(out[base:base+strSize], e.Name)
		binary.LittleEndian.PutUint32(out[base+strSize:base+strSize+4], uint32(i))
		binary.LittleEndian.PutUint32(out[base+strSize+4:base+strSize+8], curOffset)
		binary.LittleEndian.PutUint32(out[base+strSize+8:base+strSize+12], uint32(len(e.Data)))
		binary.LittleEndian.PutUint32(out[base+strSize+12:base+strSize+16], 0)

		copy(out[dataStart+curOffset:], e.Data)
		curOffset += align16(uint32(len(e.Data)))
	}
	return out
}

// ReplaceInFile reads vanillaPac, replaces inner files by name, and writes outPac.
func ReplaceInFile(vanillaPac string, replacements map[string][]byte, outPac string) error {
	arch, err := ParseFile(vanillaPac)
	if err != nil {
		return err
	}
	replaced := make(map[string]bool, len(replacements))
	for i := range arch.Entries {
		if data, ok := replacements[arch.Entries[i].Name]; ok {
			arch.Entries[i].Data = data
			arch.Entries[i].Size = uint32(len(data))
			replaced[arch.Entries[i].Name] = true
		}
	}
	for name := range replacements {
		if !replaced[name] {
			return fmt.Errorf("replacement %q not found in %s", name, filepath.Base(vanillaPac))
		}
	}
	fpacBytes := BuildFPAC(arch.Entries, arch.Meta)
	outBytes := fpacBytes
	if arch.DFAS {
		outBytes, err = CompressDFAS(fpacBytes)
		if err != nil {
			return err
		}
	}
	if err := os.MkdirAll(filepath.Dir(outPac), 0o755); err != nil {
		return err
	}
	return os.WriteFile(outPac, outBytes, 0o644)
}

// UnpackToDir extracts all entries from pacPath into outDir and writes _pac_manifest.json.
func UnpackToDir(pacPath, outDir string) (*Archive, error) {
	arch, err := ParseFile(pacPath)
	if err != nil {
		return nil, err
	}
	if err := os.MkdirAll(outDir, 0o755); err != nil {
		return nil, err
	}
	files := make([]string, 0, len(arch.Entries))
	for _, e := range arch.Entries {
		if err := os.WriteFile(filepath.Join(outDir, e.Name), e.Data, 0o644); err != nil {
			return nil, err
		}
		files = append(files, e.Name)
	}
	m := Manifest{Source: pacPath, DFAS: arch.DFAS, Meta: arch.Meta, Files: files}
	mb, err := json.MarshalIndent(m, "", "  ")
	if err != nil {
		return nil, err
	}
	if err := os.WriteFile(filepath.Join(outDir, "_pac_manifest.json"), mb, 0o644); err != nil {
		return nil, err
	}
	return arch, nil
}

// FindEntry returns the inner entry matching name (case-insensitive).
func (a *Archive) FindEntry(name string) (*Entry, bool) {
	for i := range a.Entries {
		if strings.EqualFold(a.Entries[i].Name, name) {
			return &a.Entries[i], true
		}
	}
	return nil, false
}
