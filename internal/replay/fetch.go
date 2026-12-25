package replay

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

// ReplayMeta holds metadata returned by the configured replay database.
type ReplayMeta struct {
	UploadDatetime string `json:"upload_datetime"`
	P1Name         string `json:"p1_name"`
	P1Toon         string `json:"p1_toon"`
	P1CharID       int    `json:"p1_char_id"`
	P2Name         string `json:"p2_name"`
	P2Toon         string `json:"p2_toon"`
	P2CharID       int    `json:"p2_char_id"`
	Winner         int    `json:"winner"` // normalized: 1 = P1, 2 = P2, 0 = unknown
	Filename       string `json:"filename"`
	DownloadURL    string `json:"download_url"`
	P1SteamID      string `json:"p1_steamid64"`
	P2SteamID      string `json:"p2_steamid64"`
	MatchDatetime  string `json:"datetime"`
}

// QueryCharacterReplays supports the v9 Replay Database API, its v1 JSON
// fallback, and the older Dash endpoint, in that order.
func QueryCharacterReplays(baseURL string, charID int, page int) ([]ReplayMeta, error) {
	if strings.TrimSpace(baseURL) == "" {
		return nil, fmt.Errorf("a replay database URL is required")
	}
	baseURL = strings.TrimRight(baseURL, "/")
	if charID < 0 || charID >= len(CharIDToCode) {
		return nil, fmt.Errorf("invalid character ID %d", charID)
	}
	if page < 0 {
		return nil, fmt.Errorf("invalid replay page %d", page)
	}

	// Improvement Mod v9 uses API v2 when the replay server provides it. The
	// replay listing endpoint supports up to 100 rows per GET; bundle downloads
	// have a separate larger POST limit. One page is enough to rank the sample
	// and avoids fetching the whole database just to build a local style model.
	client := &http.Client{Timeout: 25 * time.Second}
	const pageSize = 100
	v2URL := fmt.Sprintf("%s/api/v2/replays?limit=%d&character=%d&count=1&offset=%d", baseURL, pageSize, charID, page*pageSize)
	downloadBaseURL := replayDownloadBaseURL(baseURL)
	if rows, _, _, ok := queryReplayAPI(client, v2URL, downloadBaseURL); ok {
		return rows, nil
	}

	// The public server may not have enabled v2 yet (the game itself has the
	// same fallback). Its v1 JSON API is not the Plotly callback used by older
	// versions of this tool.
	legacyBaseURL := legacyReplayListingBaseURL(baseURL)
	v1URL := fmt.Sprintf("%s/api/replays?page=%d&per_page=%d&p1_character_id=%d", legacyBaseURL, page+1, pageSize, charID)
	if rows, _, _, ok := queryReplayAPI(client, v1URL, downloadBaseURL); ok {
		return rows, nil
	}

	payload := map[string]any{
		"output": "..query-results.children...warning-text-latest.children...page-num.data..",
		"outputs": []map[string]string{
			{"id": "query-results", "property": "children"},
			{"id": "warning-text-latest", "property": "children"},
			{"id": "page-num", "property": "data"},
		},
		"inputs": []map[string]any{
			{"id": "page-request", "property": "data", "value": map[string]int{"page": page}},
		},
		"changedPropIds": []string{"page-request.data"},
		"state": []map[string]any{
			{"id": "query-button", "property": "n_clicks", "value": 1},
			{"id": "date-range", "property": "start_date", "value": nil},
			{"id": "date-range", "property": "end_date", "value": nil},
			{"id": "p1-input", "property": "value", "value": nil},
			{"id": "p1-steamid64-input", "property": "value", "value": nil},
			{"id": "p1-toon", "property": "value", "value": charID},
		},
	}

	bodyBytes, err := json.Marshal(payload)
	if err != nil {
		return nil, err
	}

	req, err := http.NewRequest("POST", legacyBaseURL+"/_dash-update-component", bytes.NewReader(bodyBytes))
	if err != nil {
		return nil, err
	}
	req.Header.Set("Content-Type", "application/json")
	req.Header.Set("User-Agent", "bbcf-ai-replay-miner/5.2")

	resp, err := client.Do(req)
	if err != nil {
		return nil, fmt.Errorf("query replay DB char=%d: %w", charID, err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return nil, fmt.Errorf("query replay DB char=%d: HTTP %d", charID, resp.StatusCode)
	}

	raw, err := io.ReadAll(resp.Body)
	if err != nil {
		return nil, err
	}
	rows, err := parseDashReplayTable(raw)
	if err != nil {
		return nil, err
	}
	for i := range rows {
		rows[i].P1CharID = characterIDFromLabel(rows[i].P1Toon)
		rows[i].P2CharID = characterIDFromLabel(rows[i].P2Toon)
	}
	return rows, nil
}

type apiReplayRow struct {
	Filename       string          `json:"filename"`
	DateTime       string          `json:"datetime_"`
	UploadDatetime string          `json:"upload_datetime_"`
	P1             json.RawMessage `json:"p1"`
	P2             json.RawMessage `json:"p2"`
	P1SteamID      json.RawMessage `json:"p1_steamid64"`
	P2SteamID      json.RawMessage `json:"p2_steamid64"`
	P1Toon         json.RawMessage `json:"p1_toon"`
	P2Toon         json.RawMessage `json:"p2_toon"`
	Winner         json.RawMessage `json:"winner"`
	DownloadURL    string          `json:"download_url"`
}

type replayAPIResponse struct {
	Replays    []apiReplayRow `json:"replays"`
	NextCursor string         `json:"next_cursor"`
	Count      int            `json:"count"`
	MaxPage    int            `json:"max_page"`
}

// Improvement Mod v9 lists replay metadata on the website, but replay files
// are served by the upload host configured in settings.ini. Prefer an explicit
// override, otherwise use the upload host supplied by the caller.
func replayDownloadBaseURL(baseURL string) string {
	if configured := strings.TrimRight(strings.TrimSpace(os.Getenv("BBCF_REPLAY_DOWNLOAD_URL")), "/"); configured != "" {
		return configured
	}
	return strings.TrimRight(strings.TrimSpace(baseURL), "/")
}

func legacyReplayListingBaseURL(baseURL string) string {
	if configured := strings.TrimRight(strings.TrimSpace(os.Getenv("BBCF_REPLAY_LISTING_URL")), "/"); configured != "" {
		return configured
	}
	return strings.TrimRight(strings.TrimSpace(baseURL), "/")
}

func queryReplayAPI(client *http.Client, requestURL, downloadBaseURL string) ([]ReplayMeta, string, int, bool) {
	req, err := http.NewRequest(http.MethodGet, requestURL, nil)
	if err != nil {
		return nil, "", 0, false
	}
	req.Header.Set("User-Agent", "bbcf-ai-replay-miner/6.0")
	resp, err := client.Do(req)
	if err != nil {
		return nil, "", 0, false
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return nil, "", 0, false
	}
	var payload replayAPIResponse
	if err := json.NewDecoder(io.LimitReader(resp.Body, 32<<20)).Decode(&payload); err != nil || payload.Replays == nil {
		return nil, "", 0, false
	}
	rows := make([]ReplayMeta, 0, len(payload.Replays))
	for _, row := range payload.Replays {
		if !plainReplayFilename(row.Filename) {
			continue
		}
		p1ID, p1OK := jsonInt(row.P1Toon)
		p2ID, p2OK := jsonInt(row.P2Toon)
		if !p1OK || !p2OK || p1ID < 0 || p1ID >= len(CharIDToCode) || p2ID < 0 || p2ID >= len(CharIDToCode) {
			continue
		}
		p1Steam, _ := jsonText(row.P1SteamID)
		p2Steam, _ := jsonText(row.P2SteamID)
		p1Name, _ := jsonText(row.P1)
		p2Name, _ := jsonText(row.P2)
		winner := replayWinnerFromAPI(row.Winner)
		downloadURL := row.DownloadURL
		if downloadURL == "" && row.Filename != "" && downloadBaseURL != "" {
			downloadURL = strings.TrimRight(downloadBaseURL, "/") + "/download/" + url.PathEscape(row.Filename)
		}
		rows = append(rows, ReplayMeta{
			UploadDatetime: row.UploadDatetime,
			P1Name:         p1Name,
			P1Toon:         charLabel(p1ID),
			P1CharID:       p1ID,
			P2Name:         p2Name,
			P2Toon:         charLabel(p2ID),
			P2CharID:       p2ID,
			Winner:         winner,
			Filename:       row.Filename,
			DownloadURL:    downloadURL,
			P1SteamID:      p1Steam,
			P2SteamID:      p2Steam,
			MatchDatetime:  row.DateTime,
		})
	}
	return rows, payload.NextCursor, payload.Count, true
}

// Replay Database API v1/v2 report winner as 0=P1 and 1=P2. Keep ReplayMeta's
// public/internal convention (1=P1, 2=P2) for the ranking code and Dash rows.
func replayWinnerFromAPI(raw json.RawMessage) int {
	winner, ok := jsonInt(raw)
	if !ok {
		return 0
	}
	switch winner {
	case 0:
		return 1
	case 1:
		return 2
	default:
		return 0
	}
}

func jsonInt(raw json.RawMessage) (int, bool) {
	if len(raw) == 0 || string(raw) == "null" {
		return -1, false
	}
	var n int
	if err := json.Unmarshal(raw, &n); err == nil {
		return n, true
	}
	var text string
	if err := json.Unmarshal(raw, &text); err != nil {
		return -1, false
	}
	n, err := strconv.Atoi(text)
	return n, err == nil
}

func jsonText(raw json.RawMessage) (string, bool) {
	if len(raw) == 0 || string(raw) == "null" {
		return "", false
	}
	var text string
	if err := json.Unmarshal(raw, &text); err == nil {
		return text, true
	}
	return string(raw), true
}

func charLabel(id int) string {
	labels := [...]string{
		"Ragna", "Jin", "Noel", "Rachel", "Taokaka", "Tager", "Litchi", "Arakune", "Bang", "Carl",
		"Hakumen", "Nu", "Tsubaki", "Hazama", "Mu", "Makoto", "Valkenhayn", "Platinum", "Relius", "Izayoi",
		"Amane", "Bullet", "Azrael", "Kagura", "Kokonoe", "Terumi", "Celica", "Lambda", "Hibiki", "Nine",
		"Naoto", "Izanami", "Susanoo", "Es", "Mai", "Jubei",
	}
	if id < 0 || id >= len(labels) {
		return ""
	}
	return labels[id]
}

func characterIDFromLabel(label string) int {
	label = strings.ToLower(strings.TrimSpace(label))
	for id := range CharIDToCode {
		if strings.ToLower(charLabel(id)) == label {
			return id
		}
	}
	return -1
}

func findDashNodeByType(v any, targetType string) map[string]any {
	switch cur := v.(type) {
	case map[string]any:
		if t, ok := cur["type"].(string); ok && t == targetType {
			return cur
		}
		if props, ok := cur["props"].(map[string]any); ok {
			if found := findDashNodeByType(props["children"], targetType); found != nil {
				return found
			}
		}
		for _, child := range cur {
			if found := findDashNodeByType(child, targetType); found != nil {
				return found
			}
		}
	case []any:
		for _, elem := range cur {
			if found := findDashNodeByType(elem, targetType); found != nil {
				return found
			}
		}
	}
	return nil
}

// parseDashReplayTable extracts ReplayMeta rows from the Dash response JSON tree.
func parseDashReplayTable(raw []byte) ([]ReplayMeta, error) {
	var root map[string]any
	if err := json.Unmarshal(raw, &root); err != nil {
		return nil, err
	}
	respObj, _ := root["response"].(map[string]any)
	qrObj, _ := respObj["query-results"].(map[string]any)
	tbodyObj := findDashNodeByType(qrObj["children"], "Tbody")
	if tbodyObj == nil {
		return nil, nil
	}
	tbodyProps, _ := tbodyObj["props"].(map[string]any)
	rows, _ := tbodyProps["children"].([]any)

	out := make([]ReplayMeta, 0, len(rows))
	for _, rowAny := range rows {
		rowMap, _ := rowAny.(map[string]any)
		rowProps, _ := rowMap["props"].(map[string]any)
		cells, _ := rowProps["children"].([]any)
		if len(cells) < 13 {
			continue
		}

		cellText := func(idx int) string {
			cm, _ := cells[idx].(map[string]any)
			cp, _ := cm["props"].(map[string]any)
			switch v := cp["children"].(type) {
			case string:
				return v
			case float64:
				return fmt.Sprintf("%.0f", v)
			case map[string]any:
				p, _ := v["props"].(map[string]any)
				if s, ok := p["children"].(string); ok {
					return s
				}
			}
			return ""
		}
		cellHref := func(idx int) string {
			cm, _ := cells[idx].(map[string]any)
			cp, _ := cm["props"].(map[string]any)
			aObj, _ := cp["children"].(map[string]any)
			aProps, _ := aObj["props"].(map[string]any)
			href, _ := aProps["href"].(string)
			return href
		}

		winner := 0
		switch cellText(6) {
		case "1":
			winner = 1
		case "2":
			winner = 2
		}

		rm := ReplayMeta{
			UploadDatetime: cellText(0),
			P1Name:         cellText(1),
			P1Toon:         cellText(2),
			P2Name:         cellText(3),
			P2Toon:         cellText(4),
			Winner:         winner,
			Filename:       cellText(8),
			DownloadURL:    cellHref(8),
			P1SteamID:      cellText(9),
			P2SteamID:      cellText(10),
			MatchDatetime:  cellText(12),
		}
		if rm.Filename != "" && strings.HasPrefix(rm.DownloadURL, "http") {
			out = append(out, rm)
		}
	}
	return out, nil
}

// DownloadReplay downloads one .dat replay into cacheDir/<filename> (reusing cached files).
func DownloadReplay(meta ReplayMeta, cacheDir string) (string, error) {
	if !plainReplayFilename(meta.Filename) {
		return "", fmt.Errorf("invalid replay filename %q", meta.Filename)
	}
	if err := os.MkdirAll(cacheDir, 0o755); err != nil {
		return "", err
	}
	dst := filepath.Join(cacheDir, meta.Filename)
	if validCachedReplay(dst) {
		return dst, nil
	}
	downloadURL, err := url.Parse(meta.DownloadURL)
	if err != nil || (downloadURL.Scheme != "http" && downloadURL.Scheme != "https") || downloadURL.Host == "" {
		return "", fmt.Errorf("invalid download URL for %s", meta.Filename)
	}

	client := &http.Client{Timeout: 20 * time.Second}
	resp, err := client.Get(downloadURL.String())
	if err != nil {
		return "", err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return "", fmt.Errorf("download %s: HTTP %d", meta.Filename, resp.StatusCode)
	}
	raw, err := io.ReadAll(io.LimitReader(resp.Body, 65537))
	if err != nil {
		return "", err
	}
	if len(raw) > 65536 {
		return "", fmt.Errorf("downloaded %s too large (%d bytes)", meta.Filename, len(raw))
	}
	if _, err := ParseReplayBytes(raw); err != nil {
		return "", fmt.Errorf("downloaded %s is not a valid replay: %w", meta.Filename, err)
	}
	tmpFile, err := os.CreateTemp(cacheDir, meta.Filename+"-*.part")
	if err != nil {
		return "", err
	}
	tmp := tmpFile.Name()
	if _, err := tmpFile.Write(raw); err != nil {
		_ = tmpFile.Close()
		_ = os.Remove(tmp)
		return "", err
	}
	if err := tmpFile.Close(); err != nil {
		_ = os.Remove(tmp)
		return "", err
	}
	if err := os.Rename(tmp, dst); err != nil {
		_ = os.Remove(tmp)
		if validCachedReplay(dst) {
			return dst, nil
		}
		return "", err
	}
	return dst, nil
}

func validCachedReplay(path string) bool {
	info, err := os.Stat(path)
	if err != nil || info.Size() < 0x08CC+12*4 || info.Size() > 65536 {
		return false
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		return false
	}
	_, err = ParseReplayBytes(raw)
	return err == nil
}

func plainReplayFilename(name string) bool {
	if name == "" || len(name) > 64 || filepath.Base(name) != name || !strings.EqualFold(filepath.Ext(name), ".dat") {
		return false
	}
	stem := strings.ToUpper(strings.SplitN(name, ".", 2)[0])
	switch stem {
	case "", "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$", "CLOCK$":
		return false
	}
	if len(stem) == 4 && (strings.HasPrefix(stem, "COM") || strings.HasPrefix(stem, "LPT")) && stem[3] >= '1' && stem[3] <= '9' {
		return false
	}
	for _, c := range name {
		if !(c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c >= '0' && c <= '9' || c == '.' || c == '_' || c == '-') {
			return false
		}
	}
	return true
}

// FetchWinningReplaysForChar queries the replay database for character `code`, ranks players by
// winning frequency (cherry-picking the strongest active winners in the DB!), and downloads up to
// `maxCount` replays into rawCacheDir.
func FetchWinningReplaysForChar(baseURL, code, rawCacheDir string, maxCount int) ([]string, []ReplayMeta, error) {
	if maxCount < 0 {
		return nil, nil, fmt.Errorf("invalid replay count %d", maxCount)
	}
	if maxCount == 0 {
		return nil, nil, nil
	}
	charID, ok := CodeToCharID[code]
	if !ok {
		return nil, nil, fmt.Errorf("unknown character code %q", code)
	}
	rows, err := QueryCharacterReplays(baseURL, charID, 0)
	if err != nil {
		return nil, nil, err
	}
	if len(rows) == 0 {
		return nil, nil, nil
	}

	// Count wins per SteamID64 in this character's replay pool so we prioritize proven winning players!
	playerWins := make(map[string]int)
	playerGames := make(map[string]int)
	for _, r := range rows {
		if r.P1SteamID != "" {
			playerGames[r.P1SteamID]++
			if r.Winner == 1 {
				playerWins[r.P1SteamID]++
			}
		}
		if r.P2SteamID != "" {
			playerGames[r.P2SteamID]++
			if r.Winner == 2 {
				playerWins[r.P2SteamID]++
			}
		}
	}

	// Score each replay: STRICTLY prioritize matches where the target character WON,
	// ranked by proven multi-win players in the DB!
	type scoredRow struct {
		meta  ReplayMeta
		score float64
	}
	scored := make([]scoredRow, 0, len(rows))
	seenFile := make(map[string]bool)
	for _, r := range rows {
		if seenFile[r.Filename] {
			continue
		}
		seenFile[r.Filename] = true
		p1IsTarget := r.P1CharID == charID
		p2IsTarget := r.P2CharID == charID
		targetWon := (p1IsTarget && r.Winner == 1) || (p2IsTarget && r.Winner == 2)

		winID := r.P1SteamID
		if r.Winner == 2 {
			winID = r.P2SteamID
		}
		wins := playerWins[winID]
		games := playerGames[winID]
		wr := 0.5
		if games > 0 {
			wr = float64(wins) / float64(games)
		}
		sc := wr*100.0 + float64(wins)*12.0
		if targetWon {
			sc += 500.0 // Strongly cherry-pick replays where THIS character WON!
		}
		if r.P1Toon != r.P2Toon {
			sc += 15.0
		}
		scored = append(scored, scoredRow{meta: r, score: sc})
	}
	sort.Slice(scored, func(i, j int) bool {
		return scored[i].score > scored[j].score
	})

	if maxCount > len(scored) {
		maxCount = len(scored)
	}
	chosen := make([]ReplayMeta, 0, maxCount)
	for i := 0; i < maxCount; i++ {
		chosen = append(chosen, scored[i].meta)
	}

	// Download chosen replays concurrently (polite 4-worker pool)
	paths := make([]string, len(chosen))
	var wg sync.WaitGroup
	sem := make(chan struct{}, 4)
	for i, m := range chosen {
		wg.Add(1)
		go func(idx int, meta ReplayMeta) {
			defer wg.Done()
			sem <- struct{}{}
			defer func() { <-sem }()
			if p, derr := DownloadReplay(meta, rawCacheDir); derr == nil {
				paths[idx] = p
			}
		}(i, m)
	}
	wg.Wait()

	validPaths := make([]string, 0, len(paths))
	validMetas := make([]ReplayMeta, 0, len(paths))
	for i, p := range paths {
		if p != "" {
			validPaths = append(validPaths, p)
			validMetas = append(validMetas, chosen[i])
		}
	}
	return validPaths, validMetas, nil
}
