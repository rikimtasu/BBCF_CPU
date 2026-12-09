#include "bbcf_cpu_ai_loader.cpp"

// The input sequencer can be driven without a game window or a D3D device.
bool InstallOverlayUIHook() { return false; }
void ShutdownOverlayUI() {}

namespace {

// The relevant rows from the v6.0 execution table. Keep the tests independent
// of which characters were included in the latest pack build.
constexpr RuntimeExecRule kComboRules[] = {
    {"ha", 0, 0, "NmlAtk5B",   "FJump",      "J",  9, 0,     9,  0},
    {"ha", 0, 0, "FHighJump",  "NmlAtkAIR2A", "N",  2, kBtnA, 4,  0},
    {"ha", 0, 0, "FJump",      "NmlAtkAIR5B", "N",  5, kBtnB, 4,  0},
    {"su", 0, 0, "NmlAtk5B",   "NmlAtk2B",    "N",  2, kBtnB, 8,  0},
    {"su", 0, 0, "NmlAtk2B",   "NmlAtk5B",    "N",  5, kBtnB, 9,  0},
    {"su", 0, 0, "NmlAtk5A",   "NmlAtk5C",    "N",  5, kBtnC, 7,  0},
    {"su", 3, 0, "NmlAtk2A",   "NmlAtk5A",    "N",  5, kBtnA, 6,  0},
    {"su", 4, 232000, "NEUTRAL", "NmlAtk5A",   "N",  5, kBtnA, 8,  0},
    {"su", 4, 232000, "NEUTRAL", "NmlAtk2A",   "N",  2, kBtnA, 7,  0},
    {"tm", 0, 0, "NmlAtk5B",   "NmlAtk2C",    "N",  2, kBtnC, 7,  0},
    {"tm", 0, 0, "NmlAtk2C",   "FHighJump",   "HJ", 9, 0,     18, 0},
    {"tm", 0, 0, "NmlAtkAIR5C", "FJump",       "J",  9, 0,     10, 0},
    {"tm", 0, 1, "FJump",      "NmlAtkAIR5C", "N",  5, kBtnC, 4,  0},
    {"tm", 0, 1, "NmlAtkAIR5C", "NmlAtkAIR5D", "N",  5, kBtnD, 10, 0},
    {"tm", 1, 0, "NmlAtk2C",   "NmlAtk6C",    "N",  6, kBtnC, 18, 50},
    {"tm", 2, 0, "NmlAtk2C",   "OD",         "OD", 5, 0,     18, 50},
};

struct Fighter {
    alignas(int32_t) uint8_t data[kOffCpuMashButtons + 6 * sizeof(int32_t)] = {};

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

    uint16_t Frame(uint16_t original = 5, int role = kRoleBoss) const {
        return EnhanceCpuInput(1, kGameModeVersus, 1, 0, role,
                               false, cpu.data, opponent.data, original);
    }
};

bool ExpectInput(const char* step, uint16_t actual, uint16_t expected) {
    if (actual == expected) return true;
    fprintf(stderr, "%s: expected input %u, got %u (%s)\n", step, expected, actual, g_liveTel.lastMode);
    return false;
}

bool TestDoubleJump() {
    Match match("tm");
    match.cpu.Set(kOffPosY, 80000);
    match.cpu.SetAction("NmlAtkAIR5C", 10, 5);

    // Until the game accepts j.C's jump cancel, the CPU must not send j.D.
    bool ok = ExpectInput("Terumi: buffer double jump", match.Frame(), 5);
    ok &= ExpectInput("Terumi: send double jump", match.Frame(), 9);
    ok &= ExpectInput("Terumi: hold double jump", match.Frame(), 9);
    for (int frame = 13; frame < 19; ++frame) {
        match.cpu.Set(kOffActionTime, frame);
        ok &= ExpectInput("Terumi: first j.C still active", match.Frame(), 5);
    }
    ok &= ExpectInput("Terumi: retry double jump", match.Frame(), 5);
    ok &= ExpectInput("Terumi: send retried double jump", match.Frame(), 9);

    match.cpu.SetAction("CmnActJumpUpper", 4, 6);
    ok &= ExpectInput("Terumi: j.C after confirmed double jump", match.Frame(), 5 | kBtnC);
    match.cpu.SetAction("NmlAtkAIR5C", 10, 7);
    ok &= ExpectInput("Terumi: j.D after second j.C", match.Frame(), 5 | kBtnD);
    return ok;
}

bool TestForwardJump() {
    Match match("ha");
    match.cpu.SetAction("NmlAtk5B", 9, 4);
    bool ok = ExpectInput("Hakumen: buffer forward jump", match.Frame(), 5);
    ok &= ExpectInput("Hakumen: send forward jump", match.Frame(), 9);

    // In this table Hakumen's high jump uses j.2A, while the forward jump uses j.B.
    match.cpu.Set(kOffPosY, 80000);
    match.cpu.SetAction("CmnActJumpUpper", 4, 5);
    ok &= ExpectInput("Hakumen: follow forward jump with j.B", match.Frame(), 5 | kBtnB);
    return ok;
}

bool TestOverdrive() {
    Match match("tm");
    match.cpu.Set(kOffHeatMeter, 5000);
    match.cpu.Set(kOffOverdriveTimeleft, 120);
    match.cpu.SetAction("NmlAtk2C", 18, 4);
    bool ok = ExpectInput("Terumi: extend 2C with 6C during Overdrive", match.Frame(), 6 | kBtnC);

    g_cpuState[1] = CpuTacticalState{};
    match.cpu.Set(kOffOverdriveTimeleft, 0);
    match.cpu.Set(kOffOverdriveMeter, 100000);
    ok &= ExpectInput("Terumi: cancel 2C into available Overdrive", match.Frame(), 5 | kBtnBurstOD);
    return ok;
}

bool TestMissingRule() {
    Match match("tm");
    match.cpu.SetAction("NmlAtk5B", 7, 4);
    bool ok = ExpectInput("Terumi: start catalogued route", match.Frame(), 2 | kBtnC);

    match.cpu.SetAction("NmlAtk6B", 12, 5);
    ok &= ExpectInput("Terumi: fall back to native combo input", match.Frame(5 | kBtnB), 5 | kBtnB);
    if (SafeReadCpuMacroActive(match.cpu.data) != 0 || ReadI32(match.cpu.data, kOffCpuThinkCooldown) != 0) {
        fputs("Terumi: native CPU was still blocked after yielding input\n", stderr);
        return false;
    }
    return ok;
}

bool TestNoRepeatedGatling() {
    Match match("su");
    match.cpu.SetAction("NmlAtk5B", 18, 4);
    bool ok = ExpectInput("Susanoo: 5B into 2B", match.Frame(), 2 | kBtnB);

    // The per-starter 2B rule points back to 5B, already used in this string.
    match.cpu.SetAction("NmlAtk2B", 18, 5);
    ok &= ExpectInput("Susanoo: no 2B to repeated 5B", match.Frame(5 | kBtnC), 5 | kBtnC);
    return ok;
}

bool TestSusanooTakesHisTurn() {
    Match match("su");
    match.cpu.Set(kOffBarrier, 10000);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffPosX, 300000);
    match.opponent.SetAction("CmnActStand", 20, 1);
    match.cpu.SetAction("CmnActFDash", 8, 1);
    bool ok = ExpectInput("Susano'o: 5B in reach while running", match.Frame(), 5 | kBtnB);

    match.opponent.Set(kOffPosX, 130000);
    match.opponent.Set(kOffBlockstun, 12);
    match.opponent.SetAction("CmnActCrouchGuard", 4, 2);
    match.cpu.SetAction("NmlAtk5A", 8, 2);
    match.cpu.Set(kOffHitstop, 5);
    ok &= ExpectInput("Susano'o: release the previous button during hitstop", match.Frame(), 5);
    match.cpu.Set(kOffHitstop, 0);
    ok &= ExpectInput("Susano'o: press 5B after a blocked 5A", match.Frame(), 5 | kBtnB);

    match.opponent.Set(kOffBlockstun, 0);
    match.opponent.Set(kOffHitboxCount, 1);
    match.opponent.SetAction("NmlAtk5C", 17, 3);
    match.cpu.SetAction("CmnActFDash", 8, 3);
    ok &= ExpectInput("Susano'o: brake and guard an active attack", match.Frame(), 1 | kBtnBarrier);
    return ok;
}

bool TestSusanooMeterlessConfirm() {
    Match match("su");
    match.opponent.SetAction("CmnActDamage", 2, 1);
    const auto confirm = [&](const char* move, int time, int hits) {
        match.cpu.SetAction(move, time, hits);
        match.opponent.HitBy(move, hits);
        return match.Frame();
    };
    bool ok = ExpectInput("Susano'o: route starts 5A into 5B", confirm("NmlAtk5A", 8, 1), 5 | kBtnB);
    ok &= ExpectInput("Susano'o: release held B before 2B", confirm("NmlAtk5B", 9, 2), 2);
    ok &= ExpectInput("Susano'o: 5B into 2B within 2C range", match.Frame(), 2 | kBtnB);
    ok &= ExpectInput("Susano'o: extend 2B into 2C", confirm("NmlAtk2B", 10, 3), 2 | kBtnC);

    match.cpu.SetAction("NmlAtk2C", 9, 4);
    ok &= ExpectInput("Susano'o: wait for first 2C hit", match.Frame(), 5);
    match.opponent.HitBy("NmlAtk2C", 4);
    ok &= ExpectInput("Susano'o: cancel first 2C hit into 5C", match.Frame(), 5 | kBtnC);
    ok &= ExpectInput("Susano'o: 5C into drive", confirm("NmlAtk5C", 17, 5), 5 | kBtnD);
    ok &= ExpectInput("Susano'o: release held D before 2D", confirm("NmlAtk5D", 17, 6), 2);
    ok &= ExpectInput("Susano'o: 5D into 2D", match.Frame(), 2 | kBtnD);
    ok &= ExpectInput("Susano'o: begin 236B after 2D hits", confirm("NmlAtk2D", 16, 7), 2);
    ok &= ExpectInput("Susano'o: continue 236B motion", match.Frame(), 3);
    ok &= ExpectInput("Susano'o: finish 236B motion", match.Frame(), 6 | kBtnB);
    ok &= ExpectInput("Susano'o: release B", match.Frame(), 6);

    match.cpu.Set(kOffMoveDamage, 390);
    ok &= ExpectInput("Susano'o: let the low kicks finish", confirm("LowAssault", 24, 8), 5);
    match.cpu.Set(kOffMoveDamage, 780);
    match.opponent.Set(kOffPosY, 80000);
    match.opponent.HitBy("LowAssault", 13);
    match.cpu.Set(kOffActionTime, 62);
    ok &= ExpectInput("Susano'o: high jump cancel the launcher kick", match.Frame(), 2);
    ok &= ExpectInput("Susano'o: send high jump", match.Frame(), 9);

    match.cpu.Set(kOffPosY, 60000);
    match.cpu.SetAction("CmnActJumpUpper", 1, 14);
    ok &= ExpectInput("Susano'o: j.B after high jump", match.Frame(), 5 | kBtnB);
    ok &= ExpectInput("Susano'o: j.B into j.C", confirm("NmlAtkAIR5B", 10, 15), 5 | kBtnC);

    match.cpu.SetAction("NmlAtkAIR5C", 15, 16);
    match.opponent.HitBy("NmlAtkAIR5C", 16);
    ok &= ExpectInput("Susano'o: wait for second j.C hit", match.Frame(), 5);
    match.opponent.HitBy("NmlAtkAIR5C", 17);
    ok &= ExpectInput("Susano'o: finish into j.D", match.Frame(), 5 | kBtnD);
    return ok;
}

bool TestSusanoo5BConversions() {
    Match match("su");
    match.opponent.Set(kOffPosX, 320000);
    match.opponent.HitBy("NmlAtk5B", 1);
    match.cpu.SetAction("NmlAtk5B", 9, 1);
    bool ok = ExpectInput("Susano'o: ranged 5B into 5C", match.Frame(), 5 | kBtnC);

    g_cpuState[1] = CpuTacticalState{};
    match.opponent.Set(kOffPosX, 130000);
    ok &= ExpectInput("Susano'o: close 5B into 2B", match.Frame(), 2 | kBtnB);
    match.opponent.HitBy("NmlAtk2B", 2);
    match.cpu.SetAction("NmlAtk2B", 10, 2);
    ok &= ExpectInput("Susano'o: close 2B into 2C", match.Frame(), 2 | kBtnC);
    match.opponent.HitBy("NmlAtk2C", 3);
    match.cpu.SetAction("NmlAtk2C", 10, 3);
    ok &= ExpectInput("Susano'o: 5B starter needs both 2C hits", match.Frame(), 5);
    match.opponent.HitBy("NmlAtk2C", 4);
    match.cpu.Set(kOffActionTime, 16);
    ok &= ExpectInput("Susano'o: cancel second 2C hit into 5C", match.Frame(), 5 | kBtnC);
    return ok;
}

bool TestSusanooBlocked5B() {
    Match match("su");
    match.cpu.Set(kOffFacingLeft, 1);
    match.cpu.SetAction("NmlAtk5B", 10, 1);
    match.opponent.Set(kOffPosX, -240000);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffBlockstun, 15);
    match.opponent.SetAction("CmnActCrouchGuard", 1, 1);
    bool ok = ExpectInput("blocked 5B: continue with forward 6B", match.Frame(), 4 | kBtnB);
    match.cpu.SetAction("NmlAtk6B", 18, 2);
    match.opponent.Set(kOffBlockstun, 17);
    ok &= ExpectInput("blocked first hit: don't press a link yet", match.Frame(), 5);
    match.cpu.Set(kOffActionTime, 32);
    match.opponent.Set(kOffBlockstun, 4);
    ok &= ExpectInput("allow second hit to come out", match.Frame(), 5);
    match.cpu.Set(kOffActionTime, 33);
    match.opponent.Set(kOffBlockstun, 18);
    ok &= ExpectInput("second hit still active", match.Frame(), 5);
    match.cpu.Set(kOffActionTime, 44);
    match.opponent.Set(kOffBlockstun, 7);
    ok &= ExpectInput("buffer 5B from further away", match.Frame(), 5 | kBtnB);
    return ok;
}

bool TestPokeAfterGuard() {
    Match match("su");
    match.cpu.SetAction("CmnActStand", 10, 1);
    match.opponent.Set(kOffPosX, 270000);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.SetAction("CmnActStand", 12, 1);
    bool ok = ExpectInput("first neutral poke", match.Frame(), 5 | kBtnB);
    match.opponent.Set(kOffHitboxCount, 1);
    match.opponent.SetAction("NmlAtk2B", 10, 2);
    for (int i = 0; i < 4; ++i) ok &= ExpectInput("hold guard against low", match.Frame(), 1);
    match.opponent.Set(kOffHitboxCount, 0);
    match.opponent.SetAction("CmnActStand", 1, 3);
    ok &= ExpectInput("press again after four buttonless frames", match.Frame(), 5 | kBtnB);
    return ok;
}

bool TestPokeAgainstBackwalk() {
    Match match("su");
    match.cpu.SetAction("CmnActStand", 8, 1);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffPosX, 260000);
    match.opponent.SetAction("CmnActBWalk", 12, 1);
    match.opponent.Set(kOffInvulnBitfield, 0x38); // Attrs left over; invincibility is off.
    bool ok = ExpectInput("still in reach while walking back", match.Frame(), 5 | kBtnB);
    match.opponent.Set(kOffInvulnBitfield, 0x3a); // The same attrs are now active.
    for (int tick = 0; tick < 6; ++tick) {
        if ((match.Frame() & ~kDirMask) != 0) {
            fputs("attacked during strike invulnerability\n", stderr);
            return false;
        }
    }
    match.opponent.Set(kOffInvulnBitfield, 0);
    match.opponent.Set(kOffTypeOfAttack, 3); // Left from the last attack; backwalk isn't a super.
    ok &= ExpectInput("challenge as soon as invulnerability expires", match.Frame(), 5 | kBtnB);
    return ok;
}

bool TestSusanoo6BGap() {
    Match match("su");
    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "su");
    match.cpu.SetAction("CmnActStand", 8, 1);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitboxCount, 1);
    match.opponent.SetAction("NmlAtk6B", 21, 1);
    match.Frame();
    match.opponent.Set(kOffHitboxCount, 0);
    for (int t = 22; t <= 32; ++t) {
        // Even if time includes hitstop, su211_05 is still between hits.
        memcpy(match.opponent.data + kOffCurrentSprite, "su211_05", 8);
        match.opponent.Set(kOffActionTime, t + 16);
        const uint16_t input = match.Frame();
        if (input != 1 && input != 4) return ExpectInput("guard between 6B's two hits", input, 1);
    }
    match.opponent.Set(kOffHitboxCount, 1);
    memcpy(match.opponent.data + kOffCurrentSprite, "su211_08", 8);
    match.opponent.Set(kOffActionTime, 37);
    match.Frame();
    match.opponent.Set(kOffHitboxCount, 0);
    memcpy(match.opponent.data + kOffCurrentSprite, "su211_09", 8);
    match.opponent.Set(kOffActionTime, 38);
    match.Frame();
    match.opponent.Set(kOffActionTime, 39);
    return ExpectInput("punish after the second hit whiffs", match.Frame(), 5 | kBtnB);
}

bool TestJabTickThrow(bool jumpAway) {
    Match match("su");
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.SetAction("CmnActCrouchGuard", 3, 1);
    for (int blocked = 1; blocked <= 3; ++blocked) {
        match.cpu.SetAction("NmlAtk5A", 8, blocked);
        match.opponent.Set(kOffBlockstun, 12);
        const uint16_t press = match.Frame();
        if (blocked == 3 && !ExpectInput("let the blocked jab recover", press, 1)) return false;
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
        if (!ok) fputs("tried tick throw against a jumping opponent\n", stderr);
        return ok;
    }
    return ExpectInput("tick throw a defender who keeps blocking", match.Frame(), 6 | kBtnThrow);
}

bool TestGuardExit() {
    Match match("su");
    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "az");
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.SetAction("Assault", 17, 1); // Azrael's Gustav Buster is +1 on a normal block.
    match.opponent.Set(kOffHitboxCount, 1);
    match.cpu.SetAction("CmnActCrouchGuard", 3, 1);
    match.cpu.Set(kOffBlockstun, 5);
    match.Frame();
    match.opponent.Set(kOffHitboxCount, 0);
    match.cpu.Set(kOffBlockstun, 0);
    for (int i = 0; i < 4; ++i) {
        if (!ExpectInput("respect blocked Gustav", match.Frame(), 1)) return false;
    }
    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "jn");
    match.opponent.SetAction("AntiAir_Slow", 14, 2);
    match.opponent.Set(kOffHitboxCount, 1);
    match.cpu.Set(kOffBlockstun, 8);
    match.Frame();
    match.opponent.Set(kOffHitboxCount, 0);
    match.cpu.Set(kOffBlockstun, 1);
    match.Frame();
    match.cpu.Set(kOffBlockstun, 0);
    return ExpectInput("punish reversal on leaving guard", match.Frame(), 5 | kBtnB);
}

bool TestSelectiveInstantBlock() {
    Match match("su");
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitboxCount, 1);
    match.opponent.SetAction("NmlAtk2B", 12, 1);
    match.cpu.SetAction("CmnActCrouchGuard", 1, 1);
    match.cpu.Set(kOffBlockstun, 7);
    bool ok = ExpectInput("guard first block", match.Frame(), 1);
    match.cpu.Set(kOffBlockstun, 6);
    ok &= ExpectInput("keep back held against unfamiliar pressure", match.Frame(), 1);
    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "su");
    match.opponent.SetAction("NmlAtk6B", 18, 2);
    match.cpu.Set(kOffBlockstun, 12);
    ok &= ExpectInput("prepare IB against a known string", match.Frame(), 2);
    ok &= ExpectInput("reapply guard after IB release", match.Frame(), 1);
    return ok;
}

bool TestRunAndTechDecisions() {
    Match match("su");
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.SetAction("CmnActStand", 20, 1);
    match.opponent.Set(kOffPosX, 410000);
    match.cpu.SetAction("CmnActFDash", 6, 1);
    bool ok = ExpectInput("carry run while 5B is out of reach", match.Frame(), 6);
    match.opponent.Set(kOffPosX, 260000);
    ok &= ExpectInput("attack when run gets into reach", match.Frame(), 5 | kBtnB);

    match.opponent.SetAction("NmlAtk2B", 12, 2);
    match.cpu.SetAction("CmnActDamageLv2", 4, 2);
    match.cpu.Set(kOffHitstun, 8);
    ok &= ExpectInput("no tech button in standing hitstun", match.Frame(), 1);
    match.cpu.Set(kOffPosY, 55000);
    match.cpu.SetAction("CmnActAirDamage", 10, 3);
    ok &= ExpectInput("air recovery still gets a tech input", match.Frame(), 4 | kBtnA);
    return ok;
}

bool TestRosterTakesOpenings(const wchar_t* dataDir) {
    g_exeDir = L".";
    auto config = GetConfigCopy();
    config.modDir = dataDir;
    SetConfigAndApply(config, false);
    LoadExecRulesTable();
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
        const auto buttons = match.Frame() & ~kDirMask;
        if (buttons == kBtnA || buttons == kBtnB || buttons == kBtnC || buttons == kBtnD) ++attacks;
    }
    printf("In-range grounded openings attacked: %d/%d\n", attacks, g_charTacticsCount);
    return attacks == 36 && g_charTacticsCount == 36;
}

bool TestRosterPunishes(const std::string& code, const FighterPlan& plan, int role, bool facingRight) {
    Match match(code.c_str());
    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "az");
    match.cpu.Set(kOffFacingLeft, !facingRight);
    match.cpu.SetAction("CmnActCrouchGuard", 1, 1);
    match.cpu.Set(kOffBlockstun, 12);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffPosX, facingRight ? 100000 : -100000);
    match.opponent.SetAction("NmlAtk6B", 13, 1); // Azrael: 13 startup, 6 active, 37 recovery, -24.
    match.opponent.Set(kOffHitboxCount, 1);
    match.Frame(5, role);
    match.opponent.Set(kOffHitboxCount, 0);
    match.opponent.Set(kOffActionTime, 32);
    match.cpu.Set(kOffBlockstun, 0);
    const uint16_t input = match.Frame(5, role);
    const auto* opener = plan.Starter(100000, 24, false, 0, false);
    if (!opener || !ExpectInput("punish before recovery ends", input, RelDir(opener->dir, facingRight) | opener->button)) return false;

    const auto* example = plan.Combo(opener->state, false, 0);
    match.cpu.SetAction(opener->state.c_str(), opener->startup, 2);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffHitstun, 24);
    match.opponent.HitBy(example ? example->hitCredit.c_str() : opener->state.c_str(), 1);
    match.Frame(5, role);
    if (const auto* clip = g_cpuState[1].recording) {
        for (size_t i = g_cpuState[1].recordingFrame; i < clip->frames.size(); ++i) {
            const auto next = match.Frame(5, role);
            const int buttons = clip->frames[i] & ~kDirMask;
            if (i >= clip->firstFollowup && buttons) {
                return ExpectInput("follow the punish with the recorded attack", next,
                                   RelDir(clip->frames[i] & kDirMask, facingRight) | buttons);
            }
        }
        return false;
    }
    // Susano'o keeps his close meterless route; other starters can first use a gatling.
    for (int i = 0; i < 4; ++i) {
        match.cpu.Set(kOffActionTime, opener->startup + i + 1);
        if ((match.Frame(5, role) & ~kDirMask) != 0) return true;
    }
    fprintf(stderr, "%s: %s punish had no conversion (%s)\n", code.c_str(), opener->state.c_str(), g_liveTel.lastMode);
    return false;
}

bool TestRecordedInputs(const std::string& code, const FighterPlan& plan, bool facingRight, const RecordedCombo* clip) {
    if (!clip) return false;
    const auto* move = plan.Move(clip->starter.c_str());
    Match match(code.c_str());
    match.cpu.Set(kOffFacingLeft, !facingRight);
    match.cpu.SetAction(move->state.c_str(), 0, 1);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffHitstun, 0);
    if (clip->target == 2) match.opponent.Set(kOffPosY, 85000);
    match.opponent.SetAction(clip->target == 2 ? "CmnActJumpDown" : "CmnActStand", 7, 1);
    for (int tick = 0; tick < move->startup; ++tick) {
        match.cpu.Set(kOffActionTime, tick);
        match.Frame(5, kRoleHuman);
        if (g_cpuState[1].recording) return false; // never commit before contact
    }
    match.cpu.Set(kOffActionTime, move->startup);
    match.opponent.SetAction("CmnActDamageLv3", 1, 2);
    match.opponent.Set(kOffHitstun, 20);
    match.opponent.HitBy(clip->hitCredit.c_str(), 1);
    const size_t start = (std::min)(static_cast<size_t>(move->startup), clip->firstFollowup);
    const int opener = clip->frames[0] & ~kDirMask;
    size_t release = 0;
    while (release < clip->frames.size() && (clip->frames[release] & opener)) ++release;
    for (size_t i = start; i < clip->frames.size(); ++i) {
        if (i == start + 3) {
            // Live facing can change mid-route; a recording contains its own sideswaps.
            match.cpu.Set(kOffFacingLeft, facingRight);
            match.cpu.SetAction("Followup", 0, 3);
        }
        match.cpu.Set(kOffHitstop, i < start + 9 ? 10 : 0);
        int buttons = clip->frames[i] & ~kDirMask;
        if (i < release) buttons &= ~opener;
        const auto actual = match.Frame(5, kRoleHuman);
        if (!ExpectInput(clip->sample.c_str(), actual, buttons | RelDir(clip->frames[i] & kDirMask, facingRight)) ||
            g_cpuState[1].recording != clip) return false;
    }
    match.cpu.Set(kOffHitstop, 0);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.SetAction("CmnActUkemi", 1, 4);
    return ExpectInput("return control to human-like AI on tech", match.Frame(4, kRoleHuman), 4) &&
        !g_cpuState[1].recording && SafeReadCpuMacroActive(match.cpu.data) == 0;
}

bool TestRosterConversions() {
    int punishes = 0, recordings = 0, antiAirs = 0;
    for (const auto& entry : g_fighterPlans) {
        if (entry.second.combos.empty()) return false;
        for (bool facingRight : {false, true}) {
            for (int role : {kRoleBoss, kRoleHuman}) {
                if (!TestRosterPunishes(entry.first, entry.second, role, facingRight)) return false;
                ++punishes;
            }
            const auto* basic = entry.second.Combo(entry.second.combos.front().starter, 0, 0);
            if (!TestRecordedInputs(entry.first, entry.second, facingRight, basic)) return false;
            ++recordings;
            for (const auto& c : entry.second.combos) {
                if (c.target != 2 || c.heat != 0) continue;
                const auto* air = entry.second.Combo(c.starter, 2, 0);
                if (!TestRecordedInputs(entry.first, entry.second, facingRight, air)) return false;
                ++antiAirs;
                break;
            }
        }
    }
    printf("Punish-to-confirm cases: %d; complete meterless grounded playbacks: %d; anti-air playbacks: %d\n", punishes, recordings, antiAirs);
    return punishes == 144 && recordings == 72 && antiAirs > 0;
}

bool TestRecordingGuards() {
    const auto* plan = FindFighterPlan("rg");
    if (!plan) return false;
    const auto* lowHeat = plan->Combo("NmlAtk5B", false, 4999);
    const auto* cashout = plan->Combo("NmlAtk5B", false, 5000);
    const auto* crouch = plan->Combo("NmlAtk5B", true, 0);
    if (!lowHeat || lowHeat->heat != 0 || !cashout || cashout->heat != 50 || !crouch || crouch->target != 1) return false;

    Match match("rg");
    match.cpu.SetAction("NmlAtk5B", 8, 1);
    match.opponent.SetAction("CmnActCrouchGuard", 1, 2);
    match.opponent.Set(kOffBlockstun, 12);
    match.opponent.Set(kOffHitstun, 0);
    match.Frame(5, kRoleHuman);
    if (g_cpuState[1].recording) return false;

    match.cpu.SetAction("NmlAtk5B", 8, 2);
    match.opponent.SetAction("CmnActDamageLv3", 1, 3);
    match.opponent.Set(kOffBlockstun, 0);
    match.opponent.Set(kOffHitstun, 16);
    match.opponent.HitBy("NmlAtk5B", 1);
    match.Frame(5, kRoleHuman);
    if (!g_cpuState[1].recording) return false;
    match.opponent.SetAction("CmnActAirUkemi", 1, 4); // stale counter on first tech frame
    if (!ExpectInput("abandon the recording on tech", match.Frame(4, kRoleHuman), 4) || g_cpuState[1].recording) return false;

    Match late("rg");
    strcpy_s(reinterpret_cast<char*>(late.opponent.data + kOffCharAbbr), 4, "az");
    late.cpu.SetAction("CmnActStand", 12, 1);
    late.opponent.Set(kOffHitstun, 0);
    late.opponent.Set(kOffHitboxCount, 1);
    late.opponent.SetAction("NmlAtk6B", 17, 1);
    late.Frame();
    late.opponent.Set(kOffHitboxCount, 0);
    late.opponent.Set(kOffActionTime, 54); // two frames left: even Ragna 5A is too slow
    return (late.Frame() & ~kDirMask) == 0 && ExpectInput("vanilla role", late.Frame(6, kRoleVanilla), 6);
}

bool TestDefendingBlockstring(int role, bool right) {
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
        third = match.Frame(back, role);
        match.cpu.Set(kOffBlockstun, 3);
        match.Frame(back, role);
    }
    bool ok = ExpectInput("Barrier against repeated close blocks", third, back | kBtnBarrier);
    match.opponent.SetAction("NmlAtk6B", 17, 4);
    match.opponent.Set(kOffHitboxCount, 1);
    match.cpu.Set(kOffBlockstun, 9);
    match.Frame(back, role);
    match.opponent.Set(kOffHitboxCount, 0);
    match.opponent.Set(kOffActionTime, 37);
    match.opponent.Set(kOffPosX, right ? 620000 : -620000);
    match.cpu.Set(kOffBlockstun, 0);
    ok &= ExpectInput("move after a blocked string ends outside punish range", match.Frame(back, role), right ? 6 : 4);
    match.opponent.Set(kOffHitboxCount, 1);
    match.opponent.Set(kOffPosX, right ? 125000 : -125000);
    match.opponent.SetAction("NmlAtk2B", 9, 5);
    match.cpu.Set(kOffBlockstun, 10);
    const auto resumed = match.Frame(back, role);
    ok &= ExpectInput("guard when pressure resumes", resumed & kDirMask, back);
    // A delayed, slow follow-up leaves a real gap even if the defender's
    // animation still says crouch guard. Don't swing until blockstun ends.
    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "su");
    match.opponent.SetAction("NmlAtk6C", 3, 6);
    match.opponent.Set(kOffHitboxCount, 0);
    match.cpu.Set(kOffBlockstun, 1);
    ok &= ExpectInput("block the overhead while still in blockstun", match.Frame(back, role),
                      (right ? 4 : 6) | kBtnBarrier);
    match.cpu.Set(kOffBlockstun, 0);
    match.opponent.Set(kOffActionTime, 7);
    int button = match.Frame(back, role) & ~kDirMask;
    if (!button) { // Barrier held A+B. A jab may need one frame to release first.
        match.opponent.Set(kOffActionTime, 8);
        button = match.Frame(back, role) & ~kDirMask;
    }
    if (button != kBtnA && button != kBtnB && button != kBtnC && button != kBtnD) {
        fputs("missed the slow reset while leaving guard\n", stderr);
        return false;
    }
    return ok;
}

bool TestSpacingAgainstBackwalk(const std::string& code, const FighterPlan& plan, int role, bool right) {
    Match match(code.c_str());
    const int sign = right ? 1 : -1;
    match.cpu.Set(kOffFacingLeft, !right);
    match.cpu.Set(kOffBarrier, 10000);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.SetAction("CmnActBWalk", 1, 1);
    int selfX = 0, enemyX = 650000, lastForward = -30, previousDir = 5, idleFrames = 0;
    bool running = false;
    for (int frame = 0; frame < 210; ++frame) {
        // No attacks and no blockstun. The opponent walks back to the corner;
        // only the CPU's emitted movement can reduce this separation.
        enemyX = (std::min)(930000, enemyX + 4500);
        match.cpu.Set(kOffPosX, sign * selfX);
        match.opponent.Set(kOffPosX, sign * enemyX);
        match.cpu.SetAction(running ? "CmnActFDash" : (previousDir == 6 ? "CmnActFWalk" : "CmnActStand"), frame + 1, running ? 2 : 1);
        const uint16_t word = match.Frame(5, role);
        const int dir = RelDir(word & kDirMask, right);
        const int buttons = word & ~kDirMask;
        if (buttons) {
            for (const auto& entry : plan.moves) {
                const auto& m = entry.second;
                if (m.dir == dir && m.button == buttons && m.reach >= enemyX - selfX) return true;
            }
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
        for (int role : {kRoleBoss, kRoleHuman}) {
            for (bool right : {false, true}) {
                if (TestSpacingAgainstBackwalk(entry.first, entry.second, role, right)) ++caught;
            }
        }
    }
    printf("Moving backwalk targets caught in poke range: %d/144\n", caught);
    return caught == 144;
}

bool TestRapidCancelPressure(int role, bool cancel, bool walksAway) {
    Match match("su");
    strcpy_s(reinterpret_cast<char*>(match.opponent.data + kOffCharAbbr), 4, "az");
    match.cpu.SetAction("CmnActCrouchGuard", 1, 1);
    match.cpu.Set(kOffBlockstun, 10);
    match.opponent.Set(kOffHitstun, 0);
    match.opponent.Set(kOffHitCount, 0);
    match.opponent.Set(kOffHeatMeter, 7000);
    match.opponent.SetAction("NmlAtk6B", 17, 1);
    match.opponent.Set(kOffHitboxCount, 1);
    match.Frame(1, role);
    match.opponent.Set(kOffHitboxCount, 0);
    match.opponent.Set(kOffActionTime, 32);
    match.cpu.Set(kOffBlockstun, 0);
    if (cancel) match.opponent.Set(kOffHeatMeter, 2000);
    const uint16_t out = match.Frame(1, role);
    if (!cancel) return (out & ~kDirMask) != 0; // Having Heat isn't a cancel.
    if (!ExpectInput("discard the old recovery on RC", out, 1)) return false;
    if (walksAway) {
        match.cpu.SetAction("CmnActStand", 1, 2);
        match.opponent.SetAction("CmnActBWalk", 1, 2);
        match.opponent.Set(kOffPosX, 620000);
        return ExpectInput("reposition after RC into retreat", match.Frame(5, role), 6);
    }
    match.opponent.SetAction("NmlAtk2B", 9, 2);
    match.opponent.Set(kOffHitboxCount, 1);
    match.cpu.Set(kOffBlockstun, 10);
    return ExpectInput("defend the new string after RC", match.Frame(1, role), 1);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    LoaderConfig config;
    config.enableAdaptiveLearning = false;
    SetConfigAndApply(config, false);
    for (const auto& rule : kComboRules) g_execRules[g_execRulesCount++] = rule;
    RuntimeCharTactics susanoo;
    strcpy_s(susanoo.abbr, "su");
    susanoo.r5A = 237800;
    susanoo.r2A = 237800;
    susanoo.r5B = 385400;
    susanoo.r2C = 147600;
    susanoo.hvyBtn = kBtnB;
    g_charTactics[g_charTacticsCount++] = susanoo;

    bool ok = TestDoubleJump();
    ok &= TestForwardJump();
    ok &= TestOverdrive();
    ok &= TestMissingRule();
    ok &= TestNoRepeatedGatling();
    ok &= TestSusanooTakesHisTurn();
    ok &= TestSusanooMeterlessConfirm();
    ok &= TestSusanoo5BConversions();
    ok &= TestSusanooBlocked5B();
    ok &= TestPokeAfterGuard();
    ok &= TestPokeAgainstBackwalk();
    ok &= TestSusanoo6BGap();
    ok &= TestJabTickThrow(false);
    ok &= TestJabTickThrow(true);
    ok &= TestGuardExit();
    ok &= TestSelectiveInstantBlock();
    ok &= TestRunAndTechDecisions();
    ok &= TestRosterTakesOpenings(argc > 1 ? argv[1] : L"dist");
    ok &= TestRosterConversions();
    ok &= TestRecordingGuards();
    for (int role : {kRoleBoss, kRoleHuman}) {
        for (bool right : {false, true}) ok &= TestDefendingBlockstring(role, right);
    }
    ok &= TestRosterSpacing();
    for (int role : {kRoleBoss, kRoleHuman}) {
        ok &= TestRapidCancelPressure(role, false, false);
        ok &= TestRapidCancelPressure(role, true, false);
        ok &= TestRapidCancelPressure(role, true, true);
    }
    if (ok) puts("Combo sequencer tests passed");
    return ok ? 0 : 1;
}
