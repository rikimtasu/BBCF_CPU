package replay

import (
	"encoding/binary"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestWriteGhostProfiles(t *testing.T) {
	dir := t.TempDir()
	mined := filepath.Join(dir, "mined")
	ins := &CharReplayInsights{
		Code:            "rg",
		Metrics:         PlaystyleMetrics{ReplaysAnalyzed: 4, DatedReplays: 3, Matchups: map[string]int{"jn": 3, "rg": 1}},
		BestNeutral:     []ScoredOption{{Token: "5B", Category: "normal", WinCount: 3, WinRate: .75, Score: 42.5}},
		BestSpecials:    []ScoredOption{{Token: "236A", Category: "special", WinCount: 2, WinRate: .6, Score: 31}},
		BestTransitions: []ScoredTransition{{FromToken: "5B", ToToken: "2C", WinCount: 2, WinRate: .8, Score: 22}},
	}
	b, err := json.Marshal(ins)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.MkdirAll(mined, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(mined, "rg.json"), b, 0o644); err != nil {
		t.Fatal(err)
	}
	out := filepath.Join(dir, "ghost_profiles.tsv")
	count, err := WriteGhostProfiles(mined, out, []string{"rg", "jn"})
	if err != nil {
		t.Fatal(err)
	}
	if count != 1 {
		t.Fatalf("profiles written = %d, want 1", count)
	}
	raw, err := os.ReadFile(out)
	if err != nil {
		t.Fatal(err)
	}
	text := string(raw)
	for _, want := range []string{"H\trg\t4\t3\trg\t1\tjn\t3", "M\trg\t5B\t43\t0.7500\t3\tnormal", "T\trg\t5B\t2C\t22\t0.8000\t2"} {
		if !containsLine(text, want) {
			t.Fatalf("ghost profile missing %q in %s", want, text)
		}
	}
}

func TestMineCoverageAndRecentTieBreak(t *testing.T) {
	win := func(button uint16, date int) *Replay {
		return &Replay{P1Code: "rg", P2Code: "jn", Date: date, Rounds: []RoundData{
			{Winner: 1, P1Inputs: []uint16{5, 5 | button}, P2Inputs: []uint16{5, 5}},
		}}
	}
	replays := []*Replay{win(BtnC, 20261224), win(BtnB, 20261224), win(BtnA, 20261223),
		{P1Code: "rg", P2Code: "rg"}, {P1Code: "jn", P2Code: "rg"}, {P1Code: "jn", P2Code: "no"}}
	ins := MineCharacterReplays("rg", replays)
	m := ins.Metrics
	if m.ReplaysAnalyzed != 5 || m.DatedReplays != 3 || m.Matchups["rg"] != 1 || m.Matchups["jn"] != 4 {
		t.Fatalf("incorrect replay coverage: %+v", m)
	}
	if len(ins.BestOpeners) != 3 || ins.TopOpenerToken != "5B" || ins.BestOpeners[2].Token != "5A" {
		t.Fatalf("expected newest winner, then alphabetical order: %+v", ins.BestOpeners)
	}
	replays[2].P2Code = "no" // 5A is now the newest example against Noel
	if have := MineCharacterReplays("rg", replays).TopOpenerToken; have != "5A" {
		t.Fatalf("recency crossed matchups: got %s", have)
	}
}

func TestQueryReplayAPIV2(t *testing.T) {
	t.Setenv("BBCF_REPLAY_DOWNLOAD_URL", "http://replay-download.test")
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/api/v2/replays" {
			t.Errorf("request path = %q", r.URL.Path)
		}
		if got := r.URL.Query().Get("limit"); got != "100" {
			t.Errorf("API v2 GET limit = %q, want 100", got)
		}
		_, _ = w.Write([]byte(`{"count":1,"next_cursor":"next","replays":[{"filename":"sample.dat","datetime_":"2026-12-21 12:30:00","upload_datetime_":"2026-12-21 12:31:00","p1":"Player A","p2":"Player B","p1_steamid64":76561198000000001,"p2_steamid64":"76561198000000002","p1_toon":0,"p2_toon":"3","winner":"1"}]}`))
	}))
	defer server.Close()

	rows, cursor, count, ok := queryReplayAPI(server.Client(), server.URL+"/api/v2/replays?limit=100", replayDownloadBaseURL(server.URL))
	if !ok || count != 1 || cursor != "next" || len(rows) != 1 {
		t.Fatalf("queryReplayAPI = rows:%d cursor:%q count:%d ok:%v", len(rows), cursor, count, ok)
	}
	row := rows[0]
	if row.P1CharID != 0 || row.P2CharID != 3 || row.P1Toon != "Ragna" || row.P2Toon != "Rachel" ||
		row.P1Name != "Player A" || row.P2Name != "Player B" || row.Winner != 2 {
		t.Fatalf("replay metadata not decoded: %+v", row)
	}
	if row.P1SteamID != "76561198000000001" || row.P2SteamID != "76561198000000002" ||
		row.DownloadURL != "http://replay-download.test/download/sample.dat" {
		t.Fatalf("replay IDs or download URL not decoded: %+v", row)
	}
}

func TestReplayWinnerFromAPI(t *testing.T) {
	for _, test := range []struct {
		value string
		want  int
	}{{`0`, 1}, {`"1"`, 2}, {`2`, 0}, {`null`, 0}} {
		if got := replayWinnerFromAPI(json.RawMessage(test.value)); got != test.want {
			t.Errorf("replayWinnerFromAPI(%s) = %d, want %d", test.value, got, test.want)
		}
	}
}

func TestLegacyReplayListingBaseURL(t *testing.T) {
	baseURL := "https://replay-upload.test:5000"
	if got := legacyReplayListingBaseURL(baseURL); got != baseURL {
		t.Fatalf("default listing host = %q", got)
	}
	t.Setenv("BBCF_REPLAY_LISTING_URL", "https://bbreplay.ovh/")
	if got := legacyReplayListingBaseURL(baseURL); got != "https://bbreplay.ovh" {
		t.Fatalf("configured listing host = %q", got)
	}
}

func TestQueryCharacterReplaysFallsBackToV1JSON(t *testing.T) {
	sawV1 := false
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/api/v2/replays":
			http.NotFound(w, r)
		case "/api/replays":
			sawV1 = true
			if r.URL.Query().Get("page") != "1" || r.URL.Query().Get("per_page") != "100" ||
				r.URL.Query().Get("p1_character_id") != "0" {
				t.Errorf("unexpected v1 query: %s", r.URL.RawQuery)
			}
			_, _ = w.Write([]byte(`{"max_page":1,"replays":[{"filename":"v1.dat","datetime_":"2026-12-21 12:30:00","upload_datetime_":"2026-12-21 12:31:00","p1":"Player A","p2":"Player B","p1_steamid64":76561198000000001,"p2_steamid64":76561198000000002,"p1_toon":0,"p2_toon":1,"winner":1}]}`))
		default:
			http.NotFound(w, r)
		}
	}))
	defer server.Close()

	rows, err := QueryCharacterReplays(server.URL, 0, 0)
	if err != nil {
		t.Fatal(err)
	}
	if !sawV1 || len(rows) != 1 || rows[0].Filename != "v1.dat" || rows[0].P1CharID != 0 || rows[0].P2CharID != 1 {
		t.Fatalf("v1 fallback rows = %+v (requested v1=%v)", rows, sawV1)
	}
}

func TestQueryCharacterReplaysFallsBackToLegacyDash(t *testing.T) {
	sawDash := false
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/api/v2/replays" || r.URL.Path == "/api/replays" {
			http.NotFound(w, r)
			return
		}
		if r.URL.Path != "/_dash-update-component" || r.Method != http.MethodPost {
			http.NotFound(w, r)
			return
		}
		sawDash = true
		var cells []any
		for i := 0; i < 13; i++ {
			text := ""
			switch i {
			case 0:
				text = "uploaded"
			case 1:
				text = "Player A"
			case 2:
				text = "Ragna"
			case 3:
				text = "Player B"
			case 4:
				text = "Jin"
			case 6:
				text = "1"
			case 8:
				text = "legacy.dat"
			case 9:
				text = "76561198000000001"
			case 10:
				text = "76561198000000002"
			case 12:
				text = "played"
			}
			child := any(text)
			if i == 8 {
				child = map[string]any{"props": map[string]any{
					"href": "https://replay.test/download/legacy.dat", "children": "legacy.dat",
				}}
			}
			cells = append(cells, map[string]any{"props": map[string]any{"children": child}})
		}
		payload := map[string]any{"response": map[string]any{"query-results": map[string]any{"children": map[string]any{
			"type": "Tbody", "props": map[string]any{"children": []any{map[string]any{"props": map[string]any{"children": cells}}}},
		}}}}
		if err := json.NewEncoder(w).Encode(payload); err != nil {
			t.Errorf("encode Dash fixture: %v", err)
		}
	}))
	defer server.Close()

	rows, err := QueryCharacterReplays(server.URL, 0, 0)
	if err != nil {
		t.Fatal(err)
	}
	if !sawDash || len(rows) != 1 || rows[0].Filename != "legacy.dat" || rows[0].Winner != 1 || rows[0].P1CharID != 0 {
		t.Fatalf("Dash fallback rows = %+v (requested Dash=%v)", rows, sawDash)
	}
}

func TestParseReplayRoundRLELayout(t *testing.T) {
	raw := make([]byte, 65536)
	put32 := func(at int, value uint32) { binary.LittleEndian.PutUint32(raw[at:at+4], value) }
	put16 := func(at int, value uint16) { binary.LittleEndian.PutUint16(raw[at:at+2], value) }
	put32(0x0010, 1)
	put32(0x0020, 2026)
	put32(0x0024, 12)
	put32(0x0028, 25)
	put32(0x0230, 32)
	put32(0x0234, 10)
	put32(0x0840, 2)
	put32(0x0488, 3)
	put32(0x048C, 1)
	put32(0x0528, 2)
	put32(0x052C, 0)

	off := 0x08CC
	write := func(word, count uint16) {
		put16(off, word)
		put16(off+2, count)
		off += 4
	}
	write(0x10, 2)
	write(0x20, 1)
	write(0x30, 3)
	write(0x40, 2)
	write(0x50, 2)
	for i := 0; i < 8; i++ { // remaining four rounds still consume one pair per side
		write(0, 0)
	}

	rep, err := ParseReplayBytes(raw)
	if err != nil {
		t.Fatal(err)
	}
	if rep.Date != 20261225 {
		t.Fatalf("decoded date = %d", rep.Date)
	}
	put32(0x0024, 13)
	if undated, err := ParseReplayBytes(raw); err != nil || undated.Date != 0 {
		t.Fatalf("bad header date should leave the replay undated: %v", err)
	}
	if rep.P1Code != "su" || rep.P2Code != "ha" || rep.RoundCount != 2 || len(rep.Rounds) != 2 {
		t.Fatalf("unexpected replay header: %+v", rep)
	}
	if got := rep.Rounds[0].P1Inputs; len(got) != 3 || got[0] != 0x10 || got[1] != 0x10 || got[2] != 0x20 {
		t.Fatalf("round 0 P1 RLE = %v", got)
	}
	if got := rep.Rounds[0].P2Inputs; len(got) != 3 || got[0] != 0x30 || got[2] != 0x30 {
		t.Fatalf("round 0 P2 RLE = %v", got)
	}
	if rep.Rounds[0].Winner != 1 || rep.Rounds[1].Winner != 2 || rep.Rounds[1].P1Inputs[1] != 0x40 {
		t.Fatalf("round 1 header/input mismatch: %+v", rep.Rounds[1])
	}
	if _, err := ParseReplayBytes(raw[:off-1]); err == nil {
		t.Fatal("truncated final empty-side pair was accepted")
	}
}

func TestDownloadReplayValidatesAndCaches(t *testing.T) {
	raw := make([]byte, 65536)
	binary.LittleEndian.PutUint32(raw[0x0010:0x0014], 1)
	binary.LittleEndian.PutUint32(raw[0x0230:0x0234], 0)
	binary.LittleEndian.PutUint32(raw[0x0234:0x0238], 1)
	binary.LittleEndian.PutUint32(raw[0x0840:0x0844], 1)
	binary.LittleEndian.PutUint32(raw[0x0488:0x048C], 1)
	for off := 0x08CC; off < 0x08CC+12*4; off += 4 {
		binary.LittleEndian.PutUint16(raw[off+2:off+4], 1)
	}
	requests := 0
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		requests++
		_, _ = w.Write(raw)
	}))
	defer server.Close()
	cache := t.TempDir()
	meta := ReplayMeta{Filename: "sample.dat", DownloadURL: server.URL + "/download/sample.dat"}
	path, err := DownloadReplay(meta, cache)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(path, []byte("stale cache"), 0o644); err != nil {
		t.Fatal(err)
	}
	if _, err := DownloadReplay(meta, cache); err != nil {
		t.Fatal(err)
	}
	if _, err := DownloadReplay(ReplayMeta{Filename: meta.Filename}, cache); err != nil {
		t.Fatal(err)
	}
	if requests != 2 {
		t.Fatalf("download requests = %d, want corrupt cache repaired then reused", requests)
	}
	if _, err := DownloadReplay(ReplayMeta{Filename: "../escape.dat", DownloadURL: meta.DownloadURL}, cache); err == nil {
		t.Fatal("path-traversing replay filename was accepted")
	}
	stored, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	if _, err := ParseReplayBytes(stored); err != nil {
		t.Fatal(err)
	}
}

func TestPlainReplayFilenameRejectsWindowsDevices(t *testing.T) {
	for _, name := range []string{"NUL.dat", "con.DAT", "CON.extra.dat", "PRN.dat", "AUX.dat", "COM1.dat", "com9.dat", "LPT1.dat", "lpt9.extra.dat", "../escape.dat", "C:sample.dat"} {
		if plainReplayFilename(name) {
			t.Errorf("unsafe Windows replay filename accepted: %q", name)
		}
	}
	for _, name := range []string{"sample.dat", "replay-01.DAT", "COM0.dat", "COM10.dat", "LPT10.dat", "NUL-replay.dat"} {
		if !plainReplayFilename(name) {
			t.Errorf("ordinary replay filename rejected: %q", name)
		}
	}
}

func containsLine(text, want string) bool {
	for _, line := range strings.Split(text, "\n") {
		if line == want {
			return true
		}
	}
	return false
}

func TestParseRealReplaySample(t *testing.T) {
	p := filepath.Join("..", "..", "work", "replays", "sample1.dat")
	raw, err := os.ReadFile(p)
	if err != nil {
		t.Skipf("sample replay not present: %v", err)
	}
	rep, err := ParseReplayBytes(raw)
	if err != nil {
		t.Fatalf("ParseReplayBytes failed: %v", err)
	}
	if rep.P1Code != "su" || rep.P2Code != "ha" || rep.MatchWinner != 1 || rep.RoundCount != 3 {
		t.Fatalf("unexpected header: p1=%s p2=%s winner=%d rounds=%d", rep.P1Code, rep.P2Code, rep.MatchWinner, rep.RoundCount)
	}
	for i, rd := range rep.Rounds {
		if len(rd.P1Inputs) != rd.Frames || len(rd.P2Inputs) != rd.Frames {
			t.Fatalf("round %d frame mismatch: got p1=%d p2=%d want %d", i, len(rd.P1Inputs), len(rd.P2Inputs), rd.Frames)
		}
	}

	ins := MineCharacterReplays("su", []*Replay{rep})
	if ins.Metrics.WinRounds != 2 || ins.Metrics.LossRounds != 1 {
		t.Fatalf("expected su 2W-1L rounds, got %dW-%dL", ins.Metrics.WinRounds, ins.Metrics.LossRounds)
	}
	t.Logf("su sample mined: opener=%s neutral=%v specials=%v trans=%d agg=%d%%",
		ins.TopOpenerToken, ins.BestNeutral, ins.BestSpecials, len(ins.BestTransitions), ins.Metrics.AggressionPct)
}
