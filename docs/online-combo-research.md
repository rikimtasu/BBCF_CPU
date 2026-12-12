# BBCF online combo-route research (2026-12-12)

Scope: primary online sources for BlazBlue: Central Fiction (BBCF2.0) combo routes that
could replace or beat the routes generated into `dist/fighters/*.tsv`, especially the
classes where `bbcf-ai.exe dlcompare` shows generated meterless 2A/5A/2B/5B routes at
55–75% of Dustloop-documented damage.

Method, in short: live Dustloop MediaWiki API wikitext was fetched for every
`BBCF/<Char>/Combos` page on 2026-12-12 and re-parsed twice — once replicating the
logic in `internal/dustloop/combotable.go` (`ParseComboTable`), and once with a
Tabber-aware wikitable parser. Rendered pages, linked Google Docs (via
`export?format=txt`), Japanese community pages and search snippets were then checked
for the thin-covered characters. Local cache figures below are from
`data/dustloop/*.json` as fetched 2026-12-09 (`fetched_at` field).

## TL;DR

1. **Terumi (tm) is a parser miss, not a thin wiki.** The live page
   https://www.dustloop.com/w/BBCF/Yuuki_Terumi/Combos contains a "Full Combo List"
   of damage-bearing wikitables (43 damaged rows by Tabber-aware recount), but the
   local cache has only the 4 TheoryBox rows, all with `damage=0`. Cause: the tables
   open mid-line inside `<tabber>` blocks
   (`|-| Anywhere or Midscreen = {| class="wikitable sortable" ...`), and
   `parseWikitables` only enters a table when a trimmed line *starts* with `{|`.
   (Parent task note said "tm=8 rows"; the cache on disk has 4 `combo_table` rows.
   Either way, the live wiki is far richer than the cache.)
2. **`FairGroup` also drops "Not in the corner" rows.** `FairGroup` in
   `internal/dustloop/combotable.go` rejects any row whose Position/Section/Title
   contains the substring `corner` — including the literal position
   "Not in the corner" (e.g. Terumi's 3245-damage 5B starter below). Those rows exist
   in the wiki and are excluded from the fair comparison anyway.
3. **Carl, Litchi and Izanami genuinely have no damage numbers on Dustloop.**
   Their `/Combos` pages are TheoryBox template pages (11 / 17 / 17 templates) whose
   tables have no Damage column at all. No damage-bearing Carl combo source was found
   anywhere online (see §5); Litchi and Izanami do have linked Google Docs and Japanese
   memos with damages.
4. **Makoto, Celica, Hibiki are thin on the wiki page but rich in linked docs.**
   Makoto's page says "under cleanup" and defers to a combo doc; Celica's page lists
   four combo docs and carries a "missing significant information" banner; Hibiki's
   doc carries 5B routes above the wiki's best.
5. **ComboSim (https://combosim.com/bbcf) is a rendered-page mirror worth cross-checking.**
   It advertises "37 characters, 2104 combos — timing from Dustloop frame data" and,
   unlike the local parser, evidently counts Terumi at 49 combos and Carl at 38 —
   consistent with parsing the *rendered* pages (Tabber tables and TheoryBox example
   tables included) rather than raw wikitext.

## 1. Dustloop `/Combos` pages — all 36 characters

URL pattern: `https://www.dustloop.com/w/BBCF/<Char_Name_With_Underscores>/Combos`
(e.g. https://www.dustloop.com/w/BBCF/Yuuki_Terumi/Combos).
Notation: numpad (`5A > 5B > j.C > jc > 66`), hit counts in parens (`5C(2)`),
follow-ups with `~`, delays `dl.`, jump cancels `jc`/`hjc`.

Columns: cache = local `combo_table` rows (damaged rows in parens); live wiki rows =
damaged wikitable rows by Tabber-aware recount of live wikitext 2026-12-12;
TB/Cm = live `{{TheoryBox}}` / `{{Cmcombo}}+{{ComboCard}}` template counts.
Small ±few differences between cache and recount are parser differences; the
structural verdicts are not.

| Code | Character | Cache rows (damaged) | Live wiki damaged rows | TB / Cm | Verdict |
|---|---|---|---|---|---|
| am | Amane Nishiki | 31 (31) | 31 | 0 / 0 | Rich table |
| ar | Arakune | 28 (0) | 0 | 38 / 0 | No-damage TheoryBox only |
| az | Azrael | 149 (133) | 133 | 21 / 0 | Rich |
| bl | Bullet | 37 (37) | 37 | 0 / 0 | Rich table |
| bn | Bang Shishigami | 51 (33) | 33 | 32 / 0 | Rich; TB bullets mostly undamaged |
| ca | Carl Clover | 11 (0) | 0 | 11 / 0 | **No damage anywhere on page** |
| ce | Celica A. Mercury | 12 (12) | 12 | 6 / 0 | Thin table; 4 linked docs |
| es | Es | 24 (24) | 24 | 0 / 0 | Wiki OK; linked doc much larger |
| ha | Hakumen | 189 (155) | ~148–155 | 42 / 0 | Rich |
| hb | Hibiki Kohaku | 17 (7) | 7 | 10 / 0 | Thin-damage; linked doc better |
| hz | Hazama | 109 (91) | 32 | 13 / 64 | Rich (Cmcombo cards parse well) |
| iz | Izayoi | 26 (0) | 0 | 26 / 0 | No-damage TheoryBox only |
| jb | Jubei | 66 (38) | 38 | 31 / 0 | Mixed; spreadsheet linked |
| jn | Jin Kisaragi | 171 (106) | 103 | 69 / 0 | Rich |
| kg | Kagura Mutsuki | 39 (0) | 2 | 39 / 0 | TheoryBox, essentially undamaged |
| kk | Kokonoe | 80 (80) | 79 | 0 / 0 | Rich table |
| lc | Litchi Faye Ling | 17 (0) | 0 | 17 / 0 | **No damage on page**; linked doc is the source |
| ma | Mai Natsume | 100 (37) | 37 | 66 / 0 | Mixed; TB mostly undamaged |
| mi | Izanami | 17 (0) | 0 | 17 / 0 | **No damage on page**; linked doc is the source |
| mk | Makoto Nanaya | 10 (9) | 9 | 3 / 0 | Thin/"under cleanup"; doc is primary |
| mu | Mu-12 | 63 (18) | 0 | 43 / 0 | TheoryBox; bullet damages partly parsed |
| no | Noel Vermillion | 64 (56) | 56 | 8 / 0 | Rich |
| nt | Naoto Kurogane | 185 (162) | 166 | 39 / 0 | Rich |
| ny | Nu-13 | 87 (62) | 0 | 28 / 63 | Template-rich (Cmcombo) |
| ph | Nine the Phantom | 31 (0) | 0 | 31 / 0 | No-damage TheoryBox only |
| pt | Platinum the Trinity | 147 (85) | 83 | 71 / 0 | Rich |
| rc | Rachel Alucard | 81 (81) | 81 | 26 / 0 | Rich |
| rg | Ragna the Bloodedge | 205 (192) | 192 | 13 / 0 | Richest table |
| rl | Relius Clover | 196 (181) | 181 | 15 / 0 | Rich |
| rm | Lambda-11 | 100 (100) | 100 | 0 / 0 | Rich table |
| su | Susano'o | 120 (86) | 0 | 34 / 87 | Template-rich (Cmcombo) |
| tb | Tsubaki Yayoi | 61 (12) | 12 | 49 / 0 | TB mostly undamaged; docs linked |
| tg | Iron Tager | 81 (81) | 81 | 0 / 0 | Rich table |
| tk | Taokaka | 37 (1) | 1 | 37 / 0 | TheoryBox, essentially undamaged; 6 docs linked |
| tm | Yuuki Terumi | 4 (0) | **43** | 4 / 0 | **Cache miss: Tabber tables not parsed** |
| vh | Valkenhayn R. Hellsing | 36 (36) | 36 | 1 / 0 | Rich table |

### Combo sections on main/Strategy/Starter/Resources pages (thin seven + Mu)

Checked live wikitext for the main, `/Starter`, `/Strategy` and `/Resources` pages of
tm, mk, ca, ce, lc, hb, mi, mu:

- **No `/Starter` page exists** (redlink) for Terumi, Hibiki, Litchi, Carl or Izanami,
  so there is no starter-guide combo material being missed there. Mu-12, Makoto and
  Celica do have Starter pages; Mu's ("Content taken from Combo page" for its oki
  section, https://www.dustloop.com/w/BBCF/Mu-12/Starter) largely recycles /Combos.
- Main character pages carry only per-move "Combos Directly From…" starter lists
  (Mu-12, Izanami — move names that can start combos, no routes or damages) and, for
  Litchi, one astral "Example Combo" (`5B m > 2C > 6D (1) > dl. 214B , 236A ~ 236B ~ 63214A ~ A , 46D`,
  https://www.dustloop.com/w/BBCF/Litchi_Faye_Ling). No additional BnB routes live only
  on main pages for the thin seven.
- Resources pages add a few things not on /Combos, none of them a damage-bearing
  combo list: Terumi's spreadsheet is heat-gain values, not combos
  (https://docs.google.com/spreadsheets/d/1ArZ8Ib0k9ZwZ4bbec9EyEx7qnAHSliefheY9v-Wiuu8/edit);
  Hibiki's Resources page links a Drive folder containing a "Combos" subfolder
  (limited access, 2018-06-20, https://drive.google.com/drive/folders/16Dn_bvkQOmdXzkd5oUbw1WIVjv-sVz2p);
  Carl's Resources page links an Evernote collection of Twitter *videos*
  (https://evernote.com/shard/s684/client/snv?noteGuid=14af88fd-3b5c-49e1-9ce7-25ea8d480900)
  and a Nirvana-disable guide (not combos).

## 2. The Mu-12 linked doc and equivalent linked docs

### Mu-12 — Pochp's Combo Doc (the linked guide)

- URL: https://docs.google.com/document/d/1XTX921JvNppLLfgn_EH1Ax4k8eU3rW000VkoGTAlQIw/edit?usp=sharing
  ("Mu-12 BBCF2 Combos"; also linked from
  https://www.dustloop.com/w/BBCF/Mu-12/Resources as "Pochp's Combo Doc", alongside
  "Pochp's Basic Mu-12 Guide" and "Pochp's Offense guide").
- Format: plain-text numpad, lower-case move names, space/comma separated
  (`6b 2d 2c 2d jc9 j.c j.b jc9 ...`), with its own notation key (`SOD`=63214C,
  `Tachi(w)`=63214B whiff, `6b1`=cancel after first hit, `j.cbbc2c` shorthand).
  ~16 KB / 411 lines as exported text. Dated "DECEMBER 2021 Update" and states
  verbatim: *"Will probably update the wiki instead of this doc"*.
- Routes not in the Dustloop Combos page: few. The wiki page itself says
  *"Most of the information available here is built on Pochp's Mu-12 Combo Guide"*
  (https://www.dustloop.com/w/BBCF/Mu-12/Combos, External References: "Archived Combo Doc"
  pointing at the same doc). The wiki's 43 TheoryBox routes are the successor
  transcription. Doc material not obviously in the wiki: the start-here "Sample Combos"
  list (§1.1 Midscreen / §1.3 Corner, e.g. the throw route
  `throw dash 6a 6b 2d 2c 2d j.cbbc2c 6c` and anti-air route
  `6a 6b 2d 2c 4d sj.c dl j.b j.2c 6b1 2d 2c 2d 2c sj.c j.2c j.2d j.2c 6c`),
  the per-character exceptions list (e.g. *"IZANAMI (2d 2c 2d 2c sj.c DOES NOT WORK)"*,
  Nine's late-superjump stein timing), and the middles/enders A/B/C decomposition
  that the wiki TheoryBoxes partly encode. The doc gives essentially no per-route
  damage numbers; damages come from the wiki TheoryBox bullets.
- Verdict: use the wiki (already cached: 18 damaged bullets); consult the doc only
  for the sample-combo list and character-specific exceptions.

### Other combo docs linked from /Combos pages (URL, coverage, format, not-in-wiki?)

Extracted from live /Combos wikitext. "Not in wiki" = judged against the wiki page's
own tables/templates.

| Char | Doc | Format / size | Routes beyond wiki page? |
|---|---|---|---|
| ce Celica | Shinespark general guide https://docs.google.com/document/d/10DkG8qkEqV28H-wzl9JVY_Z9oEiIZcsjX60eyEzqNYI/edit | Tree notation, `>` blocks, "Black route" (no blue health) vs "Blue route", no damages, ~16 KB | Yes — backfire-loop trees per starter; wiki table has only 12 rows |
| ce Celica | Stripy optimized https://docs.google.com/document/d/1-dyL_OUAOJwSnMLj5FuL-5jchNdgh253skWYqoPQkZU/edit | Space-separated numpad, no damages, 10 routes (5 midscreen + 5 corner) | Yes — double-backfire optima, e.g. `5B > 2C 5D 214B 6C > j.xxC 6B > 2C 5D 214C(bf) > 6B 5C 5D 214C(bf) > 5B 6B 3C 6D > 214B > 66 3C 6D` |
| ce Celica | jeese "Combos To Do On Rollback" https://docs.google.com/document/d/1ZI4-IUb0cBmaihIPP3K9fyi3b8kQsmv5JHeZ6S_HwVU/edit | Space-separated, per-route `Damage: NNNN`, videos linked, ~19 KB | **Yes, by author's statement**: *"cover some combo routes that were missing from other resources"* — full-health (no blue-health) 236B-link routes the other Celica docs lack |
| ce Celica | UnsafeOnHit older guide https://docs.google.com/document/d/1XBNHH7czGwLXibpOomglBw2Wi0NsZU_FcT5Z1vviSA4/edit | `>`-separated, ender menu (25m/50m/OD+50m), no damages | Partly; older than the above three |
| es Es | Es Combo Document https://docs.google.com/document/d/1qxyYy49hEQDsY4YAZWWG2yNFfdm7QbfSpZpCaYcIxmU/edit (+ Theory doc …/1L2BRY1AIrIRV72GwhLwTNBBtnQvadcMnG3pwwhhQpiQ/) | Numpad with `>`; wiki page quotes character-specific slices of it verbatim | Yes — the wiki's 24 rows are a subset; doc carries full per-character lists |
| hb Hibiki | Hibiki combo doc https://docs.google.com/document/d/1vzV-8fqyAU0hr6d_ufLo67UVp8k3y1hFW-HuXqcsqXs/edit | Bracketed damages `[3225]`, `-` separators, `.B` follow-up shorthand, ~14 KB / 328 lines | Yes — organized Fullscreen standing/crouching/Launchers/Throws; wiki has 7 damaged rows |
| jb Jubei | Spreadsheet https://docs.google.com/spreadsheets/d/1k_HGTdzXaOFyUwumOV430BUEy9Lk-xDUs4ygygt3htQ/edit + doc …/1M94HPd1rmP9YMntQ8xFPuH_8RBTcwTCnfaJfhC8wInU/ | Spreadsheet + doc | Yes — wiki: *"For a list of various other optimized combos, check this combo list"* |
| kg Kagura | Evernote notes (×2) + doc https://docs.google.com/document/d/1SJrIFtneINLNwlj327nVZ3w8lQx6cr38PjoqDdRwVxY/edit | Evernote shards (viewer JS, hard to scrape) | Wiki Kagura is 39 undamaged TheoryBoxes; docs are the damage source |
| kk Kokonoe | Docs …/19Eo3oa8S8RVsZQqptRh7c4SPSAThcn2a5xQuB3ZatwM/ and …/1MZO_8tcTBTR8mp4e70Y2Labbypj7tTmBnUdtk2LBS4c/ | Text docs | Wiki already has 80 damaged rows; docs are supplementary |
| lc Litchi | SmashSK "Litchi combos 2.0 BBCF" https://docs.google.com/document/d/1FJCRBoFY-ZBlViAK-Bm8y0NXcH2r-iWbBx2tbchUB4w/edit | Large compilation (~170 KB exported text, 2733 lines), staffed `[m]`/staffless `[e]` suffix notation, per-ender cumulative damages in parens | **Yes — this is the real Litchi combo list**; wiki page is a 17-TheoryBox summary with no damages |
| lc Litchi | Second doc https://docs.google.com/document/d/1dk6PmPN8VsjUgNx-wlqQaPYfzMnAUpnDZnFrSsUq9ek/edit | Situation-organized routes (`MIdscreen Routes`, pickups off 5D/2D sets…), ~21 KB | Yes — routes by staff state/pickup not tabulated on wiki |
| ma Mai | kcin combo doc https://docs.google.com/document/d/1L8MgvJs-hmJbMjPvecOu6Pj0n49dOKnprt1vsa2ZenM/edit + YouTube playlist | Wiki states it draws "heavily" on this doc and the playlist | Mostly transcribed already |
| mi Izanami | Combo Document & Compilation (BBCF v2.02) https://docs.google.com/document/d/1F2VW843BNFHVW0qfMLRaXDNOO1Ar0dX55_kYedA-wvo/edit | Numbered routes by mode (Normal / Exodus Ark), float notation `fl.{...}`, `~8`/`~9hjc`, ~42 KB / 940 lines | **Source of the wiki page** — same core routes; wiki is the readable subset. Damages are not in this doc (see Japanese memo §5) |
| mi Izanami | Beginner breakdown …/1kvoELVh_qtgR4-GOciSir0UqCUo0UuolT6ZSvmozL-A/ | Walkthrough of doc-1 combos 1–2; states *"While not optimal, these routes are consistent"* | No — explicitly a subset tutorial |
| mk Makoto | Makoto Combo Doc https://docs.google.com/document/d/1M2SgZBx9okd7NKjNr9dnzvguqq1goGmabechW3Y5XAU/edit | `>`-separated, `[NNNN dmg, NN heat]` per route, ~19 KB / 529 lines; header warns *"damage values might be wrong"* | **Yes — primary source**; wiki page (9 damaged rows, "under cleanup") defers to it. Also links a legacy Dustloop-forum thread (forums.dustloop.com topic 13224) |
| no Noel | Docs …/1vTN2BnqOr66tGFoq2bNJugE_0b53N-YgPtKSyogLWIM/ and …/1yjGprTGI_WhG9S191Tl0LSnAuU-g4ytG1Larv7VqzOY/ | Text docs | Supplementary; wiki already 56 damaged rows |
| ph Nine | Evernote "Kunzite and Amethyst Alt bnb characters" (linked on /Combos) | Evernote shard | Wiki Nine is undamaged TheoryBox; this note is a character-specific alt-BnB list |
| rg Ragna | Evernote CF2 notes + spreadsheet …/10F6YKUvskXiUWPc8j_jPMCgcXYBbNup4h7OYeIGvQGM/ + docs | Mixed | Wiki already richest table (192 damaged) |
| rl Relius | Myoro's Combo Doc …/1Gq12s0EPnbl3VRVgZFYv-gxdp5YPN_TigX5EmbXBVb8/ | Wiki states page content is *"taken directly from Myoro's great Combo Doc"* | No — source already transcribed |
| su Susano'o | Docs …/1TshtnAlrvogw85b_GZ8M4ho3_o3t1AjasiAjzHC-AQc/ and …/1Yra7GDARtSWwb2cnYKYliFisJ-VuZOD_bS3E7eJt6IE/ | Text docs | Supplementary; Cmcombo cards already give 86 damaged rows |
| tb Tsubaki | Evernote guide + doc …/1sEQGqiS4DkwZ7mMDM5SAA488bVH95-zq60X1ZpLsu-k/ + EN combo note | Mixed | Wiki damaged rows only 12 of 61; docs carry more |
| tk Taokaka | Six linked docs (see /Combos page) | Text docs | Wiki Taokaka has 1 damaged row of 37; docs are the damage source |
| vh Valkenhayn | Doc https://docs.google.com/document/d/1uPFn7LZulIgVh1vcoKBTFOTSMTlsky24yJkq4Ayp78U/edit | Text doc | Supplementary |
| ha Hakumen | CryptPad pad + sheet (linked on /Combos) | CryptPad (JS app, awkward to scrape) | Wiki already 155 damaged rows |

Characters whose /Combos wikitext links **no** external combo doc: am (Evernote is a
discord-linked note), ar (YouTube playlist only), az, bl (single Twitter link),
bn, ca, iz, jn, nt, ny, pt, rc (12 YouTube playlists), rm, tg, tm.

Embedded "BBCF2 <char> combo collections" YouTube videos appear on many /Combos pages
(e.g. Terumi, Es, Celica). These are video-only route demonstrations with no text
notation on the page; they are not machine-usable without watching/transcribing.

## 3. Other repositories

### ComboSim — https://combosim.com/bbcf

- Coverage: all characters. Search-indexed landing page states "37 characters,
  2104 combos — timing from Dustloop frame data", with per-character counts, e.g.
  Terumi 49, Carl 38, Hibiki 7, Makoto 27, Celica (not in excerpt), Hakumen 215,
  Ragna 194, Susano'o 9 (https://combosim.com/bbcf).
- Format: interactive step-by-step combo simulator entries derived from Dustloop.
- Not-in-Dustloop routes: none expected — it is a downstream parse of Dustloop
  *rendered* pages. Its value here is as evidence that a rendered-page parse recovers
  the Tabber tables (Terumi 49 ≈ 43 wikitable + TheoryBox/examples) that the local
  wikitext parser misses, and as a possible cross-check/bulk source (its own fetcher
  returned HTTP 530 during this research, so counts above are from the indexed page).
  Source repo linked from the site: https://github.com/1-Future/ComboSimulator.

### Japanese community wikis (atwiki / wikiwiki.jp)

Per-character Japanese wikis exist for most of the cast. The Platinum wiki's front
page (https://wikiwiki.jp/bb_platinum/) indexes them
(http://www14.atwiki.jp/karuru/ for Carl, http://www54.atwiki.jp/terumi/ for Terumi,
http://www23.atwiki.jp/makotonanaya/ for Makoto, http://www46.atwiki.jp/celica_a/ for
Celica, http://www27.atwiki.jp/raitifeirin/ for Litchi, etc.), and some characters have
moved to wikiwiki.jp (`bb_<char>` / `bb<char>` wikis) with BBCF2 combo pages, e.g.
Platinum https://wikiwiki.jp/bb_platinum/【BBCF2】コンボ (last modified 2024-01-14) and
Rachel https://wikiwiki.jp/bbrachel/コンボ. There is no `wikiwiki.jp/bbcf` wiki
(HTTP 404 checked).

Assessment: these pages are written in Japanese move-name notation, are mostly of
BBCF1.0/1.x vintage with uneven 2.0 updates, and are — with the exceptions in §3
blogs below — not better 2.0 route sources than Dustloop for farming damages.
They are better used as a glossary/cross-check than as an import source.

### Japanese blogs/sites with per-character BBCF2 combo memos (damage-bearing)

More useful than the wikis because they give route + damage and are BBCF2-dated:

- **ぱちゃぱちゃ記** (https://asasemrkk.blog.jp/, BBCF2 category) — per-character
  "コンボとメモ" posts, numpad with `>` but specials in Japanese names/abbreviations,
  damage as a bare number after each route. Posts found: Celica
  https://asasemrkk.blog.jp/archives/11657368.html, Izanami
  https://asasemrkk.blog.jp/archives/11658204.html, Hibiki
  https://asasemrkk.blog.jp/archives/12965813.html, Izayoi …/11657002, Kagura
  …/12519768, Lambda-11 …/11645785, Nu-13 …/11646664, Noel …/13380937, Es …/11658760,
  Mai …/12519287, Azrael …/11656610, Valkenhayn …/13380426 (24 BBCF2-tagged posts;
  no Carl/Litchi/Terumi/Makoto memo was found on this blog).
- **まちこうブログ** (http://j1-studio.com/machikou/bbcf2-0/platinum/combo) —
  Platinum-only, BBCF2.0, numpad + Japanese move names, damage per route; it is
  itself the source of several Platinum routes transcribed onto Dustloop.
- **Nの物置き** (https://sites.google.com/view/neotwilight/bb/kagura-combo) —
  Kagura-only BBCF2.0 site by NeoTwilight: combo theory (parts, enders) plus
  damage-tagged routes (`2966dm`, `4117dm`, `4550dm`…). Directly useful for kg,
  whose Dustloop page is undamaged TheoryBox.
- **swatanabe's diary** (https://swatanabe.hatenablog.com/entry/bbcf-combo-list-es) —
  Es-only BBCF/BBCFSE combo list: table per route with starter, recipe, HEAT (gain),
  DAMAGE, position, and a YouTube link per route. More route/damage pairs than the
  Dustloop Es table's 24.
- **こんぺブログ / kpt-memo** (https://kpt-memo.theblog.me/posts/812111 Kokonoe,
  …/posts/540607 Nine) — BBCF1.0-era (2016) Japanese combo notes; superseded for
  Kokonoe, still a fallback damage source for Nine.
- **snow flakes** (http://sts-snow-flakes.blogspot.com/2017/04/bbcf-izanami-beginner.html Izanami;
  …/2017/02/bbcf-ballet-beginner.html Bullet) — beginner-oriented, BBCF1-era,
  parts-based routes without damages for Izanami.

### Famitsu "調査報告書" special site (editorial, pre-2.0)

https://www.famitsu.com/matome/bbcf/ carries a page per character (e.g.
…/bbcf/litchi.html, …/bbcf/izanami.html, …/bbcf/hibiki.html, …/bbcf/celica.html),
each with a コンボ section written in full Japanese move names
(e.g. Litchi: 「しゃがみB→ ＋B→A一気通貫→…→国士無双」). Dated 2015–2017 (BBCF 1.x),
no damage numbers. It is a Famitsu editorial guide, not an Arc System Works
publication. Useful only as a named-move cross-reference for Japanese blogs above.

### Official Arc System Works resources

The official manuals (https://www.blazblue.jp/cf/manual-switch/) and per-character
manual pages (e.g. http://blazblue.jp/cf/manual-ps4/character/nine.html, linked from
the Nine beginner blog for commands) contain movelists/commands and system
explanation, but **no combo routes or damage tables were found in official ASW
material**. The BBCF2.0 patch-diff PDF linked from Dustloop patch notes
(http://blazblue.jp/cf/ac/images/refine_v2.pdf) is a balance changelog, not combos.

### b.bb.f2p.jp

No BBCF combo pages were found at this host: web searches for
`b.bb.f2p.jp` with ブレイブルー/コンボ returned no relevant indexed results
(checked 2026-12-12). Treat as not a usable source.

## 4. The thin seven — better source per character

### tm Yuuki Terumi — wiki is rich; fix the parser

- Live page: https://www.dustloop.com/w/BBCF/Yuuki_Terumi/Combos — Basic/Core
  TheoryBoxes (the 4 cached rows) **plus** a "Full Combo List" with Damage tables
  under Meterless/Metered/Special starters (43 damaged rows by recount).
- Meterless fair bests now visible (verbatim):
  - 5B starter, midscreen, 3245:
    `5B/2B > 5C(2) > 3C > 22C(Lv2) > 236D(Whiff) > 5A > 4D > hjc > j.B > j.C > j.c. > j.C > j.2D`
    (Damage cell literally `3245 (5B) 2811 (2B)`, Position `Not in the corner` —
    the row `FairGroup` drops for containing "corner").
  - 2A/5A starter midscreen best is only 2568:
    `2A/5A > 5B/2B > 3C > 22C(Lv2) > 236D(whiff) > 5A/2A > 4D > hjc > j.B > j.C > j.c. > j.C > j.2D`
  - Corner meterless 5B 3829 / 2A 3027 rows exist in the same tables.
- External videos on the page (Fame96 primers, Meno basics) are not needed given the tables.

### mk Makoto Nanaya — the linked combo doc is primary

- Wiki (https://www.dustloop.com/w/BBCF/Makoto_Nanaya/Combos): "This page is under
  cleanup at the moment", 9 damaged wikitable rows + 3 TheoryBox. Its best fair rows
  are already in cache, e.g. 2A 3020:
  `2A > 5B > 5C > 6C > 236A~D(2) > 5CC > 2C > 236A~D(3 > 6A > 5D(3) > 2C > 214A~D(3) > 66 > 236A`
  (unbalanced paren as printed on the wiki) and 5B 3486.
- Doc (https://docs.google.com/document/d/1M2SgZBx9okd7NKjNr9dnzvguqq1goGmabechW3Y5XAU/edit):
  ~50+ damage-tagged routes organized Midscreen/Corner/CH/Throw, with heat gains.
  It does not beat the wiki's 3486 5B row, but it is the only source for most
  Makoto starters (e.g. 2A sideswitch 2709, 2C routes) and its 2A midscreen
  recommendations (2659/2749) differ from the wiki table's.
- The page's other link, a legacy Dustloop-forum combo thread, could not be verified
  as reachable/readable during this research.

### ca Carl Clover — no damage source found; wiki theory is the best text source

- Wiki (https://www.dustloop.com/w/BBCF/Carl_Clover/Combos): "Carl Combo Theory" —
  11 TheoryBox pieces (grounded starters, doll extensions, solo examples, enders)
  plus example tables headed `# | Example Combo | Position | Difficulty | Note`
  with **no Damage column anywhere**. Routes are ad-lib doll-positioning pieces,
  e.g. basic confirm `5A > 5A > 5B > 5C > 6B > 623C`, solo example
  `5A > 5A > 5B > 6B > 2C > 9sjc. > dl. j.2C > j.B > jc. > j.B > j.2C > j.C`,
  corner BnB `5A > 5B > 5C > 623C > 623D > 9jc > dl. j.2C > j.B > 9jc. > j.B > j.2C > j.C`.
- No linked combo doc on /Combos or /Resources (only Twitter-video Evernote and a
  Nirvana-disable guide). A "[BBCF2] Carl Clover Combo Tutorial for Beginners" video
  exists on YouTube (https://www.youtube.com/watch?v=D8gPPB9YD6s) but is video-only.
- ComboSim counts Carl at 38 combos (rendered parse of the TheoryBox/examples), which
  at least enumerates the wiki's rendered routes. **For damage-bearing Carl routes
  there is currently nothing to import; generated/verified-in-engine routes are the
  fallback.** (Carl also needs Ada positioning state, which no text source encodes
  beyond prose.)

### ce Celica A. Mercury — jeese doc + Japanese memo beat the wiki table

- Wiki (https://www.dustloop.com/w/BBCF/Celica_A._Mercury/Combos): bannered
  "missing significant information"; 12 damaged rows, fair bests 2A 2897 / 5B 2911,
  e.g. `5B > 2C > 5D > 214B > 6C > jc > delay j.C > 6B > 6D` (2911, Midscreen).
- jeese doc (URL in §2): full-health routes with damages. Verbatim 2B/5B midscreen:
  `2B 2C 3C 5D 236B (md) 5B 6B 2C jc j.B j.C jc j.B j.C j.214A` — "Damage: 2761",
  with the note *"5B starter does more damage, but will need to be closer than 2B. (2761 > 3219)"*,
  i.e. the same route from raw 5B is documented at 3219. Jab routes are 2390–2713.
- Japanese memo (ぱちゃぱちゃ記, §3): backfire-loop 5B routes documented at
  3679 and 3773, e.g. `5B>2C>5D>マルトゥ>6C>jc>JC>6B>2C>BF>6B>5C>5D>6D>6D>グリエ` (3773;
  マルトゥ=214B, BF=214C backfire, グリエ=236B). Caveat: backfire routes consume
  blue health (the "Blue route" in Shinespark's doc), so for full-health play the
  jeese 236B-link routes above are the applicable ones.
- Shinespark/Stripy docs (§2) give the backfire-loop trees without damages.

### lc Litchi Faye Ling — SmashSK doc is the combo list; wiki has no damages

- Wiki (https://www.dustloop.com/w/BBCF/Litchi_Faye_Ling/Combos): 17 TheoryBoxes,
  no damage column. Core BnB (verbatim):
  `( 5A / 2A ) > 5B m > 2C > 6D(1) > dl. 214B , 236A ~ 236B ~ 63214A ~ B , 6C(1) e > [D] > 6C > j.236B + ]D[ ~ j.236C > Staff 1 > ( j.236C hits) > Staff 2 > 6C(1) > 623D`
- SmashSK doc (URL in §2): the full compilation the wiki summarizes — routes by
  staffed/staffless starter, CH, crouch confirm, corner, OD, with staff-call
  timing notes and per-ender cumulative damages in parentheses, e.g. fragments
  `… 6C(2) 236B ]D[ 236C (staff hits the opponent) 4B(e) 623D (3197)`,
  `… 4B(e) 623D (3733)`, `… 6C(1) 623D (3103)`. Caveat: a number of the doc's
  damages are explicitly qualified *"with AF"* (Active Flow bonus) and/or include
  OD/Exceed-Accel continuations — filter on those qualifiers when importing.
- Second linked doc (§2) organizes routes by staff-set pickups (5D-set, 2D-set…)
  not tabulated on the wiki.

### hb Hibiki Kohaku — linked doc beats wiki on 5B; wiki A-starter is genuinely low

- Wiki (https://www.dustloop.com/w/BBCF/Hibiki_Kohaku/Combos): 7 damaged wikitable
  rows (best fair: 5A 2297, 5B 3122 —
  `5B > 5C > 6C(1) > j236A.dB > 66B > 6D > d.5C > 6C(1) > j236A.dB > 66B > 6D > 4B > 5C > 2C > 6C(1) > j236A.C`,
  already in cache) plus 10 TheoryBoxes. One TheoryBox bullet carries a damage the
  local parser misses because `extractContentBullets` only recognizes a trailing
  ` - NNNN`: `5B~B > 6B~B > 2C > 5D > 6D > 4B > 6A > 3C > 214C, 5B > 5C > 2C > 236A~C (3627 dmg)`
  (Crouch Confirm Corner BnB, corner).
- Doc (URL in §2): Fullscreen/Crouching/Launchers/Throws with bracketed damages.
  Best fair 5B verbatim: `[3225] 5B > 5C > 6C(1) > j236A.B - 66B > 214D - 665C > 6C(1) > j236A.dB - 66B > 6D > 4B > 5D > d2C > 6C(3) > j236A.C`
  (doc notation: `-` separates blocks, `.B` = follow-up press). Its 5A routes are
  *lower* than the wiki's (best seen 2153 fullscreen), so the wiki A-starter row
  stands; the doc wins on B-starter and throw/launch coverage.
- Japanese memo (§3, ぱちゃぱちゃ記 Hibiki): 5BB starter route documented at 3057,
  `5BB>5C>6C(1)>嶄翔脚>dl裂爪>(微ﾀﾞ)>6B>6D>4B>5C>2C>JB>JC>jc>JB>JC>尖嘴刃` (named-move notation).

### mi Izanami — doc1 is the wiki's source; Japanese memo supplies the damages

- Wiki (https://www.dustloop.com/w/BBCF/Izanami/Combos): 17 TheoryBoxes, no damages.
  Core route (verbatim): `( 5A / 2A ) > ( 5B / 2B ) > 5C > 6A ~8 > fl.{ 5C > 2C > 3C ~9hjc} > dl. 5B > j.B ~8 > fl.{ 5C > 3C ~dl.9hjc} > j.C > 6A > j.63214B ~8 > fl.{ 3C }`
  ("Main midscreen combo for corner carry; can be used anywhere on screen", with the
  note that off an A starter you may omit the 2C for consistency).
- Doc1 (URL in §2) contains the identical numbered core routes (Midscreen/Corner,
  Normal and Exodus Ark modes) — importing it adds notation variants and character
  exceptions (e.g. ender fails on Taokaka/Platinum), not damages.
- Japanese memo (ぱちゃぱちゃ記 Izanami, §3) documents the same 5B core family with
  damages that the English sources lack, e.g. midscreen 5B route variants
  `①非展開3322 ②展開端到達3484 ③展開中央3422` (non-Exodus 3322 / Exodus-to-corner 3484 /
  Exodus midscreen 3422) for
  `5B>5C>6A>浮遊>5C>2C>3C>JC >5B>6A> 浮遊>5C>3C >① 8JC >5B>6A> 戒>浮遊>5C>3C …`
  (浮遊=float, 火=41236C, named-move notation; needs a glossary pass to import).
  Corner 5B routes there are documented up to 4020.

## 5. Meterless BnBs documented above ~3000 from 2A/5A/2B/5B starters

Screen applied here: starter in {2A,5A,2B,5B}, no RC/ODC/super tokens in the route,
not a counter-hit section, not corner-only unless marked. Rows marked † were verified
in the rendered source during this research; others are from the recount/cache with
the same screen (Heat-column spends are *not* screened in the recount — see warning).

| Char | Starter | Damage | Route (verbatim) | Source |
|---|---|---|---|---|
| tm † | 5B | 3245 midscreen | `5B/2B > 5C(2) > 3C > 22C(Lv2) > 236D(Whiff) > 5A > 4D > hjc > j.B > j.C > j.c. > j.C > j.2D` | Dustloop Terumi Full Combo List (not in cache) |
| mk | 2A | 3020 | `2A > 5B > 5C > 6C > 236A~D(2) > 5CC > 2C > 236A~D(3 > 6A > 5D(3) > 2C > 214A~D(3) > 66 > 236A` | Dustloop Makoto table (in cache) |
| mk | 5B | 3486 | `5B > 5C > 6C > 5D(3) > 214A~C > 5CC > 2C > 2D(3) > 5D(3) > 2C > 214A~D(3) > 66 > 214A` | Dustloop Makoto table (in cache) |
| mk † | 5B | 3349 | `5B > 6A > 5B > 5CC > 2D(2) > 236A > 6A > 2D > 6B > 214A~C > 66 > 5B > 6A > j.CB > j.B > j.623C~D` `[3349 dmg, 23 heat]` | Makoto Combo Doc (doc itself warns damages may be wrong) |
| ce † | 5B | 3219 | `2B 2C 3C 5D 236B (md) 5B 6B 2C jc j.B j.C jc j.B j.C j.214A` printed for 2B at 2761, note: 5B starter `(2761 > 3219)` | jeese Celica doc |
| ce | 5B | 3773 corner-ish backfire | `5B>2C>5D>マルトゥ>6C>jc>JC>6B>2C>BF>6B>5C>5D>6D>6D>グリエ` | JP memo (blue-health route; see §4) |
| hb † | 5B | 3225 | `[3225] 5B > 5C > 6C(1) > j236A.B - 66B > 214D - 665C > 6C(1) > j236A.dB - 66B > 6D > 4B > 5D > d2C > 6C(3) > j236A.C` | Hibiki doc |
| hb | 5B | 3122 | `5B > 5C > 6C(1) > j236A.dB > 66B > 6D > d.5C > 6C(1) > j236A.dB > 66B > 6D > 4B > 5C > 2C > 6C(1) > j236A.C` | Dustloop Hibiki table (in cache) |
| mu † | 2B | 3194 midscreen | `2B 5C 6B2 2D 2C 2D jc9 j.C j.B jc9 j.B j.C j.2C 66B1 2D 2C 2D 2C sjc9 j.C j.2C j.2D j.2C 66A 6B1 6D 6C Tachiw` | Dustloop Mu TheoryBox bullet (in cache) |
| mu | 2A | 3096 corner | `2A 2B 5C 3C SOD 2B 5C 6C 5D 2C 5D jc9 j.C jc8 j.C j.2C j.4D j.2C 6C 214D 6[D] 6C SOD 6[D] SODw` | Dustloop Mu (in cache) |
| lc † | (various) | 3103–3733 enders | e.g. fragment `… 6C(2) 236B ]D[ 236C 4B(e) 623D (3197)`, `… 4B(e) 623D (3733)` | SmashSK Litchi doc (AF/OD qualifiers on some; filter when importing) |
| mi † | 5B | 3322 midscreen (non-Exodus) | `5B>5C>6A>浮遊>5C>2C>3C>JC >5B>6A> 浮遊>5C>3C >① 8JC >5B>6A> 戒>浮遊>5C>3C` ①非展開3322 | JP memo (named-move notation) |
| ca | — | none documented | — | No damage-bearing source found |

Other documented >3000 meterless common-starter routes confirmed in-page during
this research (for context; already in wiki tables): Lambda-11 5A 3619 midscreen
(`5A > 3C > 214C > Dash > 5C > 6C > Delay > 236C > Dash > 6C > 236D > Dash > 5C > 2D > 5D > 236B`),
Ragna 2A 3195 (crouching/Jubei only), Bullet 5B 3988 crouch-confirm
(`5B cr. > 5C > 6C > jc > j.D > 623C~623D > 66A > 6C > jc > j.D > 623B`, requires
Heat-Up H1), Mai 5B 3921, Platinum 5B 3486 (まちこう BBCF2 page, JP notation;
Dustloop pt table is the English equivalent).

**Warning on automated "best" lists:** a naive starter/damage screen over the live
tables surfaces rows that are *not* fair meterless comparisons — e.g. Amane's
6000 row is a −50% Heat Distortion finisher (`(2B) > 5B > 5D > 236236D > …`,
Heat −50%), and Azrael's top 5A/5B rows are counter-hit weakpoint routes
(`HW CH 5A > 6A > IAD > j.C > …`). Any import must screen the Heat/Required-Heat
columns and CH flags, which the current `rowFromCells` only partially does
(negative Heat Gain → `MeterUsed`, but Heat-Up level requirements and
"Required Heat" columns are not uniformly captured).

## 6. Suggested import order for the mod

1. **Fix the two Dustloop parser issues, then re-fetch** (no new sources needed):
   - `parseWikitables`: enter table mode on `{|` anywhere in a line (Tabber tabs),
     not only at line start. Recovers Terumi's 43 damaged rows (and future-proofing
     against other pages adopting the same Tabber layout).
   - `FairGroup`: treat "Not in the corner" / "Not cornered" as non-corner.
   - `extractContentBullets`: also accept trailing `(NNNN dmg)` (Hibiki's 3627 row).
2. **Import the linked plain-text docs for the genuinely thin characters** — they
   export cleanly as text (`export?format=txt`): Litchi (SmashSK, filter AF/OD
   qualifiers), Makoto doc, Hibiki doc, Celica jeese doc (full-health routes),
   Izanami doc1 (notation variants; damages from the JP memo need a name glossary),
   Es doc, Taokaka docs.
3. **Carl: accept there is nothing to import.** The Dustloop theory page + ComboSim's
   rendered enumeration are the ceiling; damages would have to be measured in-engine
   (which the generated-route pipeline already does).
4. **ComboSim as a cross-check mirror** for route enumeration (especially rendered
   TheoryBox/example-table counts for ca/ar/iz/kg/ph/tk), not as a damage source.

## Source index (primary URLs used)

- Dustloop Combos (pattern): https://www.dustloop.com/w/BBCF/<Char>/Combos —
  thin seven: …/Yuuki_Terumi/Combos, …/Makoto_Nanaya/Combos, …/Carl_Clover/Combos,
  …/Celica_A._Mercury/Combos, …/Litchi_Faye_Ling/Combos, …/Hibiki_Kohaku/Combos,
  …/Izanami/Combos, …/Mu-12/Combos
- Mu-12 Pochp doc: https://docs.google.com/document/d/1XTX921JvNppLLfgn_EH1Ax4k8eU3rW000VkoGTAlQIw/edit
- Makoto doc: https://docs.google.com/document/d/1M2SgZBx9okd7NKjNr9dnzvguqq1goGmabechW3Y5XAU/edit
- Hibiki doc: https://docs.google.com/document/d/1vzV-8fqyAU0hr6d_ufLo67UVp8k3y1hFW-HuXqcsqXs/edit
- Litchi docs: https://docs.google.com/document/d/1FJCRBoFY-ZBlViAK-Bm8y0NXcH2r-iWbBx2tbchUB4w/edit ,
  https://docs.google.com/document/d/1dk6PmPN8VsjUgNx-wlqQaPYfzMnAUpnDZnFrSsUq9ek/edit
- Izanami docs: https://docs.google.com/document/d/1F2VW843BNFHVW0qfMLRaXDNOO1Ar0dX55_kYedA-wvo/edit ,
  https://docs.google.com/document/d/1kvoELVh_qtgR4-GOciSir0UqCUo0UuolT6ZSvmozL-A/edit
- Celica docs: Shinespark …/10DkG8qkEqV28H-wzl9JVY_Z9oEiIZcsjX60eyEzqNYI/ ,
  Stripy …/1-dyL_OUAOJwSnMLj5FuL-5jchNdgh253skWYqoPQkZU/ ,
  jeese …/1ZI4-IUb0cBmaihIPP3K9fyi3b8kQsmv5JHeZ6S_HwVU/ ,
  UnsafeOnHit …/1XBNHH7czGwLXibpOomglBw2Wi0NsZU_FcT5Z1vviSA4/
  (prefix https://docs.google.com/document/d/)
- ComboSim: https://combosim.com/bbcf
- JP blogs: https://asasemrkk.blog.jp/archives/11657368.html (Celica),
  https://asasemrkk.blog.jp/archives/11658204.html (Izanami),
  https://asasemrkk.blog.jp/archives/12965813.html (Hibiki),
  http://j1-studio.com/machikou/bbcf2-0/platinum/combo (Platinum),
  https://sites.google.com/view/neotwilight/bb/kagura-combo (Kagura),
  https://swatanabe.hatenablog.com/entry/bbcf-combo-list-es (Es)
- Famitsu guides: https://www.famitsu.com/matome/bbcf/ (per-character pages)
- Official ASW manual (movelists only): https://www.blazblue.jp/cf/manual-switch/
