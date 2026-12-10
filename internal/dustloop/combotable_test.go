package dustloop

import "testing"

const comboFixture = `==Combos==
===Meterless===
{| class="wikitable"
! Meter used !! Combo !! Damage !! Meter gained
|-
|| {{clr|0|0}} || {{clr|A|2Ax3}} > {{clr|C|3C}} || {{clr|A|927}} || {{clr|B| 0.4}}
|-
|| {{clr|A|1}} || {{clr|C|2C}} > hjc > {{clr|B|j.B}} || {{clr|A|2320}} || 0.6
|}
{| class="wikitable"
! # !! Combo !! Requires Magnetism !! Requires {{MMC|input=41236D|label=SB}} !! Damage
|-
| [https://example.com/v 1]
| {{clr|A|5A}} > {{clr|B|5B}} || Yes || No || 1800
|}
===Overdrive===
{{Cmcombo
 | title = {{clr|A|5A}} Corner
 | notation = 5A > 5B > 632146C
 | position = Corner
 | damage = 3844
 | heat = 27
}}
<!-- {{Cmcombo|notation=5A|damage=1}} -->
`

func TestFinishFlags(t *testing.T) {
	cases := []struct {
		sec               []string
		notation          string
		metered           bool
		starter, requires string
	}{
		{nil, "(2B) > 5B > 5D > 236236D > 5C", true, "2B", ""},
		{nil, "5B/2B > 5C > 632146C > 2B", true, "5B", ""},
		{nil, "5B > 2C > 2363214C", true, "5B", ""},
		{nil, "5B > 3C > 236B > 22C", false, "5B", ""},
		{[]string{"Combo List", "With Weakpoints"}, "5A > 5B", false, "5A", "Weakpoint"},
		{[]string{"Combo List", "Item Combos", "Magical Bomb"}, "5A > 5B", false, "5A", "Item"},
		{[]string{"Combo List", "Itemless Combos"}, "5B > 3C", false, "5B", ""},
		{[]string{"Character Specific Combos"}, "5B > 6B", false, "5B", "CharSpecific"},
		{[]string{"Core Combos: 1 Seal Routes"}, "5B > 5C", false, "5B", "Seal"},
		{[]string{"Midscreen", "Anti-air"}, "5A > 5B > hjc", false, "AA", ""},
		{nil, "AA 5A > 5B", false, "AA", ""},
		{nil, "(Air hit) 2B > 5D", false, "AA", ""},
		{nil, "Meaty 22A > 2C > 6C", false, "22A", ""},
		{nil, "Close and High j.[D], 665B En214D", false, "j.D", ""},
		{nil, "5AA/2AA > 5B > 5C", false, "5A", ""},
		{nil, "2Ax3 > 3C", false, "2A", ""},
		{nil, "Crouching Hit 5A > 5B", false, "5A", ""},
	}
	for _, c := range cases {
		r := ComboRow{Notation: c.notation, MeterUsed: -1}
		finish(&r, c.sec)
		if r.Metered != c.metered || r.Starter != c.starter || r.Requires != c.requires {
			t.Errorf("%v %q: metered=%t starter=%q requires=%q, want %t %q %q",
				c.sec, c.notation, r.Metered, r.Starter, r.Requires, c.metered, c.starter, c.requires)
		}
	}
}

func TestHeatSpentMarksMetered(t *testing.T) {
	wt := "===5B/2B/6B Starter===\n{| class=\"wikitable\"\n! # !! Combo !! Position !! Damage !! Heat\n|-\n|_\n| 5B > 5D > 6B || Midscreen || 6000 || -50%\n|-\n|_\n| 5B > 6B || Midscreen || 1500 || 12\n|}\n" +
		"{{ComboCardCustom\n| Combo = 5A > 5B\n| Damage = 3000\n| Heat Gain / Loss = −25\n}}\n"
	rows := ParseComboTable(wt)
	if len(rows) != 3 {
		t.Fatalf("want 3 rows, got %d: %+v", len(rows), rows)
	}
	if r := rows[0]; !r.Metered || r.MeterUsed != 50 || r.Damage != 6000 {
		t.Errorf("spent row: %+v", r)
	}
	if r := rows[1]; r.Metered || r.MeterUsed != -1 {
		t.Errorf("gain row: %+v", r)
	}
	if r := rows[2]; !r.Metered || r.MeterUsed != 25 {
		t.Errorf("template spent row: %+v", r)
	}
}

func TestBestFair(t *testing.T) {
	rows := []ComboRow{
		{Starter: "5B", Damage: 3000, MeterUsed: -1},
		{Starter: "2B", Damage: 3500, MeterUsed: -1, Position: "Corner"},
		{Starter: "5B", Damage: 4000, MeterUsed: -1, CounterHit: true},
		{Starter: "5B", Damage: 4100, MeterUsed: 0, Metered: true},
		{Starter: "5B", Damage: 4200, MeterUsed: -1, Requires: "Magnetism"},
		{Starter: "2A", Damage: 1200, MeterUsed: 0},
		{Starter: "AA", Damage: 2000, MeterUsed: -1},
	}
	b := BestFair(rows)
	if b["B"].Damage != 3000 || b["A"].Damage != 1200 || len(b) != 2 {
		t.Errorf("BestFair = %+v", b)
	}
}

func TestParseComboTable(t *testing.T) {
	rows := ParseComboTable(comboFixture)
	if len(rows) != 4 {
		t.Fatalf("want 4 rows, got %d: %+v", len(rows), rows)
	}
	if r := rows[0]; r.Notation != "2Ax3 > 3C" || r.Damage != 927 || r.MeterUsed != 0 || r.Metered || r.Starter != "2A" {
		t.Errorf("row0: %+v", r)
	}
	if r := rows[1]; r.MeterUsed != 1 || !r.Metered || r.Starter != "2C" || r.Damage != 2320 {
		t.Errorf("row1: %+v", r)
	}
	if r := rows[2]; r.Requires != "Magnetism" || r.Damage != 1800 || r.Starter != "5A" || r.Metered {
		t.Errorf("row2: %+v", r)
	}
	if r := rows[3]; r.Source != "Cmcombo" || r.Damage != 3844 || !r.Metered || r.Position != "Corner" {
		t.Errorf("row3: %+v", r)
	}
}
