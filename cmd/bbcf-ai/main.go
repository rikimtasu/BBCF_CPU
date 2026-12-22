// bbcf-ai: Unified Go CLI for the BlazBlue: Centralfiction CPU AI Improvement Mod.
// Orchestrates DFAS/FPAC + .jonbin parsing (bbtools port), Dustloop Cargo/Wiki fetching,
// ASWTools BBScript decompile/compile, Boss & Human AI synthesis, BBCF-IM safety auditing,
// and zero-disk-touch Tier 2 DinputDllWrapper deployment.
package main

import (
	"bytes"
	"encoding/binary"
	"encoding/json"
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"

	"bbcf-ai/internal/ai"
	"bbcf-ai/internal/bbs"
	"bbcf-ai/internal/bbtools"
	"bbcf-ai/internal/dustloop"
	"bbcf-ai/internal/jonbin"
	"bbcf-ai/internal/mapper"
	"bbcf-ai/internal/pac"
	"bbcf-ai/internal/replay"
)

var defaultGameDir = findSteamGameDir()

var pilotChars = []string{"rg", "jn", "ny"}

func findSteamGameDir() string {
	if dir := os.Getenv("BBCF_GAME_DIR"); dir != "" {
		return dir
	}
	steam := filepath.Join(os.Getenv("ProgramFiles(x86)"), "Steam")
	libraries := []string{steam}
	vdf, _ := os.ReadFile(filepath.Join(steam, "steamapps", "libraryfolders.vdf"))
	for _, line := range strings.Split(string(vdf), "\n") {
		key, value, ok := strings.Cut(strings.TrimSpace(line), `"path"`)
		if ok && key == "" {
			libraries = append(libraries, strings.ReplaceAll(strings.Trim(strings.TrimSpace(value), `"`), `\\`, `\`))
		}
	}
	for _, lib := range libraries {
		dir := filepath.Join(lib, "steamapps", "common", "BlazBlue Centralfiction")
		if _, err := os.Stat(filepath.Join(dir, "BBCF.exe")); err == nil {
			return dir
		}
	}
	return filepath.Join(steam, "steamapps", "common", "BlazBlue Centralfiction")
}

func main() {
	if len(os.Args) < 2 {
		usage()
		os.Exit(1)
	}

	root, err := os.Getwd()
	if err != nil {
		fatal(err)
	}

	sub := os.Args[1]
	args := os.Args[2:]

	switch sub {
	case "fetch":
		cmdFetch(root, args)
	case "map":
		cmdMap(root, args)
	case "build":
		cmdBuild(root, args)
	case "verify":
		cmdVerify(root, args)
	case "deploy":
		cmdDeploy(root, args)
	case "status":
		cmdStatus(root, args)
	case "parse":
		cmdParse(root, args)
	case "combos":
		cmdCombos(root, args)
	case "replays":
		cmdReplays(root, args)
	case "dlcompare":
		cmdDLCompare(root, args)
	default:
		usage()
		os.Exit(1)
	}
}

func usage() {
	fmt.Println(`bbcf-ai — BlazBlue: Centralfiction CPU AI Improvement Mod CLI (Unified Pure Go)

Commands:
  fetch  [chars...]                             Fetch & cache Dustloop Starter + Overview + MoveData + Combos + Strategy (or "all")
  map    [--game DIR] [chars...]                Unpack PAC, extract .jonbin hitboxes, map Dustloop inputs <-> BBScript skills
  build  [--game DIR] [--plans-only] [chars...]
                                                Build single-profile MatchInit PACs, fighter plans, and char_tactics.tsv to dist/
  replays [--url URL] [--per-char N] [--offline] [chars...]
                                                 Fetch and mine replay inputs for replay-inspired character styles
  verify [--game DIR] [chars...]
                                                Verify byte integrity, zero non-MatchInit diffs, and BBCF-IM ScrStateReader safety
  parse  <scr_XX.bin|char_XX_scr.pac> [out.py]  Pure-Go BBTools-py3 script decompiler (dumps readable BBCF script)
  combos [--game DIR] [chars...]                Inspect extracted MoveDB & combo routes
  dlcompare [--refresh] [--out FILE] [chars...] Compare fair meterless plan routes with Dustloop combo tables
  deploy [--game DIR]                           Install loader DLL + ini + single-profile dist/ data (never touches vanilla PACs!)
  status [--game DIR]                           Check vanilla files, built packs, loader DLL, and BBCF-IM settings.ini status`)
}

func resolveChars(args []string) []string {
	if len(args) == 0 {
		return pilotChars
	}
	if len(args) == 1 && strings.EqualFold(args[0], "all") {
		all := make([]string, 0, len(dustloop.CharWikiPage))
		for k := range dustloop.CharWikiPage {
			all = append(all, k)
		}
		sort.Strings(all)
		return all
	}
	return args
}

func cmdFetch(root string, args []string) {
	fs := flag.NewFlagSet("fetch", flag.ExitOnError)
	fs.Parse(args)
	chars := resolveChars(fs.Args())

	var wg sync.WaitGroup
	var mu sync.Mutex
	var failed int
	sem := make(chan struct{}, 2)

	for _, ch := range chars {
		wg.Add(1)
		go func(code string) {
			defer wg.Done()
			sem <- struct{}{}
			defer func() { <-sem }()
			data, err := dustloop.FetchCharacter(code)
			mu.Lock()
			defer mu.Unlock()
			if err != nil {
				fmt.Printf("[FAIL] %s: %v\n", code, err)
				failed++
				return
			}
			out := filepath.Join(root, "data", "dustloop", code+".json")
			if err := dustloop.SaveCache(data, out); err != nil {
				fmt.Printf("[FAIL] %s save: %v\n", code, err)
				failed++
				return
			}
			fmt.Printf("[OK] %-2s (%-20s) starter=%-5t key=%2d arch=%-11s moves=%2d combos=%2d\n",
				code, data.WikiName, data.StarterHasGuide, len(data.StarterKeyMoves), data.OverviewArchetype,
				len(data.Moves), len(data.ComboRoutes))
		}(ch)
	}
	wg.Wait()
	if failed > 0 {
		os.Exit(1)
	}
}

func ensureUnpackedBin(root, gameDir, code string) (string, error) {
	charDir := filepath.Join(gameDir, "data", "Char")
	scrPac := filepath.Join(charDir, fmt.Sprintf("char_%s_scr.pac", code))
	unpDir := filepath.Join(root, "work", "vanilla", code)
	binPath := filepath.Join(unpDir, fmt.Sprintf("scr_%s.bin", code))

	if _, err := os.Stat(binPath); err != nil {
		if _, err := pac.UnpackToDir(scrPac, unpDir); err != nil {
			return "", fmt.Errorf("unpack %s: %w", scrPac, err)
		}
	}
	return binPath, nil
}

func loadUnpackedEA(root, code string) *bbtools.BinScript {
	eaPath := filepath.Join(root, "work", "vanilla", code, fmt.Sprintf("scr_%sea.bin", code))
	raw, err := os.ReadFile(eaPath)
	if err != nil {
		return nil
	}
	eaBin, err := bbtools.ParseBinary(raw)
	if err != nil {
		return nil
	}
	return eaBin
}

func cmdCombos(root string, args []string) {
	fs := flag.NewFlagSet("combos", flag.ExitOnError)
	gameDir := fs.String("game", defaultGameDir, "BBCF Steam installation directory")
	fs.Parse(args)
	chars := resolveChars(fs.Args())

	pass3k, pass4k, passOD := 0, 0, 0
	for _, code := range chars {
		binPath, err := ensureUnpackedBin(root, *gameDir, code)
		if err != nil {
			fatal(err)
		}
		scr, err := bbs.ParseBinaryFile(binPath)
		if err != nil {
			fatal(err)
		}
		eaBin := loadUnpackedEA(root, code)
		hbs, err := ensureHitboxes(root, *gameDir, code)
		if err != nil {
			fatal(err)
		}
		db := ai.ExtractMoveDB(code, scr.Bin, eaBin, hbs)
		plan := ai.GenerateCombos(db)

		d0, d50, dOD := 0, 0, 0
		if plan.BestMeterless != nil {
			d0 = plan.BestMeterless.TotalDamage
		}
		if plan.BestMeter50 != nil {
			d50 = plan.BestMeter50.TotalDamage
		}
		if plan.BestMeterOD != nil {
			dOD = plan.BestMeterOD.TotalDamage
		}
		if d0 >= 3000 {
			pass3k++
		}
		if d50 >= 4000 {
			pass4k++
		}
		if dOD >= 4000 {
			passOD++
		}
		fmt.Printf("[%s] 0-Heat=%4d | 50-Heat=%4d | OD+50=%4d | launcher=%-11s | odCancel=%-10s\n",
			code, d0, d50, dOD, plan.BestLauncher, plan.BestODCancelFrom)
		fmt.Printf("     0H: %s\n", plan.BestMeterless.Notation())
		fmt.Printf("    50H: %s\n", plan.BestMeter50.Notation())
		fmt.Printf("    ODH: %s\n", plan.BestMeterOD.Notation())
	}
	fmt.Printf("\n[COMBOS] %d chars | Meterless>=3000: %d/%d | 50-Heat>=4000: %d/%d | OD+50>=4000: %d/%d\n",
		len(chars), pass3k, len(chars), pass4k, len(chars), passOD, len(chars))
}

func cmdReplays(root string, args []string) {
	fs := flag.NewFlagSet("replays", flag.ExitOnError)
	baseURL := fs.String("url", os.Getenv("BBCF_REPLAY_URL"), "BBCF_IM replay database URL (or set BBCF_REPLAY_URL)")
	perChar := fs.Int("per-char", 6, "Number of top winning replays to fetch per character")
	offline := fs.Bool("offline", false, "Skip HTTP fetching and mine cached data/replays/raw/*.dat only")
	fs.Parse(args)
	chars := resolveChars(fs.Args())

	rawDir := filepath.Join(root, "data", "replays", "raw")
	minedDir := filepath.Join(root, "data", "replays", "mined")
	_ = os.MkdirAll(rawDir, 0o755)
	_ = os.MkdirAll(minedDir, 0o755)

	if !*offline {
		if strings.TrimSpace(*baseURL) == "" {
			fatal(fmt.Errorf("set --url or BBCF_REPLAY_URL, or use --offline"))
		}
		fmt.Printf("[REPLAYS] Fetching up to %d winning replays per character for %d characters...\n", *perChar, len(chars))
		var wg sync.WaitGroup
		var mu sync.Mutex
		sem := make(chan struct{}, 2)
		totalFetched := 0
		for _, code := range chars {
			wg.Add(1)
			go func(c string) {
				defer wg.Done()
				sem <- struct{}{}
				defer func() { <-sem }()
				paths, _, err := replay.FetchWinningReplaysForChar(*baseURL, c, rawDir, *perChar)
				mu.Lock()
				defer mu.Unlock()
				if err != nil {
					fmt.Printf("[REPLAY:WARN] %-2s: %v\n", c, err)
					return
				}
				totalFetched += len(paths)
			}(code)
		}
		wg.Wait()
		fmt.Printf("[REPLAYS] Downloaded/cached %d replay selections into %s\n", totalFetched, rawDir)
	}

	// Parse EVERY cached .dat replay once so both P1 and P2 perspectives enrich all 36 chars!
	dirEntries, err := os.ReadDir(rawDir)
	if err != nil {
		fatal(err)
	}
	var allReplays []*replay.Replay
	for _, e := range dirEntries {
		if e.IsDir() || !strings.HasSuffix(strings.ToLower(e.Name()), ".dat") {
			continue
		}
		raw, rerr := os.ReadFile(filepath.Join(rawDir, e.Name()))
		if rerr != nil {
			continue
		}
		if rep, perr := replay.ParseReplayBytes(raw); perr == nil {
			allReplays = append(allReplays, rep)
		}
	}
	fmt.Printf("[REPLAYS] Decoded %d binary BBCF_IM replays from %s\n", len(allReplays), rawDir)

	var report strings.Builder
	fmt.Fprintf(&report, "# Cherry-Picked BBCF_IM Replay Options (%d decoded matches)\n", len(allReplays))
	minedCount := 0
	for _, code := range chars {
		ins := replay.MineCharacterReplays(code, allReplays)
		if err := replay.SaveInsights(ins, filepath.Join(minedDir, code+".json")); err != nil {
			fatal(err)
		}
		if ins.Metrics.ReplaysAnalyzed > 0 {
			minedCount++
		}
		topNeu := make([]string, 0, 4)
		for i := 0; i < len(ins.BestNeutral) && i < 4; i++ {
			topNeu = append(topNeu, fmt.Sprintf("%s(%.0f%%/%dW)", ins.BestNeutral[i].Token, ins.BestNeutral[i].WinRate*100, ins.BestNeutral[i].WinCount))
		}
		topSp := make([]string, 0, 3)
		for i := 0; i < len(ins.BestSpecials) && i < 3; i++ {
			topSp = append(topSp, fmt.Sprintf("%s(%.0f%%/%dW)", ins.BestSpecials[i].Token, ins.BestSpecials[i].WinRate*100, ins.BestSpecials[i].WinCount))
		}
		topTr := make([]string, 0, 3)
		for i := 0; i < len(ins.BestTransitions) && i < 3; i++ {
			topTr = append(topTr, fmt.Sprintf("%s>%s(%dW)", ins.BestTransitions[i].FromToken, ins.BestTransitions[i].ToToken, ins.BestTransitions[i].WinCount))
		}
		line := fmt.Sprintf("[%s] matches=%2d (%2dW/%2dL) opener=%-9s agg=%2d%% | neutral: %-42s | specials: %-32s | chains: %s",
			code, ins.Metrics.ReplaysAnalyzed, ins.Metrics.WinRounds, ins.Metrics.LossRounds,
			ins.TopOpenerToken, ins.Metrics.AggressionPct,
			strings.Join(topNeu, ", "), strings.Join(topSp, ", "), strings.Join(topTr, ", "))
		fmt.Println(line)
		report.WriteString(line + "\n")
	}
	reportPath := filepath.Join(root, "dist", "replay_options.txt")
	_ = os.MkdirAll(filepath.Dir(reportPath), 0o755)
	_ = os.WriteFile(reportPath, []byte(report.String()), 0o644)
	ghostOut := filepath.Join(root, "dist", "ghost_profiles.tsv")
	ghostCount, ghostErr := replay.WriteGhostProfiles(minedDir, ghostOut, replay.CharIDToCode[:])
	if ghostErr != nil {
		fatal(fmt.Errorf("ghost profiles: %w", ghostErr))
	}
	fmt.Printf("\n[REPLAYS] Mined & cherry-picked options for %d/%d characters -> %s\n", minedCount, len(chars), reportPath)
	fmt.Printf("[GHOST] Exported replay profiles for %d characters -> %s\n", ghostCount, ghostOut)
}

func cmdParse(root string, args []string) {
	if len(args) < 1 {
		fatal(fmt.Errorf("usage: bbcf-ai parse <scr_XX.bin|char_XX_scr.pac> [out.py]"))
	}
	inPath := args[0]
	var rawBin []byte
	var err error
	if strings.HasSuffix(strings.ToLower(inPath), ".pac") {
		arc, perr := pac.ParseFile(inPath)
		if perr != nil {
			fatal(perr)
		}
		base := strings.ToLower(filepath.Base(inPath))
		code := strings.TrimSuffix(strings.TrimPrefix(base, "char_"), "_scr.pac")
		ent, ok := arc.FindEntry("scr_" + code + ".bin")
		if !ok {
			fatal(fmt.Errorf("scr_%s.bin not found in %s", code, inPath))
		}
		rawBin = ent.Data
	} else {
		rawBin, err = os.ReadFile(inPath)
		if err != nil {
			fatal(err)
		}
	}
	parsed, err := bbtools.ParseBinary(rawBin)
	if err != nil {
		fatal(err)
	}
	text := bbtools.FormatReadable(parsed)
	if len(args) >= 2 {
		if err := os.MkdirAll(filepath.Dir(args[1]), 0o755); err != nil {
			fatal(err)
		}
		if err := os.WriteFile(args[1], []byte(text), 0o644); err != nil {
			fatal(err)
		}
		fmt.Printf("[PARSE] %s -> %s (states=%d instructions=%d)\n", inPath, args[1], len(parsed.States), len(parsed.Instructions))
		return
	}
	fmt.Print(text)
}

func ensureHitboxes(root, gameDir, code string) (map[string]jonbin.Envelope, error) {
	cachePath := filepath.Join(root, "data", "hitboxes", code+".json")
	if raw, err := os.ReadFile(cachePath); err == nil {
		var m map[string]jonbin.Envelope
		if json.Unmarshal(raw, &m) == nil && len(m) > 0 {
			return m, nil
		}
	}
	colPac := filepath.Join(gameDir, "data", "Char", fmt.Sprintf("char_%s_col.pac", code))
	envs, err := jonbin.ExtractFromColPac(colPac)
	if err != nil {
		return nil, err
	}
	if err := os.MkdirAll(filepath.Dir(cachePath), 0o755); err != nil {
		return nil, err
	}
	b, _ := json.MarshalIndent(envs, "", "  ")
	_ = os.WriteFile(cachePath, b, 0o644)
	return envs, nil
}

func ensureDustloop(root, code string) (*dustloop.CharacterData, error) {
	cachePath := filepath.Join(root, "data", "dustloop", code+".json")
	if d, err := dustloop.LoadCache(cachePath); err == nil {
		return d, nil
	}
	d, err := dustloop.FetchCharacter(code)
	if err != nil {
		return nil, err
	}
	_ = dustloop.SaveCache(d, cachePath)
	return d, nil
}

func cmdMap(root string, args []string) {
	fs := flag.NewFlagSet("map", flag.ExitOnError)
	gameDir := fs.String("game", defaultGameDir, "BBCF Steam installation directory")
	fs.Parse(args)
	chars := resolveChars(fs.Args())

	for _, code := range chars {
		binPath, err := ensureUnpackedBin(root, *gameDir, code)
		if err != nil {
			fatal(err)
		}
		scr, err := bbs.ParseBinaryFile(binPath)
		if err != nil {
			fatal(err)
		}
		dl, err := ensureDustloop(root, code)
		if err != nil {
			fatal(err)
		}
		hbs, err := ensureHitboxes(root, *gameDir, code)
		if err != nil {
			fatal(err)
		}
		prof := ai.LoadProfile(code, filepath.Join(root, "data", "profiles", code+".json"))
		cm := mapper.BuildCharacterMap(code, scr, dl, hbs, prof.InputOverrides)
		out := filepath.Join(root, "data", "move_maps", code+".json")
		if err := mapper.SaveMap(cm, out); err != nil {
			fatal(err)
		}
		mappedDL := 0
		withHB := 0
		for _, sm := range cm.Skills {
			if sm.Move != nil {
				mappedDL++
			}
			if sm.HasHitbox {
				withHB++
			}
		}
		fmt.Printf("[MAP] %-2s (%-19s) skills=%2d dustloop_linked=%2d hitboxes=%2d unmapped_dl=%2d\n",
			code, dl.WikiName, len(cm.Skills), mappedDL, withHB, len(cm.UnmappedInputs))
	}
}

func cmdBuild(root string, args []string) {
	fs := flag.NewFlagSet("build", flag.ExitOnError)
	gameDir := fs.String("game", defaultGameDir, "BBCF Steam installation directory")
	plansOnly := fs.Bool("plans-only", false, "Build only the per-character combo recordings and punish data")
	fs.Parse(args)
	chars := resolveChars(fs.Args())
	var tacticsList []ai.CharTactics

	for _, code := range chars {
		binPath, err := ensureUnpackedBin(root, *gameDir, code)
		if err != nil {
			fatal(err)
		}
		scr, err := bbs.ParseBinaryFile(binPath)
		if err != nil {
			fatal(err)
		}
		eaBin := loadUnpackedEA(root, code)
		dl, err := ensureDustloop(root, code)
		if err != nil {
			fatal(err)
		}
		hbs, err := ensureHitboxes(root, *gameDir, code)
		if err != nil {
			fatal(err)
		}
		prof := ai.LoadProfile(code, filepath.Join(root, "data", "profiles", code+".json"))
		cm := mapper.BuildCharacterMap(code, scr, dl, hbs, prof.InputOverrides)
		moveDB := ai.ExtractMoveDB(code, scr.Bin, eaBin, hbs)
		n, err := ai.WriteFighterPlan(filepath.Join(root, "dist", "fighters", code+".tsv"), moveDB, cm, dl)
		if err != nil {
			fatal(fmt.Errorf("[%s] fighter plan: %w", code, err))
		}
		fmt.Printf("[FIGHTER] %s: %d reproducible game-data combos\n", code, n)
		if *plansOnly {
			continue
		}
		_ = mapper.SaveMap(cm, filepath.Join(root, "data", "move_maps", code+".json"))
		comboPlan := ai.GenerateCombos(moveDB)
		tacticsList = append(tacticsList, ai.BuildCharTactics(code, cm, dl, moveDB))

		vanillaPac := filepath.Join(*gameDir, "data", "Char", fmt.Sprintf("char_%s_scr.pac", code))
		patch := ai.GeneratePatch(scr, cm, dl, prof, comboPlan)
		binBytes, skillsMod, edgesAdded, err := scr.ApplyMatchInitPatchBinary(patch)
		if err != nil {
			fatal(fmt.Errorf("[%s] %w", code, err))
		}

		workDir := filepath.Join(root, "work", "built", code)
		patchedBin := filepath.Join(workDir, fmt.Sprintf("scr_%s.bin", code))
		if err := os.MkdirAll(workDir, 0o755); err != nil {
			fatal(err)
		}
		if err := os.WriteFile(patchedBin, binBytes, 0o644); err != nil {
			fatal(err)
		}

		outPac := filepath.Join(root, "dist", "data", "Char", fmt.Sprintf("char_%s_scr.pac", code))
		if err := pac.ReplaceInFile(vanillaPac, map[string][]byte{fmt.Sprintf("scr_%s.bin", code): binBytes}, outPac); err != nil {
			fatal(err)
		}
		info, _ := os.Stat(outPac)
		fmt.Printf("[BUILD] %-2s skills=%2d edges=%2d -> %s (%dB)\n",
			code, skillsMod, edgesAdded,
			filepath.Join("dist", "data", "Char", fmt.Sprintf("char_%s_scr.pac", code)), info.Size())
	}
	if len(tacticsList) > 0 {
		tacticsOut := filepath.Join(root, "dist", "char_tactics.tsv")
		if err := ai.WriteCharTacticsTSV(tacticsList, tacticsOut); err != nil {
			fatal(err)
		}
		fmt.Printf("[TACTICS] Exported %d character entries -> %s\n", len(tacticsList), tacticsOut)
	}
	// Ghost style is intentionally a compact, optional sidecar.  It is built
	// from the cached replay insights and consumed by the native loader only in
	// offline matches.  Keep all available character profiles in the artifact,
	// even when the caller asked for a one-character plan rebuild.
	ghostOut := filepath.Join(root, "dist", "ghost_profiles.tsv")
	ghostCount, ghostErr := replay.WriteGhostProfiles(
		filepath.Join(root, "data", "replays", "mined"), ghostOut, replay.CharIDToCode[:])
	if ghostErr != nil {
		fatal(fmt.Errorf("ghost profiles: %w", ghostErr))
	}
	fmt.Printf("[GHOST] Exported replay profiles for %d characters -> %s\n", ghostCount, ghostOut)
}

func cmdVerify(root string, args []string) {
	fs := flag.NewFlagSet("verify", flag.ExitOnError)
	gameDir := fs.String("game", defaultGameDir, "BBCF Steam installation directory")
	fs.Parse(args)
	chars := resolveChars(fs.Args())

	allOK := true
	for _, code := range chars {
		vanillaBinPath, err := ensureUnpackedBin(root, *gameDir, code)
		if err != nil {
			fatal(err)
		}
		vanillaBin, err := os.ReadFile(vanillaBinPath)
		if err != nil {
			fatal(err)
		}
		vanillaScr, err := bbs.ParseBinary(vanillaBin)
		if err != nil {
			fatal(err)
		}
		vanillaStateCount := binary.LittleEndian.Uint32(vanillaBin[:4])

		builtPac := filepath.Join(root, "dist", "data", "Char", fmt.Sprintf("char_%s_scr.pac", code))
		arch, err := pac.ParseFile(builtPac)
		if err != nil {
			fmt.Printf("[FAIL] %-2s cannot parse PAC: %v\n", code, err)
			allOK = false
			continue
		}
		scrEntry, ok := arch.FindEntry(fmt.Sprintf("scr_%s.bin", code))
		if !ok {
			fmt.Printf("[FAIL] %-2s missing scr_%s.bin in PAC\n", code, code)
			allOK = false
			continue
		}
		newStateCount := binary.LittleEndian.Uint32(scrEntry.Data[:4])
		stateNamesOK := (newStateCount == vanillaStateCount)
		if stateNamesOK {
			for i := uint32(0); i < newStateCount; i++ {
				off := 4 + i*36
				if !bytes.Equal(vanillaBin[off:off+32], scrEntry.Data[off:off+32]) {
					stateNamesOK = false
					break
				}
			}
		}

		reScr, err := bbs.ParseBinary(scrEntry.Data)
		if err != nil {
			fmt.Printf("[FAIL] %-2s re-parse failed: %v\n", code, err)
			allOK = false
			continue
		}

		outsideIdentical, _ := bbs.VerifyOutsideMatchInitIdenticalBinary(vanillaScr, reScr)
		vanillaOutside15024 := 0
		for idx, ins := range vanillaScr.Bin.Instructions {
			if (idx < vanillaScr.MatchInitStart || idx > vanillaScr.MatchInitEnd) && ins.Opcode == bbtools.OpTempPriMultiplier {
				vanillaOutside15024++
			}
		}
		builtOutside15024 := 0
		for idx, ins := range reScr.Bin.Instructions {
			if (idx < reScr.MatchInitStart || idx > reScr.MatchInitEnd) && ins.Opcode == bbtools.OpTempPriMultiplier {
				builtOutside15024++
			}
		}
		noLeak15024 := (builtOutside15024 == vanillaOutside15024)

		status := "PASS"
		if !stateNamesOK || !outsideIdentical || !noLeak15024 {
			status = "FAIL"
			allOK = false
		}
		fmt.Printf("[%s] %-2s dfas=%t states=%d/%d outside_MatchInit_identical=%t bbcf_im_safe=%t temp_edges=%d\n",
			status, code, arch.DFAS, newStateCount, vanillaStateCount, outsideIdentical, noLeak15024, len(reScr.TempPriorities))
	}
	if !allOK {
		os.Exit(1)
	}
}

func copyFile(src, dst string) error {
	b, err := os.ReadFile(src)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
		return err
	}
	return os.WriteFile(dst, b, 0o644)
}

func cmdDeploy(root string, args []string) {
	fs := flag.NewFlagSet("deploy", flag.ExitOnError)
	gameDir := fs.String("game", defaultGameDir, "BBCF Steam installation directory")
	fs.Parse(args)

	dllSrc := filepath.Join(root, "dist", "bbcf_cpu_ai_loader.dll")
	if _, err := os.Stat(dllSrc); err != nil {
		fatal(fmt.Errorf("missing %s — build loader\\build.bat first", dllSrc))
	}

	dllDst := filepath.Join(*gameDir, "bbcf_cpu_ai_loader.dll")
	if err := copyFile(dllSrc, dllDst); err != nil {
		fatal(err)
	}
	fmt.Printf("[DEPLOY] Installed loader DLL -> %s\n", dllDst)

	iniSrc := filepath.Join(root, "dist", "bbcf_cpu_ai.ini")
	iniDst := filepath.Join(*gameDir, "bbcf_cpu_ai.ini")
	if err := copyFile(iniSrc, iniDst); err != nil {
		fatal(err)
	}
	fmt.Printf("[DEPLOY] Wrote config -> %s\n", iniDst)

	copied := 0
	srcDir := filepath.Join(root, "dist", "data", "Char")
	if entries, err := os.ReadDir(srcDir); err == nil {
		for _, e := range entries {
			if e.IsDir() || !strings.HasSuffix(strings.ToLower(e.Name()), ".pac") {
				continue
			}
			dst := filepath.Join(*gameDir, "BBCF_CPU_AI", "data", "Char", e.Name())
			if err := copyFile(filepath.Join(srcDir, e.Name()), dst); err != nil {
				fatal(err)
			}
			copied++
		}
	}
	fmt.Printf("[DEPLOY] Staged %d modded PAC files into %s\n",
		copied, filepath.Join(*gameDir, "BBCF_CPU_AI", "data", "Char"))

	tacticsSrc := filepath.Join(root, "dist", "char_tactics.tsv")
	if _, err := os.Stat(tacticsSrc); err == nil {
		tacticsDst := filepath.Join(*gameDir, "BBCF_CPU_AI", "char_tactics.tsv")
		if err := copyFile(tacticsSrc, tacticsDst); err != nil {
			fatal(err)
		}
		fmt.Printf("[DEPLOY] Installed char_tactics.tsv -> %s\n", tacticsDst)
	}
	ghostSrc := filepath.Join(root, "dist", "ghost_profiles.tsv")
	if _, err := os.Stat(ghostSrc); err == nil {
		ghostDst := filepath.Join(*gameDir, "BBCF_CPU_AI", "ghost_profiles.tsv")
		if err := copyFile(ghostSrc, ghostDst); err != nil {
			fatal(err)
		}
		fmt.Printf("[DEPLOY] Installed ghost_profiles.tsv -> %s\n", ghostDst)
	}
	plans, err := filepath.Glob(filepath.Join(root, "dist", "fighters", "??.tsv"))
	if err != nil {
		fatal(err)
	}
	for _, path := range plans {
		if err := copyFile(path, filepath.Join(*gameDir, "BBCF_CPU_AI", "fighters", filepath.Base(path))); err != nil {
			fatal(err)
		}
	}

	settingsPath := filepath.Join(*gameDir, "settings.ini")
	raw, err := os.ReadFile(settingsPath)
	if err != nil {
		fmt.Printf("[WARN] Could not read %s: %v\n", settingsPath, err)
		return
	}
	backupPath := filepath.Join(*gameDir, "BBCF_CPU_AI", "settings.ini.pre_cpu_ai.bak")
	if _, err := os.Stat(backupPath); err != nil {
		_ = os.MkdirAll(filepath.Dir(backupPath), 0o755)
		_ = os.WriteFile(backupPath, raw, 0o644)
	}

	lines := strings.Split(string(raw), "\n")
	updated := false
	for i, ln := range lines {
		trim := strings.TrimSpace(ln)
		if strings.HasPrefix(trim, "DinputDllWrapper") && strings.Contains(trim, "=") {
			cr := ""
			if strings.HasSuffix(ln, "\r") {
				cr = "\r"
			}
			lines[i] = "DinputDllWrapper = bbcf_cpu_ai_loader.dll" + cr
			updated = true
			break
		}
	}
	if !updated {
		lines = append(lines, "DinputDllWrapper = bbcf_cpu_ai_loader.dll")
	}
	if err := os.WriteFile(settingsPath, []byte(strings.Join(lines, "\n")), 0o644); err != nil {
		fatal(err)
	}
	fmt.Printf("[DEPLOY] Configured settings.ini -> DinputDllWrapper = bbcf_cpu_ai_loader.dll\n")
}

func cmdStatus(root string, args []string) {
	fs := flag.NewFlagSet("status", flag.ExitOnError)
	gameDir := fs.String("game", defaultGameDir, "BBCF Steam installation directory")
	fs.Parse(args)

	fmt.Printf("Game Dir: %s\n", *gameDir)
	entries, _ := os.ReadDir(filepath.Join(root, "dist", "data", "Char"))
	fmt.Printf("Built PAC packs: %d\n", len(entries))
	for _, f := range []string{"dinput8.dll", "bbcf_cpu_ai_loader.dll", "bbcf_cpu_ai.ini"} {
		p := filepath.Join(*gameDir, f)
		if info, err := os.Stat(p); err == nil {
			fmt.Printf("  [PRESENT] %-26s (%d bytes)\n", f, info.Size())
		} else {
			fmt.Printf("  [MISSING] %-26s\n", f)
		}
	}
	if raw, err := os.ReadFile(filepath.Join(*gameDir, "settings.ini")); err == nil {
		for _, ln := range strings.Split(string(raw), "\n") {
			if strings.HasPrefix(strings.TrimSpace(ln), "DinputDllWrapper") {
				fmt.Printf("  settings.ini: %s\n", strings.TrimSpace(ln))
			}
		}
	}
}

func fatal(err error) {
	fmt.Fprintf(os.Stderr, "ERROR: %v\n", err)
	os.Exit(1)
}
