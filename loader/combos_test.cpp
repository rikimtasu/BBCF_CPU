#include "bbcf_cpu_ai_loader.cpp"
#include <memory>
#include <set>

bool InstallOverlayUIHook() { return false; }
void ShutdownOverlayUI() {}

namespace {

struct Fighter {
    alignas(int32_t) uint8_t data[kOffGaugeSlotBase + 5 * kGaugeSlotStride + sizeof(int32_t)] = {};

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
        cpu.Set(kOffInvulnBitfield, 0x000BBDF9);      // Real BBCF.exe OBJ_CBase::slot_19 (0x5975c0) rest value!
        cpu.Set(kOffChipPct, 0x7fffffff);             // Real BBCF.exe sub_571e80 rest value!
        opponent.Set(kOffCurrentHP, 7000);
        opponent.Set(kOffMaxHP, 11000);
        opponent.Set(kOffInvulnBitfield, 0x000BBDF9); // Real BBCF.exe OBJ_CBase::slot_19 (0x5975c0) rest value!
        opponent.Set(kOffChipPct, 0x7fffffff);        // Real BBCF.exe sub_571e80 rest value!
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
    // Match a dynamically allocated game child. An x86 test image can be
    // mapped below the loader's lower bound for character-heap pointers.
    static const auto storage = std::make_unique<Fighter>();
    Fighter& buf = *storage;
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
    match.opponent.Set(kOffActionTime, 32);
    match.cpu.Set(kOffBlockstun, 0);
    const uint16_t input = match.Frame();
    const FighterMove* opener = nullptr;
    for (const auto& entry : plan.moves) {
        const auto& m = entry.second;
        if (!m.isAir && !m.isFollowup && m.heat == 0 && m.motion == "N" && m.InRange(100000) &&
            m.startup <= 24 && (RelDir(m.dir, facingRight) | m.button) == input && m.button) { opener = &m; break; }
    }
    if (!opener || !EqualsA(g_liveTel.lastMode, "BLOCK PUNISH")) {
        fprintf(stderr, "%s: no reachable strike inside the 24F block punish (%s)\n", code.c_str(), g_liveTel.lastMode);
        return false;
    }
    const auto* expectedCombo = plan.SelectCombo(opener->state, 0, 0, 7000, false,
        SelfPuppetReady(match.cpu.data, ReadI32(match.opponent.data, kOffPosX)), false, false, false, 100000);

    match.cpu.SetAction(opener->state.c_str(), opener->startup, 2);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffHitstun, 24);
    match.opponent.HitBy(opener->state.c_str(), 1);
    uint16_t out = match.Frame();
    if (opener->finalHitFrame > 0) {
        if (IsAttackButton(out)) return false;
        match.cpu.Set(kOffActionTime, opener->finalHitFrame);
        match.opponent.HitBy(opener->state.c_str(), 2);
        out = match.Frame();
    }
    if (expectedCombo) {
        if (g_cpuState[1].activeCombo != expectedCombo) {
            const auto* got = g_cpuState[1].activeCombo;
            // A one-hit salvage ender the loader swapped in for reach is a
            // valid conversion: walk it like the planned route.
            const FighterMove* salvageMove = got && got->steps.size() == 1 ? plan.Move(got->finisher.c_str()) : nullptr;
            const bool salvage = salvageMove && got->finisher == got->steps[0].state &&
                salvageMove->InRange(100000) && salvageMove->startup <= 24;
            if (!salvage) {
                fprintf(stderr, "%s: expected generated combo for %s (want %s dmg=%d heat=%d counter=%d) got %s (dmg=%d heat=%d counter=%d target=%d)\n",
                        code.c_str(), opener->state.c_str(),
                        expectedCombo->starter.c_str(), expectedCombo->damage, expectedCombo->heat, (int)expectedCombo->counter,
                        got ? got->starter.c_str() : "(null)", got ? got->damage : -1, got ? got->heat : -1,
                        got ? (int)got->counter : -1, got ? got->target : -1);
                return false;
            }
            expectedCombo = got;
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
            } else if (first.motion == "LK") {
                return g_cpuState[1].comboStepIdx == 0 && out == 5;
            } else if (first.button && (out & first.button) == first.button) {
                return true;
            } else if (first.motion == "66" && out == RelDir(6, facingRight)) {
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
                                const GeneratedCombo* combo, bool forceExact = false) {
    if (!combo || combo->steps.empty()) return false;
    const auto* opener = plan.Move(combo->starter.c_str());
    if (!opener) return false;

    Match match(code.c_str());
    match.cpu.Set(kOffFacingLeft, !facingRight);
    match.cpu.Set(kOffHeatMeter, combo->heat * 100);
    // Exercise the recorded route at nominal starter contact. Tip hits
    // can legitimately select a different ender (TestRagnaTipConfirm).
    const int contactDistance = combo->nominalContact ? combo->nominalContact : (std::min)(120000, opener->reach * 3 / 4);
    match.opponent.Set(kOffPosX, facingRight ? contactDistance : -contactDistance);
    for (const auto& s : combo->steps) {
        if (s.motion == "OD") match.cpu.Set(kOffOverdriveMeter, 100000);
    }
    // Puppet route playback needs a live Nirvana child next to the opponent.
    Fighter& nirvanaBuf = TestNirvanaBuf();
    AttachTestNirvana(match);
    nirvanaBuf.Set(kOffPosX, ReadI32(match.opponent.data, kOffPosX));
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
        const int32_t oppWallX = facingRight ? kCornerBoundX : -kCornerBoundX;
        match.opponent.Set(kOffPosX, oppWallX);
        match.cpu.Set(kOffPosX, oppWallX + (facingRight ? -contactDistance : contactDistance));
        // Keep the fake puppet next to the opponent (wall distance would
        // otherwise fail the puppet-ready gate for corner+minerva routes).
        nirvanaBuf.Set(kOffPosX, oppWallX + (facingRight ? -100000 : 100000));
    }

    // Model the attacker advance the verifier credits (forward lunge per
    // landed step, jump/dash credits): without it the frozen starter
    // spacing makes the loader salvage steps whose contact separation
    // the verifier proved. Clamped at the opponent (verifier clamp).
    const auto advanceAttacker = [&](int amount) {
        if (amount == 0) return;
        const int32_t cx = ReadI32(match.cpu.data, kOffPosX);
        const int32_t ox = ReadI32(match.opponent.data, kOffPosX);
        const int curDx = cx >= ox ? static_cast<int>(cx - ox) : static_cast<int>(ox - cx);
        int amt = amount;
        if (amt > curDx) amt = curDx;
        match.cpu.Set(kOffPosX, facingRight ? cx + amt : cx - amt);
    };

    // Must not start combo before starter hits.
    for (int tick = 0; tick < opener->startup; ++tick) {
        if (combo->counter) {
            // Arm the CH latch with an attack in the posture this route
            // expects: crouching routes need a crouching attacker (Azrael
            // 2A, frame 4 of 9F startup), others a standing one (6B).
            if (combo->target == 1) match.opponent.SetAction("NmlAtk2A", 4, 1);
            else match.opponent.SetAction("NmlAtk6B", 6, 1);
        }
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
    // Long motions (2363214) legitimately start during hitstop instead:
    // the loader queues the first direction so the final button lands by
    // the cancel deadline. Accept exactly that first direction and skip
    // it when walking the step below.
    const uint16_t confirmOut = match.Frame();
    int confirmMotionSkip = 0;
    if (confirmOut != 5 && g_cpuState[1].activeCombo) {
        const GeneratedCombo* eff = g_cpuState[1].activeCombo;
        bool okMotion = false;
        if (eff && !eff->steps.empty()) {
            const ComboStep& fs = eff->steps.front();
            if (fs.motion.size() > 2 && fs.motion != "J" && fs.motion != "HJ" &&
                fs.motion != "RC" && fs.motion != "LK" && fs.motion != "OD" && fs.motion != "66" &&
                fs.motion[0] >= '1' && fs.motion[0] <= '9') {
                okMotion = confirmOut == RelDir(static_cast<uint16_t>(fs.motion[0] - '0'), facingRight);
                if (okMotion) confirmMotionSkip = 1;
            }
        }
        if (!okMotion) {
            fprintf(stderr, "hitstop sync on starter: expected input 5, got %u (%s)\n", confirmOut, g_liveTel.lastMode);
            return false;
        }
    }
    if (!g_cpuState[1].activeCombo) {
        const bool puppetReadyDbg = SelfPuppetReady(match.cpu.data, ReadI32(match.opponent.data, kOffPosX));
        const auto* manual = plan.SelectCombo(combo->starter, combo->target, combo->heat * 100,
                                              ReadI32(match.opponent.data, kOffCurrentHP),
                                              false, puppetReadyDbg,
                                              ReadI32(match.cpu.data, kOffOverdriveMeter) >= kFullBurstGauge &&
                                              ReadI32(match.cpu.data, kOffOverdriveTimeleft) <= 0,
                                              combo->counter, combo->corner);
        fprintf(stderr, "%s: failed to select combo for %s (target=%d heat=%d minerva=%d corner=%d puppetReady=%d manual=%s)\n",
                code.c_str(), combo->starter.c_str(), combo->target, combo->heat,
                (int)combo->minerva, (int)combo->corner, (int)puppetReadyDbg,
                manual ? manual->starter.c_str() : "(null)");
        return false;
    }
    if (forceExact && g_cpuState[1].activeCombo != combo) {
        // Exhaustive audit: play the exact exported route (the way the
        // Training replay driver forces its queued route at confirm), not
        // whichever variant SelectCombo prefers this time.
        auto& st = g_cpuState[1];
        st.activeCombo = combo;
        st.comboStepIdx = 0;
        st.comboLastHitCount = hitCount;
        st.comboLastHitAction = ReadI32(match.cpu.data, kOffStateChangedCount);
        st.comboDealtDamage = (combo->stepDamage.size() > 1) ? combo->stepDamage[0] : combo->damage;
        st.lastStepFiredAct[0] = '\0';
        st.lastStepFiredTick = 0;
        for (auto& v : st.stepPressDx) v = -1;
        ClearMacro(st);
        confirmMotionSkip = 0;
    } else {
        // SelectCombo may legitimately prefer a near-equal variant (Puppet/OD/
        // HKD preference): walk whichever route the loader actually selected.
        combo = g_cpuState[1].activeCombo;
    }
    const auto finalContact = [&]() {
        const auto* m = plan.Move(ReadActionName(match.cpu.data));
        if (m && m->finalHitFrame > 0) {
            curActionTime = (std::max)(curActionTime, m->finalHitFrame);
            match.cpu.Set(kOffActionTime, curActionTime);
            match.opponent.HitBy(m->state.c_str(), ++hitCount);
        }
    };
    for (size_t idx = 0; idx < combo->steps.size(); ++idx) {
        const ComboStep& step = combo->steps[idx];
        match.cpu.Set(kOffHitstop, 0);
        finalContact();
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
                jumpCount = 0;
                match.cpu.Set(kOffPosY, 0);
                match.cpu.SetAction("CmnActStand", 1, stateChange);
            }
        }

        if (step.motion == "N") {
            const uint16_t want = RelDir(step.dir, facingRight) | static_cast<uint16_t>(step.button);
            uint16_t actual = match.Frame();
            if (g_cpuState[1].activeCombo != combo) {
                if (forceExact) {
                    // At nominal contact the planned step must be the press;
                    // a salvage swap means this exact route does not play.
                    fprintf(stderr, "%s: %s step %zu exact route salvaged to %s\n", code.c_str(),
                            combo->starter.c_str(), idx,
                            g_cpuState[1].activeCombo ? g_cpuState[1].activeCombo->finisher.c_str() : "(null)");
                    return false;
                }
                // The loader salvaged this step to a reachable ender at live
                // spacing (the harness freezes dx at nominal contact, where
                // drift is not modeled). Walk the ender instead.
                const GeneratedCombo* salv = g_cpuState[1].activeCombo;
                if (!salv || salv->steps.size() != 1 || salv->finisher != salv->steps[0].state) return false;
                const auto& es = salv->steps[0];
                const uint16_t wantSalv = RelDir(es.dir, facingRight) | static_cast<uint16_t>(es.button);
                if (actual == RelDir(es.dir, facingRight)) {
                    match.cpu.Set(kOffActionTime, ++curActionTime);
                    actual = match.Frame();
                }
                if (!ExpectInput("salvage ender press", actual, wantSalv)) return false;
                ++stateChange;
                match.cpu.SetAction(es.state.c_str(), 10, stateChange);
                match.cpu.Set(kOffPosY, selfY);
                match.opponent.HitBy(es.state.c_str(), ++hitCount);
                match.Frame();
                combo = salv;
                break;
            }
            if (actual == RelDir(step.dir, facingRight)) {
                match.cpu.Set(kOffActionTime, ++curActionTime);
                actual = match.Frame();
            }
            if (!ExpectInput(step.state.c_str(), actual, want)) {
                fprintf(stderr, "%s: %s step %zu from %s at distance %d\n", code.c_str(), combo->starter.c_str(), idx,
                        ReadActionName(match.cpu.data), g_liveTel.dx);
                return false;
            }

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
                const auto* sm = plan.Move(step.state.c_str());
                if (sm && sm->isAir && selfY == 0) selfY = 90000;
            }
            match.cpu.Set(kOffPosY, selfY);
            match.opponent.HitBy(step.state.c_str(), ++hitCount);
            if (!FighterPlan::IsPuppetStepState(step.state)) {
                if (const auto* sm = plan.Move(step.state.c_str())) advanceAttacker(sm->fwdMove);
            }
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
            advanceAttacker(30000);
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
            // Link waits for a neutral ground or airborne action.
            if (!ExpectInput("link recovery wait", match.Frame(), 5)) return false;
            ++stateChange;
            inAirJump = false;
            curActionTime = 1;
            match.cpu.Set(kOffPosY, selfY);
            match.cpu.SetAction(selfY > 0 ? "CmnActJump" : "CmnActStand", curActionTime, stateChange);
        } else if (step.motion == "OD") {
            // Overdrive spends Burst and enters its activation state.
            if (!ExpectInput("overdrive activation press", match.Frame(),
                             static_cast<uint16_t>(5 | kBtnBurstOD))) return false;
            ++stateChange;
            inAirJump = false;
            curActionTime = 1;
            match.cpu.Set(kOffPosY, selfY);
            match.cpu.Set(kOffOverdriveMeter, 0);
            match.cpu.Set(kOffOverdriveTimeleft, 120);
            match.cpu.SetAction(selfY > 0 ? "CmnActAirOverDriveBegin" : "CmnActOverDriveBegin", curActionTime, stateChange);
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
            if (idx == 0 && confirmMotionSkip > 0 && !expected.empty()) {
                expected.erase(expected.begin(), expected.begin() + confirmMotionSkip);
            }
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
                // Run must be held forward until the attack-cancel frame.
                match.cpu.SetAction("CmnActFDash", 1, stateChange);
                advanceAttacker(45000);
                for (int frame = 1; frame < 8; ++frame) {
                    if (!ExpectInput("hold dash", match.Frame(), RelDir(6, facingRight))) return false;
                    match.cpu.Set(kOffActionTime, frame + 1);
                }
                curActionTime = 8;
            } else {
                match.cpu.SetAction(step.state.c_str(), curActionTime, stateChange);
                if (const auto* sm = plan.Move(step.state.c_str())) {
                    advanceAttacker(sm->fwdMove);
                    if (sm->isAir && selfY == 0) selfY = 90000;
                }
            }
            match.cpu.Set(kOffPosY, selfY);
            match.opponent.HitBy(step.state.c_str(), ++hitCount);
        }
        (void)inAirJump;
    }

    // Final step reached -> clean COMBO FINISH neutral until combo ends.
    finalContact();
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

// Every exported route must survive the loader safety filter (loaded
// count == exported C-row count) and play back exactly in both facings.
// Failures are collected, not fatal at the first one, so a single run
// names every route that has to be fixed or dropped.
bool TestAllRoutesPlayback(const wchar_t* dataDir) {
    const auto describe = [](const FighterPlan& plan, size_t index, bool facingRight) {
        const auto& c = plan.combos[index];
        std::string out = c.starter;
        for (const auto& s : c.steps) out += " > " + s.state + ":" + s.motion;
        char tail[128];
        sprintf_s(tail, " | target=%d heat=%d dmg=%d%s%s%s%c", c.target, c.heat, c.damage,
                  c.counter ? " CH" : "", c.corner ? " corner" : "", c.minerva ? " minerva" : "",
                  facingRight ? 'R' : 'L');
        return out + tail;
    };
    bool ok = true;
    // Exported vs loaded: a mismatch means the safety filter dropped a
    // route the exporter shipped.
    for (const auto& entry : g_fighterPlans) {
        const std::wstring path = std::wstring(dataDir) + L"/fighters/" +
            std::wstring(entry.first.begin(), entry.first.end()) + L".tsv";
        std::ifstream file(path);
        int exported = 0;
        std::string line;
        while (std::getline(file, line)) {
            if (line.rfind("C\t", 0) == 0) ++exported;
        }
        if (file.fail() && !file.eof()) continue;
        if (exported != static_cast<int>(entry.second.combos.size())) {
            fprintf(stderr, "%s: exported %d routes but loader loaded %zu (safety filter dropped %d)\n",
                    entry.first.c_str(), exported, entry.second.combos.size(),
                    exported - static_cast<int>(entry.second.combos.size()));
            ok = false;
        }
    }

    int total = 0, passed = 0;
    std::vector<std::string> failures;
    for (const auto& entry : g_fighterPlans) {
        const FighterPlan& plan = entry.second;
        for (size_t i = 0; i < plan.combos.size(); ++i) {
            const GeneratedCombo* combo = &plan.combos[i];
            for (bool facingRight : {false, true}) {
                ++total;
                if (TestGeneratedComboPlayback(entry.first, plan, facingRight, combo, true)) {
                    ++passed;
                } else {
                    failures.push_back(entry.first + " " + describe(plan, i, facingRight));
                }
            }
        }
    }
    printf("Exact playback all routes: %d/%d passed (%zu failed)\n", passed, total, failures.size());
    for (const auto& f : failures) printf("FAIL %s\n", f.c_str());
    return ok && failures.empty();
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

bool TestRecoveryDashPlayback(bool facingRight) {
    Match match("rg");
    match.cpu.Set(kOffFacingLeft, !facingRight);
    match.opponent.Set(kOffPosX, facingRight ? 100000 : -100000);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.HitBy("NmlAtk2C", 1);
    match.cpu.SetAction("NmlAtk2C", 12, 1);
    match.Frame();

    GeneratedCombo route{};
    route.starter = "NmlAtk2C";
    route.steps = {{"Link", "LK", 5, 0, 11}, {"ShortDash", "66", 6, 0, 1}, {"NmlAtk5A", "N", 5, kBtnA, 1}};
    auto& st = g_cpuState[1];
    ClearActiveCombo(st);
    ClearMacro(st);
    st.activeCombo = &route;
    if (!ExpectInput("run link waits for recovery", match.Frame(), 5)) return false;

    const uint16_t forward = RelDir(6, facingRight);
    match.cpu.SetAction("CmnActStand", 1, 2);
    if (!ExpectInput("run link begins on recovery", match.Frame(), forward)) return false;
    match.cpu.SetAction("CmnActFWalk", 1, 3);
    if (!ExpectInput("run link releases forward", match.Frame(), 5)) return false;
    if (!ExpectInput("run link double taps forward", match.Frame(), forward)) return false;

    match.cpu.SetAction("CmnActFDash", 1, 4);
    if (!ExpectInput("run link holds through dash startup", match.Frame(), forward)) return false;
    match.cpu.Set(kOffActionTime, 8);
    const bool ok = ExpectInput("run link taps 5A on dash frame 8", match.Frame(), 5 | kBtnA);
    ClearActiveCombo(st);
    return ok;
}

bool TestAirLinkPlayback() {
    Match match("rg");
    match.cpu.Set(kOffPosY, 170000);
    match.cpu.SetAction("NmlAtkAIR5C", 12, 1);
    match.opponent.Set(kOffPosY, 210000);
    match.opponent.SetAction("CmnActAirDamageLv3", 1, 2);
    match.opponent.HitBy("NmlAtkAIR5C", 1);
    match.Frame();

    GeneratedCombo route{};
    route.starter = "NmlAtkAIR5C";
    route.steps = {{"Link", "LK", 5, 0, 11}, {"NmlAtkAIR5B", "N", 5, kBtnB, 1}};
    auto& st = g_cpuState[1];
    ClearActiveCombo(st);
    ClearMacro(st);
    st.activeCombo = &route;
    if (!ExpectInput("air link waits for recovery", match.Frame(), 5)) return false;

    match.cpu.SetAction("Air_AntiAirC", 1, 2);
    if (!ExpectInput("air link waits through non-neutral state", match.Frame(), 5)) return false;
    match.cpu.SetAction("CmnActJump", 1, 3);
    const bool ok = ExpectInput("air link taps j.B once actionable", match.Frame(), 5 | kBtnB);
    ClearActiveCombo(st);
    return ok;
}

// Connect on the last active frame, hold action time still during hitstop,
// and record the real input words up through the last legal cancel frame.
bool TestLateContactMotions() {
    int tested = 0, onTime = 0;
    for (const auto& entry : g_fighterPlans) {
        const auto& plan = entry.second;
        std::set<std::pair<std::string, std::string>> seen;
        for (const auto& combo : plan.combos) {
            for (size_t i = 0; i < combo.steps.size(); ++i) {
                const auto& step = combo.steps[i];
                const auto* prev = plan.Move((i ? combo.steps[i - 1].state : combo.starter).c_str());
                const auto* next = plan.Move(step.state.c_str());
                if (!prev || !next || step.motion.size() < 3 || step.motion.find_first_not_of("123456789") != std::string::npos ||
                    prev->isAir != next->isAir || !prev->swordObject.empty() || prev->lastActive < step.minFrame ||
                    prev->AllowsLate(step.state, step.minFrame) || FighterPlan::IsPuppetStepState(prev->state) ||
                    FighterPlan::IsPuppetStepState(step.state) || !seen.emplace(prev->state, step.state).second) continue;

                for (bool right : {false, true}) {
                    Match match(entry.first.c_str());
                    match.cpu.Set(kOffFacingLeft, !right);
                    match.cpu.Set(kOffHeatMeter, 10000);
                    match.cpu.Set(kOffPosY, prev->isAir ? 90000 : 0);
                    match.cpu.SetAction(prev->state.c_str(), prev->lastActive - 1, 1);
                    match.opponent.Set(kOffPosX, right ? 100000 : -100000);
                    match.opponent.Set(kOffHitstun, 0);
                    match.opponent.Set(kOffHitCount, 0);
                    match.Frame();
                    auto& st = g_cpuState[1];
                    ClearMacro(st);
                    st.activeCombo = &combo;
                    st.comboStepIdx = i;
                    match.cpu.Set(kOffActionTime, prev->lastActive);
                    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
                    match.opponent.Set(kOffHitstun, 24);
                    match.opponent.HitBy(prev->state.c_str(), 1);
                    std::vector<uint16_t> words, want;
                    for (char digit : step.motion) want.push_back(RelDir(digit - '0', right));
                    want.back() |= static_cast<uint16_t>(step.button);
                    for (int stop = 10; stop >= 0; --stop) {
                        match.cpu.Set(kOffHitstop, stop);
                        words.push_back(match.Frame());
                    }
                    ++tested;
                    const auto start = std::search(words.begin(), words.end(), want.begin(), want.end());
                    if (start != words.end() && words.end() - start - static_cast<int>(want.size()) <= 2) {
                        ++onTime;
                    } else if (tested - onTime <= 2) {
                        fprintf(stderr, "%s %s > %s (%s): missed cancel at frame %d\n", entry.first.c_str(),
                                prev->state.c_str(), step.state.c_str(), step.motion.c_str(), prev->lastActive);
                    }
                }
            }
        }
    }
    printf("Last-active-frame motion cancels entered by deadline (both facings): %d/%d\n", onTime, tested);
    return tested > 0 && onTime == tested;
}

bool TestReplayMotionStarter() {
    const auto* plan = FindFighterPlan("tg");
    if (!plan) return false;
    const auto* route = plan->Combo("RollingAttack", 0, 0, false);
    if (!route) return false;
    Match match("tg");
    match.cpu.SetAction("CmnActStand", 8, 1);
    match.opponent.Set(kOffPosX, 340000);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.SetAction("CmnActStand", 8, 1);
    match.Frame();
    g_replayControl = {};
    g_replayControl.enabled = true;
    auto& st = g_cpuState[1];
    st.replayNextIdx = static_cast<int>(route - plan->combos.data());
    const auto frame = [&]() {
        return EnhanceCpuInput(1, kGameModeTraining, kRoleModded, false, match.cpu.data, match.opponent.data, 5);
    };
    bool ok = true;
    for (int tick = 0; tick < 2; ++tick) {
        ok &= ExpectInput("approach for Sledgehammer", frame(), 6);
        ok &= st.replayDesired == route;
    }
    match.opponent.Set(kOffPosX, 50000);
    for (const uint16_t want : {2, 3, 6 | kBtnA}) {
        ok &= ExpectInput("Training Sledgehammer starter", frame(), want);
    }
    ok &= !st.activeCombo && st.replaySentStarter;
    match.cpu.SetAction("RollingAttack", 20, 2);
    match.cpu.Set(kOffHitstop, 8);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffHitstun, 26);
    match.opponent.HitBy("RollingAttack", 1);
    frame();
    ok &= st.replayPlaying == route;
    match.cpu.Set(kOffHitstop, 0);
    int actionTime = 22;
    for (const uint16_t want : {2, 3, 6 | kBtnA}) {
        match.cpu.Set(kOffActionTime, actionTime++);
        ok &= ExpectInput("Training Sledgehammer follow-up", frame(), want);
    }
    match.cpu.SetAction("RollingAttackA2nd", 1, 3);
    ok &= ExpectInput("waiting for Sledgehammer hit", frame(), 5);
    match.cpu.Set(kOffActionTime, 22);
    match.opponent.HitBy("RollingAttackA2nd", 2);
    frame();
    match.opponent.SetAction("CmnActAirUkemi", 1, 3);
    match.opponent.Set(kOffHitstun, 0);
    frame();
    ok &= st.replayCompleted == 1 && st.replayDropped == 0 && st.replayWhiffed == 0;
    printf("Training replay 236A > 236A: completed=%d, dropped=%d, no confirm=%d\n",
           st.replayCompleted, st.replayDropped, st.replayWhiffed);
    g_replayControl = {};
    return ok;
}

bool TestWaitForHitBeforeRapidCancel() {
    Match match("rg");
    match.cpu.Set(kOffHeatMeter, 5000);
    match.cpu.SetAction("NmlAtk3C", 12, 1);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.HitBy("NmlAtk3C", 1);
    match.Frame();
    GeneratedCombo route{};
    route.starter = "NmlAtk3C";
    route.steps = {{"MidAssault", "214", 5, kBtnB, 11}, {"RapidCancel", "RC", 5, 112, 19}, {"NmlAtk5A", "N", 5, kBtnA, 1}};
    auto& st = g_cpuState[1];
    ClearActiveCombo(st);
    ClearMacro(st);
    st.activeCombo = &route;
    st.comboLastHitCount = 1;
    st.comboLastHitAction = 1;
    match.cpu.SetAction("MidAssault", 19, 2);
    bool ok = ExpectInput("don't RC an unconfirmed move", match.Frame(), 5) && st.comboStepIdx == 0;
    match.cpu.Set(kOffActionTime, 20);
    match.opponent.HitBy("MidAssault", 2);
    ok &= ExpectInput("RC after the hit", match.Frame(), 5 | kBtnA | kBtnB | kBtnC);
    ClearActiveCombo(st);
    return ok;
}

bool TestRagnaTipConfirm(bool right) {
    Match match("rg");
    match.cpu.Set(kOffFacingLeft, !right);
    match.opponent.Set(kOffPosX, right ? 310000 : -310000);
    match.cpu.SetAction("NmlAtk5B", 8, 1);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffHitstun, 19);
    match.opponent.HitBy("NmlAtk5B", 1);
    const auto* plan = FindFighterPlan("rg");
    if (!plan || !plan->Move("NmlAtk5B")->InRange(310000) || plan->Move("NmlAtk3C")->InRange(310000)) return false;
    // The close 5B conversion cannot reach here. 5D is an explicit hit
    // cancel, costs no Heat, reaches at 392000, and starts in 15 frames.
    if (!ExpectInput("5B tip hit converts to 5D", match.Frame(), 5 | kBtnD)) return false;
    match.cpu.SetAction("NmlAtk5D", 15, 2);
    match.opponent.HitBy("NmlAtk5D", 2);
    match.Frame();
    const auto& st = g_cpuState[1];
    const auto* ender = plan->Move("NmlAtk5D");
    if (ender && ender->finalHitFrame > 0) {
        if (!st.activeCombo || st.comboStepIdx == st.activeCombo->steps.size()) return false;
        match.cpu.Set(kOffActionTime, ender->finalHitFrame);
        match.opponent.HitBy("NmlAtk5D", 3);
        match.Frame();
    }
    bool ok = st.activeCombo && st.activeCombo->finisher == "NmlAtk5D" &&
        st.comboStepIdx == st.activeCombo->steps.size();
    // Between 3C's exported reach (208000) and raw reach (260000) the planned
    // normal is unproven; the CPU must salvage to 5D instead of pressing 3C.
    // (Runs last: constructing a Match resets the shared CPU state.)
    {
        Match mid("rg");
        mid.cpu.Set(kOffFacingLeft, !right);
        mid.opponent.Set(kOffPosX, right ? 240000 : -240000);
        mid.cpu.SetAction("NmlAtk5B", 8, 1);
        mid.opponent.SetAction("CmnActDamageLv3", 1, 2);
        mid.opponent.Set(kOffHitstun, 19);
        mid.opponent.HitBy("NmlAtk5B", 1);
        ok &= ExpectInput("5B mid-range hit salvages to 5D", mid.Frame(), 5 | kBtnD);
    }
    return ok;
}

bool TestHitstopBeforeStun() {
    Match match("tg");
    match.cpu.SetAction("NmlAtk5A", 7, 1);
    match.cpu.Set(kOffHitstop, 8);
    match.opponent.Set(kOffHitstop, 8);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.SetAction("CmnActDamageLv1", 1, 2);
    match.opponent.HitBy("NmlAtk5A", 1);
    match.Frame();
    if (!g_cpuState[1].activeCombo) {
        fputs("confirmed grounded hit lost during hitstop before hitstun\n", stderr);
        return false;
    }
    match.opponent.SetAction("CmnActStandGuard", 1, 3);
    match.opponent.Set(kOffBlockstun, 10);
    match.Frame();
    return !g_cpuState[1].activeCombo;
}

bool TestActiveRouteKeepsOverdrive() {
    Match match("rg");
    const auto* route = FindFighterPlan("rg")->Combo("NmlAtk5B", 0, 0, false);
    if (!route) return false;
    match.opponent.Set(kOffPosX, route->nominalContact ? route->nominalContact : 130000);
    match.cpu.SetAction("NmlAtk5B", 8, 1);
    match.cpu.Set(kOffOverdriveMeter, 100000);
    match.cpu.Set(kOffHitstop, 8);
    match.opponent.HitBy("NmlAtk5B", 1);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.Frame();
    const auto* selected = g_cpuState[1].activeCombo;
    if (selected != route || route->steps.front().motion != "N") return false;
    match.cpu.Set(kOffHitstop, 2);
    if (!ExpectInput("play confirmed route with full OD", match.Frame(), route->steps.front().dir | route->steps.front().button)) return false;
    return g_cpuState[1].activeCombo == selected;
}

bool TestReplayFinisherContact(bool connects, bool lethal = false) {
    const auto* plan = FindFighterPlan("tg");
    const auto* route = plan ? plan->Combo("RollingAttack", 0, 0, false) : nullptr;
    if (!route || route->steps.size() != 1) return false;
    Match match("tg");
    match.cpu.SetAction("CmnActStand", 1, 1);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.HitBy(route->starter.c_str(), 1);
    match.Frame();
    auto& st = g_cpuState[1];
    st.activeCombo = route;
    st.replayPlaying = route;
    st.comboLastHitCount = 1;
    g_replayControl = {};
    g_replayControl.enabled = true;
    const auto frame = [&]() {
        return EnhanceCpuInput(1, kGameModeTraining, kRoleModded, false, match.cpu.data, match.opponent.data, 5);
    };
    match.cpu.SetAction(route->finisher.c_str(), 1, 2);
    frame(); // Finisher animation starts before its hitbox appears.
    if (connects) {
        match.cpu.Set(kOffActionTime, 20);
        match.opponent.HitBy(route->finisher.c_str(), 2);
        if (lethal) match.opponent.Set(kOffCurrentHP, 0);
        frame();
    }
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.SetAction("CmnActAirUkemi", 1, 3);
    frame();
    const bool ok = st.replayCompleted == (connects ? 1 : 0) && st.replayDropped == (connects ? 0 : 1) &&
        (connects || strstr(st.replayOutcome, route->finisher.c_str()) != nullptr);
    if (!ok) fprintf(stderr, "Finisher %s: completed=%d dropped=%d\n", connects ? "hit" : "whiff", st.replayCompleted, st.replayDropped);
    g_replayControl = {};
    return ok;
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

bool TestLethalAndUnburstableExceedAccel() {
    // 1. At healthy enemy HP (10000), do NOT waste Burst/OD on a round-start 5B hit for Flow!
    {
        Match match("rg");
        match.cpu.Set(kOffOverdriveMeter, 100000);
        match.cpu.SetAction("NmlAtk5B", 8, 1);
        match.opponent.Set(kOffCurrentHP, 10000);
        match.opponent.HitBy("NmlAtk5B", 1);
        match.opponent.SetAction("CmnActDamageLv3", 1, 2);
        const uint16_t out = match.Frame();
        if ((out & kBtnBurstOD) == kBtnBurstOD) {
            fprintf(stderr, "wasted OD cancel at 10000 enemy HP (%s)\n", g_liveTel.lastMode);
            return false;
        }
    }
    // 2. At lethal HP vs full-Burst opponent, cash out unburstable OD -> Exceed Accel,
    //    hold through OD activation, and cancel if hit confirm is lost.
    {
        Match match("rg");
        match.cpu.Set(kOffOverdriveMeter, 100000);
        match.opponent.Set(kOffCurrentHP, 1750);
        match.opponent.Set(kOffOverdriveMeter, 100000); // Enemy can Burst a multi-hit normal combo!
        match.cpu.SetAction("NmlAtk5B", 8, 1);
        match.opponent.HitBy("NmlAtk5B", 1);
        match.opponent.SetAction("CmnActDamageLv3", 1, 2);
        bool ok = ExpectInput("unburstable lethal OD cancel vs full-Burst enemy", match.Frame(), 5 | kBtnBurstOD);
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
}

bool TestNoRawNeutralOverdriveWaste(int points, int timer, int locked) {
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
    if ((input & kBtnBurstOD) == kBtnBurstOD) {
        fprintf(stderr, "wasted raw OD in full-screen neutral (pts=%d): %s\n", points, g_liveTel.lastMode);
        return false;
    }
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

bool TestSurvivalAndChipDefense() {
    // 1. Blue Burst escapes heavy combos regardless of Active Flow state (never sacrifice life for Flow!).
    auto checkBurst = [&](int points, int timer, int locked, bool wantBurst) {
        Match match("es");
        match.cpu.Set(kOffCurrentHP, 2200);
        match.cpu.Set(kOffMaxHP, 10500);
        match.cpu.Set(kOffOverdriveMeter, 100000);
        match.cpu.Set(kOffHitstun, 20);
        match.cpu.Set(kOffHitCount, 5);
        match.cpu.Set(kOffComboDamage, 2800);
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
    if (!checkBurst(4000, 0, 0, true)) return false;
    if (!checkBurst(10000, 300, 1, true)) return false;
    if (!checkBurst(0, 0, 1, true)) return false;

    // 2. Chip-kill Barrier works down to 1 Barrier gauge (<= 2000), even on special startup (atkType == 0)
    //    and Drive attacks (5D), and NEVER skips Barrier on unsafe moves when chip-killable!
    {
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.Set(kOffCurrentHP, 600);
        match.cpu.Set(kOffBarrier, 350); // Below old 2000 threshold!
        match.cpu.SetAction("CmnActCrouchGuard", 2, 1);
        match.cpu.Set(kOffBlockstun, 0);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffTypeOfAttack, 0); // Startup frame before kOffTypeOfAttack updates
        match.opponent.Set(kOffPosX, 180000);
        match.opponent.SetAction("Assault", 11, 1); // Ragna Hell's Fang startup
        const uint16_t out = match.Frame();
        if (!ExpectInput("Barrier chip special at 350 Barrier gauge", out, 1 | kBtnBarrier)) return false;
    }
    // 2b. Critical HP (<= 1000) in blockstun holds Barrier even on a normal hit (guards normal->special cancel chip).
    {
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.Set(kOffCurrentHP, 700);
        match.cpu.Set(kOffBarrier, 500);
        match.cpu.SetAction("CmnActCrouchGuard", 2, 1);
        match.cpu.Set(kOffBlockstun, 8);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffTypeOfAttack, 1);
        match.opponent.Set(kOffPosX, 150000);
        match.opponent.SetAction("NmlAtk5B", 9, 1);
        if (!ExpectInput("Barrier blockstun at critical chip HP", match.Frame(), 1 | kBtnBarrier)) return false;
    }

    // 3. Counter Assault (6 + A + B) in blockstun escapes chip-death pressure when Barrier is depleted!
    {
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.Set(kOffCurrentHP, 1100);
        match.cpu.Set(kOffBarrier, 800);
        match.cpu.Set(kOffHeatMeter, 5000);
        match.cpu.SetAction("CmnActCrouchGuard", 2, 1);
        match.cpu.Set(kOffBlockstun, 10);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 140000);
        match.opponent.SetAction("NmlAtk5B", 9, 1);
        const uint16_t out = match.Frame();
        if (!ExpectInput("Counter Assault vs chip crisis", out, 6 | kBtnA | kBtnB)) return false;
    }

    // 4. Zero-Barrier chip-kill emergency: pop Frame-1 invulnerable Defensive Overdrive instead of dying!
    {
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.Set(kOffCurrentHP, 500);
        match.cpu.Set(kOffBarrier, 0);
        match.cpu.Set(kOffOverdriveMeter, 100000);
        match.cpu.SetAction("CmnActStand", 5, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffTypeOfAttack, 2);
        match.opponent.Set(kOffPosX, 180000);
        match.opponent.Set(kOffHitboxCount, 1);
        match.opponent.SetAction("Assault", 15, 1);
        const uint16_t out = match.Frame();
        if (!ExpectInput("Zero-Barrier survival Overdrive vs lethal chip", out, 5 | kBtnBurstOD)) return false;
    }

    // 5. Corner Barrier Pushback activates on hit 2 when pinned in own corner.
    {
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "az");
        match.cpu.Set(kOffPosX, -kCornerBoundX);
        match.cpu.Set(kOffBarrier, 10000);
        match.cpu.SetAction("CmnActCrouchGuard", 1, 1);
        match.opponent.Set(kOffPosX, -kCornerBoundX + 130000);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        uint16_t second = 0;
        for (int contact = 1; contact <= 2; ++contact) {
            match.opponent.SetAction("NmlAtk2B", 9, contact);
            match.opponent.Set(kOffHitboxCount, 1);
            match.cpu.Set(kOffBlockstun, 12);
            second = match.Frame(1);
            match.cpu.Set(kOffBlockstun, 3);
            match.Frame(1);
        }
        if (!ExpectInput("Corner Barrier pushback on hit 2", second, 1 | kBtnBarrier)) return false;
    }

    // 6. Offense tools (Overhead, Crush Trigger on guardMeter >= 2, Rapid Cancel) stay active even when Flow is locked!
    {
        Match match("rg");
        match.cpu.Set(kOffActiveFlowLocked, 1);
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 200000);
        match.opponent.SetAction("CmnActCrouch", 10, 1);
        if (!ExpectInput("Overhead mixup works with Flow locked", match.Frame(), 6 | kBtnB)) return false;
    }
    {
        Match match("rg");
        match.cpu.Set(kOffHeatMeter, 2500);
        match.cpu.Set(kOffActiveFlowLocked, 1);
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 150000);
        match.opponent.SetAction("CmnActCrouchGuard", 5, 1);
        g_cpuState[1].enemyGuardMeter = 2;
        if (!ExpectInput("Crush Trigger vs turtle with Flow locked", match.Frame(), 5 | kBtnA | kBtnB)) return false;
    }
    {
        Match match("rg");
        match.cpu.Set(kOffHeatMeter, 5000);
        match.cpu.Set(kOffActiveFlowLocked, 1);
        match.cpu.SetAction("MidAssault", 20, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffBlockstun, 12);
        match.opponent.SetAction("CmnActStandGuard", 1, 2);
        if (!ExpectInput("Offensive Rapid Cancel works with Flow locked", match.Frame(), 5 | kBtnA | kBtnB | kBtnC)) return false;
    }

    // 7. Frame-1 Throw Reject.
    {
        Match match("rg");
        match.cpu.SetAction("CmnActLockWait", 1, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.SetAction("ThrowExe", 1, 1);
        if (!ExpectInput("Frame-1 throw reject", match.Frame(), 5 | kBtnThrow)) return false;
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
    const auto* freeRoute = FindFighterPlan("rg")->Combo("NmlAtk5B", 0, 0, false);
    if (!freeRoute || freeRoute->stepDamage.empty() || freeRoute->stepDamage.front() < 200) return false;
    const int distance = freeRoute->nominalContact ? freeRoute->nominalContact : 130000;
    // The HP reading is after Ragna's 660-damage 5B. Don't count that hit twice.
    {
        Match match("rg");
        match.opponent.Set(kOffPosX, distance);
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
        match.opponent.Set(kOffPosX, distance);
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
        match.opponent.Set(kOffPosX, distance);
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
        match.cpu.SetAction("NmlAtk2B", 9, 1);
        match.opponent.SetAction("CmnActDamageLv3", 1, 2);
        match.opponent.Set(kOffPosY, 0);
        match.opponent.Set(kOffHitstun, 20);
        match.opponent.HitBy("NmlAtk2B", 1);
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

// Queue a specific generated route in Training and then confirm the same
// starter in Versus. Both entry points must enforce the same prerequisites.
bool TestRoutePrerequisite(const char* code, const GeneratedCombo& candidate, int selfX, int enemyX,
                           int gauge, bool available) {
    Match match(code);
    SetUpDuel(match, 1, "rg", 100000);
    match.cpu.Set(kOffFacingLeft, enemyX < selfX);
    match.cpu.Set(kOffPosX, selfX);
    match.opponent.Set(kOffPosX, enemyX);
    match.cpu.Set(kOffHeatMeter, candidate.heat * 100);
    match.cpu.Set(kOffOverdriveMeter, gauge);
    match.cpu.Set(kOffActiveFlowLocked, 1);
    const auto* plan = FindFighterPlan(code);
    if (FighterPlan::RouteUsesOD(candidate)) {
        // OD routes are conserved unless lethal (or huge comeback spike): set lethal HP!
        const FighterMove* sm = plan ? plan->Move(candidate.starter.c_str()) : nullptr;
        const int rem = candidate.DamageAfterStarter(sm ? sm->damage : 0, false);
        match.opponent.Set(kOffCurrentHP, (std::max)(200, rem - 130));
    }
    match.Frame();
    auto& st = g_cpuState[1];
    g_replayControl = {};
    g_replayControl.enabled = true;
    st.replayNextIdx = static_cast<int>(&candidate - plan->combos.data());
    EnhanceCpuInput(1, kGameModeTraining, kRoleModded, false, match.cpu.data, match.opponent.data, 5);
    const bool queued = st.replayDesired == &candidate;
    g_replayControl = {};

    match.cpu.SetAction(candidate.starter.c_str(), plan->Move(candidate.starter.c_str())->startup, 2);
    match.cpu.Set(kOffHitstop, 8);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffHitstun, 24);
    match.opponent.HitBy(candidate.starter.c_str(), 1);
    match.Frame();
    if (queued == available && st.activeCombo && (st.activeCombo == &candidate) == available) return true;
    fprintf(stderr, "%s %s: replay queued=%d; versus used requested route=%d (want %d), x=%d/%d gauge=%d\n",
            code, candidate.starter.c_str(), queued, st.activeCombo == &candidate, available, selfX, enemyX, gauge);
    return false;
}

bool TestRouteGaugeAndWallSide() {
    const auto* tager = FindFighterPlan("tg");
    const auto* ragna = FindFighterPlan("rg");
    if (!tager || !ragna) return false;
    const auto od = std::find_if(tager->combos.begin(), tager->combos.end(), [](const GeneratedCombo& c) {
        return c.starter == "NmlAtk2C" && c.target == 0 && !c.counter && !c.corner && FighterPlan::RouteUsesOD(c);
    });
    const auto corner = std::find_if(ragna->combos.begin(), ragna->combos.end(), [](const GeneratedCombo& c) {
        return c.starter == "NmlAtk5A" && c.target == 0 && !c.counter && c.corner && c.heat == 0;
    });
    if (od == tager->combos.end() || corner == ragna->combos.end()) return false;
    bool ok = true;
    for (int gauge : {80000, 99999, 100000}) ok &= TestRoutePrerequisite("tg", *od, 0, 100000, gauge, gauge == 100000);
    const int nominal = corner->nominalContact ? corner->nominalContact : 120000;
    for (int side : {-1, 1}) {
        const int enemyAbs = kCornerBoundX - 25000;
        ok &= TestRoutePrerequisite("rg", *corner, side * (enemyAbs - nominal), side * enemyAbs, 0, true);
        ok &= TestRoutePrerequisite("rg", *corner, side * enemyAbs, side * (enemyAbs - nominal), 0, false);
    }
    return ok;
}

bool TestLostOverdriveBeforeCancel() {
    Match match("tg");
    SetUpDuel(match, 0, "rg", 100000);
    match.cpu.Set(kOffHeatMeter, 5000);
    match.cpu.Set(kOffOverdriveMeter, 100000);
    match.cpu.Set(kOffActiveFlowLocked, 1);
    match.opponent.Set(kOffCurrentHP, 1600); // Lethal only with OD route (1732 rem vs 1573 non-OD)
    match.cpu.SetAction("NmlAtk2C", 15, 2);
    match.cpu.Set(kOffHitstop, 8);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffHitstun, 24);
    match.opponent.HitBy("NmlAtk2C", 1);
    DuelFrame(match, 0);
    auto& st = g_cpuState[0];
    if (!st.activeCombo || st.activeCombo->steps.front().motion != "OD") return false;
    match.cpu.Set(kOffHitstop, 0);
    match.cpu.Set(kOffOverdriveMeter, 0);
    if ((DuelFrame(match, 0) & kBtnBurstOD) == kBtnBurstOD) return false;
    match.cpu.SetAction("CmnActStand", 1, 3);
    DuelFrame(match, 0);
    if (st.activeCombo) fputs("continued OD route after the move recovered without activating OD\n", stderr);
    return !st.activeCombo;
}

bool TestThrowTechAndRecovery(int slot) {
    Match match("rg");
    SetUpDuel(match, slot, "rg", 120000);
    match.opponent.SetAction("NmlAtkThrow", 9, 2);
    match.opponent.Set(kOffHitboxCount, 1);
    bool ok = ExpectInput("tech an active throw", DuelFrame(match, slot), 5 | kBtnThrow);

    SetUpDuel(match, slot, "rg", 250000);
    match.cpu.SetAction("CmnActJumpDown", 2, 2);
    match.cpu.Set(kOffPosY, 140000);
    match.opponent.SetAction("NmlAtkThrow", 9, 2);
    DuelFrame(match, slot);
    match.cpu.Set(kOffPosY, 0);
    match.cpu.SetAction("CmnActStand", 1, 3);
    match.opponent.Set(kOffHitboxCount, 0);
    match.opponent.Set(kOffActionTime, 14);
    // The hitbox missed; the CPU is free and 19 frames of recovery remain.
    const auto punish = DuelFrame(match, slot);
    if (!IsAttackButton(punish) || !EqualsA(g_liveTel.lastMode, "WHIFF PUNISH")) {
        fprintf(stderr, "TestThrowTechAndRecovery slot=%d punish=%u mode=%s lastInput=%u\n",
                slot, punish, g_liveTel.lastMode, g_cpuState[slot].lastInput);
        ok = false;
    }
    match.cpu.SetAction("CmnActLockWait", 1, 4);
    ok &= ExpectInput("actual throw lock still gets a tech", DuelFrame(match, slot), 5 | kBtnThrow);
    return ok;
}

bool TestProjectileAltitude(int slot) {
    Fighter& shot = TestNirvanaBuf();
    for (int dy : {-300000, 0, 300000}) {
        Match match("rg");
        SetUpDuel(match, slot, "jn", 600000);
        match.cpu.SetAction("CmnActJumpDown", 2, 2);
        match.cpu.Set(kOffPosY, 310000);
        match.cpu.Set(kOffBarrier, 10000);
        shot.Set(kOffHitboxCount, 1);
        shot.Set(kOffPosY, 310000 + dy);
        const auto* child = shot.data;
        memcpy(match.opponent.data + kOffMainChildEntity, &child, sizeof(child));
        const uint16_t expected = dy == 0 ? 4 | kBtnBarrier : 6;
        if (!ExpectInput("guard projectiles at the defender's height", DuelFrame(match, slot), expected)) return false;
    }
    return true;
}

bool TestProjectileJumpIn(int slot, bool newAttack) {
    Match match("ar");
    SetUpDuel(match, slot, "rg", 300000);
    match.opponent.SetAction("Shot", 1, 2);
    if (!ExpectInput("jump over Dead Spike startup", DuelFrame(match, slot), 9)) return false;
    match.cpu.SetAction("CmnActJumpPre", 1, 2);
    match.opponent.Set(kOffActionTime, 2);
    if (!ExpectInput("continue jump over the same startup", DuelFrame(match, slot), 9)) return false;
    match.cpu.SetAction("CmnActJumpUpper", 1, 3);
    match.cpu.Set(kOffPosY, 45000);
    if (newAttack) {
        match.opponent.SetAction("NmlAtk5C", 13, 3);
        match.opponent.Set(kOffHitboxCount, 1);
        return ExpectInput("abandon air dash against a new strike", DuelFrame(match, slot), 4);
    }
    for (uint16_t input : {6, 5, 6}) {
        if (!ExpectInput("air dash over Dead Spike", DuelFrame(match, slot), input)) return false;
    }
    return true;
}

bool TestPostBlockHabitChange() {
    Match match("rg");
    SetUpDuel(match, 0, "rg", 170000);
    int state = 2;
    const auto blockJab = [&]() {
        match.cpu.SetAction("NmlAtk5A", 5, state);
        match.opponent.SetAction("CmnActCrouchGuard", 1, state++);
        match.opponent.Set(kOffBlockstun, 10);
        DuelFrame(match, 0);
    };
    const auto exitBlock = [&](bool mash) {
        match.cpu.SetAction("CmnActStand", 1, state);
        match.opponent.SetAction(mash ? "NmlAtk5A" : "CmnActCrouch", 1, state++);
        match.opponent.Set(kOffBlockstun, 0);
        for (int frame = 1; frame <= 6; ++frame) {
            match.opponent.Set(kOffActionTime, frame);
            DuelFrame(match, 0);
        }
    };
    for (int i = 0; i < 2; ++i) { blockJab(); exitBlock(true); }
    blockJab();
    if (!EqualsA(g_liveTel.lastMode, "PRESSURE: FRAME TRAP DELAY")) return false;
    for (int i = 0; i < 20; ++i) { exitBlock(false); blockJab(); }
    if (!EqualsA(g_liveTel.lastMode, "TICK THROW: WAIT")) return false;
    for (int i = 0; i < 2; ++i) { exitBlock(true); blockJab(); }
    return EqualsA(g_liveTel.lastMode, "PRESSURE: FRAME TRAP DELAY");
}

bool TestReplayPositionsBeforePress() {
    Match match("rg");
    SetUpDuel(match, 1, "rg", 406645);
    match.Frame();
    g_replayControl = {};
    g_replayControl.enabled = true;
    const auto frame = [&]() { return EnhanceCpuInput(1, kGameModeTraining, kRoleModded, false, match.cpu.data, match.opponent.data, 5); };
    bool ok = true;
    for (int i = 0; i < 905; ++i) {
        frame();
        if (g_cpuState[1].replaySentStarter) { fputs("replay swung before it reached starter range\n", stderr); ok = false; break; }
    }
    match.opponent.Set(kOffPosX, -100000);
    for (const char* pose : {"CmnActFDownLoop", "CmnActStandGuard"}) {
        match.opponent.SetAction(pose, 2, 3);
        frame();
        if (g_cpuState[1].replaySentStarter) ok = false;
    }
    g_replayControl = {};
    return ok;
}

bool TestReplayPunishesLiveOpponent() {
    Match match("rg");
    SetUpDuel(match, 1, "rg", 406645);
    g_replayControl = {};
    g_replayControl.enabled = true;
    auto& st = g_cpuState[1];
    const auto frame = [&]() { return EnhanceCpuInput(1, kGameModeTraining, kRoleModded, true, match.cpu.data, match.opponent.data, 5); };
    frame();
    bool ok = !st.replaySentStarter;
    match.cpu.Set(kOffPosX, -286645); // The CPU walked up: separation is now 120000.
    frame();
    ok &= !st.replaySentStarter; // a live opponent's idle pose is not a whiff

    match.opponent.SetAction("NmlAtk5C", 16, 2);
    match.opponent.Set(kOffHitboxCount, 1);
    match.cpu.SetAction("CmnActBDash", 4, 2);
    frame(); // 5C missed the backdash
    match.cpu.SetAction("CmnActStand", 1, 3);
    match.opponent.Set(kOffHitboxCount, 0);
    match.opponent.Set(kOffActionTime, 35);
    frame();
    ok &= !st.replaySentStarter; // two frames remaining; nothing reaches in time

    match.opponent.SetAction("NmlAtk5C", 16, 3);
    match.opponent.Set(kOffHitboxCount, 1);
    match.cpu.SetAction("CmnActBDash", 4, 4);
    frame();
    match.cpu.SetAction("CmnActStand", 1, 5);
    match.opponent.Set(kOffHitboxCount, 0);
    match.opponent.Set(kOffActionTime, 17); // 20 real recovery frames
    const uint16_t firstInput = frame();
    const auto* route = st.replayDesired;
    const auto* move = route ? FindFighterPlan("rg")->Move(route->starter.c_str()) : nullptr;
    if (!move || !st.replaySentStarter || !route->FitsContact(120000, kCornerBoundX - 406645) || move->FramesToContact(5) > 20) {
        fputs("replay failed to take the positioned whiff punish\n", stderr);
        g_replayControl = {};
        return false;
    }
    if (move->motion == "N") ok &= firstInput == (RelDir(move->dir, false) | move->button);
    else {
        const std::string& motion = move->motion;
        for (size_t n = 0; n < motion.size(); ++n) {
            const uint16_t word = n == 0 ? firstInput : frame();
            ok &= word == (RelDir(motion[n] - '0', false) | (n + 1 == motion.size() ? move->button : 0));
        }
    }
    match.cpu.SetAction(move->state.c_str(), 1, 6);
    frame();
    ok &= !st.activeCombo;
    match.cpu.Set(kOffActionTime, move->startup);
    match.cpu.Set(kOffHitstop, 8);
    match.opponent.SetAction("CmnActDamageLv3", 1, 4);
    match.opponent.Set(kOffHitstun, 17);
    match.opponent.HitBy(move->state.c_str(), 1);
    frame();
    ok &= st.activeCombo == route && st.replayPlaying == route;
    printf("Live-opponent replay: 2F recovery waited; 20F recovery at dx=120000 -> %s (%dF startup), confirmed=%d\n",
           move->state.c_str(), move->startup, st.replayPlaying == route);
    g_replayControl = {};
    return ok;
}

// A queued route the confirm refuses (here: Overdrive at 80% Burst) is a
// skip, not a drop. The old counters reported it as DROPPED on step 1.
bool TestReplayRefusedRouteCountsSkipped() {
    const auto* plan = FindFighterPlan("tg");
    if (!plan) return false;
    const auto it = std::find_if(plan->combos.begin(), plan->combos.end(), [](const GeneratedCombo& c) {
        return c.starter == "NmlAtk2C" && c.target == 0 && !c.counter && !c.corner && FighterPlan::RouteUsesOD(c);
    });
    if (it == plan->combos.end()) return false;
    Match match("tg");
    SetUpDuel(match, 1, "rg", 100000);
    match.cpu.Set(kOffHeatMeter, 5000);
    match.cpu.Set(kOffOverdriveMeter, 80000);
    match.cpu.Set(kOffActiveFlowLocked, 1);
    match.Frame();
    auto& st = g_cpuState[1];
    g_replayControl = {};
    g_replayControl.enabled = true;
    st.replayNextIdx = static_cast<int>(it - plan->combos.begin());
    st.replayDesired = &*it;
    st.replaySentStarter = true;
    st.replayStartDistance = 100000;
    match.cpu.SetAction("NmlAtk2C", 15, 2);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffHitstun, 24);
    match.opponent.HitBy("NmlAtk2C", 1);
    const auto frame = [&]() { return EnhanceCpuInput(1, kGameModeTraining, kRoleModded, false, match.cpu.data, match.opponent.data, 5); };
    frame();
    frame();
    const bool ok = st.replaySkipped == 1 && st.replayDropped == 0 &&
        strstr(st.replayOutcome, "SKIPPED") != nullptr;
    if (!ok) fprintf(stderr, "refused route: skipped=%d dropped=%d outcome=%s\n", st.replaySkipped, st.replayDropped, st.replayOutcome);
    g_replayControl = {};
    return ok;
}

bool TestGroundStarterThatLeavesFloor() {
    Match match("rg");
    SetUpDuel(match, 0, "rg", 120000);
    match.cpu.SetAction("NmlAtk6D", 1, 2);
    DuelFrame(match, 0);
    match.cpu.Set(kOffPosY, 90000);
    match.cpu.Set(kOffActionTime, 20);
    DuelFrame(match, 0);
    if (g_cpuState[0].activeCombo) return false;
    match.cpu.Set(kOffActionTime, 21);
    match.cpu.Set(kOffHitstop, 8);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffHitstun, 17);
    match.opponent.HitBy("NmlAtk6D", 1);
    DuelFrame(match, 0);
    if (!g_cpuState[0].activeCombo) fputs("Ragna's grounded 6D lost its confirm after takeoff\n", stderr);
    return g_cpuState[0].activeCombo && g_cpuState[0].activeCombo->starter == "NmlAtk6D";
}

bool TestRagnaSweepReplay(bool right) {
    const auto* plan = FindFighterPlan("rg");
    const auto* route = plan ? plan->Combo("NmlAtk3C", 0, 0, false) : nullptr;
    if (!route || route->steps.size() != 3 || route->steps[0].state != "AntiAirC" ||
        route->steps[1].state != "AntiAir2nd" || route->steps[2].state != "AntiAir3rdTate") return false;
    const auto* dp = plan->Move("AntiAirC");
    if (!dp || !route->FitsContact(91466, kCornerBoundX)) return false;
    Match match("rg");
    SetUpDuel(match, 1, "rg", 91466);
    match.cpu.Set(kOffFacingLeft, !right);
    match.opponent.Set(kOffPosX, right ? 91466 : -91466);
    match.Frame();
    auto& st = g_cpuState[1];
    g_replayControl = {};
    g_replayControl.enabled = true;
    st.replayNextIdx = static_cast<int>(route - plan->combos.data());
    const auto frame = [&]() { return EnhanceCpuInput(1, kGameModeTraining, kRoleModded, false, match.cpu.data, match.opponent.data, 5); };
    uint16_t sweep = frame();
    if (sweep == RelDir(3, right) && !st.replaySentStarter) sweep = frame();
    bool ok = ExpectInput("in-range Ragna sweep", sweep, RelDir(3, right) | kBtnC);
    match.cpu.SetAction("NmlAtk3C", 12, 2);
    match.opponent.SetAction("CmnActFDownDown", 1, 2);
    match.opponent.Set(kOffHitstun, 40);
    match.opponent.HitBy("NmlAtk3C", 1);
    for (int stop = 12; stop >= 2; --stop) {
        match.cpu.Set(kOffHitstop, stop);
        match.opponent.Set(kOffHitstop, stop);
        const auto word = frame();
        if (stop == 4) ok &= ExpectInput("623C forward", word, RelDir(6, right));
        if (stop == 3) ok &= ExpectInput("623C down", word, 2);
        if (stop == 2) ok &= ExpectInput("623C final input", word, RelDir(3, right) | kBtnC);
    }
    ok &= st.stepPressDx[0] == 91466; // press-distance telemetry recorded
    // Replay the low 3C launch from the verifier. Deliver the finisher's hit
    // only if the move actually fits before the opponent reaches the floor.
    match.cpu.Set(kOffHitstop, 0);
    match.opponent.Set(kOffHitstop, 0);
    for (int f = 1; f <= dp->startup; ++f) {
        const int y = 13000 * f - 2000 * f * (f - 1) / 2; // documented hitstun gravity
        match.cpu.SetAction("AntiAirC", f, 3);
        match.opponent.Set(kOffPosY, (std::max)(0, y));
        if (f == dp->startup && ok && dp->InRange(91466) && y > 0 && y <= dp->reachY) {
            match.opponent.HitBy("AntiAirC", 2);
        }
        frame();
    }
    // Free Inferno Divider follow-ups: 236C (AntiAir2nd), then 214C
    // (AntiAir3rdTate). Each motion's first direction is queued on the
    // frame the previous step's hit lands, so walk the remaining dirs.
    frame();
    ok &= ExpectInput("236C follow-up final", frame(), RelDir(6, right) | kBtnC);
    match.cpu.SetAction("AntiAir2nd", 20, 4);
    match.opponent.HitBy("AntiAir2nd", 3);
    frame();
    ok &= ExpectInput("214C follow-up back", frame(), RelDir(1, right));
    ok &= ExpectInput("214D follow-up final", frame(), RelDir(4, right) | kBtnD);
    match.cpu.SetAction("AntiAir3rdTate", 10, 5);
    match.opponent.HitBy("AntiAir3rdTate", 4);
    frame();
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffPosY, 0);
    match.opponent.SetAction("CmnActFDownLoop", 1, 3);
    frame();
    printf("Ragna sweep replay dx=91466 facing %s: 3C > 623C, completed=%d dropped=%d no-confirm=%d\n",
           right ? "right" : "left", st.replayCompleted, st.replayDropped, st.replayWhiffed);
    ok &= st.replayCompleted == 1 && !st.replayDropped && !st.replayWhiffed;
    g_replayControl = {};
    return ok;
}

bool TestRagna6CLaunchConfirm(bool connects) {
    Match match("rg");
    SetUpDuel(match, 0, "rg", 120000);
    match.cpu.SetAction("NmlAtk6C", 20, 2);
    match.opponent.SetAction("CmnActDamageLv4", 1, 2);
    match.opponent.Set(kOffHitstun, 19);
    match.opponent.HitBy("NmlAtk6C", 1);
    bool ok = ExpectInput("wait for 6C's launcher after hit one", DuelFrame(match, 0), 5);
    const auto* combo = g_cpuState[0].activeCombo;
    if (!combo || combo->steps.empty() || combo->steps.front().state != "NmlAtk6D") {
        fprintf(stderr, "Ragna 6C expected 6D continuation, selected %s at dx=%d\n", combo && !combo->steps.empty() ? combo->steps.front().state.c_str() : "none", g_liveTel.dx);
        return false;
    }
    match.cpu.Set(kOffActionTime, 26);
    ok &= ExpectInput("the second active frame range alone isn't a confirm", DuelFrame(match, 0), 5);
    if (connects) {
        match.opponent.Set(kOffPosY, 38000);
        match.opponent.HitBy("NmlAtk6C", 2);
        ok &= ExpectInput("6D after 6C's actual launch", DuelFrame(match, 0), 6 | kBtnD);
    } else {
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.SetAction("CmnActStand", 1, 3);
        DuelFrame(match, 0);
        ok &= !g_cpuState[0].activeCombo;
    }
    return ok;
}

bool TestJumpTransitionAtLoggedHeight() {
    Match match("rg");
    match.cpu.SetAction("NmlAtk6A", 12, 1);
    match.opponent.SetAction("CmnActVDownDown", 1, 2);
    match.opponent.Set(kOffPosY, 180000);
    match.opponent.HitBy("NmlAtk6A", 1);
    match.Frame();
    GeneratedCombo route{};
    route.starter = "NmlAtk6A";
    route.steps = {{"FJump", "J", 9, 0, 11}, {"NmlAtkAIR5A", "N", 5, kBtnA, 1}};
    auto& st = g_cpuState[1];
    ClearActiveCombo(st);
    ClearMacro(st);
    st.activeCombo = &route;
    st.comboLastHitCount = 1;
    st.comboLastHitAction = 1;
    bool ok = ExpectInput("jump lead", match.Frame(), 5);
    ok &= ExpectInput("jump up-forward", match.Frame(), 9);
    match.cpu.SetAction("CmnActJumpPre", 1, 2);
    match.Frame();
    match.cpu.SetAction("_NEUTRAL", 1, 3);
    match.cpu.Set(kOffPosY, 60200);
    match.opponent.Set(kOffHitstun, 0); // airborne damage pose, not ukemi
    ok &= ExpectInput("air normal on observed takeoff", match.Frame(), 5 | kBtnA);
    ok &= st.activeCombo == &route && st.comboStepIdx == 1;
    match.opponent.Set(kOffPosY, 0);
    match.opponent.SetAction("CmnActFDownLoop", 1, 3);
    match.Frame();
    return ok && !st.activeCombo;
}

// The _NEUTRAL takeoff exemption exists for the first jump out of a grounded
// cancel. A second (air) jump must still see a real jump action before the
// loader presses the next air normal.
bool TestSecondJumpNeedsRealTakeoff() {
    Match match("rg");
    match.cpu.SetAction("NmlAtkAIR5A", 5, 1);
    match.cpu.Set(kOffPosY, 90000);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffPosY, 120000);
    match.opponent.HitBy("NmlAtkAIR5A", 3);
    match.Frame();
    GeneratedCombo route{};
    route.starter = "NmlAtk6A";
    route.steps = {{"FJump", "J", 9, 0, 1}, {"NmlAtkAIR5A", "N", 5, kBtnA, 1},
                   {"FJump", "J", 9, 0, 1}, {"NmlAtkAIR5B", "N", 5, kBtnB, 1}};
    auto& st = g_cpuState[1];
    ClearActiveCombo(st);
    ClearMacro(st);
    st.activeCombo = &route;
    st.comboStepIdx = 2;
    st.comboLastHitCount = 3;
    st.comboLastHitAction = 1;
    bool ok = ExpectInput("second jump lead-in", match.Frame(), 5);
    ok &= ExpectInput("second jump up-forward", match.Frame(), 9);
    // Same _NEUTRAL report that legitimately completes a first jump: here it
    // must not advance the step or press j.B. The jump macro may still emit
    // its final held 9 for one frame before the loader syncs.
    match.cpu.SetAction("_NEUTRAL", 1, 2);
    uint16_t out = match.Frame();
    if (out == 9) out = match.Frame();
    ok &= ExpectInput("second jump waits for real takeoff", out, 5);
    ok &= st.activeCombo == &route && st.comboStepIdx == 2;
    match.cpu.SetAction("CmnActAirJump", 1, 3);
    ok &= ExpectInput("air normal after real second takeoff", match.Frame(), 5 | kBtnB);
    ok &= st.activeCombo == &route && st.comboStepIdx == 3;
    ClearActiveCombo(st);
    return ok;
}

// Fresh wakeup against a committed, imminent grounded strike must answer
// with the invulnerable reversal; expired windows, far-off startups and
// command throws must not draw it.
bool TestWakeupReversal() {
    auto setup = [](Match& match) {
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffPosX, 150000);
        match.cpu.Set(kOffBlockstun, 0);
        match.cpu.Set(kOffHitstun, 0);
    };
    bool ok = true;
    {   // Meaty 5C (13F startup) at frame 10 on the first actionable frame.
        Match match("rg");
        setup(match);
        match.cpu.SetAction("CmnActBDownLoop", 4, 1);
        match.opponent.SetAction("CmnActStand", 5, 1);
        match.Frame();
        match.cpu.SetAction("CmnActStand", 1, 2);
        match.opponent.SetAction("NmlAtk5C", 10, 2);
        match.Frame();
        ok &= EqualsA(g_liveTel.lastMode, "WAKEUP REVERSAL");
        if (!ok) fprintf(stderr, "wakeup vs imminent strike: mode=%s\n", g_liveTel.lastMode);
    }
    {   // Same strike arriving after the fresh-wakeup window: no reversal.
        Match match("rg");
        setup(match);
        match.cpu.SetAction("CmnActBDownLoop", 4, 1);
        match.opponent.SetAction("CmnActStand", 5, 1);
        match.Frame();
        for (int f = 0; f < 5; ++f) {
            match.cpu.SetAction("CmnActStand", 1, 2 + f);
            match.Frame();
        }
        match.cpu.SetAction("CmnActStand", 1, 9);
        match.opponent.SetAction("NmlAtk5C", 10, 3);
        match.Frame();
        ok &= !EqualsA(g_liveTel.lastMode, "WAKEUP REVERSAL");
    }
    {   // Strike still 21F from active: handled as a normal interrupt/guard.
        Match match("rg");
        setup(match);
        match.cpu.SetAction("CmnActBDownLoop", 4, 1);
        match.opponent.SetAction("CmnActStand", 5, 1);
        match.Frame();
        match.cpu.SetAction("CmnActStand", 1, 2);
        match.opponent.SetAction("NmlAtk6B", 2, 2); // 24F startup, frame 2
        match.Frame();
        ok &= !EqualsA(g_liveTel.lastMode, "WAKEUP REVERSAL");
    }
    {   // Command throw: DP is excluded (jump evade owns this case).
        Match match("rg");
        setup(match);
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "tg");
        match.cpu.SetAction("CmnActBDownLoop", 4, 1);
        match.opponent.SetAction("CmnActStand", 5, 1);
        match.Frame();
        match.cpu.SetAction("CmnActStand", 1, 2);
        match.opponent.SetAction("CommandThrow", 3, 2); // Tager 6F 360
        match.Frame();
        ok &= !EqualsA(g_liveTel.lastMode, "WAKEUP REVERSAL");
    }
    return ok;
}

// Picker sanity on synthetic plans: Combo() is damage-first (never pays
// Heat for less damage), and a knockdown salvage only wins within the
// same damage tolerance SelectCombo uses.
bool TestPickerDamageDiscipline() {
    FighterPlan plan;
    auto mkMove = [](const char* state, int damage, int startup, bool hkd) {
        FighterMove m{};
        m.state = state;
        m.damage = damage;
        m.startup = startup;
        m.isHKD = hkd;
        m.dir = 5;
        m.button = 64;
        m.reach = 300000;
        return m;
    };
    FighterMove from = mkMove("NmlAtk5B", 600, 9, false);
    from.hitCancels = {"NmlAtk5C", "NmlAtk6C"};
    plan.moves[from.state] = from;
    plan.moves["NmlAtk5C"] = mkMove("NmlAtk5C", 300, 10, true);
    plan.moves["NmlAtk6C"] = mkMove("NmlAtk6C", 1200, 12, false);
    bool ok = true;
    const FighterMove* ender = plan.HitCancelEnder(from, 100000, 20, false);
    ok &= ender && ender->state == "NmlAtk6C"; // 300dmg HKD must not beat 1200dmg
    plan.moves["NmlAtk5C"] = mkMove("NmlAtk5C", 1150, 10, true);
    ender = plan.HitCancelEnder(from, 100000, 20, false);
    ok &= ender && ender->state == "NmlAtk5C"; // within 120 tolerance: HKD wins

    auto mkCombo = [](const char* starter, int heat, int damage) {
        GeneratedCombo c{};
        c.starter = starter;
        c.heat = heat;
        c.damage = damage;
        return c;
    };
    plan.combos = {mkCombo("S", 0, 3000), mkCombo("S", 50, 2500),
                   mkCombo("T", 0, 3000), mkCombo("T", 50, 3500)};
    const auto* s = plan.Combo("S", 0, 5000);
    ok &= s && s->heat == 0;  // paid tier deals less: never spend
    const auto* t = plan.Combo("T", 0, 5000);
    ok &= t && t->heat == 50; // paid tier deals more: cash in

    // SelectCombo: marginal paid gains conserve Heat; lethal or near-cap Heat
    // spends it; cheaper paid tier within tolerance wins; OD is conserved unless lethal.
    plan.combos = {mkCombo("S", 0, 3000), mkCombo("S", 50, 3100)};
    const auto* sel = plan.SelectCombo("S", 0, 5000, 100000, false, true, true, false);
    ok &= sel && sel->heat == 0;
    sel = plan.SelectCombo("S", 0, 5000, 2900, false, true, true, false);
    ok &= sel && sel->heat == 50; // paid alone kills (3100 >= 2900+120 > 3000)
    plan.combos = {mkCombo("S", 0, 3000), mkCombo("S", 50, 3250)};
    sel = plan.SelectCombo("S", 0, 5000, 100000, false, true, true, false);
    ok &= sel && sel->heat == 0; // +250 at 50% Heat is conserved
    sel = plan.SelectCombo("S", 0, 9000, 100000, false, true, true, false);
    ok &= sel && sel->heat == 50; // near-cap Heat (>=85%) cashes in +250
    plan.combos = {mkCombo("S", 0, 3000), mkCombo("S", 25, 3550), mkCombo("S", 50, 3600)};
    sel = plan.SelectCombo("S", 0, 5000, 100000, false, true, true, false);
    ok &= sel && sel->heat == 25; // 25H within tolerance of 50H: spend less
    // OD route conservation: +160 dmg at full HP must conserve OD, but lethal takes OD.
    GeneratedCombo odRoute = mkCombo("S", 50, 3660);
    ComboStep odStep{};
    odStep.state = "Overdrive";
    odStep.motion = "OD";
    odStep.dir = 5;
    odStep.button = 240;
    odStep.minFrame = 1;
    odRoute.steps.push_back(odStep);
    plan.combos = {mkCombo("S", 50, 3500), odRoute};
    sel = plan.SelectCombo("S", 0, 5000, 10000, false, true, true, false);
    ok &= sel && !FighterPlan::RouteUsesOD(*sel); // conserve OD for +160 at 10k HP
    sel = plan.SelectCombo("S", 0, 5000, 3500, false, true, true, false);
    ok &= sel && FighterPlan::RouteUsesOD(*sel);  // spend OD when it alone kills (3660 >= 3620 > 3500)
    if (!ok) fprintf(stderr, "picker discipline failed\n");
    return ok;
}

// A fast-descending opponent whose only in-range anti-airs are too slow
// for the intercept deadline must be guarded, not AA'd into a whiff.
bool TestAntiAirDeadline() {
    Match match("rg");
    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
    match.cpu.SetAction("CmnActStand", 5, 1);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffPosX, 150000);
    match.opponent.Set(kOffPosY, 400000);
    match.opponent.SetAction("CmnActJump", 5, 1);
    match.Frame();
    match.opponent.Set(kOffPosY, 300000); // -100000/frame descent, deadline 8F
    match.opponent.SetAction("CmnActJump", 6, 1);
    const uint16_t out = match.Frame();
    const bool ok = !EqualsA(g_liveTel.lastMode, "ATTACK FIRST: ANTI-AIR") && !IsAttackButton(out);
    if (!ok) fprintf(stderr, "late anti-air pressed: mode=%s out=%u\n", g_liveTel.lastMode, out);
    return ok;
}

bool TestPositionedWhiffPunish(int slot) {
    bool ok = true;
    const auto* plan = FindFighterPlan("rg");
    {
        Match match("rg");
        SetUpDuel(match, slot, "rg", 310000);
        match.opponent.SetAction("NmlAtk3C", 14, 2);
        match.opponent.Set(kOffHitboxCount, 1);
        ok &= !IsAttackButton(DuelFrame(match, slot)) && EqualsA(g_liveTel.lastMode, "SPACE: WAIT FOR WHIFF");
        match.opponent.Set(kOffActionTime, 15);
        match.opponent.Set(kOffHitboxCount, 0);
        ok &= IsAttackButton(DuelFrame(match, slot)) && EqualsA(g_liveTel.lastMode, "WHIFF PUNISH");
    }
    for (int retreat : {0, 16000}) {
        Match match("rg");
        SetUpDuel(match, slot, "rg", 406645 - retreat);
        match.opponent.SetAction("NmlAtk5C", 16, 2);
        match.opponent.Set(kOffHitboxCount, 1);
        DuelFrame(match, slot);
        match.opponent.Set(kOffPosX, slot == 0 ? 406645 : -406645);
        match.opponent.Set(kOffActionTime, 17);
        match.opponent.Set(kOffHitboxCount, 0);
        const auto input = DuelFrame(match, slot);
        if (IsAttackButton(input) != (retreat == 0)) {
            fprintf(stderr, "whiff punish at dx=406645 retreat=%d: input=%u (%s)\n", retreat, input, g_liveTel.lastMode);
            ok = false;
        }
    }
    for (int window : {7, 19}) {
        Match match("rg");
        SetUpDuel(match, slot, "rg", 300000);
        match.opponent.SetAction("NmlAtk5C", 16, 2);
        match.opponent.Set(kOffHitboxCount, 1);
        DuelFrame(match, slot);
        if (window == 19) QueueDash(g_cpuState[slot], slot == 0);
        match.opponent.SetAction("NmlAtk5C", 37 - window, 2);
        match.opponent.Set(kOffHitboxCount, 0);
        const auto input = DuelFrame(match, slot);
        if (window == 7) {
            if (IsAttackButton(input)) { fputs("swung at 300000 with only seven recovery frames\n", stderr); ok = false; }
        } else {
            bool fits = false;
            for (const auto& entry : plan->moves) {
                const auto& m = entry.second;
                if (!m.isAir && m.motion == "N" && (m.dir | m.button) == input && m.InRange(300000) && m.startup <= window) fits = true;
            }
            if (!fits || !EqualsA(g_liveTel.lastMode, "WHIFF PUNISH")) { fputs("pending dash took priority over reachable whiff punish\n", stderr); ok = false; }
        }
    }
    return ok;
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

    const auto* withoutCounter = plan.SelectCombo("NmlAtk6B", 0, 0, 100000, false,
                                                 false, true, false);
    const auto* withCounter = plan.SelectCombo("NmlAtk6B", 0, 0, 100000, false,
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
        if (plan->combos[i].target == 0 && !plan->combos[i].counter) {
            const auto* sm = plan->Move(plan->combos[i].starter.c_str());
            if (sm && sm->motion == "N") { expected = &plan->combos[i]; expectedIdx = static_cast<int>(i); break; }
        }
    }
    if (!expected || expected->counter) return false;
    const FighterMove* starterMove = plan->Move(expected->starter.c_str());
    if (!starterMove || starterMove->motion != "N") return false;

    g_replayControl.enabled = false;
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
    int oppX = expected->nominalContact ? expected->nominalContact : 50000;
    const int spacing = (std::min)(120000, starterMove->reach * 3 / 4);
    if (spacing >= expected->minContact && (expected->maxContact == 0 || spacing <= expected->maxContact)) oppX = spacing;
    match.opponent.Set(kOffPosX, oppX);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffBlockstun, 0);
    match.opponent.SetAction("CmnActStand", 10, 1);
    match.Frame(); // absorb the plan-change reset before queueing our route
    g_cpuState[1].lastInput = 5;
    g_replayControl.enabled = true;
    g_cpuState[1].replayNextIdx = expectedIdx;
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

bool TestSmartCpuUpgrades() {
    bool ok = true;

    // 1. Instant Block unlocks punishes on -5F moves (Ragna 5C: startup 13, lastActive 16, lastFrame 36, onBlock -5).
    {
        Match match("rg");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActStand", 5, 1);
        match.cpu.Set(kOffActiveFlowPoints, 1000);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 200000);
        match.opponent.SetAction("NmlAtk5C", 8, 1);
        match.Frame(); // initial guard
        match.opponent.Set(kOffActionTime, 9); // startup - 4 -> IB prime
        ok &= ExpectInput("IB prime before 5C", match.Frame(), 2);
        match.opponent.Set(kOffActionTime, 10); // re-guard
        match.Frame();
        // Contact with IB (+750p Flow, shorter blockstun ending on frame 25 -> 12F remaining recovery!)
        match.opponent.Set(kOffActionTime, 13);
        match.opponent.Set(kOffHitboxCount, 1);
        match.cpu.SetAction("CmnActCrouchGuard", 1, 2);
        match.cpu.Set(kOffBlockstun, 8);
        match.cpu.Set(kOffActiveFlowPoints, 1750);
        match.Frame();
        match.opponent.Set(kOffActionTime, 25);
        match.opponent.Set(kOffHitboxCount, 0);
        match.cpu.Set(kOffBlockstun, 0);
        const uint16_t punish = match.Frame();
        if (!IsAttackButton(punish) || !EqualsA(g_liveTel.lastMode, "BLOCK PUNISH")) {
            fprintf(stderr, "IB punish on -5F 5C failed: out=%u mode=%s\n", punish, g_liveTel.lastMode);
            ok = false;
        }
    }

    // 2. Do NOT Barrier-Pushback heavily unsafe non-cancellable moves (-12 MidAssault) after 3 defended hits.
    {
        Match match("rg");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActCrouchGuard", 1, 1);
        match.cpu.Set(kOffBarrier, 10000);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 140000);
        match.Frame();
        g_cpuState[1].defendedHits = 3;
        match.opponent.SetAction("MidAssault", 22, 2);
        match.opponent.Set(kOffHitboxCount, 1);
        match.cpu.Set(kOffBlockstun, 10);
        const uint16_t out = match.Frame();
        if ((out & kBtnBarrier) != 0) {
            fprintf(stderr, "Barrier pushed back unsafe -12 MidAssault: out=%u mode=%s\n", out, g_liveTel.lastMode);
            ok = false;
        }
    }

    // 3. Dash-in punish on a big whiff (24F recovery) far outside normal reach.
    {
        Match match("rg");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActStand", 5, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 550000);
        match.opponent.SetAction("NmlAtk5C", 16, 2);
        match.opponent.Set(kOffHitboxCount, 1);
        match.Frame();
        match.opponent.Set(kOffActionTime, 17); // 20F recovery left, far outside reach
        match.opponent.Set(kOffHitboxCount, 0);
        match.Frame();
        if (!EqualsA(g_liveTel.lastMode, "PUNISH: DASH INTO RANGE")) {
            fprintf(stderr, "expected dash-in whiff punish, got mode=%s\n", g_liveTel.lastMode);
            ok = false;
        }
    }

    // 4. Safe special blockstring cancel (Es 5C -7 on block -> 236A/236B safe projectile special).
    {
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("NmlAtk5C", 12, 1);
        match.cpu.Set(kOffHitstop, 0);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 340000);
        match.opponent.Set(kOffBlockstun, 14);
        match.opponent.SetAction("CmnActStandGuard", 1, 1);
        match.Frame();
        if (!EqualsA(g_liveTel.lastMode, "PRESSURE: SAFE SPECIAL")) {
            fprintf(stderr, "Es 5C blockstring did not cancel into safe special: mode=%s\n", g_liveTel.lastMode);
            ok = false;
        }
    }

    // 5. Corner-aware Back-Throw switches sides when CPU itself is cornered.
    {
        Match match("rg");
        match.cpu.Set(kOffPosX, -kCornerBoundX);
        match.cpu.Set(kOffFacingLeft, 0);
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffPosX, -kCornerBoundX + 120000);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.SetAction("CmnActStandGuard", 10, 1);
        const uint16_t out = match.Frame();
        ok &= ExpectInput("Back-throw out of own corner", out, static_cast<uint16_t>(4 | kBtnThrow));
        if (!EqualsA(g_liveTel.lastMode, "BACK THROW TO CORNER")) {
            fprintf(stderr, "expected back-throw label, got mode=%s\n", g_liveTel.lastMode);
            ok = false;
        }
    }

    // 6. Defensive Wakeup Overdrive reversal for character without meterless DP (Amane at 0 Heat, 100% OD).
    {
        Match match("am");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.Set(kOffHeatMeter, 0);
        match.cpu.Set(kOffOverdriveMeter, 100000);
        match.cpu.Set(kOffCurrentHP, 4500);
        match.cpu.Set(kOffMaxHP, 10000);
        match.cpu.SetAction("CmnActBDownLoop", 4, 1);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffPosX, 150000);
        match.opponent.SetAction("CmnActStand", 5, 1);
        match.Frame();
        match.cpu.SetAction("CmnActStand", 1, 2);
        match.opponent.SetAction("NmlAtk5C", 10, 2);
        const uint16_t out = match.Frame();
        ok &= ExpectInput("Wakeup Overdrive reversal without DP", out, static_cast<uint16_t>(5 | kBtnBurstOD));
        if (!EqualsA(g_liveTel.lastMode, "WAKEUP OVERDRIVE")) {
            fprintf(stderr, "expected WAKEUP OVERDRIVE, got mode=%s\n", g_liveTel.lastMode);
            ok = false;
        }
    }

    // 7. Emergency Survival Blue Burst at lethal HP (<12%, <=1200) even while building Active Flow.
    {
        Match match("rg");
        match.cpu.Set(kOffCurrentHP, 900);
        match.cpu.Set(kOffMaxHP, 11000);
        match.cpu.Set(kOffOverdriveMeter, 100000);
        match.cpu.Set(kOffHitstun, 20);
        match.cpu.Set(kOffHitCount, 4);
        match.cpu.Set(kOffComboDamage, 2500);
        match.cpu.Set(kOffActiveFlowPoints, 5000);
        match.cpu.Set(kOffActiveFlowTimer, 0);
        match.cpu.Set(kOffActiveFlowLocked, 0);
        match.cpu.SetAction("CmnActDamageLv3", 4, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffTypeOfAttack, 2);
        match.opponent.Set(kOffPosX, 150000);
        match.opponent.SetAction("Assault", 8, 1);
        ok &= ExpectInput("Emergency survival Blue Burst at lethal HP", match.Frame(), static_cast<uint16_t>(5 | kBtnBurstOD));
    }

    // 8. Expiring Overdrive Exceed Accel cashout (OD timer <= 30, Flow already active, non-lethal HP).
    {
        Match match("rg");
        match.cpu.Set(kOffOverdriveTimeleft, 20);
        match.cpu.Set(kOffActiveFlowTimer, 400);
        match.cpu.SetAction("NmlAtk5B", 8, 1);
        match.cpu.Set(kOffHitstop, 1);
        match.opponent.Set(kOffCurrentHP, 5000);
        match.opponent.Set(kOffPosX, 150000);
        match.opponent.Set(kOffHitstun, 22);
        match.opponent.SetAction("CmnActDamageLv3", 1, 2);
        match.opponent.HitBy("NmlAtk5B", 1);
        const uint16_t out = match.Frame();
        ok &= ExpectInput("Expiring OD Exceed Accel cashout", out, static_cast<uint16_t>(5 | kBtnBurstOD));
        if (!EqualsA(g_liveTel.lastMode, "OD CASHOUT: EXCEED ACCEL")) {
            fprintf(stderr, "expected OD CASHOUT: EXCEED ACCEL, got mode=%s\n", g_liveTel.lastMode);
            ok = false;
        }
    }

    // 9. Adaptive Okizeme: against a wakeup masher, choose a fast anti-mash meaty instead of slow 24F 6B overhead.
    {
        Match match("rg");
        match.cpu.SetAction("CmnActStand", 5, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 140000);
        match.opponent.SetAction("CmnActStandUp", 10, 1);
        match.Frame();
        g_cpuState[1].oppWakeupMashes = 2;
        g_cpuState[1].oppWakeupCalm = 0;
        g_cpuState[1].neutralPokeCooldown = 0;
        g_cpuState[1].flowMixupCooldown = 0;
        g_cpuState[1].lastInput = 5;
        const uint16_t out = match.Frame();
        if (!IsAttackButton(out) || !EqualsA(g_liveTel.lastMode, "OKI: ANTI-MASH MEATY")) {
            fprintf(stderr, "expected OKI: ANTI-MASH MEATY vs wakeup masher, got out=%u mode=%s\n", out, g_liveTel.lastMode);
            ok = false;
        }
    }

    // 10. Air combat: Air hit-confirm chain (j.B -> j.C), Air Throw, and velocity-projected Anti-Air.
    {
        // 10a. Air hit-confirm chain (Ragna j.5B -> j.5C)
        Match match("rg");
        match.cpu.Set(kOffPosY, 120000);
        match.cpu.SetAction("NmlAtkAIR5B", 10, 1);
        match.cpu.Set(kOffHitstop, 1);
        match.opponent.Set(kOffPosX, 130000);
        match.opponent.Set(kOffPosY, 110000);
        match.opponent.Set(kOffHitstun, 20);
        match.opponent.SetAction("CmnActAirDamage", 1, 2);
        match.opponent.HitBy("NmlAtkAIR5B", 1);
        const uint16_t out = match.Frame();
        if (!IsAttackButton(out) || !EqualsA(g_liveTel.lastMode, "AIR HIT CANCEL")) {
            fprintf(stderr, "expected AIR HIT CANCEL on j.B hit, got out=%u mode=%s\n", out, g_liveTel.lastMode);
            ok = false;
        }
    }
    {
        // 10b. Air Throw against close airborne opponent
        Match match("rg");
        match.cpu.Set(kOffPosY, 120000);
        match.cpu.SetAction("CmnActJump", 5, 1);
        match.opponent.Set(kOffPosX, 120000);
        match.opponent.Set(kOffPosY, 120000);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.SetAction("CmnActJump", 5, 1);
        const uint16_t out = match.Frame();
        ok &= ExpectInput("Air Throw vs close airborne opponent", out, static_cast<uint16_t>(5 | kBtnThrow));
        if (!EqualsA(g_liveTel.lastMode, "AIR THROW")) {
            fprintf(stderr, "expected AIR THROW, got mode=%s\n", g_liveTel.lastMode);
            ok = false;
        }
    }
    {
        // 10c. Velocity-projected Anti-Air intercepts fast incoming air-dasher outside all static AA reaches
        Match match("rg");
        const auto* rgPlan = FindFighterPlan("rg");
        const auto* aa5D = rgPlan ? rgPlan->Move("NmlAtk5D") : nullptr;
        if (!aa5D) return false;
        match.cpu.SetAction("CmnActStand", 5, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosY, 250000);
        match.opponent.Set(kOffPosX, aa5D->reach + 55000);
        match.opponent.SetAction("CmnActAirFDash", 2, 1);
        match.Frame();
        match.opponent.Set(kOffPosX, aa5D->reach + 40000); // closingSpeed = +15000/F -> inside 5D reach in 3F!
        match.opponent.SetAction("CmnActAirFDash", 3, 1);
        const uint16_t out = match.Frame();
        if (!IsAttackButton(out) || !EqualsA(g_liveTel.lastMode, "ATTACK FIRST: ANTI-AIR")) {
            fprintf(stderr, "expected pre-emptive velocity-projected anti-air, got out=%u mode=%s\n", out, g_liveTel.lastMode);
            ok = false;
        }
    }

    printf("Smart CPU AI upgrades (IB punish, safe special cancels, OD/burst, oki, air): %s\n", ok ? "PASS" : "FAIL");
    return ok;
}

bool TestEsAndRosterStrengthUpgrades() {
    bool ok = true;

    // 1. Es chains 5A -> B/C normal on block (no longer drops blockstrings because 5B/2B/5C are -7..-9!).
    {
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("NmlAtk5A", 7, 1);
        match.cpu.Set(kOffHitstop, 0);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 130000);
        match.opponent.Set(kOffBlockstun, 12);
        match.opponent.SetAction("CmnActCrouchGuard", 1, 1);
        const uint16_t out = match.Frame();
        if (!IsAttackButton(out) || !EqualsA(g_liveTel.lastMode, "BLOCK CANCEL")) {
            fprintf(stderr, "Es 5A failed to gatling into B/C normal on block: out=%u mode=%s\n", out, g_liveTel.lastMode);
            ok = false;
        }
    }

    // 2. Es tip-range 5C hit (dx=360k, outside 222k combo maxContact) cancels into Assault (214C) instead of stopping!
    {
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("NmlAtk5C", 13, 1);
        match.cpu.Set(kOffHitstop, 1);
        match.opponent.Set(kOffPosX, 360000);
        match.opponent.Set(kOffHitstun, 22);
        match.opponent.SetAction("CmnActDamageLv3", 1, 2);
        match.opponent.HitBy("NmlAtk5C", 1);
        match.Frame();
        if (!EqualsA(g_liveTel.lastMode, "HIT CANCEL: SPECIAL")) {
            fprintf(stderr, "Es tip-range 5C did not cancel into special ender: mode=%s\n", g_liveTel.lastMode);
            ok = false;
        }
    }

    // 3. Es 6A overhead hit converts into follow-up normal/special instead of stopping at 650 dmg!
    {
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("NmlAtk6A", 27, 1);
        match.cpu.Set(kOffHitstop, 1);
        match.opponent.Set(kOffPosX, 140000);
        match.opponent.Set(kOffHitstun, 22);
        match.opponent.SetAction("CmnActDamageLv3", 1, 2);
        match.opponent.HitBy("NmlAtk6A", 1);
        const uint16_t out = match.Frame();
        if (!IsAttackButton(out) && !EqualsA(g_liveTel.lastMode, "HIT CANCEL: SPECIAL") &&
            !EqualsA(g_liveTel.lastMode, "COMBO STEP") && !EqualsA(g_liveTel.lastMode, "HIT CANCEL")) {
            fprintf(stderr, "Es 6A overhead hit failed to convert: out=%u mode=%s\n", out, g_liveTel.lastMode);
            ok = false;
        }
    }

    // 4. Es close-mid neutral (dx=200k) chooses fast 8F 5B over slow 12F 5C, while tip range (dx=380k) chooses 5C!
    {
        const FighterPlan* esPlan = FindFighterPlan("es");
        if (!esPlan) return false;
        const FighterMove* closePick = esPlan->Starter(200000, 18, false, 0, true);
        const FighterMove* tipPick = esPlan->Starter(380000, 18, false, 0, true);
        if (!closePick || closePick->state != "NmlAtk5B") {
            fprintf(stderr, "Es close-mid Starter picked %s instead of NmlAtk5B\n", closePick ? closePick->state.c_str() : "(null)");
            ok = false;
        }
        if (!tipPick || tipPick->state != "NmlAtk5C") {
            fprintf(stderr, "Es tip-range Starter picked %s instead of NmlAtk5C\n", tipPick ? tipPick->state.c_str() : "(null)");
            ok = false;
        }
    }

    // 5. Es throws mid-long fireballs (dx=550k) and uses proactive IAD jump-in vs mid-range blocker (dx=280k).
    {
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 550000);
        match.opponent.SetAction("CmnActStand", 10, 1);
        match.Frame();
        if (!EqualsA(g_liveTel.lastMode, "NEUTRAL: PROJECTILE COVER")) {
            fprintf(stderr, "Es failed to throw mid-long fireball at dx=550k: mode=%s\n", g_liveTel.lastMode);
            ok = false;
        }
    }
    {
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 280000);
        match.opponent.SetAction("CmnActStandGuard", 10, 1);
        g_cpuState[1].enemyGuardMeter = 2;
        const uint16_t out = match.Frame();
        if (out != 9 || !EqualsA(g_liveTel.lastMode, "MIXUP: IAD JUMP-IN")) {
            fprintf(stderr, "Es failed proactive IAD jump-in at dx=280k vs blocker: out=%u mode=%s\n", out, g_liveTel.lastMode);
            ok = false;
        }
    }

    // 6. Pre-guard closes standing-neutral hole when opponent starts an un-interruptible invuln DP.
    {
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 170000);
        match.opponent.SetAction("AntiAirC", 1, 2); // Invuln DP frame 1 (before startup-5)
        const uint16_t out = match.Frame();
        if (out != 1 && out != 4) {
            fprintf(stderr, "Es stood neutral instead of pre-guarding frame-1 DP: out=%u mode=%s\n", out, g_liveTel.lastMode);
            ok = false;
        }
    }

    // 7. Anti-air Ragna Blood Scythe (JumpAssault 37F & AirJumpAssault 21F) cleanly in time!
    {
        // 7a. Grounded Blood Scythe mid-air at mid-range (dx=290k, y=220k, frame 14 -> Es 6B anti-air!)
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 290000);
        match.opponent.Set(kOffPosY, 220000);
        match.opponent.SetAction("JumpAssault", 14, 2);
        const uint16_t out = match.Frame();
        if (!IsAttackButton(out) || !EqualsA(g_liveTel.lastMode, "ATTACK FIRST: ANTI-AIR")) {
            fprintf(stderr, "Es failed to anti-air mid-range Blood Scythe (JumpAssault): out=%u mode=%s\n", out, g_liveTel.lastMode);
            ok = false;
        }
    }
    {
        // 7b. Grounded Blood Scythe during low takeoff dead zone (dx=140k, y=20k, frame 9 -> Es 2C anti-air!)
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 140000);
        match.opponent.Set(kOffPosY, 20000);
        match.opponent.SetAction("JumpAssault", 9, 2);
        const uint16_t out = match.Frame();
        if (!IsAttackButton(out) || !EqualsA(g_liveTel.lastMode, "ATTACK FIRST: ANTI-AIR")) {
            fprintf(stderr, "Es failed to anti-air takeoff Blood Scythe (y=20k): out=%u mode=%s\n", out, g_liveTel.lastMode);
            ok = false;
        }
    }
    {
        // 7c. Air Blood Scythe (AirJumpAssault 21F, dx=145k, y=200k, frame 6 -> Es 2C anti-air!)
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 145000);
        match.opponent.Set(kOffPosY, 200000);
        match.opponent.SetAction("AirJumpAssault", 6, 2);
        const uint16_t out = match.Frame();
        if (!IsAttackButton(out) || !EqualsA(g_liveTel.lastMode, "ATTACK FIRST: ANTI-AIR")) {
            fprintf(stderr, "Es failed to anti-air Air Blood Scythe: out=%u mode=%s\n", out, g_liveTel.lastMode);
            ok = false;
        }
    }
    {
        // 7d. Late-startup Blood Scythe (frame 30 of 37 -> only 6F left, too late for 10F 2C -> invuln 623C DP!)
        Match match("es");
        strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "rg");
        match.cpu.SetAction("CmnActStand", 10, 1);
        match.opponent.Set(kOffHitstun, 0);
        match.opponent.Set(kOffHitCount, 0);
        match.opponent.Set(kOffPosX, 220000);
        match.opponent.Set(kOffPosY, 200000);
        match.opponent.SetAction("JumpAssault", 30, 2);
        match.Frame();
        if (!EqualsA(g_liveTel.lastMode, "ATTACK FIRST: ANTI-AIR DP")) {
            fprintf(stderr, "Es failed late invuln DP anti-air vs Blood Scythe: mode=%s\n", g_liveTel.lastMode);
            ok = false;
        }
    }

    printf("Es & roster strength upgrades (blockstrings, tip confirms, 6A, zoning, IAD, pre-guard): %s\n", ok ? "PASS" : "FAIL");
    return ok;
}

} // namespace

bool TestEngineDataAndBBScriptClosures() {
    // 1. Verify BBCF.exe-proven BBScript tags & derived frame data on Es's plan.
    {
        const FighterPlan* es = FindFighterPlan("es");
        if (!es) {
            fprintf(stderr, "es plan missing for BBScript closure test\n");
            return false;
        }
        const FighterMove* mv2A = es->Move("NmlAtk2A");
        const FighterMove* mv6A = es->Move("NmlAtk6A");
        const FighterMove* mv2C = es->Move("NmlAtk2C");
        const FighterMove* mv6B = es->Move("NmlAtk6B");
        const FighterMove* mv5D = es->Move("NmlAtk5D");
        const FighterMove* mvChage = es->Move("Chage");
        const FighterMove* mvUlt = es->Move("UltimateAssault");
        if (!mv2A || mv2A->onBlock == 999 || mv2A->onBlock < -2 || mv2A->onBlock > 2 || mv2A->isAirUnblock) {
            fprintf(stderr, "es 2A failed BBScript blockstun/air-attr closure: ob=%d airunblock=%d\n",
                    mv2A ? mv2A->onBlock : 999, mv2A ? (int)mv2A->isAirUnblock : -1);
            return false;
        }
        if (!mv6A || !mv6A->isFootInv || mv6A->isInvuln || !es->Combo("NmlAtk6A", false, 0)) {
            fprintf(stderr, "es 6A failed footinv/HKD-cancel combo closure\n");
            return false;
        }
        if (!mv2C || !mv2C->isHeadInv || mv2C->isInvuln || !mv6B || !mv6B->isHeadInv || mv6B->isInvuln) {
            fprintf(stderr, "es 2C/6B failed headinv (non-full-invuln) closure\n");
            return false;
        }
        if (!mv5D || !mv5D->spawnsDelayedHit) {
            fprintf(stderr, "es 5D failed delayed EA-crest closure\n");
            return false;
        }
        if (!mvChage || mvChage->buffsSlot != 31) {
            fprintf(stderr, "es Chage failed buff:31 closure\n");
            return false;
        }
        if (!mvUlt || !mvUlt->ignoresBurst || !mvUlt->dealsChip) {
            fprintf(stderr, "es UltimateAssault failed noburst/chip closure\n");
            return false;
        }
    }

    // 2. Live GuardPoint (CharData+0x99C > 0, BBCF.exe 0x573eca): never swing strikes into
    //    active GuardPoint; throw through it when in throw range!
    {
        Match m("es");
        strcpy_s(reinterpret_cast<char*>(m.opponent.data + kOffCharAbbr), 4, "tg");
        m.cpu.Set(kOffPosX, 0);
        m.opponent.Set(kOffPosX, 130000);
        m.opponent.Set(kOffHitstun, 0);
        m.opponent.Set(kOffBlockstun, 0);
        m.opponent.Set(kOffGuardPoint, 1);
        m.cpu.SetAction("CmnActStand", 20, 1);
        m.opponent.SetAction("CmnActStand", 10, 4);
        const uint16_t word = m.Frame();
        if ((word & kBtnThrow) != kBtnThrow) {
            fprintf(stderr, "expected throw through live GuardPoint (0x99C), got %u (%s)\n",
                    word, g_liveTel.lastMode);
            return false;
        }
        // Outside throw range, never swing a strike into GuardPoint!
        Match mFar("es");
        strcpy_s(reinterpret_cast<char*>(mFar.opponent.data + kOffCharAbbr), 4, "tg");
        mFar.cpu.Set(kOffPosX, 0);
        mFar.opponent.Set(kOffPosX, 260000);
        mFar.opponent.Set(kOffHitstun, 0);
        mFar.opponent.Set(kOffBlockstun, 0);
        mFar.opponent.Set(kOffGuardPoint, 1);
        mFar.cpu.SetAction("CmnActStand", 20, 1);
        mFar.opponent.SetAction("CmnActStand", 10, 4);
        const uint16_t farWord = mFar.Frame();
        if (IsAttackButton(farWord)) {
            fprintf(stderr, "swung strike into live GuardPoint (0x99C) at mid-range: %u (%s)\n",
                    farWord, g_liveTel.lastMode);
            return false;
        }
    }

    // 3. Live AttackIgnoresBurst (CharData+0x4F8 != 0, BBCF.exe 0x58e820): never waste Blue Burst!
    {
        Match m("es");
        m.cpu.Set(kOffPosX, 0);
        m.opponent.Set(kOffPosX, 120000);
        m.cpu.Set(kOffCurrentHP, 1800);
        m.cpu.Set(kOffOverdriveMeter, kFullBurstGauge);
        m.cpu.Set(kOffHitstun, 30);
        m.cpu.Set(kOffHitCount, 5);
        m.cpu.Set(kOffComboDamage, 2500);
        m.opponent.Set(kOffHitstun, 0);
        m.opponent.Set(kOffHitboxCount, 1);
        m.opponent.Set(kOffAttackIgnoresBurst, 1);
        m.cpu.SetAction("CmnActHit", 10, 5);
        m.opponent.SetAction("NmlAtk5C", 12, 4);
        const uint16_t word = m.Frame();
        if ((word & kBtnBurstOD) == kBtnBurstOD) {
            fprintf(stderr, "wasted Blue Burst into live AttackIgnoresBurst (0x4F8): %u (%s)\n",
                    word, g_liveTel.lastMode);
            return false;
        }
    }

    // 4. Live CanChipDamage (CharData+0x661 != 0, BBCF.exe 0x5d3a20): hold BARRIER: PREVENT CHIP
    //    even if kOffTypeOfAttack == 0 and the opponent's move is unknown to the TSV!
    {
        Match m("es");
        m.cpu.Set(kOffPosX, 0);
        m.opponent.Set(kOffPosX, 180000);
        m.cpu.Set(kOffCurrentHP, 1500);
        m.cpu.Set(kOffBarrier, 3000);
        m.cpu.Set(kOffBlockstun, 12);
        m.opponent.Set(kOffHitstun, 0);
        m.opponent.Set(kOffTypeOfAttack, 0);
        m.opponent.data[kOffCanChipDamage] = 1;
        m.cpu.SetAction("CmnActCrouchGuardLoop", 5, 2);
        m.opponent.SetAction("UnknownSpecialMove", 10, 4);
        const uint16_t word = m.Frame();
        if ((word & kBtnBarrier) != kBtnBarrier || strcmp(g_liveTel.lastMode, "BARRIER: PREVENT CHIP") != 0) {
            fprintf(stderr, "failed live CanChipDamage (0x661) Barrier check: %u (%s)\n",
                    word, g_liveTel.lastMode);
            return false;
        }
    }

    // 5. Live ThrowInvincibility (CharData+0x998 master bit 0x02 + bit 0x8000, BBCF.exe 0x597290):
    //    never whiff throw when active, AND still attack/throw normally at rest value 0xBBDF9!
    {
        Match m("es");
        m.cpu.Set(kOffPosX, 0);
        m.opponent.Set(kOffPosX, 120000);
        m.opponent.Set(kOffHitstun, 0);
        m.opponent.Set(kOffBlockstun, 0);
        m.opponent.Set(kOffInvulnBitfield, 0x8002);
        m.cpu.SetAction("CmnActStand", 20, 1);
        m.opponent.SetAction("CmnActCrouchGuardEnd", 10, 4);
        g_cpuState[1].enemyGuardMeter = 4;
        g_cpuState[1].enemyPostBlockFrames = 10;
        g_cpuState[1].enemyPostWakeupFrames = 20;
        const uint16_t word = m.Frame();
        if ((word & kBtnThrow) == kBtnThrow) {
            fprintf(stderr, "whiffed throw into live Op22033 ThrowInvincibility (0x8002): %u (%s)\n",
                    word, g_liveTel.lastMode);
            return false;
        }
        // At BBCF.exe's real neutral rest value 0xBBDF9 (master gate 0x06 == 0),
        // CPU MUST act normally in neutral (never stuck by 0x0080/0x8000/0x10000/0x0100)!
        Match mRest("es");
        mRest.cpu.Set(kOffPosX, 0);
        mRest.opponent.Set(kOffPosX, 240000);
        mRest.opponent.Set(kOffHitstun, 0);
        mRest.opponent.Set(kOffBlockstun, 0);
        mRest.opponent.Set(kOffInvulnBitfield, 0x000BBDF9);
        mRest.cpu.SetAction("CmnActStand", 20, 1);
        mRest.opponent.SetAction("CmnActStand", 20, 1);
        const uint16_t restWord = mRest.Frame();
        if (!IsAttackButton(restWord)) {
            fprintf(stderr, "CPU stuck at neutral with BBCF.exe rest invuln 0xBBDF9: %u (%s)\n",
                    restWord, g_liveTel.lastMode);
            return false;
        }
    }

    // 6. Live SLOT_31 (CharData+0x2010C, BBCF.exe 0x5c3eb0): Es casts Type: Enhancer (Chage 214D)
    //    at full-screen when SLOT_31 == 0, and skips it when SLOT_31 == 1!
    {
        Match m("es");
        m.cpu.Set(kOffPosX, 0);
        m.opponent.Set(kOffPosX, 850000);
        m.opponent.Set(kOffHitstun, 0);
        m.opponent.Set(kOffBlockstun, 0);
        m.cpu.Set(kOffGaugeSlotBase, 0); // SLOT_31 == 0
        m.cpu.SetAction("CmnActStand", 20, 1);
        m.opponent.SetAction("CmnActStand", 20, 1);
        m.Frame();
        if (strcmp(g_liveTel.lastMode, "NEUTRAL: INSTALL BUFF") != 0) {
            fprintf(stderr, "es did not activate Chage when SLOT_31 == 0: %s\n", g_liveTel.lastMode);
            return false;
        }
        Match mBuffed("es");
        mBuffed.cpu.Set(kOffPosX, 0);
        mBuffed.opponent.Set(kOffPosX, 850000);
        mBuffed.opponent.Set(kOffHitstun, 0);
        mBuffed.opponent.Set(kOffBlockstun, 0);
        mBuffed.cpu.Set(kOffGaugeSlotBase, 1); // SLOT_31 == 1 (already buffed!)
        mBuffed.cpu.SetAction("CmnActStand", 20, 1);
        mBuffed.opponent.SetAction("CmnActStand", 20, 1);
        mBuffed.Frame();
        if (strcmp(g_liveTel.lastMode, "NEUTRAL: INSTALL BUFF") == 0) {
            fprintf(stderr, "es re-cast Chage when SLOT_31 == 1!\n");
            return false;
        }
    }
    return true;
}

bool TestGhostScoreBias() {
    if (GhostScoreBias(120, 100) != 60 || GhostScoreBias(486, 100) != 96 ||
        GhostScoreBias(1000, 100) != 107 || GhostScoreBias(486, 35) != 33 ||
        GhostScoreBias(1099, 100) != 108 || GhostScoreBias(2147483647, 100) != 119 ||
        GhostScoreBias(486, 0) != 0 || GhostScoreBias(-1, 100) != 0 ||
        GhostScoreBias(0, 100) != 0 || GhostScoreBias(486, -1) != 0 ||
        GhostScoreBias(1000, 200) != 107) return false;

    for (int weight : {0, 1, 35, 100, 200}) {
        int previous = 0;
        for (int score = 0; score <= 2000; ++score) {
            const int bias = GhostScoreBias(score, weight);
            if (bias < previous || bias > 120 * (std::min)(100, weight) / 100) return false;
            previous = bias;
        }
    }
    return true;
}

// Use actual shipped score ranges in controlled, equally legal situations:
// stronger evidence must win rather than collapse into a map-order tie.
bool TestGhostEvidenceRanking() {
    std::ifstream file("dist/ghost_profiles.tsv");
    if (!file) return false;
    std::unordered_map<std::string, GhostProfile> profiles;
    ReadGhostProfiles(file, profiles);
    if (profiles.size() != 36) return false;
    int neutralPicks = 0, rangedPicks = 0, transitionRanks = 0;
    bool ok = true;
    for (const auto& entry : profiles) {
        int low = 1000, high = 0, lowTransition = 1000, highTransition = 0;
        for (const auto& row : entry.second.moveScores) {
            if (row.second <= 120) continue;
            low = (std::min)(low, row.second);
            high = (std::max)(high, row.second);
        }
        for (const auto& row : entry.second.transitionScores) {
            if (row.second <= 120) continue;
            lowTransition = (std::min)(lowTransition, row.second);
            highTransition = (std::max)(highTransition, row.second);
        }
        if (high <= low || highTransition <= lowTransition) return false;
        bool neutralOK = true, rangedOK = true, transitionOK = true;
        for (int weight : {35, 100}) {
            FighterPlan plan;
            FighterMove normal;
            normal.state = "A_LowerEvidence";
            normal.dir = 5;
            normal.button = kBtnB;
            normal.startup = 6;
            normal.damage = 500;
            normal.reach = 300000;
            normal.onBlock = 0;
            FighterMove preferred = normal;
            preferred.state = "Z_HigherEvidence";
            preferred.dir = 6;
            preferred.button = kBtnC;
            plan.moves.emplace(normal.state, normal);
            plan.moves.emplace(preferred.state, preferred);
            GhostProfile ghost;
            ghost.moveScores = {{"5B", low}, {"6C", high}};
            const GhostStyle style{&ghost, weight};
            const auto starter = [&](bool neutral, int biasWeight) {
                const GhostStyle starterStyle{&ghost, biasWeight};
                return plan.Starter(100000, 18, false, 0, neutral, 0, nullptr, false, 0, false, &starterStyle);
            };
            const auto* pick = starter(true, weight);
            neutralOK &= pick && pick->state == preferred.state;
            // Disabled style and guaranteed punishes keep the unbiased choice.
            const auto* disabled = starter(true, 0);
            const auto* punish = starter(false, weight);
            ok &= disabled && disabled->state == normal.state && punish && punish->state == normal.state;
            plan.moves[preferred.state].reach = 50000;
            pick = starter(true, weight);
            ok &= pick && pick->state == normal.state;
            plan.moves[preferred.state].reach = 300000;
            plan.moves[preferred.state].onBlock = -20;
            pick = starter(true, weight);
            ok &= pick && pick->state == normal.state;
            plan.moves[preferred.state].onBlock = 0;

            for (auto& move : plan.moves) {
                move.second.rangeUse = RangeUse::Zoning;
                move.second.minX = 50000;
                move.second.maxX = 300000;
                move.second.minY = -50000;
                move.second.maxY = 50000;
            }
            pick = plan.RangedMove(RangeUse::Zoning, 100000, 0, 0, false, 0, &style);
            rangedOK &= pick && pick->state == preferred.state;
            pick = plan.RangedMove(RangeUse::Zoning, 100000, 0, 0, false, 5, &style);
            ok &= pick && pick->state == normal.state; // Explicit matchup direction stays first.
            plan.moves[preferred.state].maxX = 50000;
            pick = plan.RangedMove(RangeUse::Zoning, 100000, 0, 0, false, 0, &style);
            ok &= pick && pick->state == normal.state;
            transitionOK &= GhostScoreBias(highTransition, weight) > GhostScoreBias(lowTransition, weight);
        }
        neutralPicks += neutralOK;
        rangedPicks += rangedOK;
        transitionRanks += transitionOK;
    }
    printf("Ghost evidence ranking (35%% and 100%% weights): neutral %d/36, zoning %d/36, transitions %d/36\n",
           neutralPicks, rangedPicks, transitionRanks);
    return ok && neutralPicks == 36 && rangedPicks == 36 && transitionRanks == 36;
}

bool TestGhostHighEvidenceProfileParsing() {
    // The miner's log-frequency score can exceed 1000 (e.g. 2048 winning
    // observations). These rows must not disappear when the dataset grows.
    std::istringstream input(
        "M\trg\t5B\t1099\t0.9995\t2048\tnormal\n"
        "T\trg\t5B\t6C\t1099\t0.9995\t2048\n"
        "M\trg\t6C\t2147483648\t0.9995\t2048\tnormal\n");
    std::unordered_map<std::string, GhostProfile> profiles;
    const size_t rows = ReadGhostProfiles(input, profiles);
    const auto profile = profiles.find("rg");
    if (rows != 2 || profile == profiles.end()) return false;
    FighterMove from;
    from.dir = 5;
    from.button = kBtnB;
    FighterMove to;
    to.dir = 6;
    to.button = kBtnC;
    return profile->second.MoveScore(from) == 1099 &&
           profile->second.TransitionScore(from, to) == 1099 &&
           GhostScoreBias(profile->second.MoveScore(from), 100) == 108 &&
           profile->second.MoveScore(to) == 0;
}

bool TestGhostWorker() {
    SetEnvironmentVariableW(L"BBCF_IM_WORKER", L"1");
    const bool worker = IsGhostWorker();
    SetEnvironmentVariableW(L"BBCF_IM_WORKER", L"0");
    const bool main = !IsGhostWorker();
    SetEnvironmentVariableW(L"BBCF_IM_WORKER", nullptr);
    return worker && main && !IsGhostWorker();
}

bool TestGhostCoverage() {
    std::istringstream input(
        "H\trg\t22\t20\tjn\t20\trg\t2\r\n"
        "H\trg\t1\t2\tjn\t1\n" // too many dated
        "H\trg\t2\t1\tjn\t1\tjn\t1\n" // duplicate matchup
        "H\trg\t2\t1\tjn\t1\n" // incomplete total
        "H\trg\t2\t1\tjn\t2x\n"
        "M\trg\t6C\t123\t0.7500\t3\tnormal\n");
    std::unordered_map<std::string, GhostProfile> profiles;
    if (ReadGhostProfiles(input, profiles) != 1 || profiles.size() != 1) return false;
    FighterPlan plan;
    plan.ghostProfile = profiles.at("rg");
    const auto coverage = ProfileCoverage(&plan, "jn");
    return coverage.loaded && coverage.replays == 22 && coverage.dated == 20 && coverage.vsOpponent == 20 &&
           ProfileCoverage(&plan, "no").vsOpponent == 0 && !ProfileCoverage(nullptr, "jn").loaded;
}

bool TestGhostProfileParsing() {
    std::istringstream input(
        "# replay-derived preference rows\n"
        "M\trg\t6C\t123\t0.7500\t3\tnormal\n"
        "M\trg\t5C\t900\t0.8000\t3\tnormal\n"
        "T\trg\t6C\t5B\t210\t0.8000\t4\n"
        "M\trg\tbad\t-1\t0.0000\t0\tnormal\n"
        "M\trg\t6B\t42junk\t0.7500\t3\tnormal\r\n");
    std::unordered_map<std::string, GhostProfile> profiles;
    if (ReadGhostProfiles(input, profiles) != 3) return false;
    const auto it = profiles.find("rg");
    if (it == profiles.end()) return false;

    FighterMove from;
    from.dir = 6;
    from.button = kBtnC;
    FighterMove to;
    to.dir = 5;
    to.button = kBtnB;
    if (it->second.MoveScore(from) != 123 || it->second.TransitionScore(from, to) != 210 ||
        GhostMoveToken(from) != "6C") return false;

    FighterPlan plan;
    FighterMove normal;
    normal.state = "NmlAtk5B";
    normal.dir = 5;
    normal.button = kBtnB;
    normal.startup = 5;
    normal.reach = 300000;
    normal.onBlock = 0;
    plan.moves.emplace("NmlAtk5B", normal);
    FighterMove preferred = normal;
    preferred.state = "NmlAtk6C";
    preferred.dir = 6;
    preferred.button = kBtnC;
    plan.moves.emplace("NmlAtk6C", preferred);
    FighterMove outOfRange = normal;
    outOfRange.state = "NmlAtk5C";
    outOfRange.button = kBtnC;
    outOfRange.reach = 50000;
    plan.moves.emplace("NmlAtk5C", outOfRange);
    const GhostStyle disabledStyle{&it->second, 0};
    const GhostStyle enabledStyle{&it->second, 100};
    const FighterMove* baseline = plan.Starter(100000, 18, false, 0, true);
    const FighterMove* zeroWeight = plan.Starter(100000, 18, false, 0, true, 0, nullptr, false, 0, false,
                                                 &disabledStyle);
    if (!baseline || !zeroWeight || baseline->state != zeroWeight->state) return false;
    const FighterMove* pick = plan.Starter(100000, 18, false, 0, true, 0, nullptr, false, 0, false,
                                           &enabledStyle);
    if (!pick || pick->state != "NmlAtk6C") return false;
    FighterMove low = normal;
    low.state = "NmlAtk2B";
    low.dir = 2;
    low.isLow = true;
    plan.moves.emplace("NmlAtk2B", low);
    const FighterMove* lowPick = plan.Starter(100000, 18, false, 0, true, 0, nullptr, true, 0, false,
                                              &enabledStyle);
    if (!lowPick || lowPick->state != "NmlAtk2B") return false;

    FighterMove air = preferred;
    air.isAir = true;
    air.dir = 5;
    if (GhostMoveToken(air) != "j.C") return false;
    air.dir = 2;
    if (GhostMoveToken(air) != "j.2C") return false;
    FighterMove crouch = normal;
    crouch.dir = 1;
    if (GhostMoveToken(crouch) != "2B") return false;

    std::ifstream generated("dist/ghost_profiles.tsv");
    if (!generated) return false;
    std::unordered_map<std::string, GhostProfile> generatedProfiles;
    const size_t generatedRows = ReadGhostProfiles(generated, generatedProfiles);
    const FighterPlan* loadedRagna = FindFighterPlan("rg");
    return generatedRows >= 100 && generatedProfiles.size() == 36 && generatedProfiles.count("rg") != 0 &&
           loadedRagna && !loadedRagna->ghostProfile.moveScores.empty() &&
           !loadedRagna->ghostProfile.transitionScores.empty();
}

bool TestRelativeDisplacementLargeAddress() {
    const auto resolves = [](uint32_t nextInstruction, uint32_t target) {
        const int32_t rel = RelativeDisplacement(nextInstruction, target);
        return nextInstruction + static_cast<uint32_t>(rel) == target;
    };
    return resolves(0xF0000005u, 0x10000000u) && resolves(0x10000000u, 0xF0000005u);
}

int wmain(int argc, wchar_t** argv) {
    LoaderConfig config;
    config.enableGhostStyle = true;
    SetConfigAndApply(config, false);

    bool ok = true;
    auto check = [&](const char* name, bool res) {
        if (!res) fprintf(stderr, "FAILED TEST: %s\n", name);
        ok &= res;
    };
    check("TestRosterTakesOpenings", TestRosterTakesOpenings(argc > 1 ? argv[1] : L"dist"));
    for (int slot : {0, 1}) {
        check("TestThrowTechAndRecovery", TestThrowTechAndRecovery(slot));
        check("TestPositionedWhiffPunish", TestPositionedWhiffPunish(slot));
        check("TestProjectileAltitude", TestProjectileAltitude(slot));
        check("TestProjectileJumpIn(false)", TestProjectileJumpIn(slot, false));
        check("TestProjectileJumpIn(true)", TestProjectileJumpIn(slot, true));
        bool duelOK = TestCpuVsCpuSuperRead(slot);
        duelOK &= TestWakeupSuperBudget(slot);
        duelOK &= TestPriorityGamePlans(slot);
        duelOK &= TestNuSwordContact(slot, true);
        duelOK &= TestNuSwordContact(slot, false);
        duelOK &= TestNuSwordDrop(slot);
        printf("CPU-vs-CPU P%d: super reads, priority roster and Nu sword confirms: %s\n", slot + 1, duelOK ? "PASS" : "FAIL");
        ok &= duelOK;
    }
    check("TestRouteGaugeAndWallSide", TestRouteGaugeAndWallSide());
    check("TestReplayPositionsBeforePress", TestReplayPositionsBeforePress());
    check("TestReplayPunishesLiveOpponent", TestReplayPunishesLiveOpponent());
    check("TestGroundStarterThatLeavesFloor", TestGroundStarterThatLeavesFloor());
    check("TestRagnaSweepReplay(false)", TestRagnaSweepReplay(false));
    check("TestRagnaSweepReplay(true)", TestRagnaSweepReplay(true));
    check("TestRagna6CLaunchConfirm(false)", TestRagna6CLaunchConfirm(false));
    check("TestRagna6CLaunchConfirm(true)", TestRagna6CLaunchConfirm(true));
    check("TestJumpTransitionAtLoggedHeight", TestJumpTransitionAtLoggedHeight());
    check("TestSecondJumpNeedsRealTakeoff", TestSecondJumpNeedsRealTakeoff());
    check("TestReplayRefusedRouteCountsSkipped", TestReplayRefusedRouteCountsSkipped());
    check("TestWakeupReversal", TestWakeupReversal());
    check("TestPickerDamageDiscipline", TestPickerDamageDiscipline());
    check("TestAntiAirDeadline", TestAntiAirDeadline());
    check("TestLostOverdriveBeforeCancel", TestLostOverdriveBeforeCancel());
    check("TestPostBlockHabitChange", TestPostBlockHabitChange());
    check("TestCounterLatchWindow", TestCounterLatchWindow());
    check("TestComboReplay", TestComboReplay());
    check("TestCanonicalComboDirections", TestCanonicalComboDirections());
    check("TestRosterConversions", TestRosterConversions());
    check("TestAllRoutesPlayback", TestAllRoutesPlayback(argc > 1 ? argv[1] : L"dist"));
    check("TestComboGuards", TestComboGuards());
    check("TestRecoveryDashPlayback(false)", TestRecoveryDashPlayback(false));
    check("TestRecoveryDashPlayback(true)", TestRecoveryDashPlayback(true));
    check("TestAirLinkPlayback", TestAirLinkPlayback());
    check("TestLateContactMotions", TestLateContactMotions());
    check("TestReplayMotionStarter", TestReplayMotionStarter());
    check("TestWaitForHitBeforeRapidCancel", TestWaitForHitBeforeRapidCancel());
    check("TestRagnaTipConfirm(false)", TestRagnaTipConfirm(false));
    check("TestRagnaTipConfirm(true)", TestRagnaTipConfirm(true));
    check("TestHitstopBeforeStun", TestHitstopBeforeStun());
    check("TestActiveRouteKeepsOverdrive", TestActiveRouteKeepsOverdrive());
    check("TestReplayFinisherContact(true)", TestReplayFinisherContact(true));
    check("TestReplayFinisherContact(true,true)", TestReplayFinisherContact(true, true));
    check("TestReplayFinisherContact(false)", TestReplayFinisherContact(false));
    for (bool right : {false, true}) check("TestDefendingBlockstring", TestDefendingBlockstring(right));
    check("TestFrameDataGuardDiscipline", TestFrameDataGuardDiscipline());
    check("TestJabTickThrow(false)", TestJabTickThrow(false));
    check("TestJabTickThrow(true)", TestJabTickThrow(true));
    check("TestRosterSpacing", TestRosterSpacing());
    check("TestRapidCancelPressure(false,false)", TestRapidCancelPressure(false, false));
    check("TestRapidCancelPressure(true,false)", TestRapidCancelPressure(true, false));
    check("TestRapidCancelPressure(true,true)", TestRapidCancelPressure(true, true));
    check("TestLethalAndUnburstableExceedAccel", TestLethalAndUnburstableExceedAccel());
    check("TestNoRawNeutralOverdriveWaste(9899)", TestNoRawNeutralOverdriveWaste(9899, 0, 0));
    check("TestNoRawNeutralOverdriveWaste(9900)", TestNoRawNeutralOverdriveWaste(9900, 0, 0));
    check("TestNoRawNeutralOverdriveWaste(10000)", TestNoRawNeutralOverdriveWaste(10000, 300, 1));
    for (bool right : {false, true}) check("TestStationaryFlowPressure", TestStationaryFlowPressure(right));
    check("TestAttackFirstOverDefense", TestAttackFirstOverDefense());
    check("TestSurvivalAndChipDefense", TestSurvivalAndChipDefense());
    check("TestSmartResourceAndLethalKillMath", TestSmartResourceAndLethalKillMath());
    check("TestCommandThrowJumpEvadeAndGuardCrushCashout", TestCommandThrowJumpEvadeAndGuardCrushCashout());
    check("TestMotionOverheadsIADAndLandingConversion", TestMotionOverheadsIADAndLandingConversion());
    check("TestInstantBlockAndOffensiveRapidCancel", TestInstantBlockAndOffensiveRapidCancel());
    check("TestLiveOpponentHabitAdaptation", TestLiveOpponentHabitAdaptation());
    check("TestPostBlockstringTurnRetakeAndTempo", TestPostBlockstringTurnRetakeAndTempo());
    check("TestSmartCpuUpgrades", TestSmartCpuUpgrades());
    check("TestEsAndRosterStrengthUpgrades", TestEsAndRosterStrengthUpgrades());
    check("TestEngineDataAndBBScriptClosures", TestEngineDataAndBBScriptClosures());
    check("TestGhostScoreBias", TestGhostScoreBias());
    check("TestGhostEvidenceRanking", TestGhostEvidenceRanking());
    check("TestGhostHighEvidenceProfileParsing", TestGhostHighEvidenceProfileParsing());
    check("TestGhostProfileParsing", TestGhostProfileParsing());
    check("TestGhostCoverage", TestGhostCoverage());
    check("TestGhostWorker", TestGhostWorker());
    check("TestRelativeDisplacementLargeAddress", TestRelativeDisplacementLargeAddress());

    if (ok) puts("All game-data CPU AI tests passed");
    return ok ? 0 : 1;
}
