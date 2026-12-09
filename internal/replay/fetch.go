package replay

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"time"
)

// ReplayMeta holds metadata returned by the configured replay database.
type ReplayMeta struct {
	UploadDatetime string `json:"upload_datetime"`
	P1Name         string `json:"p1_name"`
	P1Toon         string `json:"p1_toon"`
	P2Name         string `json:"p2_name"`
	P2Toon         string `json:"p2_toon"`
	Winner         int    `json:"winner"` // 1 or 2
	Filename       string `json:"filename"`
	DownloadURL    string `json:"download_url"`
	P1SteamID      string `json:"p1_steamid64"`
	P2SteamID      string `json:"p2_steamid64"`
	MatchDatetime  string `json:"datetime"`
}

// QueryCharacterReplays queries the replay service's Plotly Dash endpoint
// for matches featuring character ID (0..35).
func QueryCharacterReplays(baseURL string, charID int, page int) ([]ReplayMeta, error) {
	if strings.TrimSpace(baseURL) == "" {
		return nil, fmt.Errorf("a replay database URL is required")
	}
	baseURL = strings.TrimRight(baseURL, "/")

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

	client := &http.Client{Timeout: 25 * time.Second}
	req, err := http.NewRequest("POST", baseURL+"/_dash-update-component", bytes.NewReader(bodyBytes))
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
	return parseDashReplayTable(raw)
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
	if err := os.MkdirAll(cacheDir, 0o755); err != nil {
		return "", err
	}
	dst := filepath.Join(cacheDir, meta.Filename)
	if info, err := os.Stat(dst); err == nil && info.Size() >= 0x0900 {
		return dst, nil
	}

	client := &http.Client{Timeout: 20 * time.Second}
	resp, err := client.Get(meta.DownloadURL)
	if err != nil {
		return "", err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return "", fmt.Errorf("download %s: HTTP %d", meta.Filename, resp.StatusCode)
	}
	raw, err := io.ReadAll(resp.Body)
	if err != nil {
		return "", err
	}
	if len(raw) < 0x0900 {
		return "", fmt.Errorf("downloaded %s too small (%d bytes)", meta.Filename, len(raw))
	}
	if err := os.WriteFile(dst, raw, 0o644); err != nil {
		return "", err
	}
	return dst, nil
}

// FetchWinningReplaysForChar queries the replay database for character `code`, ranks players by
// winning frequency (cherry-picking the strongest active winners in the DB!), and downloads up to
// `maxCount` replays into rawCacheDir.
func FetchWinningReplaysForChar(baseURL, code, rawCacheDir string, maxCount int) ([]string, []ReplayMeta, error) {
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
	targetCode := code
	toonMatchesTarget := func(toonName string) bool {
		low := strings.ToLower(strings.TrimSpace(toonName))
		for id, c := range CharIDToCode {
			if c == targetCode {
				// Match either exact Dash display label or prefix
				labels := [36]string{
					"ragna", "jin", "noel", "rachel", "taokaka", "tager",
					"litchi", "arakune", "bang", "carl", "hakumen", "nu",
					"tsubaki", "hazama", "mu", "makoto", "valkenhayn", "platinum",
					"relius", "izayoi", "amane", "bullet", "azrael", "kagura",
					"kokonoe", "terumi", "celica", "lambda", "hibiki", "nine",
					"naoto", "izanami", "susanoo", "es", "mai", "jubei",
				}
				return low == labels[id]
			}
		}
		return false
	}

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
		p1IsTarget := toonMatchesTarget(r.P1Toon)
		p2IsTarget := toonMatchesTarget(r.P2Toon)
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
