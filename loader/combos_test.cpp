#include "bbcf_cpu_ai_loader.cpp"

bool InstallOverlayUIHook() { return false; }
void ShutdownOverlayUI() {}

namespace {

struct Fighter {
    alignas(int32_t) uint8_t data[kOffActiveFlowLocked + sizeof(int32_t)] = {};

    void Set(uintptr_t offset, int32_t value) {
        memcpy(data + offset, &value, sizeof(value));
    }

    void SetAction(const char* name, int time, int change) {
        strcpy_s(reinterpret_cast<char*>(data + kOffCurrentAction), 32, name);
        Set(kOffActionTime, time);
        Set(kOffStateChangedCount, change);
    }

    void HitBy(const char* move, int count) {
        strcpy_s(reinterpret_cast<char*>(data + kOffHitByAction), 32, move);
        Set(kOffHitCount, count);
    }
};

struct Match {
    Fighter cpu;
    Fighter opponent;

    explicit Match(const char* character) {
        g_cpuState[1] = CpuTacticalState{};
        strcpy_s(reinterpret_cast<char*>(cpu.data + kOffCharAbbr), 4, character);
        strcpy_s(reinterpret_cast<char*>(opponent.data + kOffCharAbbr), 4, "jb");
        cpu.Set(kOffCurrentHP, 11000);
        cpu.Set(kOffMaxHP, 11000);
        opponent.Set(kOffCurrentHP, 7000);
        opponent.Set(kOffMaxHP, 11000);
        opponent.Set(kOffPosX, 130000);
        opponent.Set(kOffHitstun, 30);
        opponent.Set(kOffHitCount, 3);
        opponent.SetAction("CmnActBDown", 4, 3);
    }

    uint16_t Frame(uint16_t original = 5, int role = kRoleModded) const {
        return EnhanceCpuInput(1, kGameModeVersus, role, false, cpu.data, opponent.data, original);
    }
};

bool ExpectInput(const char* step, uint16_t actual, uint16_t expected) {
    if (actual == expected) return true;
    fprintf(stderr, "%s: expected input %u, got %u (%s)\n", step, expected, actual, g_liveTel.lastMode);
    return false;
}

bool IsAttackButton(uint16_t word) {
    const uint16_t b = word & kBtnBurstOD;
    return b == kBtnA || b == kBtnB || b == kBtnC || b == kBtnD;
}

bool TestRosterTakesOpenings(const wchar_t* dataDir) {
    g_exeDir = L".";
    auto config = GetConfigCopy();
    config.modDir = dataDir;
    SetConfigAndApply(config, false);
    LoadCharTacticsTable();
    LoadFighterPlans();
    int attacks = 0;
    for (int i = 0; i < g_charTacticsCount; ++i) {
        Match match(g_charTactics[i].abbr);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 100000);
        match.opponent.SetAction("CmnActStand", 10, 1);
        match.cpu.SetAction("CmnActFDash", 8, 1);
        match.cpu.Set(kOffBarrier, 10000);
        if (IsAttackButton(match.Frame())) ++attacks;
    }
    printf("In-range grounded openings attacked: %d/%d\n", attacks, g_charTacticsCount);
    return attacks == 36 && g_charTacticsCount == 36 && g_fighterPlans.size() == 36;
}

// Gives the test CPU a live Nirvana child next to the (default-positioned)
// opponent so puppet-segment routes are selectable in playback/punish tests.
Fighter& TestNirvanaBuf() {
    static Fighter buf;
    buf = Fighter{};
    buf.Set(kOffPosX, 100000);
    buf.SetAction("NirvanaControl", 5, 1);
    return buf;
}

void AttachTestNirvana(Match& match) {
    Fighter& buf = TestNirvanaBuf();
    const uintptr_t childPtr = reinterpret_cast<uintptr_t>(buf.data);
    memcpy(match.cpu.data + kOffMainChildEntity, &childPtr, sizeof(childPtr));
}

bool TestRosterPunishes(const std::string& code, const FighterPlan& plan, bool facingRight) {
    Match match(code.c_str());
    AttachTestNirvana(match);
    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "az");
    match.cpu.Set(kOffFacingLeft, !facingRight);
    match.cpu.SetAction("CmnActCrouchGuard", 1, 1);
    match.cpu.Set(kOffBlockstun, 12);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffPosX, facingRight ? 100000 : -100000);
    match.opponent.SetAction("NmlAtk6B", 13, 1); // Azrael 6B: -24 on block
    match.opponent.Set(kOffHitboxCount, 1);
    match.Frame();
    match.opponent.Set(kOffHitboxCount, 0);
    const auto* opener = plan.Starter(100000, 24, false, 0, false);
    if (!opener) return false;
    // The punishment usually lands during the blocked move's recovery. A few
    // starters only have a counter-hit route at Heat 0; for those, keep the
    // opponent inside 6B's startup so the counter latch arms.
    const auto* expectedCombo = plan.Combo(opener->state, 0, 0, false);
    const auto* counterCombo = expectedCombo ? nullptr : plan.Combo(opener->state, 0, 0, true);
    if (!expectedCombo && counterCombo && counterCombo->counter) expectedCombo = counterCombo;
    match.opponent.Set(kOffActionTime, (counterCombo && counterCombo->counter) ? 13 : 32);
    match.cpu.Set(kOffBlockstun, 0);
    const uint16_t input = match.Frame();
    if (!ExpectInput((code + ": punish before recovery ends").c_str(), input,
                     RelDir(opener->dir, facingRight) | opener->button)) return false;

    match.cpu.SetAction(opener->state.c_str(), opener->startup, 2);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffHitstun, 24);
    match.opponent.HitBy(opener->state.c_str(), 1);
    uint16_t out = match.Frame();
    if (expectedCombo) {
        if (g_cpuState[1].activeCombo != expectedCombo) {
            const auto* got = g_cpuState[1].activeCombo;
            fprintf(stderr, "%s: expected generated combo for %s (want %s dmg=%d heat=%d counter=%d) got %s (dmg=%d heat=%d counter=%d target=%d)\n",
                    code.c_str(), opener->state.c_str(),
                    expectedCombo->starter.c_str(), expectedCombo->damage, expectedCombo->heat, (int)expectedCombo->counter,
                    got ? got->starter.c_str() : "(null)", got ? got->damage : -1, got ? got->heat : -1,
                    got ? (int)got->counter : -1, got ? got->target : -1);
            return false;
        }
        const ComboStep& first = expectedCombo->steps.front();
        if (first.motion == "N") {
            const uint16_t want = RelDir(first.dir, facingRight) | static_cast<uint16_t>(first.button);
            if (out == RelDir(first.dir, facingRight) || out == 5) {
                // Advance to the step's earliest press frame: startup+1 for a
                // regular cancel, later for a late gatling (CancelEntryStart).
                match.cpu.Set(kOffActionTime, (std::max)(opener->startup + 1, first.minFrame));
                out = match.Frame();
            }
            return ExpectInput((code + ": follow punish with generated combo normal").c_str(), out, want);
        }
        for (int f = 0; f < 10; ++f) {
            if (first.motion == "J" || first.motion == "HJ") {
                if (out == RelDir(first.dir, facingRight)) return true;
            } else if ((out & first.button) == first.button) {
                return true;
            }
            match.cpu.Set(kOffActionTime, opener->startup + f + 1);
            out = match.Frame();
        }
        fprintf(stderr, "%s: %s first combo motion %s did not complete (%s)\n",
                code.c_str(), opener->state.c_str(), first.motion.c_str(), g_liveTel.lastMode);
        return false;
    }
    if ((out & ~kDirMask) != 0) return true;
    for (int i = 0; i < 4; ++i) {
        match.cpu.Set(kOffActionTime, opener->startup + i + 1);
        if ((match.Frame() & ~kDirMask) != 0) return true;
    }
    fprintf(stderr, "%s: %s punish had no conversion (%s)\n", code.c_str(), opener->state.c_str(), g_liveTel.lastMode);
    return false;
}

bool TestGeneratedComboPlayback(const std::string& code, const FighterPlan& plan, bool facingRight,
                                const GeneratedCombo* combo) {
    if (!combo || combo->steps.empty()) return false;
    const auto* opener = plan.Move(combo->starter.c_str());
    if (!opener) return false;

    Match match(code.c_str());
    match.cpu.Set(kOffFacingLeft, !facingRight);
    match.cpu.Set(kOffHeatMeter, combo->heat * 100);
    for (const auto& s : combo->steps) {
        if (s.motion == "OD") match.cpu.Set(kOffOverdriveMeter, 100000);
    }
    // Puppet route playback needs a live Nirvana child next to the opponent.
    Fighter& nirvanaBuf = TestNirvanaBuf();
    AttachTestNirvana(match);
    match.cpu.SetAction(opener->state.c_str(), 0, 1);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffHitstun, 0);
    if (combo->target == 2) match.opponent.Set(kOffPosY, 85000);
    match.opponent.SetAction(
        combo->target == 2 ? "CmnActJumpDown" : (combo->target == 1 ? "CmnActCrouch" : "CmnActStand"),
        7, 1);
    if (combo->counter) {
        // CH routes are only selectable when the starter lands on an opponent
        // inside an attack's startup/active: arm the latch with Azrael 6B.
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "az");
    }
    if (combo->corner) {
        // Corner routes are only selectable with the opponent near the wall.
        const int32_t oppWallX = facingRight ? (kCornerBoundX - 150000) : -(kCornerBoundX - 150000);
        match.opponent.Set(kOffPosX, oppWallX);
        match.cpu.Set(kOffPosX, oppWallX + (facingRight ? -100000 : 100000));
        // Keep the fake puppet next to the opponent (wall distance would
        // otherwise fail the puppet-ready gate for corner+minerva routes).
        nirvanaBuf.Set(kOffPosX, oppWallX + (facingRight ? -100000 : 100000));
    }

    // Must not start combo before starter hits.
    for (int tick = 0; tick < opener->startup; ++tick) {
        if (combo->counter) match.opponent.SetAction("NmlAtk6B", 6, 1);
        match.cpu.Set(kOffActionTime, tick);
        match.Frame();
        if (g_cpuState[1].activeCombo) {
            fprintf(stderr, "%s: activated combo before hit confirm\n", code.c_str());
            return false;
        }
    }

    int stateChange = 1;
    int hitCount = 1;
    int curActionTime = opener->startup;
    int selfY = 0;
    bool inAirJump = false;
    int jumpCount = 0;

    match.cpu.Set(kOffActionTime, curActionTime);
    match.cpu.Set(kOffHitstop, 8);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffHitstun, 30);
    match.opponent.HitBy(opener->state.c_str(), hitCount);

    // On hit confirm during high hitstop: select combo, sync with neutral 5.
    if (!ExpectInput("hitstop sync on starter", match.Frame(), 5)) return false;
    if (!g_cpuState[1].activeCombo) {
        const bool puppetReadyDbg = SelfPuppetReady(match.cpu.data, ReadI32(match.opponent.data, kOffPosX));
        const auto* manual = plan.SelectCombo(combo->starter, combo->target, combo->heat * 100,
                                              ReadI32(match.opponent.data, kOffCurrentHP),
                                              false, false, 0, false, puppetReadyDbg,
                                              ReadI32(match.cpu.data, kOffOverdriveMeter) >= 80000,
                                              combo->counter, combo->corner);
        fprintf(stderr, "%s: failed to select combo for %s (target=%d heat=%d minerva=%d corner=%d puppetReady=%d manual=%s)\n",
                code.c_str(), combo->starter.c_str(), combo->target, combo->heat,
                (int)combo->minerva, (int)combo->corner, (int)puppetReadyDbg,
                manual ? manual->starter.c_str() : "(null)");
        return false;
    }
    // SelectCombo may legitimately prefer a near-equal variant (Puppet/OD/
    // HKD preference): walk whichever route the loader actually selected.
    combo = g_cpuState[1].activeCombo;
    // The full OD gauge was only needed for selection eligibility; drain it
    // now so the generic OD-cancel/EA conversions don't pre-empt playback
    // of the selected route's steps (covered by their own tests).
    match.cpu.Set(kOffOverdriveMeter, 0);

    for (size_t idx = 0; idx < combo->steps.size(); ++idx) {
        const ComboStep& step = combo->steps[idx];
        match.cpu.Set(kOffHitstop, 0);
        if (curActionTime < step.minFrame) {
            curActionTime = step.minFrame;
            match.cpu.Set(kOffActionTime, curActionTime);
        }

        // Landing follow-up (grounded move directly after an air move):
        // one sync frame with the air move still active (so the loader
        // advances past it), then model the touchdown the verifier
        // charged — neutral idle on the ground — instead of the stale
        // jump height.
        {
            const FighterMove* stepMove = plan.Move(step.state.c_str());
            const FighterMove* prevMove = idx > 0 ? plan.Move(combo->steps[idx - 1].state.c_str()) : nullptr;
            if (stepMove && !stepMove->isAir && prevMove && prevMove->isAir) {
                if (!ExpectInput("landing sync", match.Frame(), 5)) return false;
                ++stateChange;
                selfY = 0;
                inAirJump = false;
                match.cpu.Set(kOffPosY, 0);
                match.cpu.SetAction("CmnActStand", 1, stateChange);
            }
        }

        if (step.motion == "N") {
            const uint16_t want = RelDir(step.dir, facingRight) | static_cast<uint16_t>(step.button);
            uint16_t actual = match.Frame();
            if (actual == RelDir(step.dir, facingRight)) {
                match.cpu.Set(kOffActionTime, ++curActionTime);
                actual = match.Frame();
            }
            if (!ExpectInput(step.state.c_str(), actual, want)) return false;

            ++stateChange;
            inAirJump = false;
            curActionTime = 8;
            if (FighterPlan::IsPuppetStepState(step.state)) {
                nirvanaBuf.SetAction(step.state.c_str(), 1, stateChange);
                // The verifier guarantees the main character is actionable by
                // the puppet's connect time; model the return to neutral only
                // when a main-character follow-up actually follows.
                if (idx + 1 < combo->steps.size()) {
                    match.cpu.SetAction("CmnActStand", 1, stateChange);
                }
            } else {
                match.cpu.SetAction(step.state.c_str(), curActionTime, stateChange);
            }
            match.cpu.Set(kOffPosY, selfY);
            match.opponent.HitBy(step.state.c_str(), ++hitCount);
        } else if (step.motion == "J" || step.motion == "HJ") {
            const uint16_t wantFirst = (step.motion == "HJ") ? 2 : 5;
            const uint16_t wantJump = RelDir(step.dir, facingRight);
            if (!ExpectInput("jump motion lead-in", match.Frame(), wantFirst)) return false;
            match.cpu.Set(kOffActionTime, ++curActionTime);
            if (!ExpectInput("jump motion direction", match.Frame(), wantJump)) return false;

            if (jumpCount == 0) {
                ++stateChange;
                match.cpu.SetAction("CmnActJumpPre", 1, stateChange);
                match.cpu.Set(kOffPosY, 0);
                if (!ExpectInput("jump pre-frames sync", match.Frame(), 5)) return false;
            }
            ++jumpCount;
            ++stateChange;
            selfY = (jumpCount == 1) ? 35000 : 85000;
            inAirJump = true;
            curActionTime = 1;
            match.cpu.Set(kOffPosY, selfY);
            match.cpu.SetAction(jumpCount == 1 ? "CmnActJump" : "CmnActAirJump", curActionTime, stateChange);
        } else if (step.motion == "RC") {
            // Rapid Cancel: the loader holds A+B+C until the game leaves the
            // cancelled move; the harness models success as neutral stand.
            if (!ExpectInput("rapid cancel press", match.Frame(),
                             static_cast<uint16_t>(5 | kBtnA | kBtnB | kBtnC))) return false;
            ++stateChange;
            inAirJump = false;
            curActionTime = 1;
            match.cpu.Set(kOffPosY, selfY);
            match.cpu.SetAction("CmnActStand", curActionTime, stateChange);
        } else if (step.motion == "LK") {
            // Link: the loader holds neutral while the previous move
            // recovers; the harness models the recovery ending in stand.
            if (!ExpectInput("link recovery wait", match.Frame(), 5)) return false;
            ++stateChange;
            inAirJump = false;
            curActionTime = 1;
            match.cpu.Set(kOffPosY, selfY);
            match.cpu.SetAction("CmnActStand", curActionTime, stateChange);
        } else if (step.motion == "OD") {
            // Overdrive activation: loader holds A+B+C+D until the game
            // leaves the current move; harness models success as BurstDD.
            if (!ExpectInput("overdrive activation press", match.Frame(),
                             static_cast<uint16_t>(5 | kBtnBurstOD))) return false;
            ++stateChange;
            inAirJump = false;
            curActionTime = 1;
            match.cpu.Set(kOffPosY, selfY);
            match.cpu.SetAction("BurstDD", curActionTime, stateChange);
        } else {
            std::vector<uint16_t> expected;
            if (step.motion == "22" && (g_cpuState[1].lastInput & kDirMask) == 2) {
                expected.push_back(5);
            }
            for (char ch : step.motion) {
                const uint16_t d = RelDir(static_cast<uint16_t>(ch - '0'), facingRight);
                // Loader inserts a neutral release only for 66 double-taps;
                // strict motions (22C) stay consecutive.
                if (step.motion == "66" && !expected.empty() && expected.back() == d) expected.push_back(5);
                expected.push_back(d);
            }
            expected.back() |= static_cast<uint16_t>(step.button);
            for (uint16_t want : expected) {
                const uint16_t actual = match.Frame();
                if (!ExpectInput(step.state.c_str(), actual, want)) return false;
                match.cpu.Set(kOffActionTime, ++curActionTime);
            }
            ++stateChange;
            inAirJump = false;
            curActionTime = 10;
            if (FighterPlan::IsPuppetStepState(step.state)) {
                nirvanaBuf.SetAction(step.state.c_str(), 1, stateChange);
                if (idx + 1 < combo->steps.size()) {
                    match.cpu.SetAction("CmnActStand", 1, stateChange);
                }
            } else if (step.motion == "66") {
                // Ground micro-dash: model the dash at the loader's
                // attack-cancelable frame (8F), still grounded.
                match.cpu.SetAction("CmnActFDash", 8, stateChange);
            } else {
                match.cpu.SetAction(step.state.c_str(), curActionTime, stateChange);
            }
            match.cpu.Set(kOffPosY, selfY);
            match.opponent.HitBy(step.state.c_str(), ++hitCount);
        }
        (void)inAirJump;
    }

    // Final step reached -> clean COMBO FINISH neutral until combo ends.
    if (!ExpectInput("combo finish neutral", match.Frame(), 5)) return false;
    if (g_cpuState[1].comboStepIdx != combo->steps.size()) {
        fprintf(stderr, "%s: combo did not reach final step (%zu/%zu)\n",
                code.c_str(), g_cpuState[1].comboStepIdx, combo->steps.size());
        return false;
    }

    // Opponent ukemi immediately clears activeCombo.
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.SetAction("CmnActUkemi", 1, 4);
    match.Frame();
    return g_cpuState[1].activeCombo == nullptr;
}

bool TestRosterConversions() {
    int punishes = 0, grounded = 0, antiAirs = 0, supers = 0, jumpCancels = 0;
    for (const auto& entry : g_fighterPlans) {
        if (entry.second.combos.empty()) return false;
        for (bool facingRight : {false, true}) {
            if (!TestRosterPunishes(entry.first, entry.second, facingRight)) return false;
            ++punishes;

            const GeneratedCombo* basic = nullptr;
            const GeneratedCombo* air = nullptr;
            const GeneratedCombo* superRoute = nullptr;
            const GeneratedCombo* jcRoute = nullptr;
            const GeneratedCombo* rcRoute = nullptr;
            const GeneratedCombo* dashRoute = nullptr;
            const GeneratedCombo* landRoute = nullptr;
            const GeneratedCombo* cornerRoute = nullptr;
            for (const auto& c : entry.second.combos) {
                if (!basic && c.target == 0 && c.heat == 0) basic = entry.second.Combo(c.starter, 0, 0);
                if (!air && c.target == 2 && c.heat == 0) air = entry.second.Combo(c.starter, 2, 0);
                if (!superRoute && c.heat == 50) superRoute = entry.second.Combo(c.starter, c.target, 5000);
                if (!jcRoute) {
                    for (const auto& s : c.steps) {
                        if (s.motion == "J" || s.motion == "HJ") {
                            jcRoute = entry.second.Combo(c.starter, c.target, c.heat * 100);
                            break;
                        }
                    }
                }
                if (!rcRoute) {
                    for (const auto& s : c.steps) {
                        if (s.motion == "RC") {
                            rcRoute = entry.second.Combo(c.starter, c.target, c.heat * 100);
                            break;
                        }
                    }
                }
                if (!dashRoute) {
                    for (const auto& s : c.steps) {
                        if (s.motion == "66") {
                            dashRoute = entry.second.Combo(c.starter, c.target, c.heat * 100);
                            break;
                        }
                    }
                }
                if (!landRoute) {
                    for (size_t si = 1; si < c.steps.size(); ++si) {
                        const FighterMove* sm = entry.second.Move(c.steps[si].state.c_str());
                        const FighterMove* pm = entry.second.Move(c.steps[si - 1].state.c_str());
                        if (sm && pm && !sm->isAir && pm->isAir) {
                            landRoute = entry.second.Combo(c.starter, c.target, c.heat * 100);
                            break;
                        }
                    }
                }
                if (!cornerRoute && c.corner) {
                    cornerRoute = &c; // the actual corner route (Combo() skips corner routes by default)
                }
            }
            if (!TestGeneratedComboPlayback(entry.first, entry.second, facingRight, basic)) return false;
            ++grounded;
            if (air) {
                if (!TestGeneratedComboPlayback(entry.first, entry.second, facingRight, air)) return false;
                ++antiAirs;
            }
            if (superRoute) {
                if (!TestGeneratedComboPlayback(entry.first, entry.second, facingRight, superRoute)) return false;
                ++supers;
            }
            if (jcRoute) {
                if (!TestGeneratedComboPlayback(entry.first, entry.second, facingRight, jcRoute)) return false;
                ++jumpCancels;
            }
            if (rcRoute) {
                if (!TestGeneratedComboPlayback(entry.first, entry.second, facingRight, rcRoute)) return false;
            }
            if (dashRoute) {
                if (!TestGeneratedComboPlayback(entry.first, entry.second, facingRight, dashRoute)) return false;
            }
            if (landRoute) {
                if (!TestGeneratedComboPlayback(entry.first, entry.second, facingRight, landRoute)) return false;
            }
            if (cornerRoute) {
                if (!TestGeneratedComboPlayback(entry.first, entry.second, facingRight, cornerRoute)) return false;
            }
        }
    }
    printf("Punish-to-confirm: %d; grounded combos: %d; anti-air: %d; 50H supers: %d; jump-cancel: %d\n",
           punishes, grounded, antiAirs, supers, jumpCancels);
    return punishes == 72 && grounded == 72 && antiAirs > 0 && supers > 0 && jumpCancels > 0;
}

bool TestComboGuards() {
    const auto* plan = FindFighterPlan("rg");
    if (!plan) return false;
    const auto* lowHeat = plan->Combo("NmlAtk5B", 0, 4999);
    const auto* cashout = plan->Combo("NmlAtk5B", 0, 5000);
    const auto* whiffCrouch = plan->Combo("NmlAtk5B", 1, 0);
    const auto* validCrouch = plan->Combo("NmlAtk2B", 1, 0);
    // Ladder: below 50 Heat only the free tier (plus any 25H cashout) is
    // affordable; at 5000 the best 50H route (Distortion Drive or Rapid
    // Cancel line, both cost 50) takes over.
    const auto* freeRoute = plan->Combo("NmlAtk5B", 0, 0);
    if (!freeRoute || freeRoute->heat != 0 ||
        !lowHeat || lowHeat->heat >= 50 ||
        !cashout || cashout->heat != 50 || cashout->damage <= freeRoute->damage ||
        whiffCrouch != nullptr || !validCrouch || validCrouch->target != 1) return false;

    Match match("rg");
    match.opponent.Set(kOffHitCount, 0);
    match.cpu.SetAction("NmlAtk5B", 8, 1);
    match.opponent.SetAction("CmnActCrouchGuard", 1, 2);
    match.opponent.Set(kOffBlockstun, 12);
    match.opponent.Set(kOffHitstun, 0);
    match.Frame();
    if (g_cpuState[1].activeCombo) {
        fputs("activated combo on blocked 5B\n", stderr);
        return false;
    }

    match.cpu.SetAction("NmlAtk5B", 8, 2);
    match.opponent.SetAction("CmnActDamageLv3", 1, 3);
    match.opponent.Set(kOffBlockstun, 0);
    match.opponent.Set(kOffHitstun, 16);
    match.opponent.HitBy("NmlAtk5B", 1);
    match.Frame();
    if (!g_cpuState[1].activeCombo) {
        fprintf(stderr, "failed to activate combo on confirmed 5B (%s)\n", g_liveTel.lastMode);
        return false;
    }
    match.opponent.SetAction("CmnActAirUkemi", 1, 4);
    match.Frame();
    if (g_cpuState[1].activeCombo) {
        fputs("failed to clear combo on AirUkemi\n", stderr);
        return false;
    }

    Match late("rg");
    strcpy_s(reinterpret_cast<char*>(late.opponent.data + kOffCharAbbr), 4, "az");
    late.cpu.SetAction("CmnActStand", 12, 1);
    late.opponent.Set(kOffHitstun, 0);
    late.opponent.Set(kOffHitboxCount, 1);
    late.opponent.SetAction("NmlAtk6B", 17, 1);
    late.Frame();
    late.opponent.Set(kOffHitboxCount, 0);
    late.opponent.Set(kOffActionTime, 54); // 2F left: too late to punish
    return (late.Frame() & ~kDirMask) == 0 && ExpectInput("vanilla role", late.Frame(6, kRoleVanilla), 6);
}

bool TestDefendingBlockstring(bool right) {
    Match match("su");
    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "az");
    match.cpu.SetAction("CmnActCrouchGuard", 1, 1);
    match.cpu.Set(kOffFacingLeft, !right);
    match.cpu.Set(kOffBarrier, 10000);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffPosX, right ? 125000 : -125000);
    const uint16_t back = right ? 1 : 3;
    uint16_t third = 0;
    for (int contact = 1; contact <= 3; ++contact) {
        match.opponent.SetAction("NmlAtk2B", 9, contact);
        match.opponent.Set(kOffHitboxCount, 1);
        match.cpu.Set(kOffBlockstun, 12);
        third = match.Frame(back);
        match.cpu.Set(kOffBlockstun, 3);
        match.Frame(back);
    }
    bool ok = ExpectInput("Barrier against repeated close blocks", third, back | kBtnBarrier);
    match.opponent.SetAction("NmlAtk6B", 17, 4);
    match.opponent.Set(kOffHitboxCount, 1);
    match.cpu.Set(kOffBlockstun, 9);
    match.Frame(back);
    match.opponent.Set(kOffHitboxCount, 0);
    match.opponent.Set(kOffActionTime, 37);
    match.opponent.Set(kOffPosX, right ? 620000 : -620000);
    match.cpu.Set(kOffBlockstun, 0);
    ok &= ExpectInput("step in after blockstring ends out of range", match.Frame(back), right ? 6 : 4);
    match.opponent.Set(kOffHitboxCount, 1);
    match.opponent.Set(kOffPosX, right ? 125000 : -125000);
    match.opponent.SetAction("NmlAtk2B", 9, 5);
    match.cpu.Set(kOffBlockstun, 10);
    ok &= ExpectInput("guard when pressure resumes", match.Frame(back) & kDirMask, back);

    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "su");
    match.opponent.SetAction("NmlAtk6C", 3, 6);
    match.opponent.Set(kOffHitboxCount, 0);
    match.cpu.Set(kOffBlockstun, 1);
    ok &= ExpectInput("block overhead while in blockstun", match.Frame(back), (right ? 4 : 6) | kBtnBarrier);
    match.cpu.Set(kOffBlockstun, 0);
    match.opponent.Set(kOffActionTime, 7);
    uint16_t btn = match.Frame(back);
    if (!IsAttackButton(btn)) {
        match.opponent.Set(kOffActionTime, 8);
        btn = match.Frame(back);
    }
    if (!IsAttackButton(btn)) {
        fputs("missed slow overhead interrupt on leaving guard\n", stderr);
        return false;
    }
    return ok;
}

bool TestFrameDataGuardDiscipline() {
    // Susano'o 6B has lastActive=37 in su.tsv: guard the gap between hit 1 (18-21) and hit 2 (33-37),
    // then punish once recovery starts at frame 38.
    {
        Match match("su");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "su");
        match.cpu.SetAction("CmnActStand", 8, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffHitboxCount, 1);
        match.opponent.SetAction("NmlAtk6B", 21, 1);
        match.Frame();
        match.opponent.Set(kOffHitboxCount, 0);
        for (int t = 22; t <= 37; ++t) {
            match.opponent.Set(kOffActionTime, t);
            const uint16_t in = match.Frame();
            if (in != 1 && in != 4) return ExpectInput("guard between 6B hits", in, 1);
        }
        match.opponent.Set(kOffActionTime, 38);
        if (!IsAttackButton(match.Frame())) {
            fputs("failed to punish Susano'o 6B whiff recovery\n", stderr);
            return false;
        }
    }
    // Azrael Assault (Gustav Buster) has onBlock=+1 in az.tsv: respect block advantage.
    {
        Match match("su");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "az");
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.SetAction("Assault", 17, 1);
        match.opponent.Set(kOffHitboxCount, 1);
        match.cpu.SetAction("CmnActCrouchGuard", 3, 1);
        match.cpu.Set(kOffBlockstun, 5);
        match.Frame();
        match.opponent.Set(kOffHitboxCount, 0);
        match.cpu.Set(kOffBlockstun, 0);
        for (int i = 0; i < 4; ++i) {
            if (!ExpectInput("respect +1 blocked Gustav", match.Frame(), 1)) return false;
        }
    }
    return true;
}

bool TestJabTickThrow(bool jumpAway) {
    Match match("su");
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.SetAction("CmnActCrouchGuard", 3, 1);
    for (int blocked = 1; blocked <= 2; ++blocked) {
        match.cpu.SetAction("NmlAtk5A", 8, blocked);
        match.opponent.Set(kOffBlockstun, 12);
        const uint16_t press = match.Frame();
        if (blocked == 2 && !ExpectInput("let blocked jab recover for tick throw", press, 1)) return false;
        match.opponent.Set(kOffBlockstun, 1);
        match.Frame();
    }
    match.opponent.Set(kOffBlockstun, 0);
    match.opponent.SetAction("CmnActCrouch", 1, 2);
    match.cpu.SetAction("CmnActStand", 1, 4);
    for (int frame = 1; frame <= 5; ++frame) {
        if (!ExpectInput("wait out throw protection", match.Frame(), 1)) return false;
    }
    if (jumpAway) {
        match.opponent.SetAction("CmnActJumpPre", 1, 3);
        const bool ok = (match.Frame() & kBtnThrow) != kBtnThrow && !g_cpuState[1].waitingForTickThrow;
        if (!ok) fputs("tried tick throw against jumping opponent\n", stderr);
        return ok;
    }
    return ExpectInput("tick throw blocking defender", match.Frame(), 6 | kBtnThrow);
}

bool TestSpacingAgainstBackwalk(const std::string& code, const FighterPlan& plan, bool right) {
    Match match(code.c_str());
    const int sign = right ? 1 : -1;
    match.cpu.Set(kOffFacingLeft, !right);
    match.cpu.Set(kOffBarrier, 10000);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.SetAction("CmnActBWalk", 1, 1);
    int selfX = 0, enemyX = 650000, lastForward = -30, previousDir = 5, idleFrames = 0;
    bool running = false;
    std::string directions;
    for (int frame = 0; frame < 210; ++frame) {
        enemyX = (std::min)(930000, enemyX + 4500);
        match.cpu.Set(kOffPosX, sign * selfX);
        match.opponent.Set(kOffPosX, sign * enemyX);
        match.cpu.SetAction(running ? "CmnActFDash" : (previousDir == 6 ? "CmnActFWalk" : "CmnActStand"), frame + 1, running ? 2 : 1);
        const uint16_t word = match.Frame();
        const int dir = RelDir(word & kDirMask, right);
        const int buttons = word & ~kDirMask;
        directions.push_back(static_cast<char>('0' + dir));
        if (buttons) {
            for (const auto& entry : plan.moves) {
                const auto& m = entry.second;
                if (m.isAir || m.button != buttons || !m.InRange(enemyX - selfX)) continue;
                if (m.motion == "N" && m.dir == dir) return true;
                if (m.rangeUse == RangeUse::Zoning && directions.size() >= m.motion.size() &&
                    directions.compare(directions.size() - m.motion.size(), m.motion.size(), m.motion) == 0) return true;
            }
            fprintf(stderr, "%s: no in-range attack for input %u at distance %d\n", code.c_str(), word, enemyX - selfX);
            return false;
        }
        if (dir == 6) {
            if (previousDir != 6 && frame - lastForward <= 5 && code != "tg") running = true;
            lastForward = frame;
            selfX += running ? 14500 : 6500;
            idleFrames = 0;
        } else {
            running = false;
            if (dir == 4) selfX -= 4500;
            if (++idleFrames > 12) return false;
        }
        previousDir = dir;
    }
    return false;
}

bool TestRosterSpacing() {
    int caught = 0;
    for (const auto& entry : g_fighterPlans) {
        for (bool right : {false, true}) {
            if (TestSpacingAgainstBackwalk(entry.first, entry.second, right)) ++caught;
        }
    }
    printf("Moving backwalk targets caught in poke range: %d/72\n", caught);
    return caught == 72;
}

bool TestRapidCancelPressure(bool cancel, bool walksAway) {
    Match match("su");
    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "az");
    match.cpu.SetAction("CmnActCrouchGuard", 1, 1);
    match.cpu.Set(kOffBlockstun, 10);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffHeatMeter, 7000);
    match.opponent.SetAction("NmlAtk6B", 17, 1);
    match.opponent.Set(kOffHitboxCount, 1);
    match.Frame(1);
    match.opponent.Set(kOffHitboxCount, 0);
    match.opponent.Set(kOffActionTime, 32);
    match.cpu.Set(kOffBlockstun, 0);
    if (cancel) match.opponent.Set(kOffHeatMeter, 2000);
    const uint16_t out = match.Frame(1);
    if (!cancel) return (out & ~kDirMask) != 0;
    if (!ExpectInput("discard old recovery on RC", out, 1)) return false;
    if (walksAway) {
        match.cpu.SetAction("CmnActStand", 1, 2);
        match.opponent.SetAction("CmnActBWalk", 1, 2);
        match.opponent.Set(kOffPosX, 620000);
        return ExpectInput("reposition after RC into retreat", match.Frame(), 6);
    }
    match.opponent.SetAction("NmlAtk2B", 9, 2);
    match.opponent.Set(kOffHitboxCount, 1);
    match.cpu.Set(kOffBlockstun, 10);
    return ExpectInput("defend new string after RC", match.Frame(1), 1);
}

bool TestFlowFinish() {
    Match match("rg");
    match.cpu.Set(kOffOverdriveMeter, 100000);
    match.cpu.SetAction("NmlAtk5B", 8, 1);
    match.opponent.HitBy("NmlAtk5B", 1);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    bool ok = ExpectInput("confirmed OD cancel at zero Heat", match.Frame(), 5 | kBtnBurstOD);
    match.cpu.SetAction("CmnActOverDriveLoop", 1, 2);
    match.cpu.Set(kOffOverdriveMeter, 0);
    match.cpu.Set(kOffOverdriveTimeleft, 120);
    ok &= ExpectInput("hold ABCD through OD for Exceed Accel", match.Frame(), 5 | kBtnBurstOD);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffBlockstun, 12);
    if ((match.Frame() & kBtnBurstOD) == kBtnBurstOD) {
        fputs("continued EA after losing hit confirm\n", stderr);
        return false;
    }
    return ok;
}

bool TestFlowCatalyst(int points, int timer, int locked, bool wantOD) {
    Match match("rg");
    match.cpu.SetAction("CmnActStand", 7, 1);
    match.cpu.Set(kOffOverdriveMeter, 100000);
    match.cpu.Set(kOffActiveFlowPoints, points);
    match.cpu.Set(kOffActiveFlowTimer, timer);
    match.cpu.Set(kOffActiveFlowLocked, locked);
    match.opponent.SetAction("CmnActStand", 20, 1);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffPosX, 800000);
    const auto input = match.Frame();
    if (ReadI32(match.cpu.data, kOffActiveFlowPoints) != points ||
        ReadI32(match.cpu.data, kOffActiveFlowTimer) != timer ||
        ReadI32(match.cpu.data, kOffActiveFlowLocked) != locked) return false;
    if (wantOD) return ExpectInput("activate Flow with OD catalyst", input, 5 | kBtnBurstOD);
    if ((input & kBtnBurstOD) == kBtnBurstOD) { fputs("spent OD without Flow opportunity\n", stderr); return false; }
    return true;
}

bool TestStationaryFlowPressure(bool right) {
    Match match("su");
    match.cpu.Set(kOffFacingLeft, !right);
    match.cpu.SetAction("CmnActStand", 12, 1);
    match.opponent.SetAction("CmnActStand", 12, 1);
    match.opponent.Set(kOffPosX, right ? 200000 : -200000);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    int attacks = 0;
    for (int i = 0; i < 24; ++i) {
        if (IsAttackButton(match.Frame())) ++attacks;
    }
    if (attacks >= 8) return true;
    fprintf(stderr, "only %d attacks in 24 neutral decisions\n", attacks);
    return false;
}

bool TestAttackFirstOverDefense() {
    // 1. Frame-1 startup counter-hit interrupt vs slow normal.
    {
        Match match("rg");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "su");
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 170000);
        match.opponent.SetAction("NmlAtk6C", 1, 1);
        if (!IsAttackButton(match.Frame())) {
            fprintf(stderr, "failed frame-1 slow normal interrupt (%s)\n", g_liveTel.lastMode);
            return false;
        }
    }
    // 2. While running forward, interrupt slow grounded special instead of Barrier-Braking.
    {
        Match match("rg");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActFDash", 6, 1);
        match.cpu.Set(kOffBarrier, 10000);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 170000);
        match.opponent.SetAction("MidAssault", 2, 1);
        if (!IsAttackButton(match.Frame())) {
            fprintf(stderr, "failed running slow special interrupt (%s)\n", g_liveTel.lastMode);
            return false;
        }
    }
    // 3. Anti-air early jump-in attack startup instead of stand guard.
    {
        Match match("rg");
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 150000);
        match.opponent.Set(kOffPosY, 120000);
        match.opponent.SetAction("NmlAtkAIR5C", 2, 1);
        if (!IsAttackButton(match.Frame())) {
            fprintf(stderr, "guarded jump-in startup instead of anti-airing (%s)\n", g_liveTel.lastMode);
            return false;
        }
    }
    // 4. Brake and guard only when attack hitbox is already active.
    {
        Match match("su");
        match.cpu.Set(kOffBarrier, 10000);
        match.cpu.SetAction("CmnActFDash", 8, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffHitboxCount, 1);
        match.opponent.SetAction("NmlAtk5C", 17, 1);
        if (!ExpectInput("brake and guard active attack", match.Frame(), 1 | kBtnBarrier)) return false;
    }
    return true;
}

bool TestActiveFlowPriority() {
    // 1. Never Blue Burst while building or holding Active Flow; Burst only after Flow is locked.
    auto checkBurst = [&](int points, int timer, int locked, bool wantBurst) {
        Match match("rg");
        match.cpu.Set(kOffCurrentHP, 2200);
        match.cpu.Set(kOffMaxHP, 11000);
        match.cpu.Set(kOffOverdriveMeter, 100000);
        match.cpu.Set(kOffHitstun, 20);
        match.cpu.Set(kOffHitCount, 6);
        match.cpu.Set(kOffComboDamage, 3000);
        match.cpu.Set(kOffActiveFlowPoints, points);
        match.cpu.Set(kOffActiveFlowTimer, timer);
        match.cpu.Set(kOffActiveFlowLocked, locked);
        match.cpu.SetAction("CmnActDamageLv3", 4, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffTypeOfAttack, 2);
        match.opponent.Set(kOffPosX, 150000);
        match.opponent.SetAction("Assault", 8, 1);
        const bool bursted = (match.Frame() & kBtnBurstOD) == kBtnBurstOD;
        if (bursted != wantBurst) {
            fprintf(stderr, "burst mismatch (pts=%d timer=%d locked=%d): %s\n", points, timer, locked, g_liveTel.lastMode);
            return false;
        }
        return true;
    };
    if (!checkBurst(4000, 0, 0, false)) return false;
    if (!checkBurst(10000, 300, 1, false)) return false;
    if (!checkBurst(0, 0, 1, true)) return false;

    // 2. Below 35% HP: OD Activation catalyst gets x2 multiplier (200p -> triggers at 9800p).
    {
        Match match("rg");
        match.cpu.Set(kOffCurrentHP, 3300);
        match.cpu.Set(kOffMaxHP, 11000);
        match.cpu.Set(kOffOverdriveMeter, 100000);
        match.cpu.Set(kOffActiveFlowPoints, 9800);
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 250000);
        match.opponent.SetAction("CmnActStand", 10, 1);
        if (!ExpectInput("<35% HP OD catalyst at 9800p", match.Frame(), 5 | kBtnBurstOD)) return false;
    }

    // 3. Crush Trigger (+3000p Flow) vs guarding opponent even at 8500p.
    {
        Match match("rg");
        match.cpu.Set(kOffHeatMeter, 2500);
        match.cpu.Set(kOffActiveFlowPoints, 8500);
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 150000);
        match.opponent.SetAction("CmnActCrouchGuard", 5, 1);
        g_cpuState[1].enemyGuardMeter = 1;
        if (!ExpectInput("Crush Trigger for 3000p Flow", match.Frame(), 5 | kBtnA | kBtnB)) return false;
    }

    // 4. Close grounded idle opponent while building Flow -> Throw catalyst (1420p).
    {
        Match match("rg");
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 130000);
        match.opponent.SetAction("CmnActStand", 10, 1);
        if (!ExpectInput("Throw catalyst while building Flow", match.Frame(), 6 | kBtnThrow)) return false;
    }

    // 5. Crouching opponent outside throw range while building Flow -> Overhead mixup (1850p).
    {
        Match match("rg");
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 200000);
        match.opponent.SetAction("CmnActCrouch", 10, 1);
        if (!ExpectInput("Overhead mixup for 1850p Flow", match.Frame(), 6 | kBtnB)) return false;
    }

    // 6. Throw Reject (1700p catalyst).
    {
        Match match("rg");
        match.cpu.SetAction("CmnActLockWait", 1, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.SetAction("ThrowExe", 1, 1);
        if (!ExpectInput("Throw reject for 1700p Flow", match.Frame(), 5 | kBtnThrow)) return false;
    }
    return true;
}

bool TestCanonicalComboDirections() {
    int routes = 0, hkdFinishers = 0;
    for (const auto& entry : g_fighterPlans) {
        for (const auto& c : entry.second.combos) {
            ++routes;
            const auto* fin = entry.second.Move(c.finisher.c_str());
            if (fin && fin->isHKD) {
                ++hkdFinishers;
            }
            for (const auto& s : c.steps) {
                if ((s.motion == "J" || s.motion == "HJ") && s.dir != 9) {
                    fprintf(stderr, "%s: %s jump step %s has corrupted dir=%d\n",
                            entry.first.c_str(), c.starter.c_str(), s.state.c_str(), s.dir);
                    return false;
                }
                if (s.motion == "N" && StartsWithA(s.state.c_str(), "NmlAtk")) {
                    const char* tail = s.state.c_str() + 6;
                    if (StartsWithA(tail, "AIR")) tail += 3;
                    if (strlen(tail) == 2 && tail[0] >= '1' && tail[0] <= '9') {
                        const int want = tail[0] - '0';
                        if (s.dir != want) {
                            fprintf(stderr, "%s: %s step %s has corrupted dir=%d (want %d)\n",
                                    entry.first.c_str(), c.starter.c_str(), s.state.c_str(), s.dir, want);
                            return false;
                        }
                    }
                }
            }
        }
    }
    printf("Routes finishing in a hard-knockdown move: %d/%d\n", hkdFinishers, routes);
    return routes >= 1300 && hkdFinishers >= 300;
}

bool TestSmartResourceAndLethalKillMath() {
    // The HP reading is after Ragna's 660-damage 5B. Don't count that hit twice.
    {
        Match match("rg");
        const auto* freeRoute = FindFighterPlan("rg")->Combo("NmlAtk5B", 0, 0);
        if (!freeRoute || freeRoute->stepDamage.empty() || freeRoute->stepDamage.front() < 200) return false;
        match.cpu.Set(kOffHeatMeter, 5000);
        match.cpu.Set(kOffActiveFlowLocked, 1);
        match.cpu.SetAction("NmlAtk5B", 8, 1);
        match.opponent.Set(kOffCurrentHP, freeRoute->damage - 150);
        match.opponent.SetAction("CmnActDamageLv3", 1, 2);
        match.opponent.HitBy("NmlAtk5B", 1);
        match.Frame();
        if (!g_cpuState[1].activeCombo || !g_cpuState[1].activeCombo->heat) {
            fputs("counted the starter twice and missed the metered finish\n", stderr);
            return false;
        }
    }
    // 1. Conserve 50 Heat when 0H route already kills cleanly and Flow is locked.
    {
        Match match("rg");
        match.cpu.Set(kOffHeatMeter, 5000);
        match.cpu.Set(kOffActiveFlowLocked, 1);
        match.opponent.Set(kOffCurrentHP, 1200);
        match.cpu.SetAction("NmlAtk5B", 8, 1);
        match.opponent.SetAction("CmnActDamageLv3", 1, 2);
        match.opponent.Set(kOffHitstun, 20);
        match.opponent.HitBy("NmlAtk5B", 1);
        match.Frame();
        if (!g_cpuState[1].activeCombo || g_cpuState[1].activeCombo->heat != 0) {
            fputs("wasted 50 Heat on 1200 HP opponent when meterless route kills\n", stderr);
            return false;
        }
    }
    // 2. Spend 50 Heat when 0H won't kill and 50H kills (even with Flow locked).
    {
        Match match("rg");
        match.cpu.Set(kOffHeatMeter, 5000);
        match.cpu.Set(kOffActiveFlowLocked, 1);
        match.opponent.Set(kOffCurrentHP, 5100);
        match.cpu.SetAction("NmlAtk5B", 8, 1);
        match.opponent.SetAction("CmnActDamageLv3", 1, 2);
        match.opponent.Set(kOffHitstun, 20);
        match.opponent.HitBy("NmlAtk5B", 1);
        match.Frame();
        if (!g_cpuState[1].activeCombo || g_cpuState[1].activeCombo->heat != 50) {
            fputs("failed to cash out 50 Heat for lethal kill\n", stderr);
            return false;
        }
    }
    // 3. During Active Flow, cash out OD -> Exceed Accel for unburstable lethal kill when normal route falls short.
    {
        Match match("rg");
        match.cpu.Set(kOffHeatMeter, 0);
        match.cpu.Set(kOffOverdriveMeter, 100000);
        match.cpu.Set(kOffActiveFlowPoints, 10000);
        match.cpu.Set(kOffActiveFlowTimer, 300);
        match.cpu.Set(kOffActiveFlowLocked, 1);
        match.opponent.Set(kOffCurrentHP, 2200);
        match.cpu.SetAction("NmlAtk6D", 21, 1);
        match.opponent.SetAction("CmnActDamageLv3", 1, 2);
        match.opponent.Set(kOffPosY, 0);
        match.opponent.Set(kOffHitstun, 20);
        match.opponent.HitBy("NmlAtk6D", 1);
        if (!ExpectInput("lethal Active Flow OD cancel into EA", match.Frame(), 5 | kBtnBurstOD)) return false;
    }
    return true;
}

bool TestCommandThrowJumpEvadeAndGuardCrushCashout() {
    // 1. Jump over Tager's 6F 360A CommandThrow instead of crouch-blocking into an unblockable grab!
    {
        Match match("rg");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "tg");
        match.cpu.SetAction("CmnActStand", 8, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 150000);
        match.opponent.SetAction("CommandThrow", 2, 1);
        if (!ExpectInput("jump evade Tager CommandThrow", match.Frame(), 9)) return false;
    }
    // 2. Cash out Guard Crush with a strike combo starter (never throw a Guard-Crushed opponent!).
    {
        Match match("rg");
        match.cpu.SetAction("CmnActStand", 8, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 130000);
        match.opponent.SetAction("CmnActGuardCrush", 3, 1);
        const uint16_t out = match.Frame();
        if (!IsAttackButton(out) || (out & kBtnThrow) == kBtnThrow) {
            fprintf(stderr, "failed to strike Guard-Crushed opponent: got %u (%s)\n", out, g_liveTel.lastMode);
            return false;
        }
    }
    // 3. Punish opponent non-attack charge/stock/taunt instead of freezing in crouch guard.
    {
        Match match("rg");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "tg");
        match.cpu.SetAction("CmnActStand", 8, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 160000);
        match.opponent.SetAction("Stock", 18, 1);
        if (!IsAttackButton(match.Frame())) {
            fprintf(stderr, "froze in guard against zero-hitbox Stock instead of attacking (%s)\n", g_liveTel.lastMode);
            return false;
        }
    }
    return true;
}

bool TestMotionOverheadsIADAndLandingConversion() {
    // 1. Celica motion overhead MidAssault (214B) vs crouching opponent.
    {
        Match match("ce");
        match.cpu.SetAction("CmnActStand", 8, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 200000);
        match.opponent.SetAction("CmnActCrouchGuard", 6, 1);
        if (!ExpectInput("Celica 214B overhead frame 1", match.Frame(), 2)) return false;
        if (!ExpectInput("Celica 214B overhead frame 2", match.Frame(), 1)) return false;
        if (!ExpectInput("Celica 214B overhead frame 3", match.Frame(), 4 | kBtnB)) return false;
    }
    // 2. Mai (no grounded overhead) uses Instant Air Dash (IAD) overhead vs crouch-blocker!
    {
        Match match("ma");
        match.cpu.SetAction("CmnActStand", 8, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 220000);
        match.opponent.SetAction("CmnActCrouchGuard", 6, 1);
        if (!ExpectInput("Mai IAD jump start vs crouch guard", match.Frame(), 9)) return false;
        match.cpu.SetAction("CmnActJump", 2, 2);
        match.cpu.Set(kOffPosY, 45000);
        if (!ExpectInput("Mai IAD air dash 6", match.Frame(), 6)) return false;
        if (!ExpectInput("Mai IAD air dash 5", match.Frame(), 5)) return false;
        if (!ExpectInput("Mai IAD air dash 6", match.Frame(), 6)) return false;
        match.Frame(); // finish 4th macro step
        match.cpu.SetAction("CmnActAirFDash", 4, 3);
        match.opponent.Set(kOffPosX, 190000);
        if (!IsAttackButton(match.Frame())) {
            fprintf(stderr, "Mai failed to press air overhead out of IAD (%s)\n", g_liveTel.lastMode);
            return false;
        }
    }
    // 3. Frame-1 CmnActJumpLanding pickup after landing from a jump-in hit!
    {
        Match match("rg");
        match.cpu.SetAction("CmnActJumpLanding", 1, 2);
        match.cpu.Set(kOffPosY, 0);
        match.opponent.Set(kOffPosX, 130000);
        match.opponent.Set(kOffPosY, 0);
        match.opponent.Set(kOffHitstun, 16);
        match.opponent.Set(kOffHitCount, 1);
        match.opponent.SetAction("CmnActDamageLv3", 2, 2);
        if (!IsAttackButton(match.Frame())) {
            fprintf(stderr, "missed frame-1 CmnActJumpLanding combo pickup (%s)\n", g_liveTel.lastMode);
            return false;
        }
    }
    return true;
}

bool TestInstantBlockAndOffensiveRapidCancel() {
    // 1. Frame-exact Instant Block prime (neutral tap 4F before active frame, then snap to guard).
    {
        Match match("su");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActStand", 8, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 305000);
        match.opponent.SetAction("NmlAtk5C", 8, 1); // Ragna 5C: startup 13
        if (!ExpectInput("initial back guard vs Ragna 5C", match.Frame(), 1)) return false;
        match.opponent.Set(kOffActionTime, 9); // startup - 4 = 9 -> Instant Block neutral prime!
        if (!ExpectInput("Instant Block neutral prime at startup-4", match.Frame(), 2)) return false;
        match.opponent.Set(kOffActionTime, 10); // startup - 3 = 10 -> snap back to crouch guard!
        if (!ExpectInput("Instant Block guard snap at startup-3", match.Frame(), 1)) return false;
    }
    // 2. Offensive Rapid Cancel (A+B+C) on blocked unsafe special (-12 MidAssault) with 50 Heat!
    {
        Match match("rg");
        match.cpu.Set(kOffHeatMeter, 5000);
        match.cpu.SetAction("MidAssault", 20, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffBlockstun, 12);
        match.opponent.SetAction("CmnActStandGuard", 1, 2);
        if (!ExpectInput("Offensive Rapid Cancel on blocked -12 MidAssault",
                         match.Frame(), 5 | kBtnA | kBtnB | kBtnC)) {
            return false;
        }
    }
    return true;
}

bool TestLiveOpponentHabitAdaptation() {
    // 1. Learn opponent's wakeup DP and bait + block on the next okizeme!
    {
        Match match("rg");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActStand", 8, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 160000);
        match.opponent.SetAction("CmnActStandUp", 4, 1);
        match.Frame();
        // Opponent wakes up with invulnerable AntiAirC (623C)!
        match.opponent.SetAction("AntiAirC", 1, 2);
        match.Frame();
        if (g_cpuState[1].oppWakeupReversals < 1) {
            fputs("failed to record opponent wakeup reversal\n", stderr);
            return false;
        }
        // Next knockdown wakeup: CPU must bait & block instead of swinging into wakeup DP!
        match.opponent.SetAction("CmnActStandUp", 4, 3);
        const uint16_t okiOut = match.Frame();
        if (okiOut != 1 && okiOut != 4) {
            fprintf(stderr, "failed to bait learned wakeup DP: got %u (%s)\n", okiOut, g_liveTel.lastMode);
            return false;
        }
    }
    // 2. End-to-end throw-tech learning -> adaptive Shimmy on subsequent tick-throw!
    {
        Match match("rg");
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 140000);
        for (int tech = 0; tech < 2; ++tech) {
            match.cpu.SetAction("CmnActStand", 8, tech * 4 + 1);
            match.opponent.SetAction("CmnActCrouchGuard", 6, tech * 4 + 1);
            g_cpuState[1].throwCooldown = 0;
            g_cpuState[1].enemyPostBlockFrames = 10;
            g_cpuState[1].enemyPostWakeupFrames = 20;
            if (!ExpectInput("initial throw attempt", match.Frame(), 6 | kBtnThrow)) return false;
            match.opponent.SetAction("CmnActThrowReject", 1, tech * 4 + 2);
            match.Frame();
        }
        if (g_cpuState[1].oppThrowTechs < 2) {
            fputs("failed to learn opponent throw-tech habit\n", stderr);
            return false;
        }
        match.cpu.SetAction("CmnActStand", 2, 10);
        match.opponent.SetAction("CmnActCrouchGuard", 4, 10);
        g_cpuState[1].throwCooldown = 0;
        g_cpuState[1].enemyGuardMeter = 2;
        g_cpuState[1].waitingForTickThrow = true;
        g_cpuState[1].enemyPostBlockFrames = 7;
        g_cpuState[1].enemyPostWakeupFrames = 20;
        g_cpuState[1].frameTick = 0; // deterministic odd tick on next Frame()
        if (!ExpectInput("Adaptive shimmy vs learned throw-techer", match.Frame(), 4)) return false;
    }
    // 3. Multi-overhead defense: stand-block secondary overheads (Susano'o 6D, Azrael 6D) via FighterPlan!
    {
        Match match("rg");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "su");
        match.cpu.SetAction("CmnActCrouchGuard", 2, 1);
        match.cpu.Set(kOffBlockstun, 4);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 220000);
        match.opponent.SetAction("NmlAtk6D", 8, 1); // Susano'o 20F 6D overhead (not su's 6C in char_tactics!)
        if (!ExpectInput("stand-block Susano'o secondary 6D overhead", match.Frame(), 4)) return false;
    }
    return true;
}

bool TestPostBlockstringTurnRetakeAndTempo() {
    // 1. All 36 characters (across both close corner pressure and midscreen pushback = 72 scenarios)
    //    must retake their turn and land counter-hits when an opponent finishes a blockstring and keeps
    //    pressing buttons — never sitting in passive guard/neutral loops!
    struct RgStep { const char* act; int startHit; int endHit; int total; int blockAdv; int pushback; bool mustConnect; };
    int retaken = 0;
    for (int ci = 0; ci < g_charTacticsCount; ++ci) {
        const char* cpuAbbr = g_charTactics[ci].abbr;
        const FighterPlan* cpuPlan = FindFighterPlan(cpuAbbr);
        if (!cpuPlan) return false;

        for (int pushScale : {0, 1}) {
            Match m2(cpuAbbr);
            strcpy_s(reinterpret_cast<char*>(m2.opponent.data + kOffCharAbbr), 4, "rg");
            m2.cpu.Set(kOffBarrier, 10000);
            m2.opponent.Set(kOffHitstun, 0);
            m2.opponent.Set(kOffHitCount, 0);
            int stateChange = 1;
            int cpuChange = 1;
            int cpuX = 0;
            int rgX = 155000;
            int blockstun = 0;
            int guardEndFrames = 0;
            const FighterMove* cpuActiveMove = nullptr;
            int cpuMoveFrame = 0;

            auto step2 = [&](uint16_t out) {
                const uint16_t dir = out & kDirMask;
                const uint16_t btn = out & kBtnBurstOD;
                m2.cpu.Set(kOffPosX, cpuX);
                m2.opponent.Set(kOffPosX, rgX);
                if (blockstun > 0) return;
                if (cpuActiveMove) {
                    ++cpuMoveFrame;
                    const int total = cpuActiveMove->lastFrame > 0 ? cpuActiveMove->lastFrame : (cpuActiveMove->startup + 18);
                    if (cpuMoveFrame > total) {
                        cpuActiveMove = nullptr;
                        m2.cpu.SetAction("CmnActStand", 1, ++cpuChange);
                    } else {
                        m2.cpu.Set(kOffActionTime, cpuMoveFrame);
                    }
                    return;
                }
                if (btn == kBtnA || btn == kBtnB || btn == kBtnC || btn == kBtnD) {
                    for (const auto& kv : cpuPlan->moves) {
                        const auto& mv = kv.second;
                        // A neutral press can never enter a follow-up state;
                        // those rows share their input with the real normal.
                        if (!mv.isAir && !mv.isFollowup && mv.motion == "N" && mv.dir == dir && mv.button == btn) {
                            cpuActiveMove = &mv;
                            cpuMoveFrame = 1;
                            guardEndFrames = 0;
                            m2.cpu.SetAction(mv.state.c_str(), 1, ++cpuChange);
                            return;
                        }
                    }
                }
                if (guardEndFrames > 0) {
                    --guardEndFrames;
                    if (guardEndFrames > 0) {
                        m2.cpu.SetAction("CmnActCrouchGuardEnd", 4 - guardEndFrames, cpuChange);
                        return;
                    }
                }
                if (dir == 6) {
                    cpuX = (std::min)(rgX - 90000, cpuX + 6500);
                    m2.cpu.SetAction("CmnActFWalk", 2, ++cpuChange);
                } else if (dir == 4) {
                    cpuX -= 4800;
                    m2.cpu.SetAction("CmnActBWalk", 2, ++cpuChange);
                } else if (dir == 1 || dir == 2) {
                    m2.cpu.SetAction("CmnActCrouch", 2, cpuChange);
                } else {
                    m2.cpu.SetAction("CmnActStand", 2, cpuChange);
                }
            };

            const RgStep seq2[] = {
                {"NmlAtk5A", 5,  7,  10,  0, pushScale ? 35000 : 12000, true},
                {"NmlAtk5B", 8,  11, 14,  0, pushScale ? 45000 : 14000, true},
                {"NmlAtk5C", 13, 16, 36, -5, pushScale ? 55000 : 16000, true},
                {"NmlAtk5B", 8,  15, 31, -7, pushScale ? 35000 : 12000, false},
                {"NmlAtk5C", 13, 16, 36, -5, pushScale ? 40000 : 12000, false},
                {"Assault",  15, 27, 53, -4, pushScale ? 30000 : 10000, false},
                {"NmlAtk5B", 8,  15, 31, -7, pushScale ? 35000 : 12000, false},
                {"NmlAtk2D", 17, 18, 41, -6, pushScale ? 35000 : 12000, false},
                {"NmlAtk5B", 8,  15, 31, -7, pushScale ? 35000 : 12000, false},
            };

            int hits = 0;
            for (size_t si = 0; si < sizeof(seq2) / sizeof(seq2[0]); ++si) {
                const auto& s = seq2[si];
                const FighterMove* rgMv = FindFighterPlan("rg")->Move(s.act);
                const int rgReach = rgMv ? rgMv->reach : 280000;
                ++stateChange;
                for (int f = 1; f <= s.total; ++f) {
                    m2.cpu.Set(kOffPosX, cpuX);
                    m2.opponent.Set(kOffPosX, rgX);
                    m2.opponent.SetAction(s.act, f, stateChange);
                    const bool active = (f >= s.startHit && f <= s.endHit);
                    m2.opponent.Set(kOffHitboxCount, active ? 1 : 0);

                    if (si >= 3 && cpuActiveMove && cpuMoveFrame == cpuActiveMove->startup &&
                        (rgX - cpuX) <= cpuActiveMove->reach && (!active || cpuMoveFrame < f)) {
                        ++hits;
                    }
                    if (f == s.startHit && (s.mustConnect || (rgX - cpuX) <= rgReach) &&
                        (!cpuActiveMove || cpuMoveFrame < cpuActiveMove->startup)) {
                        blockstun = (std::max)(10, (s.total - s.startHit) + s.blockAdv);
                        rgX += s.pushback;
                        cpuActiveMove = nullptr;
                        m2.cpu.SetAction("CmnActCrouchGuard", 1, ++cpuChange);
                    } else if (blockstun > 0) {
                        --blockstun;
                        if (blockstun == 0) {
                            guardEndFrames = 3;
                            m2.cpu.SetAction("CmnActCrouchGuardEnd", 1, ++cpuChange);
                        }
                    }
                    m2.cpu.Set(kOffBlockstun, blockstun);
                    step2(m2.Frame());
                }
            }
            if (hits == 0) {
                fprintf(stderr, "post-blockstring passivity on %s (pushScale=%d, last=%s)\n",
                        cpuAbbr, pushScale, g_liveTel.lastMode);
                return false;
            }
            ++retaken;
        }
    }

    // 2. Never drop a confirmed mid-range BnB combo into an out-of-range Overdrive cancel!
    {
        Match match("su");
        match.cpu.Set(kOffOverdriveMeter, 100000);
        match.cpu.SetAction("NmlAtk5B", 9, 1);
        match.opponent.Set(kOffPosX, 260000); // Inside su 5B (376k) but outside su Exceed Accel (216k)
        match.opponent.Set(kOffPosY, 0);
        match.opponent.Set(kOffHitstun, 18);
        match.opponent.HitBy("NmlAtk5B", 1);
        match.opponent.SetAction("CmnActDamageLv3", 1, 2);
        const uint16_t out = match.Frame();
        if ((out & kBtnBurstOD) == kBtnBurstOD || !g_cpuState[1].activeCombo) {
            fprintf(stderr, "su dropped mid-range 5B combo into out-of-range OD cancel (%s)\n", g_liveTel.lastMode);
            return false;
        }
    }

    // 3. Running in against a non-guarding opponent strikes for full combo damage instead of raw-throwing!
    {
        Match match("su");
        match.cpu.SetAction("CmnActFDash", 6, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 130000);
        match.opponent.SetAction("CmnActStand", 8, 1);
        const uint16_t out = match.Frame();
        if (!IsAttackButton(out) || (out & kBtnThrow) == kBtnThrow) {
            fprintf(stderr, "su raw-threw on dash-in instead of striking for full combo (%s)\n", g_liveTel.lastMode);
            return false;
        }
    }

    // 4. Blow up fake projectile blockstring resets (e.g. Ragna 5C -> 236D Dead Spike 26F startup!)
    //    either with a grounded counter-hit interrupt or an IAD jump-in over the projectile!
    for (const char* cpuAbbr : {"su", "mi"}) {
        Match match(cpuAbbr);
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActCrouchGuardEnd", 1, 2);
        match.cpu.Set(kOffBlockstun, 0);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 235000);
        match.opponent.SetAction("Shot", 2, 3); // Ragna 236D Dead Spike startup frame 2 (26F startup!)
        const uint16_t out = match.Frame();
        if (!IsAttackButton(out) && (out & kDirMask) != 9) {
            fprintf(stderr, "%s respected fake Ragna 236D Dead Spike reset instead of interrupting/IADing: %u (%s)\n",
                    cpuAbbr, out, g_liveTel.lastMode);
            return false;
        }
    }

    // 5. Verify recovery detection even when sprite kOffHitboxCount > 0 with BBCF 0x600 AttackOff bitflag set!
    {
        Match match("su");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActCrouchGuard", 1, 1);
        match.cpu.Set(kOffBlockstun, 8);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 170000);
        match.opponent.SetAction("AntiAirC", 9, 1); // Ragna 623C (-28 on block, lastActive=0)
        match.opponent.Set(kOffHitboxCount, 1);
        match.opponent.Set(kOffStateBitflags, 0);
        match.Frame();
        // Recovery frames with kOffHitboxCount still 1, but 0x600 flag marks hitbox inactive in BBCF.exe!
        match.opponent.Set(kOffStateBitflags, 0x200);
        match.cpu.Set(kOffBlockstun, 0);
        match.cpu.SetAction("CmnActCrouchGuardEnd", 1, 2);
        match.opponent.Set(kOffActionTime, 18);
        const uint16_t f1 = match.Frame();
        match.opponent.Set(kOffActionTime, 19);
        const uint16_t f2 = match.Frame();
        if (!IsAttackButton(f1) && !IsAttackButton(f2)) {
            fprintf(stderr, "failed to punish blocked 623C when kOffStateBitflags 0x200 disabled hitbox (%s)\n",
                    g_liveTel.lastMode);
            return false;
        }
    }

    printf("Post-blockstring turn retakes against mashing opponent: %d/72\n", retaken);
    return retaken == 72;
}

void SetUpDuel(Match& match, int slot, const char* opponent, int distance) {
    g_cpuState[slot] = CpuTacticalState{};
    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, opponent);
    match.cpu.SetAction("CmnActStand", 8, 1);
    match.cpu.Set(kOffFacingLeft, slot);
    match.opponent.Set(kOffFacingLeft, !slot);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffPosX, slot == 0 ? distance : -distance);
    match.opponent.SetAction("CmnActStand", 8, 1);
}

uint16_t DuelFrame(Match& match, int slot) {
    const uint16_t word = EnhanceCpuInput(slot, kGameModeVersus, kRoleModded, true, match.cpu.data, match.opponent.data, 5);
    return RelDir(word & kDirMask, slot == 0) | (word & ~kDirMask);
}

bool TestCpuVsCpuSuperRead(int slot) {
    Match match("su");
    bool ok = true;
    for (int heat : {0, 2500, 4999, 5000}) {
        SetUpDuel(match, slot, "rg", 170000);
        match.opponent.SetAction("MidAssault", 2, 1); // a meterless 20F overhead
        match.opponent.Set(kOffHeatMeter, heat);
        match.opponent.Set(kOffTypeOfAttack, 3);
        if (!IsAttackButton(DuelFrame(match, slot))) {
            fprintf(stderr, "P%d missed interrupt at %d/10000 Heat (%s)\n", slot + 1, heat, g_liveTel.lastMode);
            ok = false;
        }
    }
    SetUpDuel(match, slot, "rg", 205000);
    match.opponent.Set(kOffTypeOfAttack, 3);
    match.opponent.Set(kOffHeatMeter, 5000);
    if (!IsAttackButton(DuelFrame(match, slot))) return false; // 50 Heat, no super started
    match.opponent.Set(kOffHeatMeter, 0);
    match.opponent.SetAction("UltimateAssault", 1, 2); // meter already paid at startup
    ok &= ExpectInput("paid Distortion", DuelFrame(match, slot), 1);
    match.opponent.Set(kOffActionTime, 14);
    ok &= ExpectInput("still in the paid action", DuelFrame(match, slot), 1);
    match.opponent.SetAction("MidAssault", 1, 3);
    if (!IsAttackButton(DuelFrame(match, slot))) return false; // commitment ends with its action

    SetUpDuel(match, slot, "rg", 205000);
    match.opponent.SetAction("UltimateAssault", 11, 1);
    match.opponent.Set(kOffHeatMeter, 4999);
    if (!IsAttackButton(DuelFrame(match, slot))) return false; // no payment, flash or attack box
    match.opponent.Set(kOffHeatMeter, 5000);
    ok &= ExpectInput("funded Distortion startup", DuelFrame(match, slot), 1);
    match.opponent.SetAction("AstralHeat", 1, 2);
    g_cpuState[slot].neutralPokeCooldown = 0;
    if (!IsAttackButton(DuelFrame(match, slot))) return false; // 50 Heat doesn't fund an Astral
    match.opponent.Set(kOffHeatMeter, 0);
    match.opponent.SetAction("BurstDD", 1, 3);
    ok &= ExpectInput("zero-Heat Exceed Accel", DuelFrame(match, slot), 1);

    SetUpDuel(match, slot, "rg", 205000);
    match.opponent.SetAction("UltimateAssault", 12, 4); // first sample can be after payment
    match.opponent.Set(kOffMoveSuperflashTime, 3);
    ok &= ExpectInput("live superflash at zero Heat", DuelFrame(match, slot), 1);
    match.opponent.Set(kOffMoveSuperflashTime, 0);
    match.opponent.SetAction("NmlAtk6B", 24, 5);
    match.opponent.Set(kOffHitboxCount, 1);
    ok &= ExpectInput("ordinary overhead still needs standing guard", DuelFrame(match, slot), 4);
    match.opponent.Set(kOffHitboxCount, 0);
    return ok;
}

bool TestWakeupSuperBudget(int slot) {
    Match match("rg");
    SetUpDuel(match, slot, "rg", 173000);
    match.opponent.Set(kOffHeatMeter, 5000);
    match.opponent.SetAction("CmnActBDown2Stand", 1, 2);
    DuelFrame(match, slot);
    match.opponent.SetAction("UltimateAssault", 1, 3);
    match.opponent.Set(kOffHeatMeter, 0);
    if (!ExpectInput("observed wakeup super", DuelFrame(match, slot), 1)) return false;

    match.opponent.SetAction("CmnActBDown2Stand", 1, 4);
    bool attacked = false;
    for (int frame = 1; frame <= 4; ++frame) {
        match.opponent.Set(kOffActionTime, frame);
        if (IsAttackButton(DuelFrame(match, slot))) attacked = true;
    }
    if (!attacked) { fputs("baited an unaffordable wakeup super\n", stderr); return false; }
    match.opponent.Set(kOffHeatMeter, 5000);
    return ExpectInput("bait the learned reversal once affordable", DuelFrame(match, slot), 1);
}

bool TestPriorityGamePlans(int slot) {
    auto sequence = [slot](const char* code, const char* enemyAct, int dx, int y, int selfY,
                           std::initializer_list<uint16_t> inputs) {
        Match match(code);
        SetUpDuel(match, slot, "rg", dx);
        match.opponent.SetAction(enemyAct, 1, 2);
        match.opponent.Set(kOffPosY, y);
        match.cpu.Set(kOffPosY, selfY);
        if (selfY) match.cpu.SetAction("CmnActJump", 5, 2);
        for (uint16_t expected : inputs) {
            if (!ExpectInput(code, DuelFrame(match, slot), expected)) return false;
        }
        return true;
    };
    bool ok = true;
    // A knockdown leaves time for Nirvana's activation and negative-edge Volante.
    Match carl("ca");
    SetUpDuel(carl, slot, "rg", 550000);
    carl.opponent.SetAction("CmnActBDownLoop", 1, 2);
    for (int frame = 0; frame < 16; ++frame) ok &= ExpectInput("activate Nirvana", DuelFrame(carl, slot), 5 | kBtnD);
    for (uint16_t word : {4 | kBtnD, 2 | kBtnD, 1 | kBtnD, 1}) ok &= ExpectInput("Volante", DuelFrame(carl, slot), word);

    ok &= sequence("mi", "CmnActFDownLoop", 330000, 0, 0, {4 | kBtnD});
    ok &= sequence("mi", "CmnActStand", 265000, 0, 0, {2, 3, 6 | kBtnA}); // Ghost Peak Strike
    ok &= sequence("rc", "CmnActBDownLoop", 650000, 0, 0, {2, 1, 4 | kBtnA}); // George XIII
    ok &= sequence("rc", "CmnActStand", 650000, 0, 0, {2, 3, 6 | kBtnB});
    ok &= sequence("rc", "CmnActStand", 1150000, 0, 0, {2, 3, 6 | kBtnC});
    ok &= sequence("lc", "CmnActStand", 495000, 0, 0, {5 | kBtnC}); // staff 5C
    ok &= sequence("es", "CmnActFDownLoop", 260000, 0, 0, {5 | kBtnD}); // crest
    ok &= sequence("iz", "CmnActStand", 850000, 0, 0, {2, 3, 6 | kBtnA});
    ok &= sequence("kk", "CmnActFDownLoop", 900000, 0, 0, {2, 1, 4 | kBtnC});
    ok &= sequence("ar", "CmnActBDownLoop", 600000, 0, 0, {2, 3, 6 | kBtnD});
    ok &= sequence("ma", "CmnActStand", 297000, 0, 0, {5 | kBtnC});
    ok &= sequence("ph", "CmnActStand", 490000, 0, 0, {5 | kBtnB});
    ok &= sequence("su", "CmnActStand", 360000, 0, 0, {5 | kBtnB});
    ok &= sequence("bn", "CmnActStand", 248000, 0, 0, {5 | kBtnB});
    ok &= sequence("vh", "CmnActStand", 235000, 0, 0, {5 | kBtnB});
    ok &= sequence("jn", "CmnActStand", 900000, 0, 0, {2, 3, 6 | kBtnA});
    ok &= sequence("nt", "CmnActStand", 213000, 0, 0, {5 | kBtnC});
    ok &= sequence("nt", "CmnActStandGuard", 213000, 0, 0, {3 | kBtnC}); // go low against actual high guard

    ok &= sequence("ny", "CmnActFDash", 750000, 0, 0, {5 | kBtnD});
    ok &= sequence("ny", "CmnActCrouchGuard", 900000, 0, 0, {4 | kBtnD});
    ok &= sequence("ny", "CmnActAirFDash", 520000, 270000, 0, {6 | kBtnD});
    ok &= sequence("ny", "CmnActJump", 450000, 820000, 0, {2 | kBtnD});
    ok &= sequence("ny", "CmnActBDownLoop", 850000, 0, 0, {2, 1, 4 | kBtnD});
    ok &= sequence("ny", "CmnActCrouchGuard", 310000, 0, 85000, {2, 1, 4 | kBtnD});
    ok &= sequence("ny", "CmnActJump", 530000, 360000, 240000, {5 | kBtnD});
    ok &= sequence("ny", "CmnActStand", 470000, 0, 95000, {6 | kBtnD});

    // Second roster pass: spacing pokes at the tip of each tuned normal.
    ok &= sequence("am", "CmnActStand", 280000, 0, 0, {5 | kBtnB});
    ok &= sequence("az", "CmnActStand", 330000, 0, 0, {5 | kBtnC});
    ok &= sequence("bl", "CmnActStand", 250000, 0, 0, {5 | kBtnB});
    ok &= sequence("ce", "CmnActStand", 330000, 0, 0, {5 | kBtnC});
    ok &= sequence("ha", "CmnActStand", 480000, 0, 0, {4 | kBtnC});
    ok &= sequence("hb", "CmnActStand", 250000, 0, 0, {5 | kBtnC});
    ok &= sequence("hz", "CmnActStand", 170000, 0, 0, {5 | kBtnB});
    ok &= sequence("jb", "CmnActStandGuard", 250000, 0, 0, {2 | kBtnB});
    ok &= sequence("kg", "CmnActStand", 250000, 0, 0, {6 | kBtnB});
    ok &= sequence("mk", "CmnActStand", 170000, 0, 0, {5 | kBtnB});
    ok &= sequence("mu", "CmnActStand", 370000, 0, 0, {5 | kBtnC});
    ok &= sequence("no", "CmnActStand", 290000, 0, 0, {5 | kBtnC});
    ok &= sequence("pt", "CmnActStand", 290000, 0, 0, {5 | kBtnB});
    ok &= sequence("rg", "CmnActStand", 300000, 0, 0, {5 | kBtnB});
    ok &= sequence("rl", "CmnActStand", 280000, 0, 0, {5 | kBtnB});
    ok &= sequence("tb", "CmnActStand", 250000, 0, 0, {5 | kBtnB});
    ok &= sequence("tg", "CmnActStand", 230000, 0, 0, {5 | kBtnB});
    ok &= sequence("tk", "CmnActStand", 290000, 0, 0, {3 | kBtnC});
    ok &= sequence("tm", "CmnActStand", 170000, 0, 0, {5 | kBtnB});
    ok &= sequence("rm", "CmnActStand", 165000, 0, 0, {5 | kBtnB});

    // Ranged tools whose SkillEstRange windows were verified from the scripts.
    ok &= sequence("hz", "CmnActStand", 500000, 0, 0, {2, 3, 6 | kBtnA}); // 236A chain shot
    ok &= sequence("rg", "CmnActStand", 650000, 0, 0, {2, 3, 6 | kBtnD}); // 236D Dead Spike
    ok &= sequence("mu", "CmnActStand", 600000, 0, 0, {6 | kBtnC});       // 6C sword
    ok &= sequence("no", "CmnActStand", 1100000, 0, 0, {2, 3, 6 | kBtnB}); // 236B drive shot
    ok &= sequence("rm", "CmnActStand", 900000, 0, 0, {5 | kBtnD});        // 5D sword
    ok &= sequence("rm", "CmnActAirFDash", 550000, 600000, 0, {2 | kBtnD}); // high 2D sword
    ok &= sequence("am", "CmnActBDownLoop", 500000, 0, 0, {2, 1, 4 | kBtnC}); // 214C Ginga setup
    ok &= sequence("rl", "CmnActFDownLoop", 1100000, 0, 0, {2, 2 | kBtnC}); // 22C Ignis gear (strict 22: consecutive, no neutral)
    return ok;
}

bool TestNuSwordContact(int slot, bool blocked) {
    Match nu("ny");
    SetUpDuel(nu, slot, "rg", 610000);
    bool ok = ExpectInput("Nu 5D", DuelFrame(nu, slot), 5 | kBtnD);
    nu.cpu.SetAction("NmlAtk5D", 15, 2);
    ok &= ExpectInput("release D on whiff", DuelFrame(nu, slot), 5);
    nu.opponent.SetAction(blocked ? "CmnActStandGuard" : "CmnActDamageLv3", 1, 2);
    if (blocked) nu.opponent.Set(kOffBlockstun, 16);
    else {
        nu.opponent.Set(kOffHitstun, 24);
        nu.opponent.HitBy("NY_Sword5D", 1);
    }
    ok &= ExpectInput("confirmed second sword", DuelFrame(nu, slot), 5 | kBtnD);
    nu.cpu.SetAction("NmlAtk5D_2nd", 13, 3);
    if (blocked) {
        for (int i = 0; i < 3; ++i) ok &= ExpectInput("no Sickle Storm on block", DuelFrame(nu, slot), 5);
        return ok;
    }
    nu.opponent.HitBy("NY_SwordDChain", 2);
    for (uint16_t word : {2, 3, 6 | kBtnD}) ok &= ExpectInput("5DD into Sickle Storm", DuelFrame(nu, slot), word);
    return ok;
}

bool TestNuSwordDrop(int slot) {
    Match nu("ny");
    SetUpDuel(nu, slot, "rg", 610000);
    nu.cpu.SetAction("NmlAtk5D", 19, 1);
    nu.opponent.SetAction("CmnActDamageLv3", 1, 2);
    nu.opponent.HitBy("TimelagShot_Obj", 1); // other projectile; the 5D itself missed
    nu.opponent.Set(kOffHitstun, 24);
    bool ok = ExpectInput("no sword follow-up on unrelated hit", DuelFrame(nu, slot), 5);
    nu.cpu.SetAction("NmlAtk5D_2nd", 13, 2);
    nu.opponent.HitBy("NY_SwordDChain", 2);
    ok &= ExpectInput("start confirmed ender", DuelFrame(nu, slot), 2);
    nu.opponent.Set(kOffHitstun, 0);
    nu.opponent.Set(kOffHitCount, 0);
    nu.opponent.SetAction("CmnActUkemi", 1, 3);
    for (int i = 0; i < 3; ++i) {
        if (DuelFrame(nu, slot) & kBtnD) return false;
    }
    return ok;
}

// Counter-hit support: the latch window (startup+active only, never recovery),
// and SelectCombo's refusal to play CH routes unless the latch fired.
bool TestCounterLatchWindow() {
    FighterPlan plan;
    FighterMove mv;
    mv.state = "NmlAtk6B";
    mv.motion = "N";
    mv.button = 2;
    mv.startup = 13;
    // Exported lastActive is the absolute last active frame
    // (startup + activeSpan - 1): 13 startup + 3 active -> frame 15.
    mv.lastActive = 15;
    plan.moves["NmlAtk6B"] = mv;

    bool ok = true;
    ok &= EnemyCounterableAtConfirm(&plan, "NmlAtk6B", 1);
    ok &= EnemyCounterableAtConfirm(&plan, "NmlAtk6B", 13);
    ok &= EnemyCounterableAtConfirm(&plan, "NmlAtk6B", 15);
    ok &= !EnemyCounterableAtConfirm(&plan, "NmlAtk6B", 16);   // recovery
    ok &= !EnemyCounterableAtConfirm(&plan, "CmnActStand", 5); // not an attack
    ok &= !EnemyCounterableAtConfirm(&plan, "UnknownMove", 5);
    ok &= !EnemyCounterableAtConfirm(nullptr, "NmlAtk6B", 5);
    ok &= !EnemyCounterableAtConfirm(&plan, "", 5);

    GeneratedCombo plain;
    plain.starter = "NmlAtk6B";
    plain.damage = 1000;
    plain.hits = 1;
    plain.finisher = "NmlAtk5A";
    ComboStep s{};
    s.state = "NmlAtk5A";
    s.motion = "N";
    s.dir = 5;
    s.button = 1;
    s.minFrame = 1;
    plain.steps.push_back(s);
    GeneratedCombo ch = plain;
    ch.damage = 1500;
    ch.counter = true;
    plan.combos = {plain, ch};

    const auto* withoutCounter = plan.SelectCombo("NmlAtk6B", 0, 0, 100000, false, false, 0, false,
                                                 false, true, false);
    const auto* withCounter = plan.SelectCombo("NmlAtk6B", 0, 0, 100000, false, false, 0, false,
                                               false, true, true);
    ok &= withoutCounter == &plan.combos[0];
    ok &= withCounter == &plan.combos[1];
    return ok;
}

// Training combo replay: the driver picks the first posture-matching route,
// emits its starter, and the confirm plays exactly that queued route.
bool TestComboReplay() {
    const FighterPlan* plan = FindFighterPlan("rg");
    if (!plan || plan->combos.empty()) return false;
    const GeneratedCombo* expected = nullptr;
    int expectedIdx = -1;
    for (size_t i = 0; i < plan->combos.size(); ++i) {
        if (plan->combos[i].target == 0) { expected = &plan->combos[i]; expectedIdx = static_cast<int>(i); break; }
    }
    if (!expected || expected->counter) return false;
    const FighterMove* starterMove = plan->Move(expected->starter.c_str());
    if (!starterMove || starterMove->motion != "N") return false;

    g_replayControl.enabled = true;
    g_replayControl.paused = false;
    g_replayControl.loop = true;
    g_replayControl.requestNext = 0;
    g_replayControl.requestPrev = 0;
    g_replayControl.requestRestart = 0;
    g_replayControl.active = false;

    Match match("rg");
    match.cpu.Set(kOffPosX, 0);
    match.cpu.Set(kOffHeatMeter, 10000);
    match.cpu.Set(kOffOverdriveMeter, 100000);
    match.cpu.Set(kOffHitstun, 0);
    match.cpu.Set(kOffBlockstun, 0);
    match.cpu.SetAction("CmnActStand", 1, 1);
    match.opponent.Set(kOffPosX, 50000);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffBlockstun, 0);
    match.opponent.SetAction("CmnActStand", 10, 1);
    const auto frame = [&]() {
        return EnhanceCpuInput(1, kGameModeTraining, kRoleModded, false,
                               match.cpu.data, match.opponent.data, 5);
    };
    const uint16_t want = static_cast<uint16_t>(starterMove->dir | starterMove->button);
    bool ok = ExpectInput("replay starter press", frame(), want);

    // Confirm the starter: the queued route must be the one that plays.
    match.cpu.SetAction(expected->starter.c_str(), starterMove->startup, 2);
    match.cpu.Set(kOffHitstop, 8);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffHitstun, 24);
    match.opponent.HitBy(expected->starter.c_str(), 1);
    frame();
    ok &= g_cpuState[1].activeCombo == expected;
    if (g_cpuState[1].activeCombo != expected) {
        fprintf(stderr, "rg replay: confirm played %s, want queued %s\n",
                g_cpuState[1].activeCombo ? g_cpuState[1].activeCombo->starter.c_str() : "(null)",
                expected->starter.c_str());
    }
    ok &= g_replayControl.active && g_replayControl.routeIndex == expectedIdx;

    g_replayControl.enabled = false;
    g_replayControl.requestNext = 0;
    g_replayControl.requestPrev = 0;
    g_replayControl.requestRestart = 0;
    g_replayControl.active = false;
    return ok;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    LoaderConfig config;
    SetConfigAndApply(config, false);

    bool ok = TestRosterTakesOpenings(argc > 1 ? argv[1] : L"dist");
    for (int slot : {0, 1}) {
        bool duelOK = TestCpuVsCpuSuperRead(slot);
        duelOK &= TestWakeupSuperBudget(slot);
        duelOK &= TestPriorityGamePlans(slot);
        duelOK &= TestNuSwordContact(slot, true);
        duelOK &= TestNuSwordContact(slot, false);
        duelOK &= TestNuSwordDrop(slot);
        printf("CPU-vs-CPU P%d: super reads, priority roster and Nu sword confirms: %s\n", slot + 1, duelOK ? "PASS" : "FAIL");
        ok &= duelOK;
    }
    ok &= TestCounterLatchWindow();
    ok &= TestComboReplay();
    ok &= TestCanonicalComboDirections();
    ok &= TestRosterConversions();
    ok &= TestComboGuards();
    for (bool right : {false, true}) ok &= TestDefendingBlockstring(right);
    ok &= TestFrameDataGuardDiscipline();
    ok &= TestJabTickThrow(false);
    ok &= TestJabTickThrow(true);
    ok &= TestRosterSpacing();
    ok &= TestRapidCancelPressure(false, false);
    ok &= TestRapidCancelPressure(true, false);
    ok &= TestRapidCancelPressure(true, true);
    ok &= TestFlowFinish();
    ok &= TestFlowCatalyst(9899, 0, 0, false);
    ok &= TestFlowCatalyst(9900, 0, 0, true);
    ok &= TestFlowCatalyst(10000, 300, 1, false);
    ok &= TestFlowCatalyst(9999, 0, 1, false);
    for (bool right : {false, true}) ok &= TestStationaryFlowPressure(right);
    ok &= TestAttackFirstOverDefense();
    ok &= TestActiveFlowPriority();
    ok &= TestSmartResourceAndLethalKillMath();
    ok &= TestCommandThrowJumpEvadeAndGuardCrushCashout();
    ok &= TestMotionOverheadsIADAndLandingConversion();
    ok &= TestInstantBlockAndOffensiveRapidCancel();
    ok &= TestLiveOpponentHabitAdaptation();
    ok &= TestPostBlockstringTurnRetakeAndTempo();

    if (ok) puts("All game-data CPU AI tests passed");
    return ok ? 0 : 1;
}
