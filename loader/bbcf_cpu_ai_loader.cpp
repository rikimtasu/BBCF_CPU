// bbcf_cpu_ai_loader.cpp
// Win32 (x86) DinputDllWrapper companion for HaiKamDesu/BBCF-Improvement-Mod.
//
// Layer 1 (Zero-Disk-Touch PAC Redirection):
// - Forwards DirectInput8Create to system32\dinput8.dll
// - IAT-hooks BBCF.exe's KERNEL32!CreateFileA / CreateFileW
// - Redirects data\Char\char_*_scr.pac reads to <ModDir>\<Profile>\data\Char\<file>
// - Automatically bypasses in Online (GameMode == 15) and ReplayTheater (GameMode == 11)
//
// Layer 2 (Universal Boss Tactical, Combo & Meter Engine v3):
// - Hooks InputSlot::ConsumePackedInput at BBCF.exe+0x1538F0 via a clean 6-byte trampoline
//   (BBCF-IM hooks the upstream call site at 0x15A338 -> zero overlap!).
// - Runs in ALL offline CPU modes: VS CPU (Beginner..Hell), Arcade, Survival, Abyss, Story, Training.
// - Identifies CPU-controlled players strictly via BBCF.exe+0x7F530 logic:
//     Arcade (1) & Versus (5): GameStateSingleton+0x118+idx*0x710 != 1
//     Training (6):            Training dummy CPU flag via 0x15A323 -> 0x2DAA00
//     Story/Abyss/Other:       ctrl != humanSide
// - Features:
//     1. Frame-1 Rising-Edge Throw Tech
//     2. Smart Defensive Blue Burst & Corner-Aware Frame-1 Tech
//     3. Real-Time Jin Dustloop Optimal Combo Sequencer (Meterless Hard-Knockdown BnBs)
//     4. Real-Time HP-Aware Lethal Kill-Confirm Meter Cash-Out (Jin saves Heat & OD until kill!)
//     5. Projectile-Aware Iron Defense + Safe Instant Block + Barrier Guard + Barrier Brake
//     6. Frame-1 Input Reading (Anti-Air 2C -> Air BnB, Blocked-DP/Whiff Punish 5C, Dash Check)
//     7. Relentless Meaty Okizeme (Safe DP-bait + 2B/2A/6A/Throw) & Safe Stagger Blockstrings
//     8. Active Dash-Block Neutral Footsies & Real-Time .jonbin Hitbox-Only Gate
//
// Layer 3 (In-Game Dear ImGui Config UI [F2]):
// - Hooks BBCF.exe+0x3B8BA EndScene call-site via overlay_ui.cpp (zero conflict with BBCF-IM's F1 UI!)

#include "ai_config.h"
#include "version.h"
#include "fighter_plan.h"
#include "overlay_ui.h"

#include <unknwn.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <mutex>

namespace {

// Verified BBCF.exe (Steam x86) static singleton RVAs:
constexpr uintptr_t kGameStateSingletonRva = 0x8903B0;
constexpr uintptr_t kGameStateGuardRva = 0x8929C0;
constexpr uintptr_t kGameModeOffset = 0x108;
constexpr uintptr_t kGameStateOffset = 0x10C;
constexpr uintptr_t kPlayerTypeBaseOffset = 0x118;
constexpr uintptr_t kPlayerTypeStride = 0x710;
// Verified via zword on OBJ_CCharBase::IsCpuControlled (BBCF.exe+0x17E640 -> 0x47E6D0):
// PlayerMatchInfo[idx] = GameStateSingleton + 0x1648 + idx*0x20; +0x10 is isHuman (0=CPU, 1=Human).
constexpr uintptr_t kPlayerMatchInfoBaseOffset = 0x1648;
constexpr uintptr_t kPlayerMatchInfoStride = 0x20;
constexpr uintptr_t kPlayerMatchInfoIsHumanOffset = 0x10;
constexpr uintptr_t kP1CharDataPtrOffset = 0x25E8;
constexpr uintptr_t kP2CharDataPtrOffset = 0x25EC;
constexpr uintptr_t kHumanSideOffset = 0x25F0;
constexpr uintptr_t kP1ControllerIdOffset = 0x25F4;
constexpr uintptr_t kP2ControllerIdOffset = 0x25F8;

constexpr int kGameModeArcade = 1;
constexpr int kGameModeVersus = 5;
constexpr int kGameModeTraining = 6;
constexpr int kGameModeReplayTheater = 11;
constexpr int kGameModeOnline = 15;
constexpr int kGameStateInMatch = 15;

// Universal InputSlot::ConsumePackedInput (0x1538F0: 55 8B EC 83 EC 3C)
constexpr uintptr_t kConsumeInputRva = 0x1538F0;
constexpr size_t kConsumeInputStolenBytes = 6;
constexpr uintptr_t kInputSlotStride = 0x1C;

// Training Dummy CPU call site (0x15A323 -> 0x2DAA00)
constexpr uintptr_t kTrainingCpuCallSiteRva = 0x15A323;
constexpr uintptr_t kTrainingCpuTargetRva = 0x2DAA00;

// Verified CharData field offsets (BBCF-Improvement-Mod src/Game/CharData.h + BBCF.exe):
constexpr uintptr_t kOffHitstop = 0x0008;
constexpr uintptr_t kOffStateChangedCount = 0x0018;
constexpr uintptr_t kOffHurtboxCount = 0x0094;
constexpr uintptr_t kOffHitboxCount = 0x0098;
constexpr uintptr_t kOffActionTime = 0x0160;
constexpr uintptr_t kOffOverdriveTimeleft = 0x01C0;
constexpr uintptr_t kOffMoveSuperflashTime = 0x01D4;
constexpr uintptr_t kOffSuperflashTime = 0x01DC;
constexpr uintptr_t kOffLastChildEntity = 0x022C;
constexpr uintptr_t kOffExtraChildEntities = 0x0230;
constexpr uintptr_t kOffMainChildEntity = 0x024C;
constexpr uintptr_t kOffFacingLeft = 0x0264;
constexpr uintptr_t kOffPosX = 0x0268;
constexpr uintptr_t kOffPosY = 0x026C;
constexpr uintptr_t kOffStateBitflags = 0x025C;  // (flags & 0x600) == 0 -> hitbox truly active
constexpr uintptr_t kOffTypeOfAttack = 0x0488;   // 1=normal, 2=special, 3=DD/EA, 5=AH
constexpr uintptr_t kOffMoveDamage = 0x0490;
constexpr uintptr_t kOffAtkLowLevel = 0x04EA;    // int8_t > 0 => Low (Gedan: hits standing -> crouch guard!)
constexpr uintptr_t kOffAtkMidLevel = 0x04EB;    // int8_t > 0 => Overhead (Chudan: hits crouching -> stand guard!)
constexpr uintptr_t kOffAtkAirLevel = 0x04EC;    // int8_t > 0 => Air-unblockable (requires Air Barrier!)
constexpr uintptr_t kOffInvulnBitfield = 0x0998;
constexpr uintptr_t kOffCurrentHP = 0x09D4;
constexpr uintptr_t kOffMaxHP = 0x09D8;
constexpr uintptr_t kOffCurrentSprite = 0x1338;
constexpr uintptr_t kOffCurrentAction = 0x2070;
constexpr uintptr_t kOffCharAbbr = 0x2248;
constexpr uintptr_t kOffBlockstun = 0x2274;
constexpr uintptr_t kOffHitstun = 0x5170;
constexpr uintptr_t kOffHitCount = 0x5770;
constexpr uintptr_t kOffComboDamage = 0x5780;
constexpr uintptr_t kOffHitByAction = 0x57E0;
constexpr uintptr_t kOffHeatMeter = 0x5AD4;      // 0..10000 (5000 = 50% Heat)
constexpr uintptr_t kOffOverdriveMeter = 0x5AE4; // 0..100000 (100000 = Ready)
constexpr uintptr_t kOffBarrier = 0x5B04;        // 0..10000

// Verified via zword on sub_5c5f80 / sub_5c5ec0 / sub_5c5aa0 / sub_5ca700 (BBCF.exe+0x1CA921):
// In sub_5ca700, when IsCpuControlled()==1:
//   1. sub_5c5aa0 runs FIRST, injecting virtual skill bits (0x1E690) if 0x1E6A8==0, AND setting
//      button held/not-held flags from 0x1E704[0..5] (A,B,C,D,E,F) & 0x1E71C[0..5] (mash).
//   2. If 0x1E6A8==0, sub_5ca700 returns early (100% native BBScript 1-frame skill execution!).
//   3. If 0x1E6A8!=0, sub_5ca700 parses InputSlot[idx] (we sync 0x1E704[0..5] with outWord so
//      sub_5c5aa0 NEVER leaves conflicting NOT_HELD flags on buttons we press!).
constexpr uintptr_t kOffSkillTableBase = 0x5B28;
constexpr uintptr_t kSkillStride = 0x2B4;
constexpr uintptr_t kSkillMacroLenOff = 0x9C;        // skill+0x9C (0x5B28+0x9C=0x5BC4) = native macro len
constexpr uintptr_t kOffCpuActiveSkillIdx = 0x1E690; // int32_t (-1 = none)
constexpr uintptr_t kOffCpuThinkCooldown = 0x1E6A0;  // int32_t (0 => sub_5c5f80 thinks immediately!)
constexpr uintptr_t kOffCpuHesitation = 0x1E6A4;     // int32_t
constexpr uintptr_t kOffCpuMacroActive = 0x1E6A8;    // int32_t (1 => sub_5ca700 consumes InputSlot!)
constexpr uintptr_t kOffCpuFrameCounter = 0x1E6FC;   // int32_t (incremented in sub_5c5f80)
constexpr uintptr_t kOffCpuHeldButtons = 0x1E704;    // int32_t[6] native CPU held expiration frames (A..F)
constexpr uintptr_t kOffCpuMashButtons = 0x1E71C;    // int32_t[6] native CPU auto-mash timers (A..F)

// Packed battle input bit flags (verified in BBCF.exe+0x1538F0):
constexpr uint16_t kBtnA = 16;
constexpr uint16_t kBtnB = 32;
constexpr uint16_t kBtnC = 64;
constexpr uint16_t kBtnD = 128;
constexpr uint16_t kBtnBarrier = kBtnA | kBtnB;
constexpr uint16_t kBtnThrow = kBtnB | kBtnC;
constexpr uint16_t kBtnBurstOD = kBtnA | kBtnB | kBtnC | kBtnD;
constexpr uint16_t kDirMask = 0x000F;

using DirectInput8Create_t = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
using CreateFileA_t = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using CreateFileW_t = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using ConsumeInput_t = void(__thiscall*)(void* inputSlot);
using GetTrainingCpuInput_t = int(__thiscall*)(void* thisPtr, int playerIndex, uint16_t* outInput);

HMODULE g_selfModule = nullptr;
HMODULE g_realDinput = nullptr;
DirectInput8Create_t g_origDirectInput8Create = nullptr;
CreateFileA_t g_origCreateFileA = nullptr;
CreateFileW_t g_origCreateFileW = nullptr;
ConsumeInput_t g_origConsumeInput = nullptr;
GetTrainingCpuInput_t g_origGetTrainingCpuInput = nullptr;
uint8_t* g_trampolineMem = nullptr;

bool g_iatOkA = false;
bool g_iatOkW = false;
bool g_consumeHookOk = false;
bool g_trainingHookOk = false;
bool g_overlayHookOk = false;
std::once_flag g_initLogOnce;

uintptr_t g_slotBase = 0;
uintptr_t g_lastSeenSlot = 0;
bool g_trainingCpuActive[2] = {false, false};
bool g_loggedLiveForMatch[2] = {false, false};

// CPU vs CPU state (safely saves & restores PlayerMatchInfo[0..1].isHuman)
bool g_cpuVsCpuApplied = false;
int32_t g_savedMatchInfoIsHuman[2] = {1, 0};
bool g_roundAlreadyScored = false;
int g_cVcP1Wins = 0;
int g_cVcP2Wins = 0;
int g_cVcDraws = 0;
int g_cVcTotalRounds = 0;

std::mutex g_logMutex;
std::mutex g_cfgMutex;
std::mutex g_telMutex;
std::wstring g_exeDir;
std::wstring g_iniPath;
std::wstring g_logPath;

LoaderConfig g_cachedCfg;
bool g_hasCachedCfg = false;
LiveMatchTelemetry g_liveTel;

enum class ComboJump { None, Forward, High, Double };
constexpr int kComboActionLimit = 16;

struct CpuTacticalState {
    int32_t lastEnemyStateChange = -1;
    int32_t lastSelfStateChange = -1;
    int32_t prevEnemyX = 0;
    int32_t previousDistance = 0;
    bool enemyWasOnRight = false;
    bool hasPrevEnemyX = false;
    bool enemyHitboxSeen = false;
    bool blockedCurrentEnemyState = false;
    int enemyZeroHitboxStreak = 0;
    int enemyIdleFrames = 0;
    int postBlockHoldFrames = 0;

    int brakeHoldFrames = 0;
    uint16_t brakeDir = 4;
    int ibHoldFrames = 0;
    uint16_t ibGuardDir = 1;
    bool ibUseBarrier = false;
    int ibCooldownFrames = 0;

    int throwTechPulse = 0;
    uint16_t lastInput = 5;
    int punishHoldFrames = 0;
    uint16_t punishInput = 5;

    int okiCycle = 0;
    int blockStringHits = 0;
    int blockStringJitter = 0;
    int neutralDashCooldown = 0;
    int neutralPokeCooldown = 0;
    int odCancelCooldown = 0;
    int throwCooldown = 0;
    int exFreezeUsed = 0;
    int enemyPostBlockFrames = 30;
    int enemyPostWakeupFrames = 30;
    int32_t prevEnemyBlockstun = 0;
    int32_t prevSelfBlockstun = 0;
    int defendedHits = 0;
    int previousEnemyHeat = -1;
    int cancelledEnemyState = -1;
    int cancelWatchFrames = 0;
    int enemyGuardMeter = 0;
    int enemyGuardDecayTimer = 0;
    bool waitingForTickThrow = false;
    bool pressureHitBlocked = false;
    ComboJump comboJump = ComboJump::None;
    ComboJump pendingComboJump = ComboJump::None;
    char comboActions[kComboActionLimit][32] = {};
    int comboActionCount = 0;
    int32_t previousEnemyHitCount = 0;
    int32_t hitCountBeforeAction = 0;
    bool confirmedThisAction = false;
    uint32_t actionStartTick = 0;
    bool startedFacingRight = true;
    bool startedGrounded = false;
    bool startedVsAir = false;
    bool startedVsCrouch = false;
    bool enemyWasCrouching = false;
    int lastEnemyActionTime = 0;
    int enemyMoveFrame = 0;
    int framesOutOfBlock = 0;
    const FighterPlan* fighterPlan = nullptr;
    const RecordedCombo* recording = nullptr;
    bool recordingFacingRight = true;
    uint16_t releasedOpener = 0;
    size_t recordingFrame = 0;
    bool usedRecording = false;
    bool susanooMeterless = false;
    bool susanooTriedKick = false;
    int cornerFreezeUsed = 0;
    uint32_t rngState = 0x9E3779B9u;

    // Hybrid v4.0 surgical authority & Instant-Block state
    bool wasDllOverride = false;
    bool prevSentBack = false;
    uint32_t statIbResets = 0;
    uint32_t statGuardFrames = 0;
    uint32_t statBarrierFrames = 0;
    uint32_t statThrowTechs = 0;
    uint32_t statPunishes = 0;
    uint32_t statDllFrames = 0;
    uint32_t statBbFrames = 0;

    // Frame-accurate macro queue (for 66 dash close-in / throw pickup)
    uint16_t macroSteps[16] = {};
    int macroLen = 0;
    int macroIdx = 0;
    bool macroIsCombo = false;
    bool roundStartGambitDone = false;
    bool hadDamageInRound = false;
    char lastComboFiredAct[32] = {};
    uint32_t lastComboFiredTick = 0;
    int blockStaggerFrames = 0;
    int neutralWalkDir = 0; // 0=none, 1=fwd, -1=back
    int neutralWalkFrames = 0;

    uint32_t frameTick = 0;
};

CpuTacticalState g_cpuState[2];

// -----------------------------------------------------------------------------
// v5.0 REAL-TIME ADAPTIVE OPPONENT HABIT LEARNER ("MIND-READER")
// Learns what the opponent (human or CPU) likes to do on the fly across rounds,
// decays slowly every ~20s so it re-adapts if the opponent switches tactics,
// and dynamically shifts Boss AI's counters (shimmy DP baits, frametraps, throws,
// anti-air hair-triggers, anti-zoning rushdown, and move-specific punishes!).
// -----------------------------------------------------------------------------
struct TrackedEnemyMove {
    char act[32] = {};
    int uses = 0;
    int hitUs = 0;
    int blockedUs = 0;
    int whiffed = 0;
};

struct OpponentHabitModel {
    char opponentAbbr[4] = {};
    int totalEvents = 0;
    int decayTimer = 0;

    int blockedByEnemy = 0;
    int hitOnEnemy = 0;
    int wakeupOpps = 0;
    int wakeupMashes = 0;
    int wakeupReversals = 0;
    int postBlockOpps = 0;
    int postBlockMashes = 0;
    int jumpCount = 0;
    int projectileCount = 0;
    int rushDashCount = 0;
    int throwAttempts = 0;
    int lowCount = 0;
    int overheadCount = 0;

    int32_t lastTrackedEnemyState = -1;
    int32_t prevEnemyHitstun = 0;
    bool prevEnemyInAir = false;
    bool prevEnemyFDash = false;
    bool prevEnemyProj = false;
    bool curMoveCountedHit = false;
    bool curMoveCountedBlock = false;
    int curMoveSlot = -1;
    bool wakeupWindowCounted = false;
    bool postBlockWindowCounted = false;

    TrackedEnemyMove moves[16];
    int moveCount = 0;
};

struct AdaptiveCounters {
    bool active = false;
    int samples = 0;
    int turtlePct = 0;
    int mashPct = 0;
    int dpPct = 0;
    int jumpPct = 0;
    int zonePct = 0;
    int rushPct = 0;
    int throwPct = 0;

    bool counterTurtle = false;
    bool counterMasher = false;
    bool counterWakeupDp = false;
    bool counterJumper = false;
    bool counterZoner = false;
    bool counterRush = false;
    bool counterThrower = false;
    bool curMoveIsSpammed = false;
    bool curMoveFrequentlyWhiffs = false;

    char topMove[32] = "-";
    int topMoveCount = 0;
    char planSummary[64] = "Gathering opponent habits...";
};

OpponentHabitModel g_habitModel[2];
std::mutex g_habitMutex;

void ResetHabitModel(OpponentHabitModel& hm, const char* oppAbbr) {
    hm = OpponentHabitModel{};
    if (oppAbbr && oppAbbr[0]) {
        hm.opponentAbbr[0] = oppAbbr[0];
        hm.opponentAbbr[1] = oppAbbr[1];
        hm.opponentAbbr[2] = '\0';
    }
}

int FindOrInsertTrackedMove(OpponentHabitModel& hm, const char* act) {
    if (!act || act[0] == '\0') return -1;
    for (int i = 0; i < hm.moveCount; ++i) {
        if (strcmp(hm.moves[i].act, act) == 0) return i;
    }
    int slot = -1;
    if (hm.moveCount < 16) {
        slot = hm.moveCount++;
    } else {
        int minIdx = 0;
        for (int i = 1; i < 16; ++i) {
            if (hm.moves[i].uses < hm.moves[minIdx].uses) minIdx = i;
        }
        slot = minIdx;
    }
    hm.moves[slot] = TrackedEnemyMove{};
    strncpy_s(hm.moves[slot].act, act, _TRUNCATE);
    return slot;
}

void ClearMacro(CpuTacticalState& st) {
    st.macroLen = 0;
    st.macroIdx = 0;
    st.macroIsCombo = false;
    st.pendingComboJump = ComboJump::None;
}

inline uint16_t RelDir(uint16_t relNum, bool facingRight) {
    if (facingRight) return relNum;
    switch (relNum) {
        case 1: return 3;
        case 3: return 1;
        case 4: return 6;
        case 6: return 4;
        case 7: return 9;
        case 9: return 7;
        default: return relNum;
    }
}

inline uint32_t NextRand(CpuTacticalState& st, int32_t mixA, int32_t mixB) {
    uint32_t x = st.rngState ^ static_cast<uint32_t>(mixA * 2654435761u) ^
                 static_cast<uint32_t>(mixB * 2246822519u) ^
                 static_cast<uint32_t>(GetTickCount()) ^ (st.frameTick * 747796405u);
    if (x == 0) x = 0x6D2B79F5u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    st.rngState = x;
    return x;
}

inline int RandMod(CpuTacticalState& st, int mod, int32_t mixA, int32_t mixB) {
    if (mod <= 1) return 0;
    return static_cast<int>(NextRand(st, mixA, mixB) % static_cast<uint32_t>(mod));
}

void QueueDash(CpuTacticalState& st, bool facingRight, bool isCombo = false) {
    const uint16_t fwd = RelDir(6, facingRight);
    st.macroSteps[0] = fwd;
    st.macroSteps[1] = 5;
    st.macroSteps[2] = fwd;
    st.macroSteps[3] = fwd;
    st.macroLen = 4;
    st.macroIdx = 0;
    st.macroIsCombo = isCombo;
}

void QueueBackDash(CpuTacticalState& st, bool facingRight) {
    const uint16_t back = RelDir(4, facingRight);
    st.macroSteps[0] = back;
    st.macroSteps[1] = 5;
    st.macroSteps[2] = back;
    st.macroSteps[3] = back;
    st.macroLen = 4;
    st.macroIdx = 0;
    st.macroIsCombo = false;
}

void QueueIAD(CpuTacticalState& st, bool facingRight) {
    const uint16_t upFwd = RelDir(9, facingRight);
    const uint16_t fwd = RelDir(6, facingRight);
    st.macroSteps[0] = upFwd;
    st.macroSteps[1] = 5;
    st.macroSteps[2] = fwd;
    st.macroSteps[3] = fwd;
    st.macroLen = 4;
    st.macroIdx = 0;
    st.macroIsCombo = false;
}

// 2-frame Super Jump / High Jump (2 -> 9) for catching high-launched air combos (2C / anti-air / juggle)!
void QueueHighJump(CpuTacticalState& st, bool facingRight, bool isCombo = true) {
    const uint16_t upFwd = RelDir(9, facingRight);
    st.macroSteps[0] = 2;
    st.macroSteps[1] = upFwd;
    st.macroSteps[2] = upFwd;
    st.macroLen = 3;
    st.macroIdx = 0;
    st.macroIsCombo = isCombo;
    if (isCombo) st.pendingComboJump = ComboJump::High;
}

void QueueForwardJump(CpuTacticalState& st, bool facingRight, bool isCombo = true) {
    const uint16_t upFwd = RelDir(9, facingRight);
    st.macroSteps[0] = 5;
    st.macroSteps[1] = upFwd;
    st.macroSteps[2] = upFwd;
    st.macroLen = 3;
    st.macroIdx = 0;
    st.macroIsCombo = isCombo;
}

// Universal BBCF motion macro queuer driven directly by dist/char_combos_exec.tsv (v6.0 Zero-Vanilla Engine!)
bool QueueExecMotion(
    CpuTacticalState& st,
    bool facingRight,
    const char* motion,
    int relDir,
    uint16_t btn,
    bool isCombo) {
    auto d = [&](int n) -> uint16_t { return RelDir(static_cast<uint16_t>(n), facingRight); };
    auto push = [&](int idx, uint16_t w) {
        if (idx >= 0 && idx < 16) st.macroSteps[idx] = w;
    };

    if (!motion || motion[0] == '\0' || strcmp(motion, "N") == 0) {
        const uint16_t dir = d(relDir);
        push(0, static_cast<uint16_t>(dir | btn));
        push(1, dir);
        st.macroLen = 2;
        st.macroIdx = 0;
        st.macroIsCombo = isCombo;
        return true;
    }
    if (strcmp(motion, "HJ") == 0) {
        QueueHighJump(st, facingRight, isCombo);
        return true;
    }
    if (strcmp(motion, "J") == 0) {
        QueueForwardJump(st, facingRight, isCombo);
        return true;
    }
    if (strcmp(motion, "OD") == 0) {
        push(0, static_cast<uint16_t>(5 | kBtnBurstOD));
        push(1, static_cast<uint16_t>(5 | kBtnBurstOD));
        push(2, 5);
        st.macroLen = 3;
        st.macroIdx = 0;
        st.macroIsCombo = isCombo;
        return true;
    }
    if (strcmp(motion, "236") == 0) {
        push(0, 2);
        push(1, d(3));
        push(2, static_cast<uint16_t>(d(6) | btn));
        push(3, d(6));
        st.macroLen = 4;
    } else if (strcmp(motion, "214") == 0) {
        push(0, 2);
        push(1, d(1));
        push(2, static_cast<uint16_t>(d(4) | btn));
        push(3, d(4));
        st.macroLen = 4;
    } else if (strcmp(motion, "623") == 0) {
        push(0, d(6));
        push(1, 2);
        push(2, static_cast<uint16_t>(d(3) | btn));
        push(3, d(3));
        st.macroLen = 4;
    } else if (strcmp(motion, "421") == 0) {
        push(0, d(4));
        push(1, 2);
        push(2, static_cast<uint16_t>(d(1) | btn));
        push(3, d(1));
        st.macroLen = 4;
    } else if (strcmp(motion, "22") == 0) {
        push(0, 2);
        push(1, 5);
        push(2, static_cast<uint16_t>(2 | btn));
        push(3, 5);
        st.macroLen = 4;
    } else if (strcmp(motion, "41236") == 0) {
        push(0, d(4));
        push(1, d(1));
        push(2, 2);
        push(3, d(3));
        push(4, static_cast<uint16_t>(d(6) | btn));
        push(5, d(6));
        st.macroLen = 6;
    } else if (strcmp(motion, "63214") == 0) {
        push(0, d(6));
        push(1, d(3));
        push(2, 2);
        push(3, d(1));
        push(4, static_cast<uint16_t>(d(4) | btn));
        push(5, d(4));
        st.macroLen = 6;
    } else if (strcmp(motion, "236236") == 0) {
        push(0, 2);
        push(1, d(3));
        push(2, d(6));
        push(3, 2);
        push(4, d(3));
        push(5, static_cast<uint16_t>(d(6) | btn));
        push(6, d(6));
        st.macroLen = 7;
    } else if (strcmp(motion, "214214") == 0) {
        push(0, 2);
        push(1, d(1));
        push(2, d(4));
        push(3, 2);
        push(4, d(1));
        push(5, static_cast<uint16_t>(d(4) | btn));
        push(6, d(4));
        st.macroLen = 7;
    } else if (strcmp(motion, "632146") == 0) {
        push(0, d(6));
        push(1, d(3));
        push(2, 2);
        push(3, d(1));
        push(4, d(4));
        push(5, static_cast<uint16_t>(d(6) | btn));
        push(6, d(6));
        st.macroLen = 7;
    } else if (strcmp(motion, "2363214") == 0) {
        push(0, 2);
        push(1, d(3));
        push(2, d(6));
        push(3, d(3));
        push(4, 2);
        push(5, d(1));
        push(6, static_cast<uint16_t>(d(4) | btn));
        push(7, d(4));
        st.macroLen = 8;
    } else if (strcmp(motion, "2141236") == 0) {
        push(0, 2);
        push(1, d(1));
        push(2, d(4));
        push(3, d(1));
        push(4, 2);
        push(5, d(3));
        push(6, static_cast<uint16_t>(d(6) | btn));
        push(7, d(6));
        st.macroLen = 8;
    } else if (strcmp(motion, "66") == 0) {
        push(0, d(6));
        push(1, 5);
        push(2, static_cast<uint16_t>(d(6) | btn));
        push(3, d(6));
        st.macroLen = 4;
    } else if (strcmp(motion, "46") == 0) {
        push(0, d(4));
        push(1, static_cast<uint16_t>(d(6) | btn));
        push(2, d(6));
        st.macroLen = 3;
    } else if (strcmp(motion, "28") == 0) {
        push(0, 2);
        push(1, static_cast<uint16_t>(8 | btn));
        push(2, 5);
        st.macroLen = 3;
    } else if (strcmp(motion, "360") == 0) {
        push(0, d(6));
        push(1, 2);
        push(2, d(4));
        push(3, static_cast<uint16_t>(8 | btn));
        push(4, 5);
        st.macroLen = 5;
    } else if (strcmp(motion, "720") == 0) {
        push(0, d(6));
        push(1, 2);
        push(2, d(4));
        push(3, 8);
        push(4, d(6));
        push(5, 2);
        push(6, d(4));
        push(7, static_cast<uint16_t>(8 | btn));
        push(8, 5);
        st.macroLen = 9;
    } else {
        return false;
    }
    st.macroIdx = 0;
    st.macroIsCombo = isCombo;
    return true;
}

// Tight 3-frame motion macros so air specials & cancel specials NEVER drop!
void QueueQCF(CpuTacticalState& st, bool facingRight, uint16_t btn, bool isCombo) {
    const uint16_t d3 = RelDir(3, facingRight);
    const uint16_t d6 = RelDir(6, facingRight);
    st.macroSteps[0] = 2;
    st.macroSteps[1] = d3;
    st.macroSteps[2] = static_cast<uint16_t>(d6 | btn);
    st.macroLen = 3;
    st.macroIdx = 0;
    st.macroIsCombo = isCombo;
}

void QueueQCB(CpuTacticalState& st, bool facingRight, uint16_t btn, bool isCombo) {
    const uint16_t d1 = RelDir(1, facingRight);
    const uint16_t d4 = RelDir(4, facingRight);
    st.macroSteps[0] = 2;
    st.macroSteps[1] = d1;
    st.macroSteps[2] = static_cast<uint16_t>(d4 | btn);
    st.macroLen = 3;
    st.macroIdx = 0;
    st.macroIsCombo = isCombo;
}

void Queue22(CpuTacticalState& st, uint16_t btn, bool isCombo) {
    st.macroSteps[0] = 2;
    st.macroSteps[1] = 5;
    st.macroSteps[2] = static_cast<uint16_t>(2 | btn);
    st.macroLen = 3;
    st.macroIdx = 0;
    st.macroIsCombo = isCombo;
}

// Tight 6-frame 632146 + btn (Touga Hyojin 632146C / Moonsong j.632146D)
void QueueHCBForward(CpuTacticalState& st, bool facingRight, uint16_t btn) {
    const uint16_t d6 = RelDir(6, facingRight);
    const uint16_t d3 = RelDir(3, facingRight);
    const uint16_t d1 = RelDir(1, facingRight);
    const uint16_t d4 = RelDir(4, facingRight);
    st.macroSteps[0] = d6;
    st.macroSteps[1] = d3;
    st.macroSteps[2] = 2;
    st.macroSteps[3] = d1;
    st.macroSteps[4] = d4;
    st.macroSteps[5] = static_cast<uint16_t>(d6 | btn);
    st.macroLen = 6;
    st.macroIdx = 0;
    st.macroIsCombo = true;
}

std::wstring GetModuleDirW(HMODULE mod) {
    wchar_t buf[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(mod, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return L".";
    std::wstring s(buf, len);
    size_t pos = s.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : s.substr(0, pos);
}

bool IsAbsolutePathW(const std::wstring& p) {
    if (p.size() >= 2 && p[1] == L':') return true;
    if (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\') return true;
    return false;
}

std::wstring ToLowerW(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

bool EndsWithW(const std::wstring& s, const std::wstring& suffix) {
    if (s.size() < suffix.size()) return false;
    return s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool StartsWithW(const std::wstring& s, const std::wstring& prefix) {
    if (s.size() < prefix.size()) return false;
    return s.compare(0, prefix.size(), prefix) == 0;
}

LoaderConfig LoadConfigLocked() {
    LoaderConfig cfg;
    if (g_iniPath.empty()) return cfg;

    const wchar_t* p = g_iniPath.c_str();
    cfg.enabled = GetPrivateProfileIntW(L"CPU_AI", L"Enabled", 1, p) != 0;
    cfg.disableInOnline = GetPrivateProfileIntW(L"CPU_AI", L"DisableInOnline", 1, p) != 0;
    cfg.disableInReplay = GetPrivateProfileIntW(L"CPU_AI", L"DisableInReplay", 1, p) != 0;
    cfg.logEnabled = GetPrivateProfileIntW(L"CPU_AI", L"Log", 1, p) != 0;
    cfg.enableTacticalHook = GetPrivateProfileIntW(L"CPU_AI", L"EnableTacticalHook", 1, p) != 0;
    cfg.enableOverlayUI = GetPrivateProfileIntW(L"CPU_AI", L"EnableOverlayUI", 1, p) != 0;
    cfg.showHudToast = GetPrivateProfileIntW(L"CPU_AI", L"ShowHudToast", 1, p) != 0;
    cfg.menuHotkey = GetPrivateProfileIntW(L"CPU_AI", L"MenuHotkey", VK_F9, p);
    if (cfg.menuHotkey != VK_F8 && cfg.menuHotkey != VK_F9 && cfg.menuHotkey != VK_F10 &&
        cfg.menuHotkey != VK_INSERT && cfg.menuHotkey != VK_HOME) {
        cfg.menuHotkey = VK_F9;
    }

    cfg.enableComboSequencer = GetPrivateProfileIntW(L"CPU_AI", L"EnableComboSequencer", 1, p) != 0;
    cfg.enableSaveMeterForKill = GetPrivateProfileIntW(L"CPU_AI", L"SaveMeterForKill", 0, p) != 0;
    cfg.killHpBonusMargin = GetPrivateProfileIntW(L"CPU_AI", L"KillHpMargin", 0, p);
    if (cfg.killHpBonusMargin < -500) cfg.killHpBonusMargin = -500;
    if (cfg.killHpBonusMargin > 1000) cfg.killHpBonusMargin = 1000;
    cfg.enableOkizeme = GetPrivateProfileIntW(L"CPU_AI", L"EnableOkizeme", 1, p) != 0;
    cfg.enableDashNeutral = GetPrivateProfileIntW(L"CPU_AI", L"EnableDashNeutral", 1, p) != 0;
    cfg.enableSmartBurstTech = GetPrivateProfileIntW(L"CPU_AI", L"EnableSmartBurstTech", 1, p) != 0;

    cfg.enableBarrierBrake = GetPrivateProfileIntW(L"CPU_AI", L"EnableBarrierBrake", 1, p) != 0;
    cfg.enableBarrierGuard = GetPrivateProfileIntW(L"CPU_AI", L"EnableBarrierGuard", 1, p) != 0;
    cfg.enableInstantBlock = GetPrivateProfileIntW(L"CPU_AI", L"EnableInstantBlock", 1, p) != 0;
    cfg.enableIronDefense = GetPrivateProfileIntW(L"CPU_AI", L"EnableIronDefense", 1, p) != 0;
    cfg.enableInputReading = GetPrivateProfileIntW(L"CPU_AI", L"EnableInputReading", 1, p) != 0;
    cfg.enableHitboxGate = GetPrivateProfileIntW(L"CPU_AI", L"EnableHitboxGate", 1, p) != 0;
    cfg.enableAdaptiveLearning = GetPrivateProfileIntW(L"CPU_AI", L"EnableAdaptiveLearning", 1, p) != 0;

    cfg.enableCpuVsCpu = GetPrivateProfileIntW(L"CPU_AI", L"EnableCpuVsCpu", 0, p) != 0;
    cfg.cpuVsCpuP1Role = GetPrivateProfileIntW(L"CPU_AI", L"CpuVsCpuP1Role", kRoleBoss, p);
    cfg.cpuVsCpuP2Role = GetPrivateProfileIntW(L"CPU_AI", L"CpuVsCpuP2Role", kRoleBoss, p);
    if (cfg.cpuVsCpuP1Role < 0 || cfg.cpuVsCpuP1Role > 2) cfg.cpuVsCpuP1Role = kRoleBoss;
    if (cfg.cpuVsCpuP2Role < 0 || cfg.cpuVsCpuP2Role > 2) cfg.cpuVsCpuP2Role = kRoleBoss;
    cfg.enforceBossAuthority = GetPrivateProfileIntW(L"CPU_AI", L"EnforceBossAuthority", 1, p) != 0;

    wchar_t buf[MAX_PATH] = {};
    if (GetPrivateProfileStringW(L"CPU_AI", L"Profile", L"boss", buf, MAX_PATH, p) > 0) {
        cfg.profile = buf;
    }
    if (GetPrivateProfileStringW(L"CPU_AI", L"ModDir", L"BBCF_CPU_AI", buf, MAX_PATH, p) > 0) {
        cfg.modDir = buf;
    }
    g_cachedCfg = cfg;
    g_hasCachedCfg = true;
    return cfg;
}

void WriteIntIni(const wchar_t* key, int val) {
    wchar_t buf[32];
    swprintf_s(buf, L"%d", val);
    WritePrivateProfileStringW(L"CPU_AI", key, buf, g_iniPath.c_str());
}

void SaveConfigLocked(const LoaderConfig& cfg) {
    if (g_iniPath.empty()) return;
    WriteIntIni(L"Enabled", cfg.enabled ? 1 : 0);
    WritePrivateProfileStringW(L"CPU_AI", L"Profile", cfg.profile.c_str(), g_iniPath.c_str());
    WritePrivateProfileStringW(L"CPU_AI", L"ModDir", cfg.modDir.c_str(), g_iniPath.c_str());
    WriteIntIni(L"DisableInOnline", cfg.disableInOnline ? 1 : 0);
    WriteIntIni(L"DisableInReplay", cfg.disableInReplay ? 1 : 0);
    WriteIntIni(L"EnableTacticalHook", cfg.enableTacticalHook ? 1 : 0);
    WriteIntIni(L"EnableOverlayUI", cfg.enableOverlayUI ? 1 : 0);
    WriteIntIni(L"ShowHudToast", cfg.showHudToast ? 1 : 0);
    WriteIntIni(L"MenuHotkey", cfg.menuHotkey);
    WriteIntIni(L"EnableComboSequencer", cfg.enableComboSequencer ? 1 : 0);
    WriteIntIni(L"SaveMeterForKill", cfg.enableSaveMeterForKill ? 1 : 0);
    WriteIntIni(L"KillHpMargin", cfg.killHpBonusMargin);
    WriteIntIni(L"EnableOkizeme", cfg.enableOkizeme ? 1 : 0);
    WriteIntIni(L"EnableDashNeutral", cfg.enableDashNeutral ? 1 : 0);
    WriteIntIni(L"EnableSmartBurstTech", cfg.enableSmartBurstTech ? 1 : 0);
    WriteIntIni(L"EnableIronDefense", cfg.enableIronDefense ? 1 : 0);
    WriteIntIni(L"EnableInputReading", cfg.enableInputReading ? 1 : 0);
    WriteIntIni(L"EnableHitboxGate", cfg.enableHitboxGate ? 1 : 0);
    WriteIntIni(L"EnableBarrierBrake", cfg.enableBarrierBrake ? 1 : 0);
    WriteIntIni(L"EnableBarrierGuard", cfg.enableBarrierGuard ? 1 : 0);
    WriteIntIni(L"EnableInstantBlock", cfg.enableInstantBlock ? 1 : 0);
    WriteIntIni(L"EnableAdaptiveLearning", cfg.enableAdaptiveLearning ? 1 : 0);
    WriteIntIni(L"EnableCpuVsCpu", cfg.enableCpuVsCpu ? 1 : 0);
    WriteIntIni(L"CpuVsCpuP1Role", cfg.cpuVsCpuP1Role);
    WriteIntIni(L"CpuVsCpuP2Role", cfg.cpuVsCpuP2Role);
    WriteIntIni(L"EnforceBossAuthority", cfg.enforceBossAuthority ? 1 : 0);
    WriteIntIni(L"Log", cfg.logEnabled ? 1 : 0);
}

bool TryReadGameState(
    int& outGameMode,
    int& outGameState,
    const uint8_t*& outP1,
    const uint8_t*& outP2,
    int32_t& outCtrl0,
    int32_t& outCtrl1,
    int32_t& outHumanSide,
    int32_t& outPType0,
    int32_t& outPType1) {
    uintptr_t base = 0;
    DWORD imgSize = 0;
    if (!IsHostBbcfExe(base, imgSize)) return false;
    if (kGameStateGuardRva + 1 > imgSize || kGameStateSingletonRva + kP2ControllerIdOffset + sizeof(int32_t) > imgSize) {
        return false;
    }

    const auto* guard = reinterpret_cast<const uint8_t*>(base + kGameStateGuardRva);
    if ((*guard & 1u) == 0u) return false;

    const uintptr_t s = base + kGameStateSingletonRva;
    outGameMode = *reinterpret_cast<const int*>(s + kGameModeOffset);
    outGameState = *reinterpret_cast<const int*>(s + kGameStateOffset);
    outP1 = *reinterpret_cast<const uint8_t* const*>(s + kP1CharDataPtrOffset);
    outP2 = *reinterpret_cast<const uint8_t* const*>(s + kP2CharDataPtrOffset);
    outHumanSide = *reinterpret_cast<const int32_t*>(s + kHumanSideOffset);
    outCtrl0 = *reinterpret_cast<const int32_t*>(s + kP1ControllerIdOffset);
    outCtrl1 = *reinterpret_cast<const int32_t*>(s + kP2ControllerIdOffset);
    outPType0 = *reinterpret_cast<const int32_t*>(s + kPlayerTypeBaseOffset);
    outPType1 = *reinterpret_cast<const int32_t*>(s + kPlayerTypeBaseOffset + kPlayerTypeStride);
    return true;
}

const char* RoleNameA(int role) {
    switch (role) {
        case kRoleBoss: return "Boss";
        case kRoleHuman: return "Human";
        case kRoleVanilla: return "Vanilla";
        default: return "Boss";
    }
}

void ApplyOrRestoreCpuVsCpuFlags(bool wantActive, bool logEnabled) {
    uintptr_t base = 0;
    DWORD imgSize = 0;
    if (!IsHostBbcfExe(base, imgSize)) return;
    if (kGameStateGuardRva + 1 > imgSize ||
        kGameStateSingletonRva + kPlayerMatchInfoBaseOffset + 2 * kPlayerMatchInfoStride > imgSize) {
        return;
    }
    const auto* guard = reinterpret_cast<const uint8_t*>(base + kGameStateGuardRva);
    if ((*guard & 1u) == 0u) return;

    const uintptr_t s = base + kGameStateSingletonRva;
    auto* isHuman0 = reinterpret_cast<int32_t*>(s + kPlayerMatchInfoBaseOffset + 0 * kPlayerMatchInfoStride + kPlayerMatchInfoIsHumanOffset);
    auto* isHuman1 = reinterpret_cast<int32_t*>(s + kPlayerMatchInfoBaseOffset + 1 * kPlayerMatchInfoStride + kPlayerMatchInfoIsHumanOffset);

    __try {
        if (wantActive) {
            if (!g_cpuVsCpuApplied) {
                g_savedMatchInfoIsHuman[0] = *isHuman0;
                g_savedMatchInfoIsHuman[1] = *isHuman1;
                g_cpuVsCpuApplied = true;
                if (logEnabled) {
                    WriteLog(L"[CpuVsCpu] ENGAGED (saved isHuman=(%d,%d) -> forcing (0,0), Pause menu kept on P1)",
                             g_savedMatchInfoIsHuman[0], g_savedMatchInfoIsHuman[1]);
                }
            }
            *isHuman0 = 0;
            *isHuman1 = 0;
        } else if (g_cpuVsCpuApplied) {
            *isHuman0 = g_savedMatchInfoIsHuman[0];
            *isHuman1 = g_savedMatchInfoIsHuman[1];
            g_cpuVsCpuApplied = false;
            if (logEnabled) {
                WriteLog(L"[CpuVsCpu] RESTORED isHuman=(%d,%d)",
                         g_savedMatchInfoIsHuman[0], g_savedMatchInfoIsHuman[1]);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Full DLL Authority Override (v6.0): claims InputSlot authority with synced 0x1E704 buttons
// AND puts vanilla sub_5c5f80 to sleep (cooldown=60) so BBCF's weak roulette engine NEVER fires
// slow/whiffable moves or hijacks our deterministic 3k-5k+ combo sequencer!
void ApplySurgicalDllOverride(const uint8_t* selfConst, uint16_t outWord) {
    if (!selfConst) return;
    uint8_t* self = const_cast<uint8_t*>(selfConst);
    __try {
        *reinterpret_cast<int32_t*>(self + kOffCpuActiveSkillIdx) = -1;
        *reinterpret_cast<int32_t*>(self + kOffCpuThinkCooldown) = 60;
        *reinterpret_cast<int32_t*>(self + kOffCpuHesitation) = 0;
        *reinterpret_cast<int32_t*>(self + kOffCpuMacroActive) = 1;

        const int32_t fc = *reinterpret_cast<const int32_t*>(self + kOffCpuFrameCounter);
        const int32_t holdUntil = fc + 2;
        auto* held = reinterpret_cast<int32_t*>(self + kOffCpuHeldButtons);
        auto* mash = reinterpret_cast<int32_t*>(self + kOffCpuMashButtons);
        held[0] = (outWord & kBtnA) ? holdUntil : 0;
        held[1] = (outWord & kBtnB) ? holdUntil : 0;
        held[2] = (outWord & kBtnC) ? holdUntil : 0;
        held[3] = (outWord & kBtnD) ? holdUntil : 0;
        held[4] = 0;
        held[5] = 0;
        for (int i = 0; i < 6; ++i) {
            mash[i] = 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Yields cleanly to Native + Dustloop-Modded BBScript (1-frame sub_5c5aa0 specials/Drives/EX/Supers
// + exact CanUseSkill cancel tables) while supercharging think speed (5x faster than Vanilla Hell CPU!).
void YieldToSuperchargedBbScript(const uint8_t* selfConst, bool wasDllOverride, bool turboZeroCooldown) {
    if (!selfConst) return;
    uint8_t* self = const_cast<uint8_t*>(selfConst);
    __try {
        const int32_t skillIdx = *reinterpret_cast<const int32_t*>(self + kOffCpuActiveSkillIdx);
        bool nativeMacroRunning = false;
        if (skillIdx >= 0 && skillIdx < 100) {
            const int32_t mLen = *reinterpret_cast<const int32_t*>(
                self + kOffSkillTableBase + static_cast<uintptr_t>(skillIdx) * kSkillStride + kSkillMacroLenOff);
            nativeMacroRunning = (mLen > 0);
        }
        if (wasDllOverride) {
            auto* held = reinterpret_cast<int32_t*>(self + kOffCpuHeldButtons);
            auto* mash = reinterpret_cast<int32_t*>(self + kOffCpuMashButtons);
            for (int i = 0; i < 6; ++i) {
                held[i] = 0;
                mash[i] = 0;
            }
            if (!nativeMacroRunning) {
                *reinterpret_cast<int32_t*>(self + kOffCpuMacroActive) = 0;
            }
        }
        auto* cd = reinterpret_cast<int32_t*>(self + kOffCpuThinkCooldown);
        const int32_t maxCd = turboZeroCooldown ? 0 : 1;
        if (*cd > maxCd) *cd = maxCd;
        auto* hes = reinterpret_cast<int32_t*>(self + kOffCpuHesitation);
        if (*hes > 1) *hes = 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline int32_t ReadI32(const uint8_t* p, uintptr_t off) {
    return *reinterpret_cast<const int32_t*>(p + off);
}

inline uint32_t ReadU32(const uint8_t* p, uintptr_t off) {
    return *reinterpret_cast<const uint32_t*>(p + off);
}

inline const char* ReadActionName(const uint8_t* p) {
    return reinterpret_cast<const char*>(p + kOffCurrentAction);
}

inline const char* ReadCharAbbr(const uint8_t* p) {
    return reinterpret_cast<const char*>(p + kOffCharAbbr);
}

int32_t SafeReadCpuMacroActive(const uint8_t* self) {
    if (!self) return 0;
    __try {
        return ReadI32(self, kOffCpuMacroActive);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void UpdateCpuVsCpuRoundScoreboard(const LoaderConfig& cfg, const uint8_t* p1, const uint8_t* p2) {
    if (!p1 || !p2) return;
    const int32_t hp1 = ReadI32(p1, kOffCurrentHP);
    const int32_t hp2 = ReadI32(p2, kOffCurrentHP);
    const int32_t max1 = ReadI32(p1, kOffMaxHP);
    const int32_t max2 = ReadI32(p2, kOffMaxHP);
    if (max1 <= 0 || max2 <= 0) return;

    if (hp1 > 0 && hp2 > 0) {
        if (g_roundAlreadyScored) {
            for (int i = 0; i < 2; ++i) {
                g_cpuState[i].statIbResets = 0;
                g_cpuState[i].statGuardFrames = 0;
                g_cpuState[i].statBarrierFrames = 0;
                g_cpuState[i].statThrowTechs = 0;
                g_cpuState[i].statPunishes = 0;
                g_cpuState[i].statDllFrames = 0;
                g_cpuState[i].statBbFrames = 0;
            }
        }
        g_roundAlreadyScored = false;
        return;
    }
    if (!g_roundAlreadyScored && (hp1 <= 0 || hp2 <= 0)) {
        g_roundAlreadyScored = true;
        g_cVcTotalRounds++;
        const char* winner = "DRAW";
        if (hp1 > 0 && hp2 <= 0) {
            g_cVcP1Wins++;
            winner = "P1";
        } else if (hp2 > 0 && hp1 <= 0) {
            g_cVcP2Wins++;
            winner = "P2";
        } else {
            g_cVcDraws++;
        }
        if (cfg.logEnabled) {
            const OpponentHabitModel& hm0 = g_habitModel[0];
            const char* topAct = "-";
            int topUses = 0;
            for (int i = 0; i < hm0.moveCount; ++i) {
                if (hm0.moves[i].uses > topUses) {
                    topUses = hm0.moves[i].uses;
                    topAct = hm0.moves[i].act;
                }
            }
            WriteLog(L"[CpuVsCpu] Round #%d Winner=%S | P1(%.4S %S) HP=%d/%d vs P2(%.4S %S) HP=%d/%d | Score P1=%d P2=%d Draw=%d | P1(dll=%u bb=%u grd=%u ib=%u bar=%u pun=%u tech=%u) | Adapt(ev=%d top=%S:%d)",
                     g_cVcTotalRounds, winner,
                     ReadCharAbbr(p1), RoleNameA(cfg.cpuVsCpuP1Role), hp1, max1,
                     ReadCharAbbr(p2), RoleNameA(cfg.cpuVsCpuP2Role), hp2, max2,
                     g_cVcP1Wins, g_cVcP2Wins, g_cVcDraws,
                     g_cpuState[0].statDllFrames, g_cpuState[0].statBbFrames,
                     g_cpuState[0].statGuardFrames, g_cpuState[0].statIbResets,
                     g_cpuState[0].statBarrierFrames, g_cpuState[0].statPunishes,
                     g_cpuState[0].statThrowTechs,
                     hm0.totalEvents, topAct, topUses);
        }
    }
}

bool StartsWithA(const char* s, const char* prefix) {
    if (!s || !prefix) return false;
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

bool EqualsA(const char* s, const char* target) {
    if (!s || !target) return false;
    return strcmp(s, target) == 0;
}

inline int8_t ReadI8(const uint8_t* p, uintptr_t off) {
    return *reinterpret_cast<const int8_t*>(p + off);
}

inline uint32_t ReadActiveHitboxes(const uint8_t* p) {
    const uint32_t cnt = ReadU32(p, kOffHitboxCount);
    if (cnt == 0) return 0;
    const uint32_t flags = ReadU32(p, kOffStateBitflags);
    return ((flags & 0x600u) == 0u) ? cnt : 0u;
}

// SEH-guarded scan of opponent's spawned projectile/puppet child entities (also reads child High/Low guard byte!).
bool HasEnemyProjectileThreat(const uint8_t* enemy, int32_t selfX, bool& outChildOverhead) {
    outChildOverhead = false;
    bool threat = false;
    __try {
        const uint8_t* candidates[9];
        candidates[0] = *reinterpret_cast<const uint8_t* const*>(enemy + kOffMainChildEntity);
        candidates[1] = *reinterpret_cast<const uint8_t* const*>(enemy + kOffLastChildEntity);
        for (int i = 0; i < 7; ++i) {
            candidates[2 + i] = *reinterpret_cast<const uint8_t* const*>(enemy + kOffExtraChildEntities + i * sizeof(void*));
        }
        for (int i = 0; i < 9; ++i) {
            const uint8_t* child = candidates[i];
            const uintptr_t ptrVal = reinterpret_cast<uintptr_t>(child);
            if (ptrVal < 0x100000u || ptrVal > 0x7FFF0000u || (ptrVal & 3u) != 0u) continue;
            if (ReadActiveHitboxes(child) > 0) {
                const int32_t cx = ReadI32(child, kOffPosX);
                const int32_t cdx = (cx >= selfX) ? (cx - selfX) : (selfX - cx);
                if (cdx < 420000) {
                    threat = true;
                    const int8_t cMid = ReadI8(child, kOffAtkMidLevel);
                    const int8_t cLow = ReadI8(child, kOffAtkLowLevel);
                    if (cMid > 0 && cLow <= 0) {
                        outChildOverhead = true;
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return threat;
}

bool IsEnemyAttacking(const uint8_t* enemy) {
    if (ReadActiveHitboxes(enemy) > 0) return true;
    const char* act = ReadActionName(enemy);
    if (!act || act[0] == '\0') return false;
    if (StartsWithA(act, "CmnAct")) {
        return StartsWithA(act, "CmnActBurst") || StartsWithA(act, "CmnActAirBurst");
    }
    if (StartsWithA(act, "Entry") || StartsWithA(act, "Win") || StartsWithA(act, "Lose") ||
        StartsWithA(act, "Draw") || StartsWithA(act, "Match") || StartsWithA(act, "Round") ||
        StartsWithA(act, "Wait")) {
        return false;
    }
    return true;
}

bool IsEnemyKnockedDownOrWaking(const char* act) {
    return StartsWithA(act, "CmnActDown") ||
           StartsWithA(act, "CmnActFDown") ||
           StartsWithA(act, "CmnActBDown") ||
           StartsWithA(act, "CmnActUkemi") ||
           StartsWithA(act, "CmnActStandUp") ||
           StartsWithA(act, "CmnActFStandUp") ||
           StartsWithA(act, "CmnActBStandUp") ||
           StartsWithA(act, "CmnActBound");
}

bool IsEnemyWakingUp(const char* act) {
    return StartsWithA(act, "CmnActStandUp") ||
           StartsWithA(act, "CmnActFStandUp") ||
           StartsWithA(act, "CmnActBStandUp") ||
           StartsWithA(act, "CmnActUkemi");
}

bool IsSelfGuardingAction(const char* act) {
    return StartsWithA(act, "CmnActGuard") ||
           StartsWithA(act, "CmnActCrouchGuard") ||
           StartsWithA(act, "CmnActStandGuard") ||
           StartsWithA(act, "CmnActAirGuard") ||
           StartsWithA(act, "CmnActHeavyGuard") ||
           StartsWithA(act, "CmnActAirHeavyGuard");
}

bool IsSelfNeutralIdle(const char* act) {
    return EqualsA(act, "CmnActStand") ||
           EqualsA(act, "CmnActCrouch") ||
           EqualsA(act, "CmnActFWalk") ||
           EqualsA(act, "CmnActBWalk") ||
           StartsWithA(act, "CmnActStand2Crouch") ||
           StartsWithA(act, "CmnActCrouch2Stand");
}

// Per-character runtime tactics loaded from BBCF_CPU_AI\char_tactics.tsv (36 playable chars!)
struct RuntimeCharTactics {
    char abbr[4] = {};
    int archetype = 0; // 0=all-rounder, 1=rushdown, 2=zoner, 3=grappler, 4=setplay, 5=puppet
    int32_t r5A = 165000, r2A = 175000;
    int32_t r5B = 225000, r2B = 205000;
    int32_t r5C = 300000, r2C = 255000;
    int32_t r5D = 330000;
    int aaDir = 2, aaBtn = kBtnC;
    int fastDir = 2, fastBtn = kBtnA;
    int hvyDir = 5, hvyBtn = kBtnC;
    char overheadAct[32] = {};
    char launcherAct[32] = {};
    char odCancelAct[32] = {};
    int openKind = 1; // 0=poke, 1=FDash, 2=IAD, 3=BDash, 4=FHighJump (mined from BBCF_IM replays)
    int openDir = 5;
    int openBtn = kBtnB;
    int replayAgg = 78;
};

RuntimeCharTactics g_charTactics[48];
int g_charTacticsCount = 0;

void LoadCharTacticsTable() {
    g_charTacticsCount = 0;
    if (g_exeDir.empty()) return;
    const LoaderConfig cfg = GetConfigCopy();
    std::wstring modRoot = IsAbsolutePathW(cfg.modDir) ? cfg.modDir : (g_exeDir + L"\\" + cfg.modDir);
    std::wstring tsvPath = modRoot + L"\\char_tactics.tsv";

    FILE* f = nullptr;
    if (_wfopen_s(&f, tsvPath.c_str(), L"r") != 0 || !f) return;

    char line[512];
    while (fgets(line, sizeof(line), f) && g_charTacticsCount < 48) {
        if (line[0] == '#' || line[0] == '\r' || line[0] == '\n' || line[0] == '\0') continue;
        RuntimeCharTactics ct{};
        char ovBuf[32] = {};
        char launchBuf[32] = {};
        char odBuf[32] = {};
        int parsed = sscanf_s(
            line,
            "%3s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%31s\t%31s\t%31s\t%d\t%d\t%d\t%d",
            ct.abbr, static_cast<unsigned>(sizeof(ct.abbr)),
            &ct.archetype,
            &ct.r5A, &ct.r2A, &ct.r5B, &ct.r2B, &ct.r5C, &ct.r2C, &ct.r5D,
            &ct.aaDir, &ct.aaBtn, &ct.fastDir, &ct.fastBtn, &ct.hvyDir, &ct.hvyBtn,
            ovBuf, static_cast<unsigned>(sizeof(ovBuf)),
            launchBuf, static_cast<unsigned>(sizeof(launchBuf)),
            odBuf, static_cast<unsigned>(sizeof(odBuf)),
            &ct.openKind, &ct.openDir, &ct.openBtn, &ct.replayAgg);
        if (parsed >= 15) {
            if (parsed >= 16 && strcmp(ovBuf, "-") != 0) {
                strncpy_s(ct.overheadAct, ovBuf, _TRUNCATE);
            }
            if (parsed >= 17 && strcmp(launchBuf, "-") != 0) {
                strncpy_s(ct.launcherAct, launchBuf, _TRUNCATE);
            } else {
                strncpy_s(ct.launcherAct, "NmlAtk2C", _TRUNCATE);
            }
            if (parsed >= 18 && strcmp(odBuf, "-") != 0) {
                strncpy_s(ct.odCancelAct, odBuf, _TRUNCATE);
            } else {
                strncpy_s(ct.odCancelAct, "NmlAtk5C", _TRUNCATE);
            }
            if (parsed < 22) {
                ct.openKind = 1;
                ct.openDir = 5;
                ct.openBtn = kBtnB;
                ct.replayAgg = 78;
            }
            g_charTactics[g_charTacticsCount++] = ct;
        }
    }
    fclose(f);
}

const RuntimeCharTactics* FindCharTactics(const char* abbr) {
    if (!abbr || !abbr[0]) return nullptr;
    for (int i = 0; i < g_charTacticsCount; ++i) {
        if (g_charTactics[i].abbr[0] == abbr[0] && g_charTactics[i].abbr[1] == abbr[1]) {
            return &g_charTactics[i];
        }
    }
    return nullptr;
}

// v6.0 Deterministic Combo, Safe Pressure & Zero-Whiff Neutral Table loaded from char_combos_exec.tsv
struct RuntimeExecRule {
    char abbr[4] = {};
    int mode = 0;            // 0=0H>=3k, 1=50H>=4k, 2=OD+50H, 3=SafeBlockstring, 4=FastSafeNeutralPoke
    int airPhaseOrReach = 0; // Modes 0..3: airPhase (0 or 1); Mode 4: exact 80% .jonbin reachMaxX!
    char fromAct[32] = {};
    char toAct[32] = {};
    char motion[12] = {};
    int dir = 5;
    int btn = 0;
    int minFrame = 6;
    int heatReq = 0;
};

// Dustloop's no-seal jab BnB: A > 5B > 2B > 2C(1) > 5C > 5D > 2D > 236B > hjc.j.B > j.C > j.D.
// https://www.dustloop.com/w/BBCF/Susano%27o/Combos#Basic_Combos
constexpr int kSusanooCloseRouteReach = 193000;
constexpr int kSusanooKickDamage = 780; // The final hit of LowAssault enables its jump cancel.
constexpr RuntimeExecRule kSusanooCloseRoute[] = {
    {"su", 0, 0, "NmlAtk5A",    "NmlAtk5B",    "N",   5, kBtnB, 7, 0},
    {"su", 0, 0, "NmlAtk2A",    "NmlAtk5B",    "N",   5, kBtnB, 6, 0},
    {"su", 0, 0, "NmlAtk5B",    "NmlAtk2B",    "N",   2, kBtnB, 8, 0},
    {"su", 0, 0, "NmlAtk2B",    "NmlAtk2C",    "N",   2, kBtnC, 9, 0},
    {"su", 0, 0, "NmlAtk2C",    "NmlAtk5C",    "N",   5, kBtnC, 9, 0},
    {"su", 0, 0, "NmlAtk5C",    "NmlAtk5D",    "N",   5, kBtnD, 16, 0},
    {"su", 0, 0, "NmlAtk5D",    "NmlAtk2D",    "N",   2, kBtnD, 16, 0},
    {"su", 0, 0, "NmlAtk2D",    "LowAssault",  "236", 5, kBtnB, 15, 0},
    {"su", 0, 0, "LowAssault",  "FHighJump",   "HJ",  9, 0, 0, 0},
    {"su", 0, 0, "FHighJump",   "NmlAtkAIR5B", "N",   5, kBtnB, 1, 0},
    {"su", 0, 0, "NmlAtkAIR5B", "NmlAtkAIR5C", "N",   5, kBtnC, 9, 0},
    {"su", 0, 0, "NmlAtkAIR5C", "NmlAtkAIR5D", "N",   5, kBtnD, 15, 0},
};

const RuntimeExecRule* FindSusanooMeterlessRule(
    const char* action, int32_t dx, int32_t reach5D, bool tryKick) {
    // The shorter ranged route avoids the close-range 2C and finishes with 236A.
    static constexpr RuntimeExecRule ranged5B = {"su", 0, 0, "NmlAtk5B", "NmlAtk5C", "N", 5, kBtnC, 8, 0};
    static constexpr RuntimeExecRule ranged2B = {"su", 0, 0, "NmlAtk2B", "NmlAtk5C", "N", 5, kBtnC, 9, 0};
    static constexpr RuntimeExecRule ranged5C = {"su", 0, 0, "NmlAtk5C", "NmlAtk2D", "N", 2, kBtnD, 16, 0};
    static constexpr RuntimeExecRule tackle = {"su", 0, 0, "NmlAtk2D", "Assault", "236", 5, kBtnA, 15, 0};
    if (dx > kSusanooCloseRouteReach) {
        if (EqualsA(action, ranged5B.fromAct)) return &ranged5B;
        if (EqualsA(action, ranged2B.fromAct)) return &ranged2B;
    }
    if (dx > reach5D && EqualsA(action, ranged5C.fromAct)) return &ranged5C;
    if (EqualsA(action, tackle.fromAct) && !tryKick) return &tackle;
    for (const auto& rule : kSusanooCloseRoute) {
        if (EqualsA(action, rule.fromAct)) return &rule;
    }
    return nullptr;
}

// 6B is active on 18–21 and 33–37, then recovers for ten frames. Use its
// animation when available so hitstop doesn't advance the recovery estimate.
bool Susanoo6BReached(const uint8_t* fighter, const char* sprite, int frame) {
    const char* current = reinterpret_cast<const char*>(fighter + kOffCurrentSprite);
    if (strncmp(current, "su211_", 6) == 0) return strncmp(current, sprite, 8) >= 0;
    return ReadI32(fighter, kOffActionTime) >= frame;
}

constexpr int kMaxExecRules = 2560;
RuntimeExecRule g_execRules[kMaxExecRules];
int g_execRulesCount = 0;

std::map<std::string, FighterPlan> g_fighterPlans;

const FighterPlan* FindFighterPlan(const char* abbr) {
    auto it = g_fighterPlans.find(abbr);
    return it == g_fighterPlans.end() ? nullptr : &it->second;
}

void LoadFighterPlans() {
    for (auto& st : g_cpuState) { st.recording = nullptr; st.fighterPlan = nullptr; st.usedRecording = false; }
    g_fighterPlans.clear();
    const auto cfg = GetConfigCopy();
    const auto dir = (IsAbsolutePathW(cfg.modDir) ? cfg.modDir : g_exeDir + L"\\" + cfg.modDir) + L"\\fighters\\";
    WIN32_FIND_DATAW entry{};
    HANDLE h = FindFirstFileW((dir + L"??.tsv").c_str(), &entry);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const wchar_t* name = entry.cFileName;
        if (wcslen(name) != 6 || name[0] < L'a' || name[0] > L'z' || name[1] < L'a' || name[1] > L'z') continue;
        const char code[] = {static_cast<char>(name[0]), static_cast<char>(name[1]), '\0'};
        std::ifstream file((dir + name).c_str());
        FighterPlan plan;
        if (file && plan.Read(file)) g_fighterPlans.emplace(code, std::move(plan));
    } while (FindNextFileW(h, &entry));
    FindClose(h);
}

void LoadExecRulesTable() {
    g_execRulesCount = 0;
    if (g_exeDir.empty()) return;
    const LoaderConfig cfg = GetConfigCopy();
    std::wstring modRoot = IsAbsolutePathW(cfg.modDir) ? cfg.modDir : (g_exeDir + L"\\" + cfg.modDir);
    std::wstring tsvPath = modRoot + L"\\char_combos_exec.tsv";

    FILE* f = nullptr;
    if (_wfopen_s(&f, tsvPath.c_str(), L"r") != 0 || !f) return;

    char line[512];
    while (fgets(line, sizeof(line), f) && g_execRulesCount < kMaxExecRules) {
        if (line[0] == '#' || line[0] == '\r' || line[0] == '\n' || line[0] == '\0') continue;
        RuntimeExecRule r{};
        int parsed = sscanf_s(
            line,
            "%3s\t%d\t%d\t%31s\t%31s\t%11s\t%d\t%d\t%d\t%d",
            r.abbr, static_cast<unsigned>(sizeof(r.abbr)),
            &r.mode, &r.airPhaseOrReach,
            r.fromAct, static_cast<unsigned>(sizeof(r.fromAct)),
            r.toAct, static_cast<unsigned>(sizeof(r.toAct)),
            r.motion, static_cast<unsigned>(sizeof(r.motion)),
            &r.dir, &r.btn, &r.minFrame, &r.heatReq);
        if (parsed >= 10) {
            g_execRules[g_execRulesCount++] = r;
        }
    }
    fclose(f);
}

bool HasComboAction(const CpuTacticalState& st, const char* action) {
    for (int i = 0; i < st.comboActionCount; ++i) {
        if (strcmp(st.comboActions[i], action) == 0) return true;
    }
    return false;
}

const RuntimeExecRule* FindExecComboRule(
    const char* abbr,
    int mode,
    int airPhase,
    const char* fromAct,
    int32_t selfHeat,
    bool canCancelToOD,
    const CpuTacticalState& st) {
    if (!abbr || !abbr[0] || !fromAct || !fromAct[0]) return nullptr;
    for (int i = 0; i < g_execRulesCount; ++i) {
        const RuntimeExecRule& r = g_execRules[i];
        if (r.mode == mode && r.airPhaseOrReach == airPhase &&
            r.abbr[0] == abbr[0] && r.abbr[1] == abbr[1] &&
            strcmp(r.fromAct, fromAct) == 0 &&
            selfHeat >= r.heatReq * 100) {
            if ((!canCancelToOD && strcmp(r.motion, "OD") == 0) || HasComboAction(st, r.toAct)) {
                continue;
            }
            return &r;
        }
    }
    return nullptr;
}

const RuntimeExecRule* FindSafeBlockRule(const char* abbr, const char* fromAct) {
    if (!abbr || !abbr[0] || !fromAct || !fromAct[0]) return nullptr;
    for (int i = 0; i < g_execRulesCount; ++i) {
        const RuntimeExecRule& r = g_execRules[i];
        if (r.mode == 3 && r.abbr[0] == abbr[0] && r.abbr[1] == abbr[1] &&
            strcmp(r.fromAct, fromAct) == 0) {
            return &r;
        }
    }
    return nullptr;
}

// Picks a verified fast (<=10F), safe (OnBlock>=-4) neutral poke whose 80% .jonbin hitbox GUARANTEES contact!
const RuntimeExecRule* PickFastNeutralPoke(
    const char* abbr,
    int32_t dx,
    CpuTacticalState& st,
    int32_t selfX,
    int32_t enemyX,
    int32_t* outMaxPokeReach = nullptr) {
    if (outMaxPokeReach) *outMaxPokeReach = 185000;
    if (!abbr || !abbr[0]) return nullptr;
    const RuntimeExecRule* cands[8] = {};
    const auto* plan = FindFighterPlan(abbr);
    int candCount = 0;
    int32_t maxReach = 0;
    for (int i = 0; i < g_execRulesCount; ++i) {
        const RuntimeExecRule& r = g_execRules[i];
        if (r.mode == 4 && r.abbr[0] == abbr[0] && r.abbr[1] == abbr[1]) {
            if (plan) {
                const auto* m = plan->Move(r.toAct);
                if (!m || m->button != r.btn || m->dir != r.dir) continue;
            }
            if (r.airPhaseOrReach > maxReach) maxReach = r.airPhaseOrReach;
            if (dx <= r.airPhaseOrReach && candCount < 8) {
                cands[candCount++] = &r;
            }
        }
    }
    if (outMaxPokeReach && maxReach > 0) *outMaxPokeReach = maxReach;
    if (candCount == 0) return nullptr;
    return cands[RandMod(st, candCount, selfX, enemyX)];
}

bool MustStandGuard(const uint8_t* enemy, bool childOverhead) {
    if (childOverhead) return true;

    const int32_t enemyY = ReadI32(enemy, kOffPosY);
    const char* act = ReadActionName(enemy);
    const char* abbr = ReadCharAbbr(enemy);

    // 1. Direct BBCF engine guard-type bytes (100% universal across all 36 characters!):
    //    0x04EB (AtkMidDamageLevel) > 0 => Overhead (hits crouching -> MUST Stand Guard!)
    //    0x04EA (AtkLowDamageLevel) > 0 => Low (hits standing -> MUST Crouch Guard!)
    const int8_t atkLow = ReadI8(enemy, kOffAtkLowLevel);
    const int8_t atkMid = ReadI8(enemy, kOffAtkMidLevel);
    if (atkMid > 0 && atkLow <= 0) return true;
    if (atkLow > 0 && atkMid <= 0) return false;

    // 2. Airborne opponent (even low IAD j.B/j.C at Y > 8000!) -> Stand Guard!
    if (enemyY > 8000 || StartsWithA(act, "NmlAtkAIR") || StartsWithA(act, "Air")) {
        return true;
    }
    // 3. Fallback action-name check (fires even on startup frame 1 before AtkMidDamageLevel runs)
    if (strstr(act, "Chudan") != nullptr || StartsWithA(act, "MidAssault")) {
        return true;
    }
    if (const RuntimeCharTactics* ect = FindCharTactics(abbr)) {
        if (ect->overheadAct[0] != '\0' && EqualsA(act, ect->overheadAct)) {
            return true;
        }
    }
    if (EqualsA(abbr, "rg") && EqualsA(act, "NmlAtk6B")) return true;
    if (EqualsA(abbr, "jn") && EqualsA(act, "NmlAtk6A")) return true;
    if (EqualsA(abbr, "ny") && EqualsA(act, "NmlAtk4D")) return true;
    return false;
}

// Returns true ONLY when the opponent is mathematically locked inside an un-blockable active attack
// (special move, committed heavy normal, or active mid-air attack) — making Blue Burst UNBAITABLE!
bool IsOpponentLockedForUnbaitableBurst(const uint8_t* enemy, int32_t dx) {
    const int32_t atkType = ReadI32(enemy, kOffTypeOfAttack);
    const int32_t actTime = ReadI32(enemy, kOffActionTime);
    const int32_t enemyY = ReadI32(enemy, kOffPosY);
    const uint32_t hitboxes = ReadU32(enemy, kOffHitboxCount);
    const char* act = ReadActionName(enemy);

    if (!act || act[0] == '\0' || StartsWithA(act, "CmnAct")) return false;
    // Never burst against fast/jump-cancelable normals (easy Burst bait!)
    if (EqualsA(act, "NmlAtk5A") || EqualsA(act, "NmlAtk2A") ||
        EqualsA(act, "NmlAtk5B") || EqualsA(act, "NmlAtk2B") ||
        EqualsA(act, "NmlAtk5C")) {
        return false;
    }
    // 1. Committed Special Move (cannot guard during active/startup of specials!)
    if (atkType == 2 && actTime >= 4 && actTime <= 18 && dx < 285000) {
        return true;
    }
    // 2. Active frames of heavy non-jump-cancelable normals
    if (hitboxes > 0 && actTime <= 18 && dx < 255000 &&
        (EqualsA(act, "NmlAtk3C") || EqualsA(act, "NmlAtk6C") ||
         EqualsA(act, "NmlAtk5D") || EqualsA(act, "NmlAtk6D") || EqualsA(act, "NmlAtk2D"))) {
        return true;
    }
    // 3. Active mid-air attack (opponent cannot block while attacking in the air!)
    if (enemyY > 40000 && hitboxes > 0 && StartsWithA(act, "NmlAtkAIR") && dx < 255000) {
        return true;
    }
    return false;
}

bool IsEnemyDpOrHeavyRecovery(const char* act) {
    return StartsWithA(act, "AntiAir") ||
           StartsWithA(act, "Ultimate") ||
           StartsWithA(act, "BurstDD") ||
           StartsWithA(act, "BloodWeapon") ||
           StartsWithA(act, "MidAssault") ||
           StartsWithA(act, "Assault") ||
           StartsWithA(act, "RushAssault") ||
           EqualsA(act, "NmlAtk3C") ||
           EqualsA(act, "NmlAtk6C") ||
           EqualsA(act, "NmlAtk2C") ||
           EqualsA(act, "NmlAtk5C") ||
           EqualsA(act, "NmlAtk5D") ||
           EqualsA(act, "NmlAtk2D") ||
           EqualsA(act, "NmlAtk6D");
}

bool IsEnemyThrowAction(const char* act) {
    return EqualsA(act, "NmlAtkThrow") ||
           EqualsA(act, "NmlAtkBackThrow") ||
           EqualsA(act, "NmlAtkAirThrow") ||
           StartsWithA(act, "ThrowExe") ||
           StartsWithA(act, "AirThrowExe");
}

bool IsSelfThrowLocked(const char* act) {
    return EqualsA(act, "CmnActLockWait") ||
           EqualsA(act, "CmnActAirLockWait") ||
           StartsWithA(act, "CmnActLock");
}

bool IsEnemyCrouching(const char* act) {
    return StartsWithA(act, "CmnActCrouch") ||
           StartsWithA(act, "CmnActStand2Crouch") ||
           EqualsA(act, "NmlAtk2A") ||
           EqualsA(act, "NmlAtk2B") ||
           EqualsA(act, "NmlAtk2C") ||
           EqualsA(act, "NmlAtk3C");
}

// Tight anti-whiff guaranteed connect ranges (reads all 36 chars from .jonbin char_tactics.tsv!)
void GetGuaranteedReach(const char* abbr, uint16_t buttons, uint16_t dir, int32_t& outMaxX, int32_t& outMaxY) {
    const bool downHeld = (dir == 1 || dir == 2 || dir == 3);
    outMaxY = 170000;

    if (const RuntimeCharTactics* ct = FindCharTactics(abbr)) {
        if (buttons & kBtnA) { outMaxX = downHeld ? ct->r2A : ct->r5A; outMaxY = downHeld ? 155000 : 240000; return; }
        if (buttons & kBtnB) { outMaxX = downHeld ? ct->r2B : ct->r5B; outMaxY = downHeld ? 115000 : 225000; return; }
        if (buttons & kBtnC) { outMaxX = downHeld ? ct->r2C : ct->r5C; outMaxY = downHeld ? 460000 : 240000; return; }
        if (buttons & kBtnD) { outMaxX = ct->r5D; outMaxY = 260000; return; }
    }

    if (EqualsA(abbr, "jn")) {
        if (buttons & kBtnA) { outMaxX = downHeld ? 175000 : 155000; outMaxY = downHeld ? 150000 : 230000; return; }
        if (buttons & kBtnB) { outMaxX = downHeld ? 200000 : 195000; outMaxY = downHeld ? 105000 : 220000; return; }
        if (buttons & kBtnC) { outMaxX = downHeld ? 255000 : 320000; outMaxY = downHeld ? 480000 : 240000; return; }
        if (buttons & kBtnD) { outMaxX = 320000; outMaxY = 240000; return; }
    } else if (EqualsA(abbr, "rg")) {
        if (buttons & kBtnA) { outMaxX = downHeld ? 185000 : 205000; outMaxY = downHeld ? 160000 : 300000; return; }
        if (buttons & kBtnB) { outMaxX = downHeld ? 210000 : 310000; outMaxY = downHeld ? 115000 : 220000; return; }
        if (buttons & kBtnC) { outMaxX = downHeld ? 220000 : 410000; outMaxY = downHeld ? 200000 : 220000; return; }
        if (buttons & kBtnD) { outMaxX = 380000; outMaxY = 380000; return; }
    } else if (EqualsA(abbr, "ny")) {
        if (buttons & kBtnA) { outMaxX = downHeld ? 180000 : 165000; outMaxY = downHeld ? 150000 : 260000; return; }
        if (buttons & kBtnB) { outMaxX = downHeld ? 205000 : 145000; outMaxY = downHeld ? 95000 : 220000; return; }
        if (buttons & kBtnC) { outMaxX = downHeld ? 245000 : 280000; outMaxY = downHeld ? 350000 : 240000; return; }
        if (buttons & kBtnD) { outMaxX = 1250000; outMaxY = 420000; return; }
    }

    if (buttons & kBtnA) { outMaxX = 170000; outMaxY = 180000; return; }
    if (buttons & kBtnB) { outMaxX = 205000; outMaxY = 200000; return; }
    if (buttons & kBtnC) { outMaxX = 290000; outMaxY = 250000; return; }
    outMaxX = 330000;
    outMaxY = 260000;
}

thread_local int g_telCurPlayer = 0;

void SetTelMode(const char* modeStr) {
    std::lock_guard<std::mutex> lock(g_telMutex);
    strncpy_s(g_liveTel.lastMode, modeStr, _TRUNCATE);
    if (g_telCurPlayer == 0) {
        strncpy_s(g_liveTel.p1LastMode, modeStr, _TRUNCATE);
    } else {
        strncpy_s(g_liveTel.p2LastMode, modeStr, _TRUNCATE);
    }
}

// Compute conservative Jin lethal kill thresholds based on hitCount, Overdrive, and user margin.
void ComputeJinLethalFlags(
    const LoaderConfig& cfg,
    int32_t enemyHP,
    int32_t enemyHitCount,
    int32_t selfHeat,
    int32_t selfOD,
    bool selfODActive,
    bool& outCanKill50Ground,
    bool& outCanKillODGround,
    bool& outCanKill50Air,
    bool& outCanKillExceedAccel) {
    const int32_t m = cfg.killHpBonusMargin;

    // Conservative scaled damage estimates for Jin's Touga (632146C), OD Touga, Moonsong (j.632146D), Exceed Accel
    const int32_t ground50Dmg = selfODActive
        ? ((enemyHitCount <= 5) ? 3400 : (enemyHitCount <= 9 ? 2500 : 1900))
        : ((enemyHitCount <= 3) ? 2400 : (enemyHitCount <= 7 ? 1700 : 1150));

    const int32_t odCancelSuperDmg = (enemyHitCount <= 5) ? 3900 : (enemyHitCount <= 9 ? 2900 : 2200);

    const int32_t air50Dmg = selfODActive
        ? ((enemyHitCount <= 6) ? 3600 : 2600)
        : ((enemyHitCount <= 6) ? 2300 : 1550);

    const int32_t eaDmg = (enemyHitCount <= 6) ? 1850 : 1350;

    outCanKill50Ground = (selfHeat >= 5000) && (enemyHP > 0) && (enemyHP <= ground50Dmg + m);
    outCanKillODGround = (!selfODActive) && (selfOD >= 100000) && (selfHeat >= 5000) &&
                         (enemyHP > 0) && (enemyHP <= odCancelSuperDmg + m);
    outCanKill50Air = (selfHeat >= 5000) && (enemyHP > 0) && (enemyHP <= air50Dmg + m);
    outCanKillExceedAccel = selfODActive && (enemyHP > 0) && (enemyHP <= eaDmg + m);
}

// Movement, guard and other moves can already have released the requested button.
inline uint16_t PulseButton(const CpuTacticalState& st, uint16_t dir, uint16_t btn) {
    return (st.lastInput & btn) ? dir : static_cast<uint16_t>(dir | btn);
}

void LogInitOnce();

// Frame-by-frame Boss Tactical, Combo & Meter Engine (v3.5)
uint16_t EnhanceCpuInput(
    int playerIndex,
    int gameMode,
    int32_t pType0,
    int32_t pType1,
    int slotRole,
    bool cpuVsCpuActive,
    const uint8_t* self,
    const uint8_t* enemy,
    uint16_t orig) {
    if (playerIndex < 0 || playerIndex > 1 || !self || !enemy) return orig;
    CpuTacticalState& st = g_cpuState[playerIndex];
    const auto sendInput = [&](uint16_t word) {
        st.lastInput = word;
        return word;
    };
    g_telCurPlayer = playerIndex;
    const LoaderConfig cfg = GetConfigCopy();
    const bool isBoss = (slotRole == kRoleBoss);
    if (!cfg.enforceBossAuthority && st.wasDllOverride) {
        YieldToSuperchargedBbScript(self, true, false);
        st.wasDllOverride = false;
    }
    if (!cfg.enabled || !cfg.enableTacticalHook || !isBoss) st.waitingForTickThrow = false;
    if (!cfg.enabled || !cfg.enableTacticalHook || slotRole == kRoleVanilla) {
        st.recording = nullptr;
        st.usedRecording = false;
        if (st.wasDllOverride) YieldToSuperchargedBbScript(self, true, false);
        st.wasDllOverride = false;
        ClearMacro(st);
    }
    if (!cfg.enabled) return sendInput(orig);

    // Vanilla native CPU role (for CPU vs CPU benchmarking: Boss vs Vanilla Hell CPU!)
    if (slotRole == kRoleVanilla || !cfg.enableTacticalHook) {
        SetTelMode("VANILLA NATIVE CPU");
        if (cpuVsCpuActive && playerIndex == 0) {
            if (SafeReadCpuMacroActive(self) == 0) return sendInput(5); // Prevent P1 human pad drift from interfering with Vanilla P1 CPU
        }
        return sendInput(orig);
    }

    st.frameTick++;

    const int32_t selfX = ReadI32(self, kOffPosX);
    const int32_t selfY = ReadI32(self, kOffPosY);
    const int32_t enemyX = ReadI32(enemy, kOffPosX);
    const int32_t enemyY = ReadI32(enemy, kOffPosY);
    const int32_t dx = (enemyX >= selfX) ? (enemyX - selfX) : (selfX - enemyX);
    const bool enemyOnRight = (enemyX >= selfX);
    const bool facingRight = (ReadI32(self, kOffFacingLeft) == 0);

    // Real-time opponent velocity tracking (anti-whiff vs backwalk / backdash baiting!)
    const bool sameSide = st.hasPrevEnemyX && st.enemyWasOnRight == enemyOnRight;
    const int32_t distanceChange = sameSide ? dx - st.previousDistance : 0;
    const int32_t enemyVelX = sameSide ? enemyX - st.prevEnemyX : 0;
    if (st.hasPrevEnemyX && !sameSide && !st.macroIsCombo) ClearMacro(st);
    st.prevEnemyX = enemyX;
    st.previousDistance = dx;
    st.enemyWasOnRight = enemyOnRight;
    st.hasPrevEnemyX = true;
    const int32_t closingSpeed = enemyOnRight ? -enemyVelX : enemyVelX; // >0 moving toward CPU, <0 retreating
    const int retreatPerFrame = (std::min)(18000, (std::max)(0, -closingSpeed));
    const int32_t predictedRetreat = retreatPerFrame * 9;

    const uint16_t backStand = enemyOnRight ? 4 : 6;
    const uint16_t backCrouch = enemyOnRight ? 1 : 3;
    const uint16_t fwdStand = enemyOnRight ? 6 : 4;

    const int32_t selfHitstop = ReadI32(self, kOffHitstop);
    const int32_t selfStateChange = ReadI32(self, kOffStateChangedCount);
    const int32_t selfActionTime = ReadI32(self, kOffActionTime);
    const int32_t selfBlockstun = ReadI32(self, kOffBlockstun);
    const int32_t selfHitstun = ReadI32(self, kOffHitstun);
    const int32_t selfBarrier = ReadI32(self, kOffBarrier);
    const int32_t selfHP = ReadI32(self, kOffCurrentHP);
    const int32_t selfMaxHP = ReadI32(self, kOffMaxHP);
    const int32_t selfHeat = ReadI32(self, kOffHeatMeter);
    const int32_t selfOD = ReadI32(self, kOffOverdriveMeter);
    const int32_t selfODLeft = ReadI32(self, kOffOverdriveTimeleft);
    const int32_t selfSuperflash = ReadI32(self, kOffSuperflashTime);
    const int32_t selfHitCount = ReadI32(self, kOffHitCount);
    const int32_t selfComboDmgTaken = ReadI32(self, kOffComboDamage);
    const char* selfAct = ReadActionName(self);
    const char* selfAbbr = ReadCharAbbr(self);
    const bool isJumpAction = (StartsWithA(selfAct, "CmnActJump") &&
                               !StartsWithA(selfAct, "CmnActJumpLanding")) ||
                              StartsWithA(selfAct, "CmnActAirJump");

    const int32_t enemyStateChange = ReadI32(enemy, kOffStateChangedCount);
    const int32_t enemyActionTime = ReadI32(enemy, kOffActionTime);
    const int32_t enemyHitstop = ReadI32(enemy, kOffHitstop);
    const int32_t enemyHitstun = ReadI32(enemy, kOffHitstun);
    const int32_t enemyBlockstun = ReadI32(enemy, kOffBlockstun);
    const int32_t enemyHP = ReadI32(enemy, kOffCurrentHP);
    const int32_t enemyMaxHP = ReadI32(enemy, kOffMaxHP);
    const int32_t enemyHitCount = ReadI32(enemy, kOffHitCount);
    const int32_t enemyInvuln = ReadI32(enemy, kOffInvulnBitfield);
    // BBCF retains the attribute mask even when the master invincibility bit is off.
    const int32_t activeInvulnAttributes = (enemyInvuln & 0x02) ? enemyInvuln : 0;
    const int32_t enemyMoveSuperflash = ReadI32(enemy, kOffMoveSuperflashTime);
    const int32_t enemySuperflash = ReadI32(enemy, kOffSuperflashTime);
    const int32_t enemyAtkType = ReadI32(enemy, kOffTypeOfAttack);
    const uint32_t enemyHitboxes = ReadActiveHitboxes(enemy);
    const char* enemyAct = ReadActionName(enemy);
    const char* enemyAbbr = ReadCharAbbr(enemy);
    const FighterPlan* selfPlan = FindFighterPlan(selfAbbr);
    const FighterPlan* enemyPlan = FindFighterPlan(enemyAbbr);
    const FighterMove* enemyMove = enemyPlan ? enemyPlan->Move(enemyAct) : nullptr;
    const FighterMove* selfMove = selfPlan ? selfPlan->Move(selfAct) : nullptr;
    const char* hitCredit = reinterpret_cast<const char*>(enemy + kOffHitByAction);
    if (st.fighterPlan != selfPlan) {
        st.fighterPlan = selfPlan;
        st.recording = nullptr;
        st.usedRecording = false;
    }

    const bool enemyAttackAction = IsEnemyAttacking(enemy);
    const bool enemyInSuperOrFlash =
        (enemySuperflash > 0) ||
        (enemyMoveSuperflash > 0) ||
        (enemyAttackAction && enemyAtkType >= 3) ||
        StartsWithA(enemyAct, "Ultimate") ||
        StartsWithA(enemyAct, "BurstDD") ||
        StartsWithA(enemyAct, "Astral") ||
        StartsWithA(enemyAct, "BloodWeapon");

    bool enemyChildOverhead = false;
    const bool enemyProjectileThreat = HasEnemyProjectileThreat(enemy, selfX, enemyChildOverhead);
    const bool enemyAttacking = enemyAttackAction || enemyProjectileThreat || enemyInSuperOrFlash;
    const bool backingAway = EqualsA(enemyAct, "CmnActBWalk") || (retreatPerFrame > 0 && IsSelfNeutralIdle(enemyAct));
    const int enemyHeat = ReadI32(enemy, kOffHeatMeter);
    // RC costs 50 Heat after contact. Remember the cancelled action, even
    // if the meter updates one input tick before its animation changes.
    const int heatSpent = st.previousEnemyHeat - enemyHeat;
    const bool spentAfterBlock = st.previousEnemyHeat >= 5000 && heatSpent >= 4900 && heatSpent <= 5100 &&
        (st.blockedCurrentEnemyState || st.prevSelfBlockstun > 0 || selfBlockstun > 0);
    st.previousEnemyHeat = enemyHeat;
    if (spentAfterBlock) {
        st.cancelledEnemyState = st.lastEnemyStateChange;
        st.cancelWatchFrames = 4;
        st.waitingForTickThrow = false;
        if (!st.macroIsCombo) ClearMacro(st);
    } else if (st.cancelWatchFrames > 0 && !selfHitstop && !enemyHitstop) {
        --st.cancelWatchFrames;
    }
    if (st.cancelledEnemyState != enemyStateChange || !enemyAttackAction || enemyActionTime < st.lastEnemyActionTime) st.cancelledEnemyState = -1;
    if (backingAway && !enemyAttacking) st.cancelWatchFrames = 0;
    const bool enemyEvading = StartsWithA(enemyAct, "CmnActBDash") || StartsWithA(enemyAct, "CmnActBackStep");
    const bool avoidStrike = enemyEvading || (activeInvulnAttributes & 0x38) != 0;
    const int32_t pokeDistance = dx + predictedRetreat;
    // For short grounded jabs/pokes, allow movement outside the measured
    // hitbox plus a hurtbox margin. Don't apply this to lunges or projectiles.
    const bool beyondNormal = enemyMove && (enemyMove->dir == 2 || enemyMove->dir == 5) &&
        (enemyMove->button == kBtnA || enemyMove->button == kBtnB) && enemyY == 0 &&
        !enemyProjectileThreat && !enemyInSuperOrFlash && dx > enemyMove->reach * 5 / 4 + 150000;
    const bool groundedThrowTarget = enemyY == 0 && !enemyAttacking && !enemyEvading &&
        !StartsWithA(enemyAct, "CmnActJump") && !IsEnemyKnockedDownOrWaking(enemyAct);

    const bool isJin = EqualsA(selfAbbr, "jn");
    const bool isSusanoo = EqualsA(selfAbbr, "su");
    const bool safeBarrierGauge = (selfBarrier > (isBoss ? 2000 : 3400));
    const bool selfODActive = (selfODLeft > 0);

    bool canKill50Ground = false, canKillODGround = false, canKill50Air = false, canKillEA = false;
    if (isJin) {
        ComputeJinLethalFlags(cfg, enemyHP, enemyHitCount, selfHeat, selfOD, selfODActive,
                              canKill50Ground, canKillODGround, canKill50Air, canKillEA);
    }
    const bool anyLethalKill = canKill50Ground || canKillODGround || canKill50Air || canKillEA;
    const int usableHeat = cfg.enableSaveMeterForKill && !anyLethalKill ? 0 : selfHeat;

    // -------------------------------------------------------------------------
    // REAL-TIME ADAPTIVE OPPONENT HABIT UPDATE & COUNTER SYNTHESIS (v5.0)
    // -------------------------------------------------------------------------
    AdaptiveCounters adapt{};
    {
        std::lock_guard<std::mutex> hlock(g_habitMutex);
        OpponentHabitModel& hm = g_habitModel[playerIndex];
        if (enemyAbbr && enemyAbbr[0] &&
            (hm.opponentAbbr[0] != enemyAbbr[0] || hm.opponentAbbr[1] != enemyAbbr[1])) {
            ResetHabitModel(hm, enemyAbbr);
        }

        // Gentle exponential decay every ~20s (1200 frames) so AI re-adapts if opponent changes playstyle!
        hm.decayTimer++;
        if (hm.decayTimer >= 1200) {
            hm.decayTimer = 0;
            auto decay = [](int& v) { v = (v * 85) / 100; };
            decay(hm.blockedByEnemy);
            decay(hm.hitOnEnemy);
            decay(hm.wakeupOpps);
            decay(hm.wakeupMashes);
            decay(hm.wakeupReversals);
            decay(hm.postBlockOpps);
            decay(hm.postBlockMashes);
            decay(hm.jumpCount);
            decay(hm.projectileCount);
            decay(hm.rushDashCount);
            decay(hm.throwAttempts);
            decay(hm.lowCount);
            decay(hm.overheadCount);
            for (int i = 0; i < hm.moveCount; ++i) {
                decay(hm.moves[i].uses);
                decay(hm.moves[i].hitUs);
                decay(hm.moves[i].blockedUs);
                decay(hm.moves[i].whiffed);
            }
        }

        // Track block vs hit ratio (Turtle detection)
        if (enemyBlockstun > 0 && st.prevEnemyBlockstun == 0) {
            hm.blockedByEnemy++;
            hm.totalEvents++;
        }
        if (enemyHitstun > 0 && hm.prevEnemyHitstun == 0) {
            hm.hitOnEnemy++;
            hm.totalEvents++;
        }
        hm.prevEnemyHitstun = enemyHitstun;

        // Track jump, forward dash, and projectile edges
        const bool curEnemyInAir = (enemyY > 45000);
        if (curEnemyInAir && !hm.prevEnemyInAir && enemyHitstun == 0) {
            hm.jumpCount++;
            hm.totalEvents++;
        }
        hm.prevEnemyInAir = curEnemyInAir;

        const bool curEnemyFDash = StartsWithA(enemyAct, "CmnActFDash") && !StartsWithA(enemyAct, "CmnActFDashStop");
        if (curEnemyFDash && !hm.prevEnemyFDash) {
            hm.rushDashCount++;
            hm.totalEvents++;
        }
        hm.prevEnemyFDash = curEnemyFDash;

        if (enemyProjectileThreat && !hm.prevEnemyProj) {
            hm.projectileCount++;
            hm.totalEvents++;
        }
        hm.prevEnemyProj = enemyProjectileThreat;

        // Reset wakeup / post-block observation windows when entering knockdown or blockstun
        if (IsEnemyKnockedDownOrWaking(enemyAct)) {
            hm.wakeupWindowCounted = false;
        }
        if (enemyBlockstun > 0) {
            hm.postBlockWindowCounted = false;
        }

        // Track current move's impact outcomes (did it hit us or get blocked?)
        if (hm.curMoveSlot >= 0 && hm.curMoveSlot < hm.moveCount) {
            if (selfHitstun > 0 && !hm.curMoveCountedHit) {
                hm.moves[hm.curMoveSlot].hitUs++;
                hm.curMoveCountedHit = true;
            }
            if (selfBlockstun > 0 && !hm.curMoveCountedBlock) {
                hm.moves[hm.curMoveSlot].blockedUs++;
                hm.curMoveCountedBlock = true;
            }
        }

        // On new enemy state transition: finalize previous move whiff + classify new move!
        if (enemyStateChange != hm.lastTrackedEnemyState) {
            if (hm.curMoveSlot >= 0 && hm.curMoveSlot < hm.moveCount &&
                !hm.curMoveCountedHit && !hm.curMoveCountedBlock && st.enemyHitboxSeen) {
                hm.moves[hm.curMoveSlot].whiffed++;
            }
            hm.lastTrackedEnemyState = enemyStateChange;
            hm.curMoveSlot = -1;
            hm.curMoveCountedHit = false;
            hm.curMoveCountedBlock = false;

            if (IsEnemyAttacking(enemy) && enemyHitstun == 0) {
                const int slot = FindOrInsertTrackedMove(hm, enemyAct);
                hm.curMoveSlot = slot;
                if (slot >= 0) {
                    hm.moves[slot].uses++;
                }
                hm.totalEvents++;

                if (IsEnemyThrowAction(enemyAct)) {
                    hm.throwAttempts++;
                }
                if (StartsWithA(enemyAct, "Shot") || strstr(enemyAct, "Shot") != nullptr) {
                    hm.projectileCount++;
                }
                if (ReadI8(enemy, kOffAtkLowLevel) > 0) {
                    hm.lowCount++;
                } else if (MustStandGuard(enemy, enemyChildOverhead)) {
                    hm.overheadCount++;
                }

                // Wakeup habit classification (within 14F of standing up!)
                if (!hm.wakeupWindowCounted && st.enemyPostWakeupFrames > 0 && st.enemyPostWakeupFrames <= 14) {
                    hm.wakeupOpps++;
                    hm.wakeupWindowCounted = true;
                    if (enemyInSuperOrFlash || (activeInvulnAttributes & 0x38) != 0 ||
                        StartsWithA(enemyAct, "AntiAir") || StartsWithA(enemyAct, "Ultimate")) {
                        hm.wakeupReversals++;
                    } else {
                        hm.wakeupMashes++;
                    }
                }
                // Post-block abare classification (pressing buttons right after exiting blockstun!)
                if (!hm.postBlockWindowCounted && st.enemyPostBlockFrames > 0 && st.enemyPostBlockFrames <= 10) {
                    hm.postBlockOpps++;
                    hm.postBlockWindowCounted = true;
                    hm.postBlockMashes++;
                }
            }
        } else {
            // Passive wakeup / passive post-block observation
            if (!hm.wakeupWindowCounted && st.enemyPostWakeupFrames == 15) {
                hm.wakeupOpps++;
                hm.wakeupWindowCounted = true;
            }
            if (!hm.postBlockWindowCounted && st.enemyPostBlockFrames == 11) {
                hm.postBlockOpps++;
                hm.postBlockWindowCounted = true;
            }
        }

        // Compute normalized 0..100% habit scores & active counters!
        auto clampPct = [](int v) { return (v < 0) ? 0 : ((v > 100) ? 100 : v); };
        adapt.samples = hm.totalEvents;
        const int totalContacts = hm.blockedByEnemy + hm.hitOnEnemy;
        if (totalContacts >= 3) {
            adapt.turtlePct = clampPct((hm.blockedByEnemy * 100) / totalContacts);
        }
        const int totalPressureOpps = hm.wakeupOpps + hm.postBlockOpps;
        if (totalPressureOpps >= 2) {
            adapt.mashPct = clampPct(((hm.wakeupMashes + hm.postBlockMashes) * 100) / totalPressureOpps);
        }
        if (hm.wakeupOpps >= 2) {
            adapt.dpPct = clampPct((hm.wakeupReversals * 100) / hm.wakeupOpps);
        }
        const int denom = (hm.totalEvents >= 6) ? hm.totalEvents : 6;
        adapt.jumpPct = clampPct((hm.jumpCount * 220) / denom);
        adapt.zonePct = clampPct((hm.projectileCount * 240) / denom);
        adapt.rushPct = clampPct((hm.rushDashCount * 240) / denom);
        adapt.throwPct = clampPct((hm.throwAttempts * 320) / denom);

        // Find top repeated opponent move & inspect current move's history
        for (int i = 0; i < hm.moveCount; ++i) {
            if (hm.moves[i].uses > adapt.topMoveCount) {
                adapt.topMoveCount = hm.moves[i].uses;
                strncpy_s(adapt.topMove, hm.moves[i].act, _TRUNCATE);
            }
        }
        if (hm.curMoveSlot >= 0 && hm.curMoveSlot < hm.moveCount) {
            const TrackedEnemyMove& cm = hm.moves[hm.curMoveSlot];
            adapt.curMoveIsSpammed = (cm.uses >= 3 || cm.hitUs >= 2);
            adapt.curMoveFrequentlyWhiffs = (cm.whiffed >= 2);
        }

        if (cfg.enableAdaptiveLearning && isBoss && hm.totalEvents >= 4) {
            adapt.active = true;
            adapt.counterWakeupDp = (adapt.dpPct >= 30);
            adapt.counterMasher = (adapt.mashPct >= 40);
            adapt.counterTurtle = (adapt.turtlePct >= 55 && !adapt.counterMasher);
            adapt.counterJumper = (adapt.jumpPct >= 35);
            adapt.counterZoner = (adapt.zonePct >= 30);
            adapt.counterRush = (adapt.rushPct >= 45);
            adapt.counterThrower = (adapt.throwPct >= 25);

            // Build concise live counter plan string for the F9 overlay
            char plan[64] = "";
            auto addTag = [&](const char* tag) {
                if (plan[0] != '\0') strcat_s(plan, " + ");
                strcat_s(plan, tag);
            };
            if (adapt.counterWakeupDp) addTag("DP-BAIT");
            if (adapt.counterMasher) addTag("FRAMETRAP");
            if (adapt.counterTurtle) addTag("THROW/MIX");
            if (adapt.counterJumper) addTag("AA-LOCK");
            if (adapt.counterZoner) addTag("ANTI-ZONE");
            if (adapt.counterRush) addTag("KEEPOUT");
            if (adapt.counterThrower) addTag("TECH+");
            if (plan[0] == '\0') strcpy_s(plan, "BALANCED PRESSURE");
            strncpy_s(adapt.planSummary, plan, _TRUNCATE);
        }
    }

    // Publish live telemetry for the F9 Dear ImGui overlay (in CPU vs CPU mode, P1 is left / P2 is right)
    if (!cpuVsCpuActive || playerIndex == 0) {
        std::lock_guard<std::mutex> lock(g_telMutex);
        g_liveTel.inMatch = true;
        g_liveTel.activeOnCpu = true;
        g_liveTel.cpuVsCpuActive = cpuVsCpuActive;
        g_liveTel.onlineBypass = false;
        g_liveTel.cpuPlayerNum = cpuVsCpuActive ? 3 : (playerIndex + 1);
        g_liveTel.gameMode = gameMode;
        g_liveTel.pType0 = pType0;
        g_liveTel.pType1 = pType1;
        strncpy_s(g_liveTel.selfAbbr, selfAbbr, 4);
        strncpy_s(g_liveTel.enemyAbbr, enemyAbbr, 4);
        g_liveTel.selfHP = selfHP;
        g_liveTel.selfMaxHP = (selfMaxHP > 0) ? selfMaxHP : 10000;
        g_liveTel.selfHeat = selfHeat;
        g_liveTel.selfOD = selfOD;
        g_liveTel.selfODLeft = selfODLeft;
        g_liveTel.selfBarrier = selfBarrier;
        g_liveTel.enemyHP = enemyHP;
        g_liveTel.enemyMaxHP = (enemyMaxHP > 0) ? enemyMaxHP : 10000;
        g_liveTel.enemyHeat = ReadI32(enemy, kOffHeatMeter);
        g_liveTel.enemyOD = ReadI32(enemy, kOffOverdriveMeter);
        g_liveTel.enemyBarrier = ReadI32(enemy, kOffBarrier);
        g_liveTel.dx = dx;
        g_liveTel.enemyHitstun = enemyHitstun;
        g_liveTel.enemyBlockstun = enemyBlockstun;
        g_liveTel.enemyHitCount = enemyHitCount;
        g_liveTel.lethalKillReady = anyLethalKill;
        g_liveTel.meterSavedMode = isJin && cfg.enableSaveMeterForKill && !anyLethalKill;
        g_liveTel.p1RoundWins = g_cVcP1Wins;
        g_liveTel.p2RoundWins = g_cVcP2Wins;
        g_liveTel.drawRounds = g_cVcDraws;
        g_liveTel.totalRounds = g_cVcTotalRounds;
        g_liveTel.adaptSamples = adapt.samples;
        g_liveTel.adaptTurtlePct = adapt.turtlePct;
        g_liveTel.adaptMashPct = adapt.mashPct;
        g_liveTel.adaptDpPct = adapt.dpPct;
        g_liveTel.adaptJumpPct = adapt.jumpPct;
        g_liveTel.adaptZonePct = adapt.zonePct;
        g_liveTel.adaptRushPct = adapt.rushPct;
        g_liveTel.adaptThrowPct = adapt.throwPct;
        strncpy_s(g_liveTel.adaptTopMove, adapt.topMove, _TRUNCATE);
        g_liveTel.adaptTopMoveCount = adapt.topMoveCount;
        strncpy_s(g_liveTel.adaptCounterPlan, adapt.planSummary, _TRUNCATE);
    }

    if (selfStateChange != st.lastSelfStateChange) {
        st.lastSelfStateChange = selfStateChange;
        st.hitCountBeforeAction = st.previousEnemyHitCount;
        st.confirmedThisAction = false;
        st.actionStartTick = st.frameTick - static_cast<uint32_t>((std::max)(0, selfActionTime));
        st.startedFacingRight = facingRight;
        st.startedGrounded = selfY == 0;
        st.startedVsAir = enemyY > 0;
        st.startedVsCrouch = IsEnemyCrouching(enemyAct) || (enemyHitstun > 0 && st.enemyWasCrouching);
        st.pressureHitBlocked = false;
        st.blockStaggerFrames = 0;
        st.blockStringJitter = RandMod(st, 5, selfX, enemyX);
        if (enemyBlockstun > 0 && !IsSelfNeutralIdle(selfAct)) {
            st.blockStringHits++;
        }
    }
    if (enemyHitstun <= 0) {
        st.enemyWasCrouching = IsEnemyCrouching(enemyAct);
        if (enemyHitCount == 0) {
            st.startedGrounded = selfY == 0;
            st.startedVsAir = enemyY > 0;
            st.startedVsCrouch = st.enemyWasCrouching;
        }
    }
    if (enemyHitCount < st.previousEnemyHitCount) {
        st.hitCountBeforeAction = 0;
        st.confirmedThisAction = false;
    }
    if (enemyHitCount > st.hitCountBeforeAction && (strncmp(hitCredit, selfAct, 32) == 0 ||
        (selfHitstop > 0 && selfHitstun == 0 && selfBlockstun == 0))) st.confirmedThisAction = true;
    // Air damage and airborne knockback can retain the combo counter after the
    // grounded hitstun timer expires. Never play through a tech or a new hitstring.
    const bool airDamage = enemyY > 0 && (strstr(enemyAct, "Damage") || StartsWithA(enemyAct, "CmnActFDown") || StartsWithA(enemyAct, "CmnActBDown"));
    const bool opponentEscaped = IsEnemyWakingUp(enemyAct) || StartsWithA(enemyAct, "CmnActAirUkemi") ||
        StartsWithA(enemyAct, "CmnActBurst") || StartsWithA(enemyAct, "CmnActAirBurst");
    const bool comboLive = enemyHitCount > 0 && (enemyHitstun > 0 || airDamage) &&
        enemyBlockstun == 0 && !opponentEscaped;
    if (!comboLive || selfHitstun > 0 || selfBlockstun > 0 || !cfg.enableComboSequencer ||
        enemyHitCount < st.previousEnemyHitCount || selfHP <= 0 || enemyHP <= 0) {
        st.recording = nullptr;
        st.usedRecording = false;
    }
    st.previousEnemyHitCount = enemyHitCount;
    if (enemyBlockstun == 0) {
        st.blockStringHits = 0;
        st.blockStaggerFrames = 0;
    }
    // Track how much the opponent is guarding so throws ONLY fire when enemy turtles!
    if (enemyBlockstun > st.prevEnemyBlockstun && enemyBlockstun > 0) {
        st.enemyGuardMeter++;
        st.enemyGuardDecayTimer = 240;
        if (selfY == 0 && StartsWithA(selfAct, "NmlAtk")) {
            // Only the second hit of Susano'o's 6B gives the +4 link.
            st.pressureHitBlocked = !isSusanoo || !EqualsA(selfAct, "NmlAtk6B") ||
                Susanoo6BReached(self, "su211_08", 33);
        }
    }
    st.prevEnemyBlockstun = enemyBlockstun;
    if (st.enemyGuardDecayTimer > 0) {
        st.enemyGuardDecayTimer--;
        if (st.enemyGuardDecayTimer == 0) st.enemyGuardMeter = 0;
    }
    if (enemyHitstun > 0) {
        st.enemyGuardMeter = 0;
        st.enemyGuardDecayTimer = 0;
    }
    if (selfHitstun > 0 || selfBlockstun > 0 || enemyHitstun > 0 || selfY != 0 ||
        !groundedThrowTarget || adapt.counterMasher) {
        st.waitingForTickThrow = false;
    }
    if ((enemyHitstun <= 0 && !comboLive) || selfHitstun > 0 || selfBlockstun > 0 || enemyBlockstun > 0 || opponentEscaped || !cfg.enableComboSequencer) {
        if (st.macroIsCombo) ClearMacro(st);
        st.comboJump = ComboJump::None;
        st.comboActionCount = 0;
        st.lastComboFiredAct[0] = '\0';
        st.susanooMeterless = false;
        st.susanooTriedKick = false;
    } else if (isJumpAction && selfY > 0 && st.pendingComboJump != ComboJump::None) {
        // The input may be buffered or rejected; change phases only once the jump starts.
        st.comboJump = st.pendingComboJump;
        st.comboActionCount = 0;
        ClearMacro(st);
    } else if (selfY == 0 && !isJumpAction &&
               (st.comboJump != ComboJump::None || st.pendingComboJump == ComboJump::Double)) {
        if (st.pendingComboJump == ComboJump::Double) ClearMacro(st);
        st.comboJump = ComboJump::None;
        st.comboActionCount = 0;
    }
    if (enemyHitstun == 0) {
        st.cornerFreezeUsed = 0;
        st.exFreezeUsed = 0;
    }
    if (enemyBlockstun > 0) {
        st.enemyPostBlockFrames = 0;
    } else if (st.enemyPostBlockFrames < 60) {
        st.enemyPostBlockFrames++;
    }
    if (IsEnemyKnockedDownOrWaking(enemyAct)) {
        st.enemyPostWakeupFrames = 0;
    } else if (st.enemyPostWakeupFrames < 60) {
        st.enemyPostWakeupFrames++;
    }

    const bool blockedContact = selfBlockstun > 0 && selfBlockstun > st.prevSelfBlockstun;
    st.prevSelfBlockstun = selfBlockstun;
    st.framesOutOfBlock = selfBlockstun > 0 ? 0 : (std::min)(st.framesOutOfBlock + 1, 120);
    if (selfHitstun > 0 || enemyHitstun > 0 || st.framesOutOfBlock > 15 || selfHP <= 0 || enemyHP <= 0) {
        st.defendedHits = 0;
    } else if (blockedContact) {
        st.defendedHits = (std::min)(3, st.defendedHits + 1);
    }
    if (enemyStateChange != st.lastEnemyStateChange || enemyActionTime < st.lastEnemyActionTime) {
        st.enemyMoveFrame = enemyActionTime;
    } else if (enemyHitstop == 0) {
        st.enemyMoveFrame += enemyActionTime - st.lastEnemyActionTime;
    }
    st.lastEnemyActionTime = enemyActionTime;
    if (enemyStateChange != st.lastEnemyStateChange) {
        st.lastEnemyStateChange = enemyStateChange;
        st.enemyHitboxSeen = (enemyHitboxes > 0) || blockedContact;
        st.blockedCurrentEnemyState = blockedContact;
        st.enemyZeroHitboxStreak = 0;
        st.punishHoldFrames = 0;
    } else {
        if (enemyHitboxes > 0) {
            st.enemyHitboxSeen = true;
            st.enemyZeroHitboxStreak = 0;
        } else if (st.enemyHitboxSeen && enemyHitstop == 0 && selfHitstop == 0 && ReadU32(enemy, kOffHitboxCount) == 0) {
            st.enemyZeroHitboxStreak++;
        } else {
            st.enemyZeroHitboxStreak = 0;
        }
        if (blockedContact) {
            st.enemyHitboxSeen = true;
            st.blockedCurrentEnemyState = true;
        }
    }

    if (selfBlockstun > 0) {
        // Brief 2-frame post-block guard for close frametraps (0 on punishable heavies/DPs for instant punish!)
        if (dx < 260000 && !IsEnemyDpOrHeavyRecovery(enemyAct)) {
            st.postBlockHoldFrames = 2;
        } else {
            st.postBlockHoldFrames = 0;
        }
    } else if (st.postBlockHoldFrames > 0) {
        st.postBlockHoldFrames--;
    }

    if (!enemyAttacking && enemyHitboxes == 0 && !enemyInSuperOrFlash && !enemyProjectileThreat) {
        st.enemyIdleFrames++;
    } else {
        st.enemyIdleFrames = 0;
    }

    if (st.ibCooldownFrames > 0) st.ibCooldownFrames--;
    if (st.neutralDashCooldown > 0) st.neutralDashCooldown--;
    if (st.neutralPokeCooldown > 0) st.neutralPokeCooldown--;
    if (st.odCancelCooldown > 0) st.odCancelCooldown--;
    if (st.throwCooldown > 0) st.throwCooldown--;

    // Hybrid v4.0 surgical exit helpers:
    // - finishOverride: takes 1-frame InputSlot authority with synced 0x1E704 buttons (zero corruption!)
    // - finishBbScript: yields cleanly to 1-frame Supercharged Native+Modded BBScript (all 36 chars' specials/Drives/EX/Supers!)
    auto finishOverride = [&](uint16_t outWord, const char* modeStr) -> uint16_t {
        if (cfg.enforceBossAuthority) {
            ApplySurgicalDllOverride(self, outWord);
        }
        st.wasDllOverride = cfg.enforceBossAuthority;
        st.statDllFrames++;
        const uint16_t d = outWord & kDirMask;
        st.prevSentBack = (d == backStand || d == backCrouch);
        SetTelMode(modeStr);
        return sendInput(outWord);
    };

    auto finishBbScript = [&](bool turboZero, const char* modeStr) -> uint16_t {
        if (isBoss || st.wasDllOverride) {
            YieldToSuperchargedBbScript(self, st.wasDllOverride, turboZero);
        }
        st.wasDllOverride = false;
        st.statBbFrames++;
        st.prevSentBack = false;
        SetTelMode(modeStr);
        if (cpuVsCpuActive && playerIndex == 0 && SafeReadCpuMacroActive(self) == 0) {
            return sendInput(5); // Keep P1 idle human controller from polluting InputSlot[0]
        }
        return sendInput(orig);
    };

    const auto poke = [&](uint16_t dir, uint16_t button, int cooldown, const char* label) {
        const uint16_t word = PulseButton(st, dir, button);
        if (word == dir) return finishOverride(dir, "RELEASE BUTTON TO REARM");
        st.neutralPokeCooldown = cooldown;
        return finishOverride(word, label);
    };

    // -------------------------------------------------------------------------
    // 0. FRAME-1 RISING-EDGE THROW TECH (Hair-trigger widened vs learned Throwers!)
    // -------------------------------------------------------------------------
    if (cfg.enableInputReading && isBoss) {
        const bool inThrowLock = IsSelfThrowLocked(selfAct);
        const int32_t techRange = adapt.counterThrower ? 295000 : 260000;
        const bool enemyThrowingClose = IsEnemyThrowAction(enemyAct) && dx < techRange;
        if (inThrowLock || enemyThrowingClose) {
            ClearMacro(st);
            st.recording = nullptr;
            st.throwTechPulse++;
            st.statThrowTechs++;
            const uint16_t techWord = (st.throwTechPulse & 1)
                ? static_cast<uint16_t>(5 | kBtnThrow)
                : static_cast<uint16_t>(5);
            return finishOverride(techWord, adapt.counterThrower ? "ADAPTIVE THROW TECH!" : "FRAME-1 THROW TECH");
        }
        st.throwTechPulse = 0;
    }

    // -------------------------------------------------------------------------
    // 1. SELF IN HITSTUN -> UNBAITABLE BLUE BURST & FRAME-1 CORNER AIR TECH
    // -------------------------------------------------------------------------
    if (selfHitstun > 0) {
        ClearMacro(st);
        st.brakeHoldFrames = 0;
        st.ibHoldFrames = 0;
        st.punishHoldFrames = 0;

        if (cfg.enableSmartBurstTech && isBoss) {
            const bool enemyBurstSafe = (enemySuperflash > 0) || (enemyMoveSuperflash > 0) ||
                                        (selfSuperflash > 0) || ((enemyInvuln & 0x200) != 0);
            const bool heavyDamageThreat = (selfHP < (selfMaxHP * 58 / 100)) || (selfComboDmgTaken >= 2200);
            if (selfOD >= 100000 && !selfODActive && !enemyBurstSafe &&
                selfHitCount >= 5 && enemyHP > 1500 && heavyDamageThreat &&
                IsOpponentLockedForUnbaitableBurst(enemy, dx)) {
                return finishOverride(static_cast<uint16_t>(5 | kBtnBurstOD), "UNBAITABLE BLUE BURST!");
            }
            if (selfY == 0 && !IsEnemyKnockedDownOrWaking(selfAct) && !StartsWithA(selfAct, "CmnActAir")) {
                return finishOverride(MustStandGuard(enemy, enemyChildOverhead) ? backStand : backCrouch,
                                      "GUARD: GROUNDED HITSTUN");
            }
            const uint16_t techDir = (selfX < -750000) ? 6 : ((selfX > 750000) ? 4 : backStand);
            return finishOverride(static_cast<uint16_t>(techDir | kBtnA), "FRAME-1 EMERGENCY TECH");
        }
        return finishBbScript(false, "HITSTUN");
    }

    // Play the game's own input recording only after its actual starter hits.
    // Its clock already includes hitstop, holds, releases, charge and side switches.
    const bool keepSusanooRoute = isBoss && isSusanoo && (st.susanooMeterless ||
        (usableHeat < 5000 && enemyHitCount == 1 && selfY == 0 && enemyY == 0));
    if (comboLive && cfg.enableComboSequencer && selfPlan && !selfBlockstun && selfHP > 0 && enemyHP > 0) {
        if (!st.usedRecording && !keepSusanooRoute && st.startedGrounded && selfMove &&
            enemyHitCount > st.hitCountBeforeAction && strnlen(hitCredit, 32) < 32) {
            const int target = st.startedVsAir ? 2 : static_cast<int>(st.startedVsCrouch);
            st.recording = selfPlan->Combo(selfMove->state, target, usableHeat, hitCredit, st.hitCountBeforeAction > 0);
            if (st.recording) {
                st.usedRecording = true;
                st.recordingFacingRight = st.startedFacingRight;
                st.recordingFrame = (std::min)(static_cast<size_t>(st.frameTick - st.actionStartTick), st.recording->firstFollowup);
                // The live starter may have been tapped where the example held it.
                // Joining mid-hold must not create another button-down edge.
                st.releasedOpener = 0;
                const uint16_t opener = st.recording->frames.front() & ~kDirMask;
                if (!(st.lastInput & opener) && st.recordingFrame < st.recording->openerHold) st.releasedOpener = opener;
                ClearMacro(st);
            }
        }
        if (st.recording) {
            if (st.recordingFrame < st.recording->frames.size()) {
                const uint16_t input = st.recording->frames[st.recordingFrame++];
                st.releasedOpener &= input;
                return finishOverride((input & ~kDirMask & ~st.releasedOpener) | RelDir(input & kDirMask, st.recordingFacingRight),
                                      "CONFIRMED CHALLENGE COMBO");
            }
            st.recording = nullptr;
        }
        if (st.usedRecording && !IsSelfNeutralIdle(selfAct)) return finishOverride(5, "RECORDED FINISHER RECOVERY");
    }

    // -------------------------------------------------------------------------
    // 2. ACTIVE DLL DASH MACRO PLAYBACK (Instant abort on ANY enemy attack!)
    // -------------------------------------------------------------------------
    if ((isBoss || st.macroIsCombo) && st.macroIdx < st.macroLen) {
        const bool abortAirborneDash = (!st.macroIsCombo) && (selfY > 0 || StartsWithA(selfAct, "CmnActJump"));
        const bool abortNeutral = (!st.macroIsCombo) &&
                                  (abortAirborneDash || enemyInSuperOrFlash || enemyProjectileThreat ||
                                   (enemyAttacking && !beyondNormal && (dx < 660000 || enemyHitboxes > 0)));
        if (abortNeutral) {
            ClearMacro(st);
        } else if (st.macroIsCombo && selfHitstop > 1) {
            // Hitstop-safe pause so combo macros NEVER expire during hitstop!
            return finishOverride(st.macroSteps[st.macroIdx], "COMBO MACRO (HITSTOP SYNC)");
        } else {
            return finishOverride(st.macroSteps[st.macroIdx++],
                                  st.macroIsCombo ? "COMBO MACRO" : "AGGRESSIVE DASH-IN");
        }
    }

    const RuntimeCharTactics* selfCT = FindCharTactics(selfAbbr);
    const bool selfIsZoner = (selfCT != nullptr && selfCT->archetype == 2);
    const bool selfIsGrappler = (selfCT != nullptr && selfCT->archetype == 3);
    const int32_t susanoo5BReach = selfCT ? selfCT->r5B : 385400;
    const bool running = StartsWithA(selfAct, "CmnActFDash") && !StartsWithA(selfAct, "CmnActFDashStop");

    // -------------------------------------------------------------------------
    // 3. Confirmed-hit combo routes from char_combos_exec.tsv.
    //    Use the native BBScript AI when there is no usable table continuation.
    // -------------------------------------------------------------------------
    if ((enemyHitstun > 0 || comboLive) && !opponentEscaped && selfBlockstun == 0 && enemyBlockstun == 0 && (isBoss || selfPlan)) {
        st.brakeHoldFrames = 0;
        st.ibHoldFrames = 0;
        st.punishHoldFrames = 0;

        if (cfg.enableComboSequencer && (selfPlan || g_execRulesCount > 0 || isSusanoo)) {
            const uint16_t hvyDir = RelDir(static_cast<uint16_t>(selfCT ? selfCT->hvyDir : 5), facingRight);
            const uint16_t hvyBtn = static_cast<uint16_t>(selfCT ? selfCT->hvyBtn : kBtnC);
            const int32_t r5B = selfCT ? selfCT->r5B : 215000;
            const int32_t r5C = selfCT ? selfCT->r5C : 295000;
            const bool aggressiveMeter = !cfg.enableSaveMeterForKill;
            const bool canCancelToOD = !selfODActive && selfOD >= 100000 && st.odCancelCooldown == 0 &&
                (aggressiveMeter ? (enemyHP <= 7800 || selfHP <= (selfMaxHP * 60 / 100)) : canKillODGround);
            const bool wantODRoute = selfHeat >= 5000 && (selfODActive || canCancelToOD);
            const bool wantMeter50Route = (selfHeat >= 2500) &&
                (aggressiveMeter || canKill50Ground || canKill50Air);

            // A. Neutral Idle Pickup (Post-Throw / Juggle / Post-OD / Dash-In -> snap onto 3k-5k+ chain!)
            if (selfY == 0 && IsSelfNeutralIdle(selfAct) && enemyHitstun >= 5) {
                st.comboActionCount = 0;
                st.lastComboFiredAct[0] = '\0';
                st.susanooMeterless = false;
                st.susanooTriedKick = false;
                if (enemyY >= 230000 && dx <= 280000 && enemyHitstun >= 11) {
                    QueueHighJump(st, facingRight, true);
                    return finishOverride(st.macroSteps[st.macroIdx++], "COMBO: HIGH JUMP CATCH!");
                }
                if (dx > r5C && dx <= 540000 && enemyHitstun >= 10) {
                    QueueDash(st, facingRight, true);
                    return finishOverride(st.macroSteps[st.macroIdx++], "COMBO: DASH PICKUP!");
                }
                if (selfPlan && enemyY == 0) {
                    if (const auto* m = selfPlan->Starter(dx, enemyHitstun, st.startedVsCrouch, usableHeat, false)) {
                        return finishOverride(PulseButton(st, RelDir(m->dir, facingRight), m->button), "GROUNDED COMBO PICKUP");
                    }
                    return finishBbScript(true, "NATIVE JUGGLE PICKUP");
                }
                if (enemyY > 110000 && dx <= 255000) {
                    return finishOverride(PulseButton(st, 2, kBtnC), "COMBO: JUGGLE LAUNCH 2C!");
                }
                if (dx <= r5B) {
                    return finishOverride(PulseButton(st, 5, kBtnB), "COMBO PICKUP: 5B!");
                }
                if (dx <= r5C) {
                    return finishOverride(PulseButton(st, hvyDir, hvyBtn), "COMBO PICKUP: HEAVY!");
                }
                QueueDash(st, facingRight, true);
                return finishOverride(st.macroSteps[st.macroIdx++], "COMBO: CLOSE GAP DASH!");
            }

            // B. Reset combo-fired latch whenever selfAct changes cleanly to a new move!
            if (strcmp(st.lastComboFiredAct, selfAct) != 0) {
                st.lastComboFiredAct[0] = '\0';
            }

            const bool isJumpState = isJumpAction || StartsWithA(selfAct, "CmnActAirDash");
            const bool forwardJump = st.comboJump == ComboJump::Forward || st.comboJump == ComboJump::Double;
            const char* lookupKey = isJumpState ? (forwardJump ? "FJump" : "FHighJump") : selfAct;
            const int airPhase = st.comboJump == ComboJump::Double ? 1 : 0;

            const bool confirmedOwnHit = isSusanoo && enemyHitCount > 0 &&
                strncmp(reinterpret_cast<const char*>(enemy + kOffHitByAction), selfAct, 32) == 0;
            const bool meterlessStarter = !wantODRoute && !(wantMeter50Route && selfHeat >= 5000) &&
                selfY == 0 && enemyY == 0 && enemyHitCount == 1 && confirmedOwnHit;
            if (meterlessStarter && (EqualsA(selfAct, "NmlAtk5A") || EqualsA(selfAct, "NmlAtk2A") ||
                EqualsA(selfAct, "NmlAtk5B") || EqualsA(selfAct, "NmlAtk2B") || EqualsA(selfAct, "NmlAtk5C"))) {
                st.susanooMeterless = true;
            }

            // Per-starter rules can lead back to an attack already used in this string.
            if (!StartsWithA(selfAct, "CmnAct") && st.comboActionCount < kComboActionLimit &&
                !HasComboAction(st, selfAct)) {
                strncpy_s(st.comboActions[st.comboActionCount++], selfAct, _TRUNCATE);
            }
            if (selfPlan && selfMove && selfMove->button && !st.confirmedThisAction && !st.susanooMeterless) {
                return finishOverride(5, "WAITING FOR CURRENT ATTACK TO HIT");
            }
            // Bridge a jab or other starter into a recorded route via a real
            // hit cancel. Never switch branches before the current move connects.
            if (selfPlan && selfMove && selfMove->button && selfY == 0 && enemyY == 0 && !st.susanooMeterless &&
                !st.usedRecording && !wantODRoute && !selfBlockstun) {
                const FighterMove* link = nullptr;
                int bestScore = -100000;
                for (const auto& name : selfMove->hitCancels) {
                    const auto* next = selfPlan->Move(name.c_str());
                    if (!next || !next->button || dx > next->reach || HasComboAction(st, name.c_str())) continue;
                    const auto* route = selfPlan->Combo(name, st.startedVsCrouch, usableHeat, nullptr, true);
                    if (st.startedVsCrouch && next->whiffsCrouching && !route) continue;
                    if (!route && (wantMeter50Route || next->startup > enemyHitstun + 1)) continue;
                    const int score = (route ? 1000 : 0) + (std::min)(next->damage, 1800) / 8 - next->startup * 5;
                    if (score > bestScore) { bestScore = score; link = next; }
                }
                if (link) {
                    if (selfHitstop > 2) {
                        return finishOverride(5, "WAITING FOR STARTER TO HIT");
                    }
                    return finishOverride(PulseButton(st, RelDir(link->dir, facingRight), link->button), "GROUNDED HIT CONFIRM");
                }
            }
            const auto findRule = [&](int mode) -> const RuntimeExecRule* {
                const auto* rule = FindExecComboRule(selfAbbr, mode, airPhase, lookupKey, selfHeat, canCancelToOD, st);
                if (!rule && isJumpState && st.comboJump == ComboJump::None) {
                    return FindExecComboRule(selfAbbr, mode, airPhase, "FJump", selfHeat, canCancelToOD, st);
                }
                return rule;
            };

            // Look up highest affordable tier: Mode 2 (OD+50H) -> Mode 1 (50H) -> Mode 0 (0H >=3k)!
            const RuntimeExecRule* susanooRule = st.susanooMeterless
                ? FindSusanooMeterlessRule(lookupKey, dx, selfCT ? selfCT->r5D : 426400,
                                          !st.susanooTriedKick && HasComboAction(st, "NmlAtk2C"))
                : nullptr;
            const RuntimeExecRule* rule = susanooRule;
            int chosenMode = 0;

            if (st.susanooMeterless && (EqualsA(selfAct, "NmlAtkAIR5D") || EqualsA(selfAct, "Assault"))) {
                return finishOverride(5, "SUSANO'O: METERLESS FINISHER");
            }
            if (!rule && wantODRoute) {
                rule = findRule(2);
                if (rule) chosenMode = 2;
            }
            if (!rule && wantMeter50Route) {
                rule = findRule(1);
                if (rule) chosenMode = 1;
            }
            if (!rule) {
                rule = findRule(0);
            }

            // D. Execute matched deterministic cancel step with hitstop & frame timing discipline!
            if (rule != nullptr) {
                const bool readyByJump = isJumpState && (selfY >= 15000) && (selfActionTime >= rule->minFrame) &&
                                         (dx <= 310000);
                const bool readyByAttack = !isJumpState && (selfHitstop <= 2) &&
                                           (selfActionTime >= rule->minFrame);
                const bool isMotionMacro = (strcmp(rule->motion, "N") != 0);
                const bool retryAllowed = !isMotionMacro ||
                                          (strcmp(st.lastComboFiredAct, selfAct) != 0) ||
                                          (st.frameTick - st.lastComboFiredTick >= 9);

                if (susanooRule != nullptr && !isJumpState) {
                    // The jab route uses 2C(1). A close 5B starter needs the second
                    // 2C hit to advance the seal cursor the same number of times.
                    const bool needsTwoHits = EqualsA(selfAct, "NmlAtkAIR5C") ||
                        (EqualsA(selfAct, "NmlAtk2C") && HasComboAction(st, "NmlAtk5B") &&
                         !HasComboAction(st, "NmlAtk5A") && !HasComboAction(st, "NmlAtk2A"));
                    if (!confirmedOwnHit || (needsTwoHits && enemyHitCount - st.hitCountBeforeAction < 2)) {
                        return finishOverride(5, "SUSANO'O: WAITING FOR HIT CONFIRM");
                    }
                    if (EqualsA(selfAct, "LowAssault") &&
                        (ReadI32(self, kOffMoveDamage) < kSusanooKickDamage || enemyY <= 0)) {
                        return finishOverride(5, "SUSANO'O: WAITING FOR LAUNCH KICK");
                    }
                }
                if ((!readyByJump && !readyByAttack) || !retryAllowed) {
                    return finishOverride(5, "COMBO: CANCEL WINDOW SYNC");
                }

                char msg[48];
                snprintf(msg, sizeof(msg), "COMBO %s: -> %s",
                         (chosenMode == 2) ? "OD" : ((chosenMode == 1) ? "50H" : "0H"), rule->toAct);
                const auto button = static_cast<uint16_t>(rule->btn);
                if (!isMotionMacro) {
                    const auto dir = RelDir(static_cast<uint16_t>(rule->dir), facingRight);
                    return finishOverride(PulseButton(st, dir, button), msg);
                }
                if (QueueExecMotion(st, facingRight, rule->motion, rule->dir, button, true)) {
                    if (susanooRule != nullptr && EqualsA(rule->toAct, "LowAssault")) {
                        st.susanooTriedKick = true;
                    }
                    if (strcmp(rule->motion, "J") == 0) {
                        st.pendingComboJump = selfY > 0 ? ComboJump::Double : ComboJump::Forward;
                    } else if (strcmp(rule->motion, "OD") == 0) {
                        st.odCancelCooldown = 45;
                    }
                    strncpy_s(st.lastComboFiredAct, selfAct, _TRUNCATE);
                    st.lastComboFiredTick = st.frameTick;
                    return finishOverride(st.macroSteps[st.macroIdx++], msg);
                }
            }

            // E. Airborne fallback when jumping in combo without a specific phase entry
            if (isJumpState && selfY >= 15000 && dx <= 280000 && selfActionTime >= 4 &&
                !HasComboAction(st, "NmlAtkAIR5C")) {
                return finishOverride(PulseButton(st, 5, kBtnC), "COMBO AIR CATCH: j.C!");
            }

            // F. Confirmed Exceed Accel finisher if OD is active and combo chain reached end
            if (selfODActive && selfY == 0 && selfHitstop <= 2 && dx <= 300000 && enemyHitstun >= 12 &&
                ((aggressiveMeter && (enemyHP <= 3500 || enemyHitCount >= 6)) || canKillEA)) {
                return finishOverride(static_cast<uint16_t>(5 | kBtnBurstOD), "CONFIRMED EXCEED ACCEL!");
            }
        }

        return finishBbScript(true, "TURBO BBSCRIPT COMBO!");
    }

    const bool standGuardNeeded = (selfY > 0) || MustStandGuard(enemy, enemyChildOverhead);
    const uint16_t idealGuardDir = standGuardNeeded ? backStand : backCrouch;
    const uint16_t ibNeutralDir = standGuardNeeded ? 5 : 2;

    // Repeated blocks are separate contacts, not repeated frames in blockstun.
    if (st.defendedHits >= 3 && selfBlockstun > 0 && selfY == 0 && dx <= 260000 &&
        cfg.enableBarrierGuard && safeBarrierGauge) {
        ++st.statGuardFrames;
        ++st.statBarrierFrames;
        return finishOverride(idealGuardDir | kBtnBarrier, "BARRIER: CREATE SPACE");
    }

    // Strict "Prefer Instant Block over Barrier — ONLY use Barrier when strictly needed!":
    //   1. Airborne against grounded attack / air-unblockable / projectile / super (Air Barrier mandatory!)
    //   2. Anti-chip-kill protection (HP <= 1400 vs Special/Super/Projectile)
    //   3. Guard-Crush (Crush Trigger) or lethal-chip Super when HP <= 2400
    const bool airUnblockable =
        (selfY > 0) &&
        ((ReadI8(enemy, kOffAtkAirLevel) > 0) || (enemyY == 0 && IsEnemyAttacking(enemy)) ||
         enemyInSuperOrFlash || enemyProjectileThreat);
    const bool chipKillDanger =
        (selfHP <= 1400) && (enemyAtkType >= 2 || enemyInSuperOrFlash || enemyProjectileThreat);
    const bool guardCrushThreat = StartsWithA(enemyAct, "NmlAtkGuardCrush") && (dx < 260000);
    const bool lowHpSuperDanger = enemyInSuperOrFlash && (selfHP <= 2400);
    const bool mustUseBarrier =
        cfg.enableBarrierGuard && safeBarrierGauge &&
        (airUnblockable || chipKillDanger || guardCrushThreat || lowHpSuperDanger);
    if (st.cancelWatchFrames > 0 || (st.cancelledEnemyState >= 0 && st.cancelledEnemyState == enemyStateChange)) {
        return finishOverride(idealGuardDir | (mustUseBarrier ? kBtnBarrier : 0), "GUARD: RECOVERY CANCELLED");
    }

    // Spend only the recovery frames that remain, not the full advertised
    // disadvantage every frame. A gap inside a multihit is not recovery.
    const bool enemySusanoo6B = EqualsA(enemyAbbr, "su") && EqualsA(enemyAct, "NmlAtk6B");
    const bool another6BHitPending = enemySusanoo6B && !Susanoo6BReached(enemy, "su211_09", 38);
    const bool knownActive = another6BHitPending || (enemyMove && enemyMove->lastActive > 0 && st.enemyMoveFrame <= enemyMove->lastActive);
    const bool knownBlock = enemyMove && st.blockedCurrentEnemyState && enemyMove->onBlock != 999;
    const bool knownWindow = enemyMove && (enemyMove->lastFrame > 0 || knownBlock);
    int window = 0;
    if (knownWindow && !knownActive) {
        window = enemyMove->lastFrame ? enemyMove->lastFrame - st.enemyMoveFrame + 1 : 120;
        if (knownBlock) window = (std::min)(window, -enemyMove->onBlock - (std::max)(0, st.framesOutOfBlock - 1));
    }
    const bool punishReady = selfHP > 0 && enemyHP > 0 && cfg.enableInputReading && selfPlan && selfY == 0 && selfBlockstun == 0 &&
        (IsSelfNeutralIdle(selfAct) || IsSelfGuardingAction(selfAct) || running) && enemyY == 0 &&
        enemyAttackAction && !avoidStrike && !enemyProjectileThreat && !enemySuperflash && !enemyMoveSuperflash &&
        st.enemyHitboxSeen && enemyHitboxes == 0 && selfHitstop == 0 && enemyHitstop == 0;
    if (punishReady && window > 0 && (enemyMove->lastActive > 0 || st.enemyZeroHitboxStreak >= 2)) {
        if (const auto* m = selfPlan->Starter(pokeDistance, window, IsEnemyCrouching(enemyAct), usableHeat, false)) {
            st.postBlockHoldFrames = 0;
            ++st.statPunishes;
            return poke(RelDir(m->dir, facingRight), m->button, 4, knownBlock ? "BLOCK PUNISH" : "WHIFF PUNISH");
        }
    }
    // The guard animation can outlast actual blockstun. A real punish takes
    // priority above; otherwise use the opening to move back into range.
    const bool guardReleased = st.defendedHits > 0 && selfBlockstun == 0 && selfHitstop == 0 && selfY == 0 &&
        IsSelfGuardingAction(selfAct);
    const bool afterPressure = st.defendedHits >= 2 && (guardReleased || IsSelfNeutralIdle(selfAct)) &&
        selfY == 0 && enemyY == 0 && selfBlockstun == 0 && selfHitstop == 0 && enemyHitstop == 0 &&
        enemyBlockstun == 0 && enemyHitstun == 0 && !enemyProjectileThreat && !enemyInSuperOrFlash &&
        !avoidStrike && !another6BHitPending;
    if (afterPressure && selfPlan && !enemyHitboxes &&
        (window >= 5 || beyondNormal || IsSelfNeutralIdle(enemyAct))) {
        if (!enemyAttackAction) {
            if (const auto* m = selfPlan->Starter(pokeDistance, 10, IsEnemyCrouching(enemyAct), usableHeat, true)) {
                return poke(RelDir(m->dir, facingRight), m->button, 4, "RETAKE TURN AFTER BLOCK");
            }
        }
        // Don't advance into a point-blank frame trap just because a button is too slow.
        if (dx > (selfCT ? selfCT->r2A : 175000)) return finishOverride(fwdStand, "STEP IN AFTER BLOCKSTRING");
    }
    // Challenge visibly slow grounded normals only when our attack will arrive
    // first. Keep guarding if a hitbox, projectile, invulnerability or flash is present.
    if (cfg.enableInputReading && selfPlan && enemyMove && enemyMove->button && enemyMove->lastActive > 0 &&
        st.enemyMoveFrame >= (isBoss ? 3 : 6) && !st.enemyHitboxSeen && enemyHitboxes == 0 &&
        selfY == 0 && enemyY == 0 && selfHitstop == 0 && enemyHitstop == 0 && selfBlockstun == 0 &&
        !avoidStrike && !enemyInSuperOrFlash && !enemyProjectileThreat && (IsSelfNeutralIdle(selfAct) || guardReleased)) {
        const int gap = enemyMove->startup - st.enemyMoveFrame - 2;
        if (gap > 0) {
            if (const auto* m = selfPlan->Starter(pokeDistance, gap, IsEnemyCrouching(enemyAct), usableHeat, false)) {
                return poke(RelDir(m->dir, facingRight), m->button, 4, "INTERRUPT SLOW STARTUP");
            }
        }
    }

    // -------------------------------------------------------------------------
    // 4. FULL-SCREEN SUPER / FLASH DEFENSE (INSTANT BLOCK FIRST! Barrier ONLY if mustUseBarrier!)
    // -------------------------------------------------------------------------
    const bool superStillDangerous =
        enemyInSuperOrFlash &&
        (enemySuperflash > 0 || enemyMoveSuperflash > 0 || enemyHitboxes > 0 ||
         !st.enemyHitboxSeen || st.enemyZeroHitboxStreak < 10 || selfBlockstun > 0);

    if (cfg.enableIronDefense && isBoss && superStillDangerous) {
        ClearMacro(st);
        st.brakeHoldFrames = 0;
        // During superflash freeze (before active hitbox), release back for 1 frame so we snap into
        // Instant Block on active frame -> +3% Heat & max frame advantage to punish the super!
        if (cfg.enableInstantBlock && !mustUseBarrier && selfY == 0 &&
            enemySuperflash >= 2 && enemyHitboxes == 0 && st.prevSentBack && st.ibCooldownFrames == 0) {
            st.ibCooldownFrames = 5;
            st.statIbResets++;
            return finishOverride(ibNeutralDir, "SUPER INSTANT BLOCK PRIME!");
        }
        st.statGuardFrames++;
        if (mustUseBarrier) {
            st.statBarrierFrames++;
            return finishOverride(static_cast<uint16_t>(idealGuardDir | kBtnBarrier), "SUPER BARRIER (MANDATORY)!");
        }
        return finishOverride(idealGuardDir, "SUPER INSTANT BLOCK!");
    }

    // -------------------------------------------------------------------------
    // 4B. BARRIER BRAKE WHILE DASHING (1-frame skid cancel ONLY when dashing!)
    // -------------------------------------------------------------------------
    if (isBoss) {
        const bool inRunSkid = StartsWithA(selfAct, "CmnActFDashStop");
        const bool inFDash = StartsWithA(selfAct, "CmnActFDash") && !inRunSkid;

        if (cfg.enableBarrierBrake && safeBarrierGauge) {
            if (st.brakeHoldFrames > 0) {
                st.brakeHoldFrames--;
                st.statBarrierFrames++;
                return finishOverride(static_cast<uint16_t>(idealGuardDir | kBtnBarrier), "BARRIER BRAKE");
            }
            if (inRunSkid && !(backingAway && !enemyAttacking)) {
                st.brakeHoldFrames = 0;
                st.statBarrierFrames++;
                return finishOverride(static_cast<uint16_t>(idealGuardDir | kBtnBarrier), "BARRIER BRAKE (SKID)");
            }
            if (inFDash) {
                const bool enemyThreat = enemyInSuperOrFlash || enemyProjectileThreat || (enemyAttacking && !beyondNormal && dx < 680000);
                const bool okiStop = IsEnemyKnockedDownOrWaking(enemyAct) && dx <= 170000;
                const bool spacingStop = !selfPlan && !isSusanoo && !IsEnemyKnockedDownOrWaking(enemyAct) &&
                    selfActionTime >= 6 && dx <= 210000;
                if (enemyThreat || okiStop || spacingStop) {
                    st.brakeHoldFrames = enemyThreat ? 1 : 0;
                    st.statBarrierFrames++;
                    return finishOverride(static_cast<uint16_t>(idealGuardDir | kBtnBarrier),
                                          enemyThreat ? "BARRIER BRAKE (THREAT)" : "BARRIER BRAKE (SPACE)");
                }
            }
        } else if ((inFDash || inRunSkid) && enemyAttacking) {
            st.statGuardFrames++;
            return finishOverride(idealGuardDir, "DASH EMERGENCY GUARD");
        }
    }

    // -------------------------------------------------------------------------
    // 5. FRAME-1 WHIFF / DP / LEARNED-SPAM-MOVE PUNISH (Starter -> Turbo BBScript Combo!)
    // -------------------------------------------------------------------------
    const bool enemyGustav = EqualsA(enemyAbbr, "az") && EqualsA(enemyAct, "Assault");
    // Both moves leave the attacker plus on a normal block. Repetition alone
    // doesn't turn a safe blockstring into a punish window.
    const bool respectBlockAdvantage = st.blockedCurrentEnemyState && (enemySusanoo6B || enemyGustav);
    const bool canContestRecovery = !knownActive && (!knownWindow || window > 0) && !respectBlockAdvantage &&
        !avoidStrike && selfHitstop == 0 && enemyHitstop == 0;
    const bool enemyMovePunishableOnBlock = IsEnemyDpOrHeavyRecovery(enemyAct);
    const int minZeroFrames = enemyInSuperOrFlash ? 10 : 2;
    const bool enemyInSafePunishWindow =
        enemyAttackAction && !(selfPlan && knownWindow) && canContestRecovery && !enemyProjectileThreat && !superStillDangerous &&
        st.enemyHitboxSeen && (enemyHitboxes == 0) && (st.enemyZeroHitboxStreak >= minZeroFrames) &&
        (selfBlockstun == 0) && (enemyActionTime >= 7) &&
        (!st.blockedCurrentEnemyState || enemyMovePunishableOnBlock);

    if (enemyInSafePunishWindow && punishReady) {
        // No exact duration: favor a fast confirm over a speculative heavy.
        if (const auto* m = selfPlan->Starter(pokeDistance, 9, IsEnemyCrouching(enemyAct), usableHeat, false)) {
            ++st.statPunishes;
            return poke(RelDir(m->dir, facingRight), m->button, 4, "FAST RECOVERY PUNISH");
        }
    }
    if (enemyInSafePunishWindow && isBoss) {
        st.postBlockHoldFrames = 0;
        if (cfg.enableInputReading && selfY == 0 && (IsSelfNeutralIdle(selfAct) || IsSelfGuardingAction(selfAct))) {
            const uint16_t hvyDirRel = static_cast<uint16_t>(selfCT ? selfCT->hvyDir : 5);
            const uint16_t hvyBtn = static_cast<uint16_t>(selfCT ? selfCT->hvyBtn : kBtnC);
            const uint16_t fastDirRel = static_cast<uint16_t>(selfCT ? selfCT->fastDir : 2);
            const uint16_t fastBtn = static_cast<uint16_t>(selfCT ? selfCT->fastBtn : kBtnA);

            int32_t max5BX = 0, max5BY = 0, max2BX = 0, max2BY = 0, maxHvyX = 0, maxHvyY = 0;
            GetGuaranteedReach(selfAbbr, kBtnB, 5, max5BX, max5BY);
            GetGuaranteedReach(selfAbbr, kBtnB, 2, max2BX, max2BY);
            GetGuaranteedReach(selfAbbr, hvyBtn, hvyDirRel, maxHvyX, maxHvyY);

            if (enemyMovePunishableOnBlock) {
                if (pokeDistance <= maxHvyX && enemyY <= maxHvyY) {
                    st.statPunishes++;
                    return finishOverride(PulseButton(st, RelDir(hvyDirRel, facingRight), hvyBtn), "DP / HEAVY PUNISH!");
                }
                if (dx > maxHvyX && dx <= 500000 && enemyActionTime <= 28 && st.neutralDashCooldown == 0) {
                    st.neutralDashCooldown = 12;
                    QueueDash(st, facingRight);
                    return finishOverride(st.macroSteps[st.macroIdx++], "DASH-IN DP PUNISH");
                }
            }
            // Adaptive Spam/Whiff Counter: punish repeated opponent habits on the fly!
            if (adapt.active && (adapt.curMoveIsSpammed || adapt.curMoveFrequentlyWhiffs)) {
                if (pokeDistance <= max5BX && enemyY <= max5BY) {
                    st.statPunishes++;
                    return poke(5, kBtnB, 6, "ADAPTIVE HABIT PUNISH: 5B!");
                }
                if (pokeDistance <= 180000 && enemyY <= 170000) {
                    st.statPunishes++;
                    return poke(RelDir(fastDirRel, facingRight), fastBtn, 6, "ADAPTIVE HABIT PUNISH!");
                }
                if (adapt.curMoveFrequentlyWhiffs && dx > max5BX && dx <= 470000 && st.neutralDashCooldown == 0) {
                    st.neutralDashCooldown = 8;
                    QueueDash(st, facingRight);
                    return finishOverride(st.macroSteps[st.macroIdx++], "ADAPTIVE WHIFF-DASH PUNISH!");
                }
            }
            if (st.neutralPokeCooldown == 0 && pokeDistance <= max5BX && enemyY <= max5BY) {
                st.statPunishes++;
                return poke(5, kBtnB, 8, "WHIFF PUNISH: 5B!");
            }
            if (st.neutralPokeCooldown == 0 && pokeDistance <= max2BX && enemyY <= max2BY) {
                st.statPunishes++;
                return poke(2, kBtnB, 8, "WHIFF PUNISH: 2B!");
            }
            if (st.neutralPokeCooldown == 0 && pokeDistance <= 175000 && enemyY <= 170000) {
                st.statPunishes++;
                return poke(RelDir(fastDirRel, facingRight), fastBtn, 8, "WHIFF PUNISH: FAST!");
            }
        }
        // Opponent's hitbox is ALREADY GONE and we have 0 blockstun -> NEVER freeze in guard!
        // Immediately yield to 1-frame Turbo BBScript to steal our turn & pressure!
        // Out of poke range during enemy recovery -> close gap cleanly with dash (zero vanilla whiff!)
        const int32_t recR5B = selfCT ? selfCT->r5B : 215000;
        if (dx > recR5B && dx <= 480000 && st.neutralDashCooldown == 0) {
            st.neutralDashCooldown = 8;
            QueueDash(st, facingRight);
            return finishOverride(st.macroSteps[st.macroIdx++], "IB / RECOVERY DASH CLOSE!");
        }
        return finishOverride(fwdStand, "IB / RECOVERY TURN STEAL!");
    }

    // -------------------------------------------------------------------------
    // 6. FRAME-1 STRICT ANTI-AIR & DASH-IN CHECK (Adaptive Hair-Trigger vs Jumpers & Rushdown!)
    // -------------------------------------------------------------------------
    if (cfg.enableInputReading && (isBoss || selfPlan) && selfY == 0 && selfBlockstun == 0 && !avoidStrike &&
        !enemyProjectileThreat && !enemyInSuperOrFlash && IsSelfNeutralIdle(selfAct)) {
        const int32_t minAaY = adapt.counterJumper ? 30000 : 45000;
        const int32_t aaExtraDx = adapt.counterJumper ? 40000 : 0;
        const int aaCd = adapt.counterJumper ? 10 : 16;
        const bool realJumpInToPunish =
            (enemyY >= minAaY && enemyY <= 305000) &&
            (closingSpeed >= -400) &&
            (enemyHitboxes == 0) &&
            (!IsEnemyAttacking(enemy) || StartsWithA(enemyAct, "CmnActAirFDash"));

        if (realJumpInToPunish && st.neutralPokeCooldown == 0) {
            if (selfPlan) {
                const FighterMove* aa = nullptr;
                for (const auto& c : selfPlan->combos) {
                    if (c.target != 2 || c.heat * 100 > usableHeat) continue;
                    const auto* m = selfPlan->Move(c.starter.c_str());
                    if (m && m->button && dx <= m->reach && enemyY <= m->reachY && (!aa || m->startup < aa->startup)) aa = m;
                }
                if (aa) return poke(RelDir(aa->dir, facingRight), aa->button, aaCd, "ANTI-AIR INTO CHALLENGE COMBO");
            }
            if (isJin && dx <= (220000 + aaExtraDx)) {
                st.neutralPokeCooldown = aaCd;
                st.statPunishes++;
                return finishOverride(PulseButton(st, 2, kBtnC),
                                      adapt.counterJumper ? "ADAPTIVE ANTI-JUMPER 2C!" : "ANTI-AIR: 2C!");
            } else if (selfCT != nullptr) {
                int32_t aaMaxX = 0, aaMaxY = 0;
                GetGuaranteedReach(selfAbbr, static_cast<uint16_t>(selfCT->aaBtn), static_cast<uint16_t>(selfCT->aaDir), aaMaxX, aaMaxY);
                if (aaMaxX > 260000) aaMaxX = 260000;
                if (dx <= (aaMaxX + aaExtraDx) && enemyY <= aaMaxY) {
                    st.neutralPokeCooldown = aaCd;
                    st.statPunishes++;
                    return finishOverride(
                        PulseButton(st, RelDir(static_cast<uint16_t>(selfCT->aaDir), facingRight), static_cast<uint16_t>(selfCT->aaBtn)),
                        adapt.counterJumper ? "ADAPTIVE ANTI-JUMPER AA!" : "ROSTER ANTI-AIR!");
                }
            }
        }

        const int32_t dashCheckDx = adapt.counterRush ? 195000 : 150000;
        const int32_t dashCheckSpd = adapt.counterRush ? 1500 : 2500;
        if (StartsWithA(enemyAct, "CmnActFDash") && !StartsWithA(enemyAct, "CmnActFDashStop") &&
            closingSpeed > dashCheckSpd && dx <= dashCheckDx && enemyY <= 140000 && st.neutralPokeCooldown == 0) {
            st.neutralPokeCooldown = adapt.counterRush ? 8 : 12;
            st.statPunishes++;
            if (adapt.counterRush && dx > 145000) {
                return finishOverride(PulseButton(st, 5, kBtnB), "ADAPTIVE ANTI-RUSH 5B!");
            }
            const uint16_t fDir = RelDir(static_cast<uint16_t>(selfCT ? selfCT->fastDir : 2), facingRight);
            const uint16_t fBtn = static_cast<uint16_t>(selfCT ? selfCT->fastBtn : kBtnA);
            return finishOverride(PulseButton(st, fDir, fBtn),
                                  adapt.counterRush ? "ADAPTIVE ANTI-RUSH CHECK!" : "DASH-IN CHECK!");
        }
    }

    const bool selfGuarding = (selfBlockstun > 0) || IsSelfGuardingAction(selfAct);

    // -------------------------------------------------------------------------
    // 7. INSTANT BLOCK-FIRST IRON DEFENSE (ZERO RECOVERY FREEZE! Prefers IB over Barrier!)
    //    - NEVER guard during opponent's post-hitbox recovery frames (steal turn immediately!)
    //    - Tighter pre-hitbox startup guard (330k) so aggressive chars don't over-block mid-screen!
    //    - Safe Chain-IB during selfBlockstun >= 3 + Startup-IB on frames 1..2!
    //    - Barrier ONLY when mustUseBarrier (air-unblockable, chip-kill, guard-crush, low-HP super!)
    // -------------------------------------------------------------------------
    const bool enemyInRecoveryAfterHitbox =
        canContestRecovery && (!st.blockedCurrentEnemyState || enemyMovePunishableOnBlock) &&
        st.enemyHitboxSeen && (enemyHitboxes == 0) && (st.enemyZeroHitboxStreak >= 3) &&
        !enemyProjectileThreat && !superStillDangerous && (selfBlockstun == 0);
    const bool enemyActiveStartupThreat =
        enemyAttackAction && !beyondNormal && !enemyInRecoveryAfterHitbox &&
        (st.enemyHitboxSeen ? (dx < 440000) : (dx < 335000));
    const bool enemyThreatInRange =
        enemyInSuperOrFlash ||
        enemyProjectileThreat ||
        (selfBlockstun > 0) ||
        (st.postBlockHoldFrames > 0 && dx < 260000 && !enemyInRecoveryAfterHitbox) ||
        (enemyHitboxes > 0 && !beyondNormal && dx < 580000) ||
        enemyActiveStartupThreat ||
        (enemyY > 15000 && IsEnemyAttacking(enemy) && !enemyInRecoveryAfterHitbox && dx < 370000);

    if (cfg.enableIronDefense && isBoss && enemyThreatInRange) {
        if (mustUseBarrier) {
            st.statGuardFrames++;
            st.statBarrierFrames++;
            return finishOverride(static_cast<uint16_t>(idealGuardDir | kBtnBarrier),
                                  (selfY > 0) ? "AIR BARRIER (MANDATORY)" : "CHIP/CRUSH BARRIER (MANDATORY)");
        }

        // Keep holding back against unfamiliar pressure. Prepare an IB for a
        // telegraphed move or a pattern the opponent has shown repeatedly.
        const bool anticipateIB = cfg.enableInstantBlock && selfHitstop == 0 &&
            (enemySusanoo6B || enemyGustav || guardCrushThreat || (adapt.active && adapt.curMoveIsSpammed));
        const bool safeChainIbReset =
            anticipateIB && (selfY == 0) && (selfBlockstun >= 3) &&
            st.prevSentBack && (st.ibCooldownFrames == 0);
        const bool safeStartupIbReset =
            anticipateIB && (selfY == 0) && (selfBlockstun == 0) &&
            (st.postBlockHoldFrames == 0) && (enemyHitboxes == 0) &&
            !enemyProjectileThreat && !enemyInSuperOrFlash &&
            (enemyActionTime >= 1 && enemyActionTime <= 2) &&
            st.prevSentBack && (st.ibCooldownFrames == 0);

        if (safeChainIbReset || safeStartupIbReset) {
            st.ibCooldownFrames = safeChainIbReset ? 5 : 6;
            st.statIbResets++;
            return finishOverride(ibNeutralDir,
                                  safeChainIbReset ? "CHAIN INSTANT BLOCK RESET!" : "STARTUP INSTANT BLOCK RESET!");
        }

        st.statGuardFrames++;
        return finishOverride(idealGuardDir,
                              enemyProjectileThreat ? "PROJECTILE INSTANT BLOCK" :
                              (standGuardNeeded ? "INSTANT STAND GUARD" : "INSTANT CROUCH GUARD"));
    }

    // -------------------------------------------------------------------------
    // 8. ADAPTIVE OKIZEME & CONDITIONED GUARD-BREAK THROW (Live Habit Counters!)
    //    - vs Wakeup DP Spammer -> SHIMMY / INSTANT-BLOCK BAIT -> Heavy Punish!
    //    - vs Masher            -> Suppress throws, fire STRICT MEATY FRAMETRAPS!
    //    - vs Turtle            -> Fast guard-break throw (1-2 blocks) + High/Low mix!
    // -------------------------------------------------------------------------
    const int32_t trueThrowRange = isSusanoo ? 160000 : (selfIsGrappler ? 115000 : 95000);
    int minGuardBeforeThrow = selfIsGrappler ? 2 : 3;
    if (adapt.counterTurtle) {
        minGuardBeforeThrow = (adapt.turtlePct >= 75) ? 1 : 2;
    }
    const bool allowAdaptiveThrow = !adapt.counterMasher;
    const bool canConditionedThrow =
        allowAdaptiveThrow &&
        (st.enemyGuardMeter >= minGuardBeforeThrow) &&
        groundedThrowTarget &&
        (enemyBlockstun == 0) &&
        (st.enemyPostBlockFrames >= 6) &&
        (st.enemyPostWakeupFrames >= 6) &&
        ((activeInvulnAttributes & 0x40) == 0) &&
        (pokeDistance <= trueThrowRange) &&
        (st.throwCooldown == 0);

    if (isBoss && selfY == 0 && selfBlockstun == 0) {
        const bool jab = EqualsA(selfAct, "NmlAtk5A") || EqualsA(selfAct, "NmlAtk2A");
        // After repeated blocks, let the jab recover instead of cancelling it.
        // A short walk covers small pushback; abandon the throw if the defender escapes.
        if (jab && st.pressureHitBlocked && groundedThrowTarget && enemyBlockstun > 0 &&
            allowAdaptiveThrow && st.enemyGuardMeter >= minGuardBeforeThrow && st.throwCooldown == 0 &&
            pokeDistance <= trueThrowRange + 45000 && IsSelfGuardingAction(enemyAct)) {
            st.waitingForTickThrow = true;
        }
        if (st.waitingForTickThrow) {
            if (canConditionedThrow && IsSelfNeutralIdle(selfAct)) {
                st.waitingForTickThrow = false;
                st.throwCooldown = 60;
                st.enemyGuardMeter = 0;
                return finishOverride(static_cast<uint16_t>(fwdStand | kBtnThrow), "TICK THROW");
            }
            if ((jab || IsSelfNeutralIdle(selfAct)) && pokeDistance <= trueThrowRange + 45000 &&
                st.enemyPostBlockFrames <= 10) {
                return finishOverride(dx > trueThrowRange ? fwdStand : backCrouch, "TICK THROW: WAIT FOR RECOVERY");
            }
            st.waitingForTickThrow = false;
        }
        // A. Adaptive Conditioned Guard-Break Throw (more aggressive vs Turtles, suppressed vs Mashers!)
        const int throwChance = adapt.counterTurtle ? 88 : (selfIsGrappler ? 70 : 60);
        if (canConditionedThrow && IsSelfNeutralIdle(selfAct) &&
            RandMod(st, 100, selfX, enemyX) < throwChance) {
            st.throwCooldown = adapt.counterTurtle ? 45 : 75;
            st.enemyGuardMeter = 0;
            st.neutralPokeCooldown = 10;
            return finishOverride(static_cast<uint16_t>(5 | kBtnThrow),
                                  adapt.counterTurtle ? "ADAPTIVE ANTI-TURTLE THROW!" : "CONDITIONED GUARD-BREAK THROW!");
        }

        // B. Adaptive Knockdown Okizeme
        if (cfg.enableOkizeme && IsEnemyKnockedDownOrWaking(enemyAct)) {
            if (dx > 185000 && IsSelfNeutralIdle(selfAct) && st.neutralDashCooldown == 0) {
                st.neutralDashCooldown = 5;
                QueueDash(st, facingRight);
                return finishOverride(st.macroSteps[st.macroIdx++], "OKI: RELENTLESS DASH CLOSE");
            }
            if (dx <= 185000 && IsEnemyWakingUp(enemyAct) && IsSelfNeutralIdle(selfAct) &&
                ((activeInvulnAttributes & 0x38) == 0)) {
                // ADAPTIVE ANTI-DP SHIMMY BAIT: If opponent spams wakeup DP/Super, hold IB on wakeup & punish!
                if (adapt.counterWakeupDp) {
                    st.statGuardFrames++;
                    return finishOverride(idealGuardDir, "ADAPTIVE WAKEUP DP BAIT!");
                }
                if (st.neutralPokeCooldown == 0) {
                    const int roll = RandMod(st, 100, selfX, enemyX);
                    st.neutralPokeCooldown = 7 + (roll % 5);
                    // ADAPTIVE ANTI-MASHER: Strict meaty 5B/2B frame-trap for Counter-Hit launch!
                    if (adapt.counterMasher) {
                        if (roll < 55 && dx <= 185000) {
                            return finishOverride(PulseButton(st, 5, kBtnB), "ADAPTIVE ANTI-MASH MEATY 5B!");
                        }
                        return finishOverride(PulseButton(st, 2, kBtnB), "ADAPTIVE ANTI-MASH MEATY 2B!");
                    }
                    // ADAPTIVE ANTI-TURTLE: Heavy High/Low Overhead/Low mixup!
                    if (isJin && roll < (adapt.counterTurtle ? 40 : 22) && dx <= 175000) {
                        return finishOverride(PulseButton(st, fwdStand, kBtnA),
                                              adapt.counterTurtle ? "ADAPTIVE ANTI-TURTLE 6A!" : "OKI: RANDOM 6A OVERHEAD!");
                    }
                    if (roll < (adapt.counterTurtle ? 75 : 44) && dx <= 185000) {
                        return finishOverride(PulseButton(st, 2, kBtnB),
                                              adapt.counterTurtle ? "ADAPTIVE ANTI-TURTLE 2B!" : "OKI: RANDOM 2B LOW!");
                    }
                    if (roll < 68 && dx <= 180000) {
                        return finishOverride(PulseButton(st, 5, kBtnB), "OKI: RANDOM 5B MEATY!");
                    }
                    return finishOverride(PulseButton(st, 2, kBtnA), "OKI: SAFE 2A MEATY!");
                }
            }
            if (dx > 140000 && IsSelfNeutralIdle(selfAct)) {
                return finishOverride(fwdStand, "OKI: WALK TIGHT");
            }
        }

        // Continue confirmed block pressure. Hit confirms are handled above.
        if (enemyBlockstun > 0 && (selfPlan || g_execRulesCount > 0 || isSusanoo)) {
            if (isSusanoo && st.pressureHitBlocked && enemyY == 0 && !avoidStrike) {
                if (EqualsA(selfAct, "NmlAtk5A") && dx <= susanoo5BReach && selfHitstop <= 2 && selfActionTime >= 7) {
                    return finishOverride(PulseButton(st, 5, kBtnB), "SUSANO'O: 5A > 5B PRESSURE");
                }
                if (EqualsA(selfAct, "NmlAtk5B") && dx <= 344000 && selfHitstop <= 2 && selfActionTime >= 8) {
                    return finishOverride(PulseButton(st, RelDir(6, facingRight), kBtnB), "SUSANO'O: 5B > 6B PRESSURE");
                }
                if (EqualsA(selfAct, "NmlAtk6B") &&
                    Susanoo6BReached(self, "su211_12", 44) && selfHitstop == 0 && dx <= susanoo5BReach) {
                    // 6B is +4; 2A/5B are links. Buffer the button in the final four recovery frames.
                    if (dx <= (selfCT ? selfCT->r2A : 237800)) {
                        return finishOverride(2 | kBtnA, "SUSANO'O: +4 INTO 2A");
                    }
                    return finishOverride(5 | kBtnB, "SUSANO'O: +4 INTO 5B");
                }
            }
            if (st.blockStaggerFrames > 0) {
                st.blockStaggerFrames--;
                return finishOverride((dx > 140000) ? fwdStand : 5, "PRESSURE: STAGGER RESET");
            }
            const RuntimeExecRule* blkRule = FindSafeBlockRule(selfAbbr, selfAct);
            if (selfPlan && blkRule) {
                const auto* target = selfPlan->Move(blkRule->toAct);
                if (!st.pressureHitBlocked || (target && dx > target->reach)) blkRule = nullptr;
            }
            if (blkRule != nullptr) {
                if (selfHitstop <= 2 && selfActionTime >= blkRule->minFrame) {
                    const int r = RandMod(st, 100, selfX, enemyX);
                    const int contChance = adapt.counterMasher ? 95 : 78;
                    if (r < contChance) {
                        const uint16_t dir = RelDir(static_cast<uint16_t>(blkRule->dir), facingRight);
                        char msg[48];
                        snprintf(msg, sizeof(msg), "SAFE BLOCKSTRING: -> %s", blkRule->toAct);
                        return finishOverride(PulseButton(st, dir, static_cast<uint16_t>(blkRule->btn)), msg);
                    }
                    // Intentional stagger reset to set up frametrap / conditioned guard-break throw!
                    st.blockStaggerFrames = 5 + (r % 5);
                    return finishOverride(5, "PRESSURE: STAGGER BAIT!");
                }
                return finishOverride(5, "PRESSURE: CANCEL SYNC");
            }
            if (IsSelfNeutralIdle(selfAct)) {
                int32_t maxPokeR = 180000;
                const RuntimeExecRule* pk = PickFastNeutralPoke(selfAbbr, dx, st, selfX, enemyX, &maxPokeR);
                if (pk != nullptr && st.neutralPokeCooldown == 0) {
                    const uint16_t dir = RelDir(static_cast<uint16_t>(pk->dir), facingRight);
                    return poke(dir, static_cast<uint16_t>(pk->btn), 6, "SAFE PRESSURE: FAST STAGGER!");
                }
                if (dx > 135000) {
                    return finishOverride(fwdStand, "PRESSURE: WALK IN");
                }
                return finishOverride(backCrouch, "PRESSURE: SAFE RESET");
            }
            if (selfMove && st.pressureHitBlocked && st.blockStringHits < 4 && selfHitstop <= 2 && !avoidStrike) {
                const FighterMove* best = nullptr;
                for (const auto& name : selfMove->blockCancels) {
                    const auto* next = selfPlan->Move(name.c_str());
                    if (!next || !next->button || dx > next->reach || next->startup > enemyBlockstun + 3 ||
                        next->onBlock == 999 || next->onBlock < -4) continue;
                    if (!best || next->onBlock > best->onBlock) best = next;
                }
                if (best) return finishOverride(PulseButton(st, RelDir(best->dir, facingRight), best->button), "BLOCK PRESSURE LINK");
            }
            if (cfg.enforceBossAuthority) {
                return finishOverride(5, "PRESSURE: SAFE RECOVERY");
            }
        }
    }

    // -------------------------------------------------------------------------
    // 9. HYBRID ADAPTIVE NEUTRAL, REPLAY ROUND-START GAMBITS & TURBO BBSCRIPT!
    //    - Round-Start Gambit: executes character's cherry-picked winning BBCF_IM replay opener!
    //    - Dash Aggression: calibrated to real winning pro aggression from BBCF_IM replays!
    //    - vs Zoner: relentless anti-zoning dash-close (235k threshold, 85% sprint!)
    //    - Mid/Close range & Blockstrings: 1-Frame Turbo BBScript (all 36 chars' full kits!)
    // -------------------------------------------------------------------------
    const bool freeToFollow = backingAway && !enemyAttacking && (IsSelfGuardingAction(selfAct) || StartsWithA(selfAct, "CmnActFDashStop"));
    const bool groundOpening = selfHP > 0 && enemyHP > 0 && selfY == 0 && enemyY == 0 && selfBlockstun == 0 && enemyBlockstun == 0 &&
        enemyHitstun == 0 && (!enemyAttacking || beyondNormal) && !avoidStrike && !IsEnemyKnockedDownOrWaking(enemyAct) &&
        selfHitstop == 0 && (running || IsSelfNeutralIdle(selfAct) || guardReleased || freeToFollow);
    if (selfPlan && groundOpening && backingAway) {
        const bool ranged = selfCT && (selfIsZoner || selfCT->archetype == 4 || selfCT->archetype == 5);
        int outerReach = 0;
        const auto* move = selfPlan->Starter(dx, ranged ? 18 : 12, IsEnemyCrouching(enemyAct), usableHeat, true,
                                              retreatPerFrame, &outerReach);
        if (isBoss && isSusanoo) {
            // Keep the meterless jab/5B confirms when that button will still reach.
            const auto* normal = selfPlan->Move(dx <= kSusanooCloseRouteReach ? "NmlAtk5A" : "NmlAtk5B");
            if (normal && dx + retreatPerFrame * normal->startup <= normal->reach) move = normal;
        }
        if (move && st.neutralPokeCooldown == 0 && (isBoss || st.enemyIdleFrames >= 3)) {
            return poke(RelDir(move->dir, facingRight), move->button, isBoss ? 6 : 12, "CATCH BACKWALK IN RANGE");
        }
        if (!move || dx > outerReach * 4 / 5) {
            const int gap = dx - outerReach;
            if (cfg.enableDashNeutral && !running && IsSelfNeutralIdle(selfAct) && !EqualsA(selfAbbr, "tg") &&
                st.neutralDashCooldown == 0 && (gap > 130000 || (gap > 50000 && distanceChange >= 0))) {
                st.neutralDashCooldown = isBoss ? 10 : 16;
                QueueDash(st, enemyOnRight);
                return finishOverride(st.macroSteps[st.macroIdx++], "DASH TO POKE RANGE");
            }
            return finishOverride(fwdStand, "FOLLOW BACKWALK");
        }
        return finishOverride(backCrouch, "HOLD POKE RANGE");
    }
    if (selfPlan && groundOpening && !(isBoss && isSusanoo) && (isBoss || st.enemyIdleFrames >= 4)) {
        if (st.neutralPokeCooldown == 0) {
            if (const auto* m = selfPlan->Starter(pokeDistance, 11, IsEnemyCrouching(enemyAct), usableHeat, true)) {
                return poke(RelDir(m->dir, facingRight), m->button, isBoss ? 6 : 12, "CONFIRMABLE NEUTRAL POKE");
            }
        }
        if (running && cfg.enableDashNeutral) return finishOverride(fwdStand, "RUN INTO POKE RANGE");
        if (isBoss && selfCT && dx > (std::max)(selfCT->r5B, selfCT->r5A) && st.neutralPokeCooldown == 0) {
            if (selfIsZoner || selfCT->archetype == 4 || selfCT->archetype == 5) {
                return finishBbScript(true, "NATIVE ZONING / SETUP");
            }
            if (EqualsA(selfAbbr, "tg")) return finishOverride(fwdStand, "WALK INTO GRAPPLING RANGE");
        }
    }

    if (isBoss) {
        const bool susanooRunning = isSusanoo && running;
        if (isSusanoo && selfY == 0 && enemyY == 0 && selfBlockstun == 0 && enemyBlockstun == 0 &&
            !enemyAttacking && !IsEnemyKnockedDownOrWaking(enemyAct) && !avoidStrike &&
            (susanooRunning || IsSelfNeutralIdle(selfAct)) && pokeDistance <= susanoo5BReach &&
            st.neutralPokeCooldown == 0) {
            const bool jab = pokeDistance <= kSusanooCloseRouteReach;
            return poke(5, jab ? kBtnA : kBtnB, 4,
                        jab ? "SUSANO'O: CLOSE 5A PRESSURE" : "SUSANO'O: 5B PRESSURE");
        }
        if (susanooRunning && cfg.enableDashNeutral && !enemyAttacking && !avoidStrike &&
            !IsEnemyKnockedDownOrWaking(enemyAct) && enemyY == 0 && dx > susanoo5BReach) {
            return finishOverride(fwdStand, "SUSANO'O: RUN INTO 5B RANGE");
        }
        if (selfHP < selfMaxHP || enemyHP < enemyMaxHP) {
            st.hadDamageInRound = true;
            st.roundStartGambitDone = true;
        } else if (st.hadDamageInRound && selfHP == selfMaxHP && enemyHP == enemyMaxHP) {
            st.hadDamageInRound = false;
            st.roundStartGambitDone = false;
        }
        // Round-Start Pro Gambit (mined from winning BBCF_IM replays at the replay database)
        if (!st.roundStartGambitDone && selfCT != nullptr && cfg.enableDashNeutral &&
            selfY == 0 && enemyY == 0 && selfBlockstun == 0 && !enemyAttacking &&
            IsSelfNeutralIdle(selfAct) && dx >= 320000 && dx <= 540000 &&
            selfHP == selfMaxHP && enemyHP == enemyMaxHP) {
            st.roundStartGambitDone = true;
            const int openRoll = RandMod(st, 100, selfX, enemyX);
            if (openRoll < 70) {
                if (selfCT->openKind == 1) {
                    st.neutralDashCooldown = 8;
                    QueueDash(st, facingRight);
                    return finishOverride(st.macroSteps[st.macroIdx++], "REPLAY GAMBIT: ROUND-START DASH!");
                } else if (selfCT->openKind == 2) {
                    st.neutralDashCooldown = 14;
                    QueueIAD(st, facingRight);
                    return finishOverride(st.macroSteps[st.macroIdx++], "REPLAY GAMBIT: ROUND-START IAD!");
                } else if (selfCT->openKind == 3) {
                    st.neutralDashCooldown = 12;
                    QueueBackDash(st, facingRight);
                    return finishOverride(st.macroSteps[st.macroIdx++], "REPLAY GAMBIT: ROUND-START BACKDASH!");
                } else if (selfCT->openKind == 4) {
                    st.neutralDashCooldown = 14;
                    QueueHighJump(st, facingRight, false);
                    return finishOverride(st.macroSteps[st.macroIdx++], "REPLAY GAMBIT: ROUND-START HIGH JUMP!");
                } else if (selfCT->openKind == 0) {
                    int32_t openMaxX = 0, openMaxY = 0;
                    GetGuaranteedReach(selfAbbr, static_cast<uint16_t>(selfCT->openBtn),
                                       static_cast<uint16_t>(selfCT->openDir), openMaxX, openMaxY);
                    if (dx <= openMaxX) {
                        st.neutralPokeCooldown = 10;
                        return finishOverride(
                            PulseButton(st, RelDir(static_cast<uint16_t>(selfCT->openDir), facingRight),
                                        static_cast<uint16_t>(selfCT->openBtn)),
                            "REPLAY GAMBIT: PRO ROUND-START POKE!");
                    }
                    st.neutralDashCooldown = 8;
                    QueueDash(st, facingRight);
                    return finishOverride(st.macroSteps[st.macroIdx++], "REPLAY GAMBIT: DASH TO PRO POKE!");
                }
            }
        }

        // v6.0 ZERO-WHIFF DETERMINISTIC NEUTRAL FOOTSIES ENGINE (ZERO VANILLA sub_5c5f80 ROULETTE!)
        // - ONLY presses verified fast (<=10F), safe (OnBlock>=-4) normals strictly inside 80% .jonbin reach!
        // - NEVER swings slow moves or out-of-range moves -> impossible to whiff-bait!
        if (selfY == 0 && enemyY == 0 && selfBlockstun == 0 && (!enemyAttacking || beyondNormal) && IsSelfNeutralIdle(selfAct)) {
            int32_t maxSafePokeReach = 185000;
            const RuntimeExecRule* safePoke = PickFastNeutralPoke(selfAbbr, pokeDistance, st, selfX, enemyX, &maxSafePokeReach);

            // 1. Inside guaranteed 80% hitbox contact range -> fire fast safe poke (hits confirm into 3k-5k combo!)
            if (safePoke != nullptr && !avoidStrike && !IsEnemyKnockedDownOrWaking(enemyAct) && st.neutralPokeCooldown == 0) {
                const uint16_t dir = RelDir(static_cast<uint16_t>(safePoke->dir), facingRight);
                char msg[48];
                snprintf(msg, sizeof(msg), "NEUTRAL POKE: %s", safePoke->toAct);
                return poke(dir, static_cast<uint16_t>(safePoke->btn), 6, msg);
            }

            // 2. Outside safe poke range -> micro-dash / walk close / shimmy bait (NEVER press buttons out of range!)
            if (cfg.enableDashNeutral && st.enemyIdleFrames >= (adapt.counterZoner ? 1 : 2)) {
                const int32_t dashThreshold = adapt.counterZoner ? 210000 : (selfIsZoner ? 460000 : (maxSafePokeReach + 75000));
                int baseDashCut = (selfCT != nullptr) ? (48 + (selfCT->replayAgg / 3)) : 68;
                if (baseDashCut < 52) baseDashCut = 52;
                if (baseDashCut > 84) baseDashCut = 84;
                const int dashRollCut = adapt.counterZoner ? 88 : baseDashCut;
                if (dx > dashThreshold && st.neutralDashCooldown == 0) {
                    const int r = RandMod(st, 100, selfX, enemyX);
                    if (r < dashRollCut) {
                        st.neutralDashCooldown = adapt.counterZoner ? 4 : (8 + (r % 6));
                        QueueDash(st, facingRight);
                        return finishOverride(st.macroSteps[st.macroIdx++],
                                              adapt.counterZoner ? "ADAPTIVE ANTI-ZONE DASH!" : "ZERO-WHIFF DASH-BLOCK CLOSE");
                    }
                    st.neutralDashCooldown = 6;
                }
            }

            // 3. Footsies micro-walk & shimmy bait (walk cleanly into poke range, or slight back-shimmy to bait whiffs!)
            if (st.neutralWalkFrames > 0) {
                st.neutralWalkFrames--;
                return finishOverride((st.neutralWalkDir >= 0) ? fwdStand : backStand,
                                      (st.neutralWalkDir >= 0) ? "FOOTSIES: WALK IN" : "FOOTSIES: WHIFF-BAIT SHIMMY");
            }
            const int wr = RandMod(st, 100, selfX, enemyX);
            if (dx > maxSafePokeReach - 15000) {
                st.neutralWalkDir = (wr < 82) ? 1 : -1;
                st.neutralWalkFrames = 6 + (wr % 7);
                return finishOverride((st.neutralWalkDir >= 0) ? fwdStand : backStand,
                                      (st.neutralWalkDir >= 0) ? "FOOTSIES: SPACE INTO HITBOX" : "FOOTSIES: WHIFF-BAIT SHIMMY");
            }
            // Close range while poke is on cooldown -> crouch-guard / ready to instant-block or punish!
            return finishOverride(backCrouch, "FOOTSIES: TIGHT GUARD READY");
        }

        // Airborne neutral (selfY > 0): jump-in strictly inside close descent box, else Air Guard!
        if (selfY > 0 && selfBlockstun == 0) {
            if (enemyY == 0 && dx <= 190000 && selfY <= 145000 && !enemyAttacking &&
                (StartsWithA(selfAct, "CmnActJump") || StartsWithA(selfAct, "CmnActAirDash"))) {
                return finishOverride(PulseButton(st, 5, kBtnC), "AIR NEUTRAL: FAST JUMP-IN j.C!");
            }
            return finishOverride(backStand, "AIR NEUTRAL: SAFE AIR GUARD");
        }

        if (selfPlan && !StartsWithA(selfAct, "CmnAct") && (!selfMove || !selfMove->button)) {
            return finishBbScript(false, "NATIVE CHARACTER ACTION");
        }
        if (cfg.enforceBossAuthority) {
            return finishOverride(5, "ZERO-VANILLA FULL DLL ENGINE");
        }
        return finishBbScript(enemyBlockstun > 0,
                              (enemyBlockstun > 0) ? "TURBO BBSCRIPT PRESSURE!" : "TURBO BBSCRIPT NEUTRAL!");
    }

    // Human mode: preserve vanilla BBScript with Instant-Block-first / Air-Barrier-only defense
    if (st.wasDllOverride) {
        YieldToSuperchargedBbScript(self, true, false);
        st.wasDllOverride = false;
    }
    const uint16_t curDir = orig & kDirMask;
    const bool holdingAnyBack = (curDir == backStand || curDir == backCrouch);
    const bool pressingHeavyBtn = (orig & (kBtnC | kBtnD)) != 0;

    if (cfg.enableBarrierGuard && safeBarrierGauge && !pressingHeavyBtn) {
        if (selfY > 0 && (StartsWithA(selfAct, "CmnActAirGuard") || (enemyAttacking && dx < 550000 && holdingAnyBack))) {
            return sendInput(static_cast<uint16_t>(backStand | kBtnBarrier));
        }
        if (holdingAnyBack && selfGuarding && chipKillDanger) {
            return sendInput(static_cast<uint16_t>(curDir | kBtnBarrier));
        }
    }

    return sendInput(orig);
}

// Universal hook on InputSlot::ConsumePackedInput (0x1538F0)
void __fastcall HookedConsumeInput(void* inputSlot, void*) {
    if (inputSlot != nullptr) {
        const uintptr_t addr = reinterpret_cast<uintptr_t>(inputSlot);
        if (g_lastSeenSlot != 0) {
            if (addr == g_lastSeenSlot + kInputSlotStride) {
                g_slotBase = g_lastSeenSlot;
            } else if (g_lastSeenSlot == addr + kInputSlotStride) {
                g_slotBase = addr;
            }
        }
        g_lastSeenSlot = addr;

        int playerIndex = -1;
        if (g_slotBase != 0) {
            if (addr == g_slotBase) playerIndex = 0;
            else if (addr == g_slotBase + kInputSlotStride) playerIndex = 1;
        }

        if (playerIndex == 0 || playerIndex == 1) {
            int gameMode = -1;
            int gameState = -1;
            const uint8_t* p1 = nullptr;
            const uint8_t* p2 = nullptr;
            int32_t ctrl0 = 0, ctrl1 = 0, humanSide = 0, pType0 = 1, pType1 = 1;

            if (TryReadGameState(gameMode, gameState, p1, p2, ctrl0, ctrl1, humanSide, pType0, pType1)) {
                if (gameState != kGameStateInMatch) {
                    const LoaderConfig curCfg = GetConfigCopy();
                    ApplyOrRestoreCpuVsCpuFlags(false, curCfg.logEnabled);
                    g_roundAlreadyScored = false;
                    g_loggedLiveForMatch[0] = false;
                    g_loggedLiveForMatch[1] = false;
                    for (auto& st : g_cpuState) {
                        ClearMacro(st);
                        st.comboJump = ComboJump::None;
                        st.comboActionCount = 0;
                        st.susanooMeterless = false;
                        st.susanooTriedKick = false;
                        st.wasDllOverride = false;
                        st.prevSentBack = false;
                        st.roundStartGambitDone = false;
                        st.lastInput = 5;
                        st.waitingForTickThrow = false;
                        st.pressureHitBlocked = false;
                        st.prevSelfBlockstun = 0;
                        st.defendedHits = 0;
                        st.previousEnemyHeat = -1;
                        st.cancelledEnemyState = -1;
                        st.cancelWatchFrames = 0;
                        st.prevEnemyBlockstun = 0;
                        st.enemyGuardMeter = 0;
                        st.lastEnemyStateChange = -1;
                        st.lastSelfStateChange = -1;
                        st.hasPrevEnemyX = false;
                        st.recording = nullptr;
                        st.usedRecording = false;
                        st.enemyWasCrouching = false;
                    }
                    if (playerIndex == 0) {
                        std::lock_guard<std::mutex> lock(g_telMutex);
                        g_liveTel.inMatch = false;
                        g_liveTel.activeOnCpu = false;
                        g_liveTel.cpuVsCpuActive = false;
                        g_liveTel.onlineBypass = false;
                        strncpy_s(g_liveTel.lastMode, "Standby", _TRUNCATE);
                        strncpy_s(g_liveTel.p1LastMode, "Standby", _TRUNCATE);
                        strncpy_s(g_liveTel.p2LastMode, "Standby", _TRUNCATE);
                    }
                } else {
                    const LoaderConfig cfg = GetConfigCopy();
                    const bool onlineBypass = (cfg.disableInOnline && gameMode == kGameModeOnline);
                    const bool replayBypass = (cfg.disableInReplay && gameMode == kGameModeReplayTheater);

                    if (onlineBypass || replayBypass) {
                        g_cpuState[playerIndex].recording = nullptr;
                        g_cpuState[playerIndex].usedRecording = false;
                        ApplyOrRestoreCpuVsCpuFlags(false, cfg.logEnabled);
                        if (playerIndex == 0) {
                            std::lock_guard<std::mutex> lock(g_telMutex);
                            g_liveTel.inMatch = true;
                            g_liveTel.activeOnCpu = false;
                            g_liveTel.cpuVsCpuActive = false;
                            g_liveTel.onlineBypass = true;
                        }
                    } else if (p1 != nullptr && p2 != nullptr) {
                        const bool allowCpuVsCpu =
                            cfg.enabled && cfg.enableCpuVsCpu &&
                            (gameMode == kGameModeVersus || gameMode == kGameModeTraining);
                        ApplyOrRestoreCpuVsCpuFlags(allowCpuVsCpu, cfg.logEnabled);

                        if (allowCpuVsCpu && playerIndex == 0) {
                            UpdateCpuVsCpuRoundScoreboard(cfg, p1, p2);
                        }

                        const int32_t myCtrl = (playerIndex == 0) ? ctrl0 : ctrl1;
                        const int32_t myPType = (playerIndex == 0) ? pType0 : pType1;

                        bool isCpu = false;
                        if (allowCpuVsCpu) {
                            isCpu = true;
                        } else if (gameMode == kGameModeArcade || gameMode == kGameModeVersus) {
                            isCpu = (myPType != 1);
                        } else if (gameMode == kGameModeTraining) {
                            isCpu = g_trainingCpuActive[playerIndex];
                        } else {
                            isCpu = (myCtrl != humanSide);
                        }

                        if (isCpu) {
                            const int slotRole = allowCpuVsCpu
                                ? ((playerIndex == 0) ? cfg.cpuVsCpuP1Role : cfg.cpuVsCpuP2Role)
                                : ((ToLowerW(cfg.profile) == L"human") ? kRoleHuman : kRoleBoss);
                            const uint8_t* self = (playerIndex == 0) ? p1 : p2;
                            const uint8_t* enemy = (playerIndex == 0) ? p2 : p1;
                            if (!g_loggedLiveForMatch[playerIndex] && cfg.logEnabled) {
                                g_loggedLiveForMatch[playerIndex] = true;
                                WriteLog(L"[TacticalLive] ACTIVE on P%d | role=%S cpuVsCpu=%d gameMode=%d pType=(%d,%d) self=%.4S enemy=%.4S authority=%d",
                                         playerIndex + 1, RoleNameA(slotRole), allowCpuVsCpu ? 1 : 0,
                                         gameMode, pType0, pType1, ReadCharAbbr(self), ReadCharAbbr(enemy),
                                         cfg.enforceBossAuthority ? 1 : 0);
                            }
                            auto* packedWord = reinterpret_cast<uint16_t*>(inputSlot);
                            *packedWord = EnhanceCpuInput(playerIndex, gameMode, pType0, pType1, slotRole, allowCpuVsCpu, self, enemy, *packedWord);

                            // If P1 is Vanilla in CPU vs CPU, ensure P1 telemetry still refreshes cleanly
                            if (allowCpuVsCpu && playerIndex == 0 && slotRole == kRoleVanilla) {
                                std::lock_guard<std::mutex> lock(g_telMutex);
                                g_liveTel.inMatch = true;
                                g_liveTel.activeOnCpu = true;
                                g_liveTel.cpuVsCpuActive = true;
                                g_liveTel.cpuPlayerNum = 3;
                                g_liveTel.gameMode = gameMode;
                                strncpy_s(g_liveTel.selfAbbr, ReadCharAbbr(p1), 4);
                                strncpy_s(g_liveTel.enemyAbbr, ReadCharAbbr(p2), 4);
                                g_liveTel.selfHP = ReadI32(p1, kOffCurrentHP);
                                g_liveTel.selfMaxHP = ReadI32(p1, kOffMaxHP);
                                g_liveTel.selfHeat = ReadI32(p1, kOffHeatMeter);
                                g_liveTel.selfOD = ReadI32(p1, kOffOverdriveMeter);
                                g_liveTel.selfBarrier = ReadI32(p1, kOffBarrier);
                                g_liveTel.enemyHP = ReadI32(p2, kOffCurrentHP);
                                g_liveTel.enemyMaxHP = ReadI32(p2, kOffMaxHP);
                                g_liveTel.enemyHeat = ReadI32(p2, kOffHeatMeter);
                                g_liveTel.enemyOD = ReadI32(p2, kOffOverdriveMeter);
                                g_liveTel.enemyBarrier = ReadI32(p2, kOffBarrier);
                                g_liveTel.p1RoundWins = g_cVcP1Wins;
                                g_liveTel.p2RoundWins = g_cVcP2Wins;
                                g_liveTel.drawRounds = g_cVcDraws;
                                g_liveTel.totalRounds = g_cVcTotalRounds;
                            }
                        }
                    }
                }
            }
            g_trainingCpuActive[playerIndex] = false;
        }
    }
    g_origConsumeInput(inputSlot);
}

int __fastcall HookedGetTrainingCpuInput(void* thisPtr, void*, int playerIndex, uint16_t* outInput) {
    int res = g_origGetTrainingCpuInput(thisPtr, playerIndex, outInput);
    if (res != 0 && (playerIndex == 0 || playerIndex == 1)) {
        g_trainingCpuActive[playerIndex] = true;
    }
    return res;
}

bool InstallConsumeInputHook() {
    uintptr_t base = 0;
    DWORD imgSize = 0;
    if (!IsHostBbcfExe(base, imgSize)) return false;
    if (kConsumeInputRva + 16 > imgSize) return false;

    auto* target = reinterpret_cast<uint8_t*>(base + kConsumeInputRva);
    static constexpr uint8_t kExpected[kConsumeInputStolenBytes] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x3C};
    if (memcmp(target, kExpected, kConsumeInputStolenBytes) != 0) {
        return false;
    }

    g_trampolineMem = reinterpret_cast<uint8_t*>(
        VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!g_trampolineMem) return false;

    memcpy(g_trampolineMem, kExpected, kConsumeInputStolenBytes);
    g_trampolineMem[kConsumeInputStolenBytes] = 0xE9;
    intptr_t jmpBackRel = reinterpret_cast<intptr_t>(target + kConsumeInputStolenBytes) -
                          reinterpret_cast<intptr_t>(g_trampolineMem + kConsumeInputStolenBytes + 5);
    *reinterpret_cast<int32_t*>(g_trampolineMem + kConsumeInputStolenBytes + 1) = static_cast<int32_t>(jmpBackRel);
    g_origConsumeInput = reinterpret_cast<ConsumeInput_t>(g_trampolineMem);

    DWORD oldProt = 0;
    if (!VirtualProtect(target, kConsumeInputStolenBytes, PAGE_EXECUTE_READWRITE, &oldProt)) {
        return false;
    }
    target[0] = 0xE9;
    intptr_t hookRel = reinterpret_cast<intptr_t>(&HookedConsumeInput) -
                       reinterpret_cast<intptr_t>(target + 5);
    *reinterpret_cast<int32_t*>(target + 1) = static_cast<int32_t>(hookRel);
    target[5] = 0x90;
    VirtualProtect(target, kConsumeInputStolenBytes, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), target, kConsumeInputStolenBytes);
    FlushInstructionCache(GetCurrentProcess(), g_trampolineMem, 16);
    return true;
}

bool InstallTrainingCpuFlagHook() {
    uintptr_t base = 0;
    DWORD imgSize = 0;
    if (!IsHostBbcfExe(base, imgSize)) return false;
    if (kTrainingCpuCallSiteRva + 5 > imgSize) return false;

    auto* callSite = reinterpret_cast<uint8_t*>(base + kTrainingCpuCallSiteRva);
    if (callSite[0] != 0xE8) return false;
    int32_t origRel = *reinterpret_cast<const int32_t*>(callSite + 1);
    uintptr_t origTarget = (base + kTrainingCpuCallSiteRva + 5) + static_cast<intptr_t>(origRel);
    if (origTarget != base + kTrainingCpuTargetRva) return false;

    g_origGetTrainingCpuInput = reinterpret_cast<GetTrainingCpuInput_t>(origTarget);

    DWORD oldProt = 0;
    if (!VirtualProtect(callSite, 5, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
    intptr_t newRel = reinterpret_cast<intptr_t>(&HookedGetTrainingCpuInput) -
                      static_cast<intptr_t>(base + kTrainingCpuCallSiteRva + 5);
    *reinterpret_cast<int32_t*>(callSite + 1) = static_cast<int32_t>(newRel);
    VirtualProtect(callSite, 5, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), callSite, 5);
    return true;
}

bool TryResolveRedirectW(const std::wstring& requestedPath, std::wstring& outRedirectPath) {
    if (requestedPath.empty()) return false;

    std::wstring norm = requestedPath;
    for (wchar_t& c : norm) {
        if (c == L'/') c = L'\\';
    }
    std::wstring lower = ToLowerW(norm);

    size_t slash = lower.find_last_of(L'\\');
    std::wstring baseName = (slash == std::wstring::npos) ? lower : lower.substr(slash + 1);
    if (!StartsWithW(baseName, L"char_") || !EndsWithW(baseName, L"_scr.pac")) {
        return false;
    }
    if (lower.find(L"bbcf_cpu_ai\\") != std::wstring::npos) {
        return false;
    }

    const LoaderConfig cfg = ReloadConfigFromIni();
    if (!cfg.enabled) return false;

    int gameMode = -1, gameState = -1;
    const uint8_t* p1 = nullptr;
    const uint8_t* p2 = nullptr;
    int32_t ctrl0 = 0, ctrl1 = 0, humanSide = 0, pType0 = 1, pType1 = 1;
    if (TryReadGameState(gameMode, gameState, p1, p2, ctrl0, ctrl1, humanSide, pType0, pType1)) {
        if (cfg.disableInOnline && gameMode == kGameModeOnline) {
            if (cfg.logEnabled) WriteLog(L"[Bypass] Online mode (15): vanilla %s", baseName.c_str());
            return false;
        }
        if (cfg.disableInReplay && gameMode == kGameModeReplayTheater) {
            if (cfg.logEnabled) WriteLog(L"[Bypass] Replay mode (11): vanilla %s", baseName.c_str());
            return false;
        }
    }

    std::wstring modRoot = IsAbsolutePathW(cfg.modDir) ? cfg.modDir : (g_exeDir + L"\\" + cfg.modDir);
    std::wstring candidate = modRoot + L"\\" + cfg.profile + L"\\data\\Char\\" + baseName;
    DWORD attrs = GetFileAttributesW(candidate.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return false;
    }

    outRedirectPath = candidate;
    if (cfg.logEnabled) {
        WriteLog(L"[Redirect] profile=%s gameMode=%d pType=(%d,%d) universalHook=%d uiHook=%d %s -> %s",
                 cfg.profile.c_str(), gameMode, pType0, pType1,
                 g_consumeHookOk ? 1 : 0, g_overlayHookOk ? 1 : 0,
                 baseName.c_str(), candidate.c_str());
    }
    return true;
}

std::wstring AnsiToWide(LPCSTR s) {
    if (!s || !*s) return L"";
    int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_ACP, 0, s, -1, &out[0], n);
    return out;
}

std::string WideToAnsi(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_ACP, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "";
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_ACP, 0, s.c_str(), -1, &out[0], n, nullptr, nullptr);
    return out;
}

void LogInitOnce() {
    std::call_once(g_initLogOnce, []() {
        const LoaderConfig cfg = GetConfigCopy();
        if (cfg.logEnabled) {
            WriteLog(L"[Init] bbcf_cpu_ai_loader v%S | IAT A=%d W=%d | UniversalConsumeHook=%d TrainingHook=%d OverlayUI=%d | tacticsChars=%d execRules=%d fighterPlans=%zu | enabled=%d profile=%s cpuVsCpu=%d p1Role=%d p2Role=%d authority=%d saveMeter=%d adaptive=%d",
                     BBCF_CPU_AI_VERSION, g_iatOkA ? 1 : 0, g_iatOkW ? 1 : 0,
                     g_consumeHookOk ? 1 : 0, g_trainingHookOk ? 1 : 0, g_overlayHookOk ? 1 : 0,
                     g_charTacticsCount, g_execRulesCount, g_fighterPlans.size(),
                     cfg.enabled ? 1 : 0, cfg.profile.c_str(),
                     cfg.enableCpuVsCpu ? 1 : 0, cfg.cpuVsCpuP1Role, cfg.cpuVsCpuP2Role,
                     cfg.enforceBossAuthority ? 1 : 0,
                     cfg.enableSaveMeterForKill ? 1 : 0, cfg.enableAdaptiveLearning ? 1 : 0);
        }
    });
}

HANDLE WINAPI HookedCreateFileA(
    LPCSTR lpFileName,
    DWORD dwDesiredAccess,
    DWORD dwShareMode,
    LPSECURITY_ATTRIBUTES lpSecurityAttributes,
    DWORD dwCreationDisposition,
    DWORD dwFlagsAndAttributes,
    HANDLE hTemplateFile) {
    LogInitOnce();
    if (lpFileName != nullptr && dwCreationDisposition == OPEN_EXISTING && (dwDesiredAccess & GENERIC_WRITE) == 0) {
        std::wstring redirected;
        if (TryResolveRedirectW(AnsiToWide(lpFileName), redirected)) {
            std::string ansiRedir = WideToAnsi(redirected);
            return g_origCreateFileA(
                ansiRedir.c_str(), dwDesiredAccess, dwShareMode, lpSecurityAttributes,
                dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
        }
    }
    return g_origCreateFileA(
        lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes,
        dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

HANDLE WINAPI HookedCreateFileW(
    LPCWSTR lpFileName,
    DWORD dwDesiredAccess,
    DWORD dwShareMode,
    LPSECURITY_ATTRIBUTES lpSecurityAttributes,
    DWORD dwCreationDisposition,
    DWORD dwFlagsAndAttributes,
    HANDLE hTemplateFile) {
    LogInitOnce();
    if (lpFileName != nullptr && dwCreationDisposition == OPEN_EXISTING && (dwDesiredAccess & GENERIC_WRITE) == 0) {
        std::wstring redirected;
        if (TryResolveRedirectW(lpFileName, redirected)) {
            return g_origCreateFileW(
                redirected.c_str(), dwDesiredAccess, dwShareMode, lpSecurityAttributes,
                dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
        }
    }
    return g_origCreateFileW(
        lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes,
        dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

bool PatchModuleIAT(HMODULE mod, const char* dllName, const char* funcName, void* replacement, void** outOrig) {
    if (!mod) return false;
    auto* base = reinterpret_cast<uint8_t*>(mod);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    const IMAGE_DATA_DIRECTORY& impDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (impDir.VirtualAddress == 0 || impDir.Size == 0) return false;

    auto* desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + impDir.VirtualAddress);
    for (; desc->Name != 0; ++desc) {
        const char* curDll = reinterpret_cast<const char*>(base + desc->Name);
        if (_stricmp(curDll, dllName) != 0) continue;

        auto* origThunk = reinterpret_cast<IMAGE_THUNK_DATA*>(
            base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
        auto* iatThunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->FirstThunk);

        for (; origThunk->u1.AddressOfData != 0; ++origThunk, ++iatThunk) {
            if (IMAGE_SNAP_BY_ORDINAL(origThunk->u1.Ordinal)) continue;
            auto* byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + origThunk->u1.AddressOfData);
            if (strcmp(reinterpret_cast<const char*>(byName->Name), funcName) != 0) continue;

            DWORD oldProt = 0;
            if (!VirtualProtect(&iatThunk->u1.Function, sizeof(void*), PAGE_READWRITE, &oldProt)) {
                return false;
            }
            if (outOrig && !*outOrig) {
                *outOrig = reinterpret_cast<void*>(iatThunk->u1.Function);
            }
            iatThunk->u1.Function = reinterpret_cast<ULONG_PTR>(replacement);
            VirtualProtect(&iatThunk->u1.Function, sizeof(void*), oldProt, &oldProt);
            return true;
        }
    }
    return false;
}

bool EnsureRealDinputLoaded() {
    if (g_origDirectInput8Create != nullptr) return true;
    wchar_t sysDir[MAX_PATH] = {};
    UINT len = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;

    std::wstring dllPath = std::wstring(sysDir, len) + L"\\dinput8.dll";
    g_realDinput = LoadLibraryW(dllPath.c_str());
    if (!g_realDinput) return false;

    g_origDirectInput8Create = reinterpret_cast<DirectInput8Create_t>(
        GetProcAddress(g_realDinput, "DirectInput8Create"));
    return g_origDirectInput8Create != nullptr;
}

void InitLoader() {
    g_exeDir = GetModuleDirW(GetModuleHandleW(nullptr));
    g_iniPath = g_exeDir + L"\\bbcf_cpu_ai.ini";
    g_logPath = g_exeDir + L"\\BBCF_CPU_AI\\loader.log";

    ReloadConfigFromIni();
    LoadCharTacticsTable();
    LoadExecRulesTable();
    LoadFighterPlans();

    HMODULE exeMod = GetModuleHandleW(nullptr);
    g_iatOkA = PatchModuleIAT(exeMod, "KERNEL32.dll", "CreateFileA",
                              reinterpret_cast<void*>(&HookedCreateFileA),
                              reinterpret_cast<void**>(&g_origCreateFileA));
    g_iatOkW = PatchModuleIAT(exeMod, "KERNEL32.dll", "CreateFileW",
                              reinterpret_cast<void*>(&HookedCreateFileW),
                              reinterpret_cast<void**>(&g_origCreateFileW));

    g_consumeHookOk = InstallConsumeInputHook();
    g_trainingHookOk = InstallTrainingCpuFlagHook();
    g_overlayHookOk = InstallOverlayUIHook();
}

} // namespace

// Shared interface implementations for ai_config.h / overlay_ui.cpp
void WriteLog(const wchar_t* fmt, ...) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logPath.empty()) return;

    size_t slash = g_logPath.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        CreateDirectoryW(g_logPath.substr(0, slash).c_str(), nullptr);
    }

    FILE* f = nullptr;
    if (_wfopen_s(&f, g_logPath.c_str(), L"a, ccs=UTF-8") != 0 || !f) return;

    SYSTEMTIME st{};
    GetLocalTime(&st);
    fwprintf(f, L"[%02u:%02u:%02u.%03u] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    va_list args;
    va_start(args, fmt);
    vfwprintf(f, fmt, args);
    va_end(args);
    fwprintf(f, L"\n");
    fclose(f);
}

bool IsHostBbcfExe(uintptr_t& outBase, DWORD& outImageSize) {
    HMODULE exe = GetModuleHandleW(nullptr);
    if (!exe) return false;
    outBase = reinterpret_cast<uintptr_t>(exe);

    wchar_t exePath[MAX_PATH] = {};
    if (GetModuleFileNameW(exe, exePath, MAX_PATH) == 0) return false;
    std::wstring pathStr(exePath);
    size_t slash = pathStr.find_last_of(L"\\/");
    std::wstring exeFile = ToLowerW((slash == std::wstring::npos) ? pathStr : pathStr.substr(slash + 1));
    if (exeFile.find(L"bbcf") == std::wstring::npos) return false;

    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(outBase);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(outBase + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    outImageSize = nt->OptionalHeader.SizeOfImage;
    return true;
}

LoaderConfig GetConfigCopy() {
    std::lock_guard<std::mutex> lock(g_cfgMutex);
    if (!g_hasCachedCfg) return LoadConfigLocked();
    return g_cachedCfg;
}

LoaderConfig ReloadConfigFromIni() {
    std::lock_guard<std::mutex> lock(g_cfgMutex);
    return LoadConfigLocked();
}

void SetConfigAndApply(const LoaderConfig& cfg, bool saveToIni) {
    std::lock_guard<std::mutex> lock(g_cfgMutex);
    g_cachedCfg = cfg;
    g_hasCachedCfg = true;
    if (saveToIni) {
        SaveConfigLocked(cfg);
    }
}

LiveMatchTelemetry GetLiveTelemetry() {
    std::lock_guard<std::mutex> lock(g_telMutex);
    return g_liveTel;
}

void ResetCpuVsCpuScoreboard() {
    g_cVcP1Wins = 0;
    g_cVcP2Wins = 0;
    g_cVcDraws = 0;
    g_cVcTotalRounds = 0;
    g_roundAlreadyScored = false;
    std::lock_guard<std::mutex> lock(g_telMutex);
    g_liveTel.p1RoundWins = 0;
    g_liveTel.p2RoundWins = 0;
    g_liveTel.drawRounds = 0;
    g_liveTel.totalRounds = 0;
}

void ResetAdaptiveHabits() {
    {
        std::lock_guard<std::mutex> hlock(g_habitMutex);
        ResetHabitModel(g_habitModel[0], nullptr);
        ResetHabitModel(g_habitModel[1], nullptr);
    }
    std::lock_guard<std::mutex> lock(g_telMutex);
    g_liveTel.adaptSamples = 0;
    g_liveTel.adaptTurtlePct = 0;
    g_liveTel.adaptMashPct = 0;
    g_liveTel.adaptDpPct = 0;
    g_liveTel.adaptJumpPct = 0;
    g_liveTel.adaptZonePct = 0;
    g_liveTel.adaptRushPct = 0;
    g_liveTel.adaptThrowPct = 0;
    strncpy_s(g_liveTel.adaptTopMove, "-", _TRUNCATE);
    g_liveTel.adaptTopMoveCount = 0;
    strncpy_s(g_liveTel.adaptCounterPlan, "Habits reset — learning...", _TRUNCATE);
}

extern "C" HRESULT WINAPI DirectInput8Create(
    HINSTANCE hinst,
    DWORD dwVersion,
    REFIID riidltf,
    LPVOID* ppvOut,
    LPUNKNOWN punkOuter) {
    LogInitOnce();
    if (!EnsureRealDinputLoaded()) {
        return E_FAIL;
    }
    return g_origDirectInput8Create(hinst, dwVersion, riidltf, ppvOut, punkOuter);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        g_selfModule = hModule;
        DisableThreadLibraryCalls(hModule);
        InitLoader();
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        ShutdownOverlayUI();
    }
    return TRUE;
}
