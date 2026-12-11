package main

import (
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"strconv"
	"strings"

	"bbcf-ai/internal/dustloop"
)

// ourFairBest reads a fighter plan's combo rows and returns the best
// generated meterless damage per starter group (A = 5A/2A, B = 5B/2B),
// restricted to target 0, 0 heat, and routes without ch/corner tags.
func ourFairBest(path string) (map[string]int, error) {
	b, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	best := map[string]int{}
	for _, ln := range strings.Split(strings.ReplaceAll(string(b), "\r\n", "\n"), "\n") {
		f := strings.Split(ln, "\t")
		if len(f) < 5 || f[0] != "C" || f[2] != "0" || f[3] != "0" {
			continue
		}
		tagged := false
		for _, t := range f[5:] {
			if t == "ch" || t == "corner" {
				tagged = true
			}
		}
		g := ""
		switch f[1] {
		case "NmlAtk5A", "NmlAtk2A":
			g = "A"
		case "NmlAtk5B", "NmlAtk2B":
			g = "B"
		}
		if tagged || g == "" {
			continue
		}
		if d, _ := strconv.Atoi(f[4]); d > best[g] {
			best[g] = d
		}
	}
	return best, nil
}

func ratio(ours, theirs int) string {
	if ours == 0 || theirs == 0 {
		return "-"
	}
	return fmt.Sprintf("%d%%", ours*100/theirs)
}

func cmdDLCompare(root string, args []string) {
	fs := flag.NewFlagSet("dlcompare", flag.ExitOnError)
	refresh := fs.Bool("refresh", false, "re-fetch only the Dustloop Combos pages before comparing")
	out := fs.String("out", filepath.Join("dist", "dustloop_compare.tsv"), "comparison report path")
	fs.Parse(args)
	chars := resolveChars(fs.Args())

	var rep strings.Builder
	rep.WriteString("# code\tgroup\tours\tdustloop\tratio\tdustloop_notation\n")
	compared, over, under := 0, 0, 0
	for _, code := range chars {
		cachePath := filepath.Join(root, "data", "dustloop", code+".json")
		d, err := ensureDustloop(root, code)
		if err != nil {
			fmt.Printf("[FAIL] %s dustloop: %v\n", code, err)
			continue
		}
		if *refresh || len(d.ComboTable) == 0 {
			rows, err := dustloop.FetchComboTable(code)
			if err != nil {
				fmt.Printf("[FAIL] %s combos: %v\n", code, err)
				continue
			}
			d.ComboTable = rows
			if routes := dustloop.RoutesFromTable(rows, 60); len(routes) > 0 {
				d.ComboRoutes = append(append([][]string{}, d.StarterCombos...), routes...)
			}
			if err := dustloop.SaveCache(d, cachePath); err != nil {
				fmt.Printf("[FAIL] %s save: %v\n", code, err)
			}
		}
		ours, err := ourFairBest(filepath.Join(root, "dist", "fighters", code+".tsv"))
		if err != nil {
			fmt.Printf("[SKIP] %s plan: %v\n", code, err)
			continue
		}
		rows := d.ComboTable
		if code == "tg" {
			// Some rows on Tager's page say Requires SB = No despite
			// containing Spark Bolt. Both inputs need a full Electricity gauge.
			rows = make([]dustloop.ComboRow, 0, len(d.ComboTable))
			for _, row := range d.ComboTable {
				if notation := strings.ToUpper(row.Notation); !strings.Contains(notation, "41236D") && !strings.Contains(notation, "623D") {
					rows = append(rows, row)
				}
			}
		}
		theirs := dustloop.BestFair(rows)
		line := fmt.Sprintf("[%s] rows=%3d", code, len(d.ComboTable))
		for _, g := range []string{"A", "B"} {
			t := theirs[g]
			line += fmt.Sprintf(" | %s ours=%4d dl=%4d %5s", g, ours[g], t.Damage, ratio(ours[g], t.Damage))
			if ours[g] > 0 && t.Damage > 0 {
				compared++
				switch pct := ours[g] * 100 / t.Damage; {
				case pct > 105:
					over++
					line += " HIGH"
				case pct < 60:
					under++
					line += " LOW"
				}
			}
			fmt.Fprintf(&rep, "%s\t%s\t%d\t%d\t%s\t%s\n", code, g, ours[g], t.Damage, ratio(ours[g], t.Damage), t.Notation)
		}
		fmt.Println(line)
	}
	if err := os.WriteFile(filepath.Join(root, *out), []byte(rep.String()), 0o644); err != nil {
		fatal(err)
	}
	fmt.Printf("\n[DLCOMPARE] %d chars | %d starter groups compared | %d above 105%% | %d below 60%% | report: %s\n",
		len(chars), compared, over, under, *out)
}
