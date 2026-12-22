# EDOPBot patterns worth reusing in BBCF CPU AI

**Snapshot (2026-12-22):** GitHub’s `commits/main` API returned EDOPBot [`13bd533760866a4663242993adc74620f7008e1a`](https://github.com/rikimtasu/edopbot/commit/13bd533760866a4663242993adc74620f7008e1a), authored 2026-12-22 02:53:43 UTC. BBCF comparisons below deliberately pin the inspected baseline [`b69589b5d352bb322009f7df9b66393e1656c3da`](https://github.com/rikimtasu/BBCF_CPU/commit/b69589b5d352bb322009f7df9b66393e1656c3da), not concurrent working-tree changes. These are source findings and proposed improvements, not new gameplay measurements.

## Priority-ranked opportunities

1. **Calibrate replay influence without flattening preferences.** EDOPBot retains evidence counts and computes Laplace-smoothed win-rate deltas with minimum sample requirements ([actual miner](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/replay/yrpx.go#L435-L480)). Runtime lookups return zero for missing/insufficient evidence, clamp threat adjustments to [-0.40, +1.20] and opener bonuses to [-1, +2.5], scale openers by 0.35 on turns 3–4, and stop after turn 4 ([lookup implementation](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/search/replay_priors.go#L63-L97)). BBCF already exports aggregate preferences with a four-replay profile gate and scores them using squared, smoothed win rate times log frequency ([export](https://github.com/rikimtasu/BBCF_CPU/blob/b69589b5d352bb322009f7df9b66393e1656c3da/internal/replay/ghost.go#L10-L40), [scoring](https://github.com/rikimtasu/BBCF_CPU/blob/b69589b5d352bb322009f7df9b66393e1656c3da/internal/replay/miner.go#L222-L228)). **Proposed:** retain the bounded contribution, but test a monotonic normalization that preserves useful ordering; consider per-option support and context-specific influence. Add ordering, boundedness, sparse/missing-data and weight-zero fixtures. At the pinned baseline, [`GhostScoreBias`](https://github.com/rikimtasu/BBCF_CPU/blob/b69589b5d352bb322009f7df9b66393e1656c3da/loader/fighter_plan.h#L94-L102) maps every score at/above 120 to the same contribution for a given weight. That is an improvement opportunity, not a claim here about how many shipped scores saturate, a fix, or a measured win-rate effect. Replay win associations are not causal proof of move strength.

2. **Trace why a candidate won.** EDOPBot writes JSONL containing action identity, state summary, score, simulations/depth/time and up to five alternatives; heuristic-only decisions get alternatives by enumerating and scoring legal responses ([record/writer](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/search/trace.go#L16-L94), [candidate construction](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/search/trace.go#L140-L218)). **Proposed BBCF trace:** decision category, observed state, rejection gates, raw replay score, base score, replay contribution, final score, chosen action and no-style counterfactual. Record elapsed time and later observable outcomes separately. Use an opt-in bounded buffer with flushing off the game hook; EDOPBot’s mutex/file writer is not a realtime-hook template. This makes saturation, inactive profiles and safety filtering distinguishable without simulating a match.

3. **Evaluate with paired scenarios and a matchup gauntlet.** EDOPBot reuses each seed with seats swapped ([paired implementation](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/cmd/arena/main.go#L330-L365)), exports a matchup matrix ([CSV/JSON implementation](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/cmd/arena/matrix_gauntlet.go#L88-L170)), and runs saved evaluation/search snapshots against the current bot ([gauntlet](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/cmd/arena/matrix_gauntlet.go#L212-L310)). **Proposed:** first compare style-off/default/candidate on identical offline decision fixtures. Later, with a validated game-control harness, pair repeatable scenarios with sides/facing swapped; cover all characters and diverse opponent snapshots. Keep matchup counts, failures/timeouts, conversion success and latency percentiles visible rather than reporting only an aggregate win rate. Matched fixtures are not full fights, and paired seeds alone do not establish deterministic BBCF gameplay.

4. **Make tuning reproducible with validated snapshots.** EDOPBot stores tuning metadata/version and parameters, rejects unreadable/malformed/non-finite or empty configs, and applies tuned values only to zero-valued caller fields ([config implementation](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/search/search_config.go#L12-L125)). **Proposed:** snapshot BBCF scoring/normalization parameters and dataset identity for comparisons, retain an explicit zero-influence switch, and validate supported versions/ranges. Do not copy card-game parameter values or assume upstream’s positive-version check is full schema compatibility validation.

## Non-negotiable scoring boundary

EDOPBot enumerates legal responses before building its root edges, then adds opener/threat adjustments inside tactical scoring ([search entry](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/search/ismcts.go#L740-L779), [opener](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/search/scorer.go#L941-L948), [threat](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/search/scorer.go#L1845-L1856)). BBCF already filters startup/crouch/range before neutral bias, checks current/projected range before ranged scoring, and traverses eligible hit-cancel targets before transition scoring ([`Starter`](https://github.com/rikimtasu/BBCF_CPU/blob/b69589b5d352bb322009f7df9b66393e1656c3da/loader/fighter_plan.h#L535-L571), [`RangedMove`](https://github.com/rikimtasu/BBCF_CPU/blob/b69589b5d352bb322009f7df9b66393e1656c3da/loader/fighter_plan.h#L656-L678), [grounded hit cancel](https://github.com/rikimtasu/BBCF_CPU/blob/b69589b5d352bb322009f7df9b66393e1656c3da/loader/bbcf_cpu_ai_loader.cpp#L2803-L2818)). Preserve **filter first, then bounded ranking**: replay preferences must not bypass defensive priorities, invent routes, or replace verification. A bounded number alone is not a legality guarantee.

## Search/simulation fit

**Do not port MCTS first.** EDOPBot can replay responses through `ocgcore`, or reconstruct a shadow duel and step it; its search falls back to heuristics when a simulation path is unavailable or the effective budget is below 5 ms ([entry/fallback](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/search/ismcts.go#L740-L829), [actual shadow-duel construction/stepping](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/search/ismcts.go#L1470-L1500), [native replay bridge](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/ocgcore/ocgcore.go#L272-L325)). This is a simulator prerequisite, not just a choice of tree policy.

BBCF’s inspected code provides a **combo-route verifier**, not a full deterministic fight simulator ([verifier scope](https://github.com/rikimtasu/BBCF_CPU/blob/b69589b5d352bb322009f7df9b66393e1656c3da/internal/ai/repro_combos.go#L1065-L1075)); runtime choices read live state, and the documented `.dat` replay pipeline lacks per-frame world-state recordings ([runtime/replay scope](https://github.com/rikimtasu/BBCF_CPU/blob/b69589b5d352bb322009f7df9b66393e1656c3da/README.md#L3-L27)). No general full-fight transition model was found in this inspection. Extending a route checker to neutral movement, projectiles, hit/block interactions and all character mechanics is substantial work. Revisit MCTS/RHEA only after validating such transitions against the game and profiling them against the hook’s realtime budget. Until then, offline route ranking and observed-state candidate tests are credible; claimed headless full fights are not.

EDOPBot’s bounded last-good-reply cache records positive rollout replies and forgets matching negative replies; its observer/GRAVE/AMAF/Smooth-UCT code also consumes tree statistics ([reply cache](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/search/policy_enhancements.go#L9-L105), [tree policies](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/internal/search/policy_enhancements.go#L113-L310)). These are later-stage research ideas, not drop-in BBCF improvements; replay input adjacency alone cannot supply validated rollout outcomes or state-conditioned safe replies.

## Reuse and license boundary

**Recommended: reuse the design, not the dependency graph.** The Go replay-count/config/trace patterns can inform BBCF’s Go tooling and C++ runtime; copying EDOPBot’s protocol/state/`ocgcore` integration is not needed. Directly adapting small source utilities is a separate option, not work performed here. EDOPBot’s [MIT license](https://github.com/rikimtasu/edopbot/blob/13bd533760866a4663242993adc74620f7008e1a/LICENSE#L1-L21) names copyright (c) 2026 GitNeko and requires the copyright and permission notices in copies or substantial portions. If copying/adapting source, preserve the full license notice in source/distributions and review separately licensed dependencies/assets rather than assuming the root MIT notice covers everything.

## Implemented and verified in this integration

The first opportunity above is now addressed by an original change to
[`GhostScoreBias`](../loader/fighter_plan.h): compress the validated score with
`120 * min(score, 1000) / (min(score, 1000) + 120)` before applying the clamped
0–100 weight. Nonpositive scores/weights still contribute zero. No EDOPBot source
or dependencies were copied. This retains differences above the old 120 cap
without increasing its maximum influence, or changing candidate eligibility.

In the shipped profile, 478/576 move scores and 529/576 transition scores exceed
120. [`TestGhostEvidenceRanking`](../loader/combos_test.cpp) uses each character's
low/high scores above that threshold in controlled, otherwise equally ranked
neutral and zoning candidates, plus transition-bias ordering checks. Both the
default 35 and maximum 100 weights are exercised. It also checks disabled style,
punish isolation, range/safety exclusion and explicit matchup direction priority.

| Offline check | Original hard cap | Compressed score |
| --- | ---: | ---: |
| Neutral preference distinctions | 0/36 | 36/36 |
| Zoning preference distinctions | 0/36 | 36/36 |
| Transition-bias distinctions | 0/36 | 36/36 |
| Exact route playback, both facings | 7,758/7,758 | 7,758/7,758 |

Reproduced by running the new tests once with the original header and then with
the changed header via `loader\build.bat test`: only the two new regression tests
failed with the old scoring; the full suite passed with the fix. `go test -count=1
./...`, `go vet ./...`, and the MSVC x86 release build (`loader\build.bat`) also
passed. These are component/scenario gains, **not measured match win-rate gains**;
the game was not launched and no game installation was modified. Decision tracing
and paired gameplay gauntlets remain follow-up work, not implemented features.
