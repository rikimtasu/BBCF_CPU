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
  build  [--game DIR] [--style boss|human|both] [--plans-only] [chars...]
                                                Generate MatchInit CPU AI patches via pure-Go BBTools, repack DFAS+FPAC to dist/
  verify [--game DIR] [--style boss|human|both] [chars...]
                                                Verify byte integrity, zero non-MatchInit diffs, and BBCF-IM ScrStateReader safety
  parse  <scr_XX.bin|char_XX_scr.pac> [out.py]  Pure-Go BBTools-py3 script decompiler (dumps readable BBCF script)
  combos  [--game DIR] [chars...]                Generate & print direct BBCF game-data combos (>=3k meterless, 4k-5k+ metered)
  replays [--url URL] [--per-char N] [chars...]  Mine cached replays (--offline) or fetch from a configured BBCF_IM service
  deploy  [--game DIR] [--profile boss|human]    Install Tier 2 DinputDllWrapper DLL + ini + dist/ packs (never touches vanilla PACs!)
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
	fmt.Printf("\n[REPLAYS] Mined & cherry-picked options for %d/%d characters -> %s\n", minedCount, len(chars), reportPath)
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

func resolveStyles(s string) []ai.Style {
	switch strings.ToLower(s) {
	case "boss":
		return []ai.Style{ai.StyleBoss}
	case "human":
		return []ai.Style{ai.StyleHuman}
	case "both", "all":
		return []ai.Style{ai.StyleBoss, ai.StyleHuman}
	default:
		fatal(fmt.Errorf("unknown style %q (use boss, human, or both)", s))
		return nil
	}
}

func cmdBuild(root string, args []string) {
	fs := flag.NewFlagSet("build", flag.ExitOnError)
	gameDir := fs.String("game", defaultGameDir, "BBCF Steam installation directory")
	styleFlag := fs.String("style", "both", "AI preset: boss, human, or both")
	plansOnly := fs.Bool("plans-only", false, "Build only the per-character combo recordings and punish data")
	fs.Parse(args)
	chars := resolveChars(fs.Args())
	styles := resolveStyles(*styleFlag)
	var tacticsList []ai.CharTactics
	var allExecRules []ai.ExecRule
	var comboReport strings.Builder
	comboReport.WriteString("# BBCF Direct Game-Data Optimal Combos (extracted from scr_XX.bin + scr_XXea.bin + .jonbin)\n")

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
		n, err := ai.WriteFighterPlan(filepath.Join(root, "dist", "fighters", code+".tsv"), *gameDir, moveDB, cm, dl.OverviewWhiffsCrouchers)
		if err != nil {
			if *plansOnly || !os.IsNotExist(err) {
				fatal(fmt.Errorf("[%s] fighter plan: %w", code, err))
			}
			fmt.Printf("[FIGHTER] %s: Challenge data unavailable, retaining existing plan\n", code)
		} else {
			fmt.Printf("[FIGHTER] %s: %d Challenge Mode recordings\n", code, n)
		}
		if *plansOnly {
			continue
		}
		_ = mapper.SaveMap(cm, filepath.Join(root, "data", "move_maps", code+".json"))
		comboPlan := ai.GenerateCombos(moveDB)
		replayIns, _ := replay.LoadInsights(filepath.Join(root, "data", "replays", "mined", code+".json"))
		tacticsList = append(tacticsList, ai.BuildCharTactics(code, cm, dl, prof, comboPlan, replayIns))

		isSafeOnBlock := func(skName string) bool {
			if sm := cm.Skills[skName]; sm != nil && sm.Move != nil {
				if sm.Move.IsReversal || sm.RequiresTension >= 25 || sm.Move.IsDistortion {
					return false
				}
				if sm.Move.StartupNum >= 13 {
					return false // Never use slow >=13F moves (like Jin 6D) as blockstring links!
				}
				if sm.Move.HasOnBlock {
					return sm.Move.OnBlockNum >= -4
				}
				return sm.Move.StartupNum > 0 && sm.Move.StartupNum <= 11
			}
			if mv := moveDB.Moves[skName]; mv != nil {
				return mv.Kind == ai.KindGroundNormal && mv.StartupFrames <= 11 && mv.RecoveryFrames <= 15
			}
			return false
		}
		isFastSafeNeutral := func(skName string) (bool, int, int) {
			mv := moveDB.Moves[skName]
			if mv == nil || mv.Kind != ai.KindGroundNormal || mv.HeatCost > 0 || mv.StartupFrames > 11 || mv.RecoveryFrames > 16 {
				return false, 0, 99
			}
			startup := mv.StartupFrames
			reach := mv.ReachMaxX
			if sm := cm.Skills[skName]; sm != nil {
				if sm.HasHitbox && sm.ReachMaxX > 0 {
					reach = sm.ReachMaxX
				}
				if sm.Move != nil {
					if sm.Move.IsReversal || sm.Move.IsThrow || sm.Move.IsAirMove || sm.RequiresTension >= 25 {
						return false, 0, 99
					}
					if sm.Move.StartupNum > 0 {
						startup = sm.Move.StartupNum
					}
					if startup > 10 {
						return false, 0, 99
					}
					if sm.Move.RecoveryNum >= 16 {
						return false, 0, 99
					}
					if sm.Move.HasOnBlock && sm.Move.OnBlockNum <= -5 {
						return false, 0, 99
					}
				}
			}
			if reach < 110000 {
				reach = 155000
			}
			// Shrink to 80% true .jonbin contact reach so opponent backwalk can NEVER whiff-punish!
			safeReach := int(float64(reach) * 0.80)
			if safeReach < 110000 {
				safeReach = 110000
			}
			if safeReach > 420000 {
				safeReach = 420000
			}
			return true, safeReach, startup
		}
		allExecRules = append(allExecRules, ai.BuildExecRules(code, comboPlan, isSafeOnBlock, isFastSafeNeutral)...)

		d0, d50, dOD := 0, 0, 0
		if comboPlan.BestMeterless != nil {
			d0 = comboPlan.BestMeterless.TotalDamage
		}
		if comboPlan.BestMeter50 != nil {
			d50 = comboPlan.BestMeter50.TotalDamage
		}
		if comboPlan.BestMeterOD != nil {
			dOD = comboPlan.BestMeterOD.TotalDamage
		}
		fmt.Fprintf(&comboReport, "[%s] 0-Heat=%4d | 50-Heat=%4d | OD+50=%4d | launcher=%s | odCancel=%s\n  0H:  %s\n  50H: %s\n  ODH: %s\n",
			code, d0, d50, dOD, comboPlan.BestLauncher, comboPlan.BestODCancelFrom,
			comboPlan.BestMeterless.Notation(), comboPlan.BestMeter50.Notation(), comboPlan.BestMeterOD.Notation())

		vanillaPac := filepath.Join(*gameDir, "data", "Char", fmt.Sprintf("char_%s_scr.pac", code))

		for _, st := range styles {
			patch := ai.GeneratePatch(scr, cm, dl, prof, comboPlan, replayIns, st)
			binBytes, skillsMod, edgesAdded, err := scr.ApplyMatchInitPatchBinary(patch)
			if err != nil {
				fatal(fmt.Errorf("[%s/%s] %w", st, code, err))
			}

			workDir := filepath.Join(root, "work", "built", string(st), code)
			patchedBin := filepath.Join(workDir, fmt.Sprintf("scr_%s.bin", code))
			if err := os.MkdirAll(workDir, 0o755); err != nil {
				fatal(err)
			}
			if err := os.WriteFile(patchedBin, binBytes, 0o644); err != nil {
				fatal(err)
			}

			outPac := filepath.Join(root, "dist", string(st), "data", "Char", fmt.Sprintf("char_%s_scr.pac", code))
			if err := pac.ReplaceInFile(vanillaPac, map[string][]byte{fmt.Sprintf("scr_%s.bin", code): binBytes}, outPac); err != nil {
				fatal(err)
			}
			info, _ := os.Stat(outPac)
			fmt.Printf("[BUILD:%-5s] %-2s skills=%2d edges=%2d 0H=%4d 50H=%4d ODH=%4d -> %s (%dB)\n",
				st, code, skillsMod, edgesAdded, d0, d50, dOD,
				filepath.Join("dist", string(st), "data", "Char", fmt.Sprintf("char_%s_scr.pac", code)), info.Size())
		}
	}
	if len(tacticsList) > 0 {
		tacticsOut := filepath.Join(root, "dist", "char_tactics.tsv")
		if err := ai.WriteCharTacticsTSV(tacticsList, tacticsOut); err != nil {
			fatal(err)
		}
		fmt.Printf("[TACTICS] Exported %d character tactical profiles -> %s\n", len(tacticsList), tacticsOut)
		combosOut := filepath.Join(root, "dist", "char_combos.txt")
		_ = os.WriteFile(combosOut, []byte(comboReport.String()), 0o644)
		fmt.Printf("[COMBOS]  Exported %d character game-data combo routes -> %s\n", len(tacticsList), combosOut)
	}
	if len(allExecRules) > 0 {
		execOut := filepath.Join(root, "dist", "char_combos_exec.tsv")
		if err := ai.WriteExecCombosTSV(allExecRules, execOut); err != nil {
			fatal(err)
		}
		fmt.Printf("[EXEC]    Exported %d deterministic DLL combo/pressure/neutral rules -> %s\n", len(allExecRules), execOut)
	}
}

func cmdVerify(root string, args []string) {
	fs := flag.NewFlagSet("verify", flag.ExitOnError)
	gameDir := fs.String("game", defaultGameDir, "BBCF Steam installation directory")
	styleFlag := fs.String("style", "both", "AI preset: boss, human, or both")
	fs.Parse(args)
	chars := resolveChars(fs.Args())
	styles := resolveStyles(*styleFlag)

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

		for _, st := range styles {
			builtPac := filepath.Join(root, "dist", string(st), "data", "Char", fmt.Sprintf("char_%s_scr.pac", code))
			arch, err := pac.ParseFile(builtPac)
			if err != nil {
				fmt.Printf("[FAIL:%-5s] %-2s cannot parse PAC: %v\n", st, code, err)
				allOK = false
				continue
			}
			scrEntry, ok := arch.FindEntry(fmt.Sprintf("scr_%s.bin", code))
			if !ok {
				fmt.Printf("[FAIL:%-5s] %-2s missing scr_%s.bin in PAC\n", st, code, code)
				allOK = false
				continue
			}
			// 1. Verify exact state table count & names (guarantees BBCF-IM ScrStateReader parity!)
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

			// 2. Pure-Go binary re-parse & byte-exact audit outside MatchInit!
			reScr, err := bbs.ParseBinary(scrEntry.Data)
			if err != nil {
				fmt.Printf("[FAIL:%-5s] %-2s re-parse failed: %v\n", st, code, err)
				allOK = false
				continue
			}

			outsideIdentical, _ := bbs.VerifyOutsideMatchInitIdenticalBinary(vanillaScr, reScr)

			// Ensure ZERO new SkillEstExTempPriority (15024) leaked outside MatchInit compared to vanilla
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
			fmt.Printf("[%s:%-5s] %-2s dfas=%t states=%d/%d outside_MatchInit_identical=%t bbcf_im_safe=%t temp_edges=%d\n",
				status, st, code, arch.DFAS, newStateCount, vanillaStateCount, outsideIdentical, noLeak15024, len(reScr.TempPriorities))
		}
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
	profile := fs.String("profile", "boss", "Default active profile in bbcf_cpu_ai.ini (boss or human)")
	fs.Parse(args)

	dllSrc := filepath.Join(root, "dist", "bbcf_cpu_ai_loader.dll")
	if _, err := os.Stat(dllSrc); err != nil {
		fatal(fmt.Errorf("missing %s — build loader\\build.bat first", dllSrc))
	}

	// 1. Copy loader DLL next to BBCF.exe (never touches dinput8.dll or data/Char/*)
	dllDst := filepath.Join(*gameDir, "bbcf_cpu_ai_loader.dll")
	if err := copyFile(dllSrc, dllDst); err != nil {
		fatal(err)
	}
	fmt.Printf("[DEPLOY] Installed loader DLL -> %s\n", dllDst)

	// 2. Write bbcf_cpu_ai.ini pointing to BBCF_CPU_AI inside gameDir
	iniDst := filepath.Join(*gameDir, "bbcf_cpu_ai.ini")
	iniContent := fmt.Sprintf(`[CPU_AI]
; Toggle modded CPU AI on (1) or off (0). Re-read on every match load!
Enabled = 1

; AI preset subfolder inside ModDir: "boss" (aggressive Boss-style) or "human" (competitive human-like)
Profile = %s

; Mod packs directory (relative to BBCF.exe folder, never touches vanilla data\Char\)
ModDir = BBCF_CPU_AI

; Safety: automatically load vanilla Steam files & disable tactical hook in Online & Replay modes
DisableInOnline = 1
DisableInReplay = 1

; In-Game Dear ImGui Config Overlay (Default F9 / VK 120; zero conflict with BBCF-IM F1/F2!)
EnableOverlayUI = 1
ShowHudToast = 1
MenuHotkey = 120

; Tactical engine: Challenge Mode recordings, generated combo rules, and punish selection
EnableTacticalHook = 1
EnforceBossAuthority = 1
EnableAdaptiveLearning = 1
EnableComboSequencer = 1
SaveMeterForKill = 0
KillHpMargin = 0
EnableOkizeme = 1
EnableDashNeutral = 1
EnableSmartBurstTech = 1
EnableIronDefense = 1
EnableInputReading = 1
EnableHitboxGate = 1
EnableBarrierBrake = 1
EnableBarrierGuard = 1
EnableInstantBlock = 1

; CPU vs CPU Mode (Versus / Training; Pause menu stays on P1!)
; Roles: 0 = Boss Tactical (Modded), 1 = Human-Like, 2 = Vanilla Native CPU
; Both P1 & P2 default to Boss CPU AI (0)!
EnableCpuVsCpu = 0
CpuVsCpuP1Role = 0
CpuVsCpuP2Role = 0

; Write redirect/bypass diagnostics to BBCF_CPU_AI\loader.log
Log = 1
`, *profile)
	if err := os.WriteFile(iniDst, []byte(iniContent), 0o644); err != nil {
		fatal(err)
	}
	fmt.Printf("[DEPLOY] Wrote config -> %s (Profile=%s)\n", iniDst, *profile)

	// 3. Copy both boss and human dist packs into <gameDir>\BBCF_CPU_AI\{boss,human}\data\Char\
	copied := 0
	for _, st := range []string{"boss", "human"} {
		srcDir := filepath.Join(root, "dist", st, "data", "Char")
		entries, err := os.ReadDir(srcDir)
		if err != nil {
			continue
		}
		for _, e := range entries {
			if e.IsDir() || !strings.HasSuffix(strings.ToLower(e.Name()), ".pac") {
				continue
			}
			dst := filepath.Join(*gameDir, "BBCF_CPU_AI", st, "data", "Char", e.Name())
			if err := copyFile(filepath.Join(srcDir, e.Name()), dst); err != nil {
				fatal(err)
			}
			copied++
		}
	}
	fmt.Printf("[DEPLOY] Staged %d modded PAC files into %s (0 vanilla files modified!)\n",
		copied, filepath.Join(*gameDir, "BBCF_CPU_AI"))

	// 3b. Copy 36-character runtime tactics table for bbcf_cpu_ai_loader.dll
	tacticsSrc := filepath.Join(root, "dist", "char_tactics.tsv")
	if _, err := os.Stat(tacticsSrc); err == nil {
		tacticsDst := filepath.Join(*gameDir, "BBCF_CPU_AI", "char_tactics.tsv")
		if err := copyFile(tacticsSrc, tacticsDst); err != nil {
			fatal(err)
		}
		fmt.Printf("[DEPLOY] Installed 36-char tactical table -> %s\n", tacticsDst)
	}
	execSrc := filepath.Join(root, "dist", "char_combos_exec.tsv")
	if _, err := os.Stat(execSrc); err == nil {
		execDst := filepath.Join(*gameDir, "BBCF_CPU_AI", "char_combos_exec.tsv")
		if err := copyFile(execSrc, execDst); err != nil {
			fatal(err)
		}
		fmt.Printf("[DEPLOY] Installed deterministic DLL combo/neutral table -> %s\n", execDst)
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

	// 4. Wire DinputDllWrapper = bbcf_cpu_ai_loader.dll in BBCF-Improvement-Mod's settings.ini
	settingsPath := filepath.Join(*gameDir, "settings.ini")
	raw, err := os.ReadFile(settingsPath)
	if err != nil {
		fmt.Printf("[WARN] Could not read %s: %v\n", settingsPath, err)
		return
	}
	// Save one-time pristine backup of settings.ini
	backupPath := filepath.Join(*gameDir, "BBCF_CPU_AI", "settings.ini.pre_cpu_ai.bak")
	if _, err := os.Stat(backupPath); err != nil {
		_ = os.MkdirAll(filepath.Dir(backupPath), 0o755)
		_ = os.WriteFile(backupPath, raw, 0o644)
		fmt.Printf("[DEPLOY] Backed up settings.ini -> %s\n", backupPath)
	}

	text := string(raw)
	lines := strings.Split(text, "\n")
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
	fmt.Printf("[DEPLOY] Configured BBCF-Improvement-Mod settings.ini -> DinputDllWrapper = bbcf_cpu_ai_loader.dll\n")
}

func cmdStatus(root string, args []string) {
	fs := flag.NewFlagSet("status", flag.ExitOnError)
	gameDir := fs.String("game", defaultGameDir, "BBCF Steam installation directory")
	fs.Parse(args)

	fmt.Printf("Game Dir: %s\n", *gameDir)
	for _, st := range []string{"boss", "human"} {
		entries, _ := os.ReadDir(filepath.Join(root, "dist", st, "data", "Char"))
		fmt.Printf("Built %-5s packs: %d\n", st, len(entries))
	}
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
