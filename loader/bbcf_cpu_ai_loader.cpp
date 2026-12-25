// bbcf_cpu_ai_loader.cpp
// Win32 (x86) DinputDllWrapper for BlazBlue: Centralfiction (Steam x86).
//
// Driven strictly by verified BBCF game data:
// - Per-character .jonbin hitboxes, Dustloop/BBScript frame & cancel tables,
//   and verified generated combos (fighters/<abbr>.tsv)
// - Per-character verified system-move ranges & overhead/anti-air tags (char_tactics.tsv)
// - Live CharData memory fields (hitboxes, guard levels, invuln, blockstun/hitstun,
//   Heat, Overdrive, Barrier, Active Flow points/timer/locked)
//
// Priorities (win-first fighting game architecture):
// 1. Ironclad defense & survival: throw tech, chip-kill Barrier (down to 1 gauge),
//    Counter Assault guard-cancel, survival Blue Burst, zero-Barrier emergency OD/DP,
//    corner Barrier pushback, and safe tactical Instant Block on punishable moves.
// 2. Guaranteed punishes & lethal/HKD conversions: full-kit whiff/block punishes,
//    smart Heat/Overdrive conservation, unburstable lethal Exceed Accel cashouts.
// 3. Space control & counter-hit interrupts: fast interrupts, projected anti-airs,
//    turn retakes, and command-throw jump evades.
// 4. Always-on adaptive offense & okizeme: safe special blockstrings, frame traps,
//    high/low/throw/command-throw/shimmy/Crush-Trigger/RC mixups regardless of Flow.

#include "ai_config.h"
#include "version.h"
#include "fighter_plan.h"
#include "overlay_ui.h"

#include <unknwn.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <mutex>

// Training combo-replay control/status (declared in ai_config.h; the
// overlay UI toggles it from another translation unit).
ComboReplayControl g_replayControl;

namespace {

// Verified BBCF.exe (Steam x86) static singleton RVAs:
constexpr uintptr_t kGameStateSingletonRva = 0x8903B0;
constexpr uintptr_t kGameStateGuardRva = 0x8929C0;
constexpr uintptr_t kGameModeOffset = 0x108;
constexpr uintptr_t kGameStateOffset = 0x10C;
constexpr uintptr_t kPlayerTypeBaseOffset = 0x118;
constexpr uintptr_t kPlayerTypeStride = 0x710;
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

// InputSlot::ConsumePackedInput (0x1538F0: 55 8B EC 83 EC 3C)
constexpr uintptr_t kConsumeInputRva = 0x1538F0;
constexpr size_t kConsumeInputStolenBytes = 6;
constexpr uintptr_t kInputSlotStride = 0x1C;

// Training Dummy CPU call site (0x15A323 -> 0x2DAA00)
constexpr uintptr_t kTrainingCpuCallSiteRva = 0x15A323;
constexpr uintptr_t kTrainingCpuTargetRva = 0x2DAA00;

// Verified CharData field offsets (BBCF.exe Steam x86):
constexpr uintptr_t kOffHitstop = 0x0008;
constexpr uintptr_t kOffStateChangedCount = 0x0018;
constexpr uintptr_t kOffHitboxCount = 0x0098;
constexpr uintptr_t kOffActionTime = 0x0160;
constexpr uintptr_t kOffOverdriveTimeleft = 0x01C0;
constexpr uintptr_t kOffMoveSuperflashTime = 0x01D4;
constexpr uintptr_t kOffSuperflashTime = 0x01DC;
constexpr uintptr_t kOffLastChildEntity = 0x022C;
constexpr uintptr_t kOffExtraChildEntities = 0x0230;
constexpr uintptr_t kOffMainChildEntity = 0x024C;
constexpr uintptr_t kOffStateBitflags = 0x025C;  // (flags & 0x600) == 0 -> hitbox active
constexpr uintptr_t kOffFacingLeft = 0x0264;
constexpr uintptr_t kOffPosX = 0x0268;
constexpr uintptr_t kOffPosY = 0x026C;
constexpr uintptr_t kOffTypeOfAttack = 0x0488;        // 1=normal, 2=special, 3=DD/EA, 5=AH
constexpr uintptr_t kOffChipPct = 0x04CC;             // Op11031 ChipPercentage (0x58e8c0; 0x7fffffff=default)
constexpr uintptr_t kOffAtkLowLevel = 0x04EA;         // > 0 => Low (crouch guard)
constexpr uintptr_t kOffAtkMidLevel = 0x04EB;         // > 0 => Overhead (stand guard)
constexpr uintptr_t kOffAtkAirLevel = 0x04EC;         // > 0 => Air-unblockable (air barrier)
constexpr uintptr_t kOffAttackIgnoresBurst = 0x04F8;  // Op11044 AttackIgnoresBurst (0x58e820)
constexpr uintptr_t kOffCanChipDamage = 0x0661;       // uint8_t AttackDefaults_Special/Super (0x5d3a20/0x5d3b10)
constexpr uintptr_t kOffInvulnBitfield = 0x0998;      // 0x02=master, 0x08/10/20/40/80000=attr, 0x80=SP, 0x100=proj, 0x200=burst, 0x8000=throw, 0x10000=air
constexpr uintptr_t kOffGuardPoint = 0x099C;          // Op22020 GuardPoint (0x5973c0; >0 active at 0x573eca)
constexpr uintptr_t kOffCurrentHP = 0x09D4;
constexpr uintptr_t kOffMaxHP = 0x09D8;
constexpr uintptr_t kOffCurrentAction = 0x2070;
constexpr uintptr_t kOffCharAbbr = 0x2248;
constexpr uintptr_t kOffBlockstun = 0x2274;
constexpr uintptr_t kOffHitstun = 0x5170;
constexpr uintptr_t kOffHitCount = 0x5770;
constexpr uintptr_t kOffComboDamage = 0x5780;
constexpr uintptr_t kOffHitByAction = 0x57E0;
constexpr uintptr_t kOffHeatMeter = 0x5AD4;      // 0..10000
constexpr uintptr_t kOffOverdriveMeter = 0x5AE4; // 0..100000
constexpr int kFullBurstGauge = 100000;
constexpr uintptr_t kOffBarrier = 0x5B04;        // 0..10000

// Verified Steam x86 Active Flow & Script/Gauge Slot offsets (BBCF.exe via zword):
constexpr uintptr_t kOffScriptSlotsBase = 0x1E9C0;    // SLOT_4..SLOT_11 (stride 4, 0x580c95)
constexpr uintptr_t kOffActiveFlowPoints = 0x2005C;
constexpr uintptr_t kOffActiveFlowTimer = 0x200D8;
constexpr uintptr_t kOffActiveFlowLocked = 0x200EC;
constexpr uintptr_t kOffGaugeSlotBase = 0x2010C;      // SLOT_31..SLOT_35 (stride 0x24, 0x5c3eb0; Es Type:Enhancer = 0x2010C)
constexpr uintptr_t kGaugeSlotStride = 0x24;
constexpr int kFlowThreshold = 10000;

// Native CPU state offsets (verified on sub_5c5aa0 / sub_5ca700):
constexpr uintptr_t kOffSkillTableBase = 0x5B28;
constexpr uintptr_t kSkillStride = 0x2B4;
constexpr uintptr_t kSkillMacroLenOff = 0x9C;
constexpr uintptr_t kOffCpuActiveSkillIdx = 0x1E690;
constexpr uintptr_t kOffCpuThinkCooldown = 0x1E6A0;
constexpr uintptr_t kOffCpuHesitation = 0x1E6A4;
constexpr uintptr_t kOffCpuMacroActive = 0x1E6A8;
constexpr uintptr_t kOffCpuFrameCounter = 0x1E6FC;
constexpr uintptr_t kOffCpuHeldButtons = 0x1E704;
constexpr uintptr_t kOffCpuMashButtons = 0x1E71C;

// Packed battle input bit flags:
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
thread_local int g_telCurPlayer = 0;

constexpr int kComboActionLimit = 16;

struct CpuTacticalState {
    int32_t lastEnemyStateChange = -1;
    int32_t lastSelfStateChange = -1;
    int32_t prevEnemyX = 0;
    int32_t prevEnemyY = 0;
    int32_t previousDistance = 0;
    bool enemyWasOnRight = false;
    bool hasPrevEnemyX = false;
    bool enemyHitboxSeen = false;
    bool blockedCurrentEnemyState = false;
    bool hitByCurrentEnemyState = false;
    int enemyZeroHitboxStreak = 0;

    int brakeHoldFrames = 0;
    int ibCooldownFrames = 0;
    int prevFlowPoints = -1;
    bool ibPrimedForEnemyState = false;
    bool ibBlockedCurrentEnemyState = false;
    int throwTechPulse = 0;
    uint16_t lastInput = 5;

    int neutralDashCooldown = 0;
    int neutralPokeCooldown = 0;
    int odCancelCooldown = 0;
    int flowODBuffer = 0;
    int flowMixupCooldown = 0;
    int throwCooldown = 0;
    int rcCooldown = 0;
    int caCooldown = 0;
    int iadFrames = 0;
    int iadProjectileState = -1; // opposing action this jump was chosen to clear
    int iadCooldown = 0;
    int projCooldown = 0;
    int shimmyFrames = 0;

    int previousEnemyBarrier = -1;
    bool barrierOnLastBlock = false;
    int enemyPostBlockFrames = 30;
    int enemyPostWakeupFrames = 30;
    int32_t prevEnemyBlockstun = 0;
    int32_t prevSelfBlockstun = 0;
    int defendedHits = 0;
    int previousEnemyHeat = -1;
    bool enemySuperThisAction = false;
    int cancelledEnemyState = -1;
    int cancelWatchFrames = 0;
    int enemyGuardMeter = 0;
    int enemyGuardDecayTimer = 0;
    bool waitingForTickThrow = false;
    bool pressureHitBlocked = false;
    int blockStringHits = 0;

    // Live cross-round opponent habit profile (resets only on match exit or character change).
    char trackedEnemyAbbr[4] = {};
    int oppCrouchSamples = 0;
    int oppStandSamples = 0;
    int oppWakeupReversals = 0;
    int cheapestWakeupReversal = 10001; // CharData Heat units; 0 for a meterless reversal
    int oppWakeupMashes = 0;
    int oppWakeupJumps = 0;
    int oppWakeupCalm = 0;
    int oppPostBlockMashes = 0; // recent mash evidence, 0..4; quiet exits subtract one
    int oppThrowTechs = 0;
    int oppBarrierUses = 0;
    int recentThrowAttemptFrames = 0;
    bool wakeupSampled = false;
    bool blockExitSampled = true; // armed by an observed blocked hit

    char comboActions[kComboActionLimit][32] = {};
    int comboActionCount = 0;
    int32_t previousEnemyHitCount = 0;
    int32_t hitCountBeforeAction = 0;
    bool confirmedThisAction = false;
    int lastConfirmedFrame = -1;
    int confirmDistance = 0;
    bool usedSwordFollowup = false;
    uint32_t actionStartTick = 0;
    bool startedFacingRight = true;
    bool startedGrounded = false;
    bool startedVsAir = false;
    bool startedVsCrouch = false;
    bool enemyWasCrouching = false;
    int lastEnemyActionTime = 0;
    int enemyMoveFrame = 0;
    // Opponent action as of the previous frame. If the starter's hit
    // registers this frame, the previous frame is the pre-hit state that
    // decides whether the hit was a counter hit.
    char prevFrameEnemyAct[32] = {};
    int prevFrameEnemyActTime = 0;
    // Self wakeup tracking: grounded-actionable frames since the last
    // knocked-down/waking state (120 = not freshly woken).
    int selfWakeupFrames = 120;
    int framesOutOfBlock = 0;

    const FighterPlan* fighterPlan = nullptr;
    const GeneratedCombo* activeCombo = nullptr;
    GeneratedCombo confirmEnder; // slot-owned single hit chosen for live spacing
    size_t comboStepIdx = 0;
    int comboLastHitCount = 0;
    int comboLastHitAction = -1;
    int comboLastPuppetAction = -1;
    int comboDealtDamage = 0;
    char lastStepFiredAct[32] = {};
    uint32_t lastStepFiredTick = 0;
    int stepPressDx[32] = {}; // dx when each combo step was first pressed (-1 = never)
    int replayMissedStepDx = -1; // press dx of the step a replay route died on

    // Training combo-replay driver state (see g_replayControl).
    const GeneratedCombo* replayDesired = nullptr;
    const GeneratedCombo* replayPlaying = nullptr;
    int replayDesiredIdx = -1;
    int replayNextIdx = 0;
    bool replaySentStarter = false;
    int replayWaitFrames = 0;
    int replayCooldown = 0;
    int replayStartDistance = 0;
    int replayContactDistance = 0;
    bool replaySawStarter = false;
    int64_t replayBestGap = -1;
    int replayStalledFrames = 0;
    size_t replayLastStepIdx = 0;
    int replayCompleted = 0;
    int replayDropped = 0;
    int replayWhiffed = 0;
    int replaySkipped = 0;
    bool replayPlayingSkipped = false;
    char replayRouteDesc[96] = {};
    char replayOutcome[64] = {};

    bool wasDllOverride = false;
    bool prevSentBack = false;

    uint16_t macroSteps[24] = {};
    int macroLen = 0;
    int macroIdx = 0;
    bool macroIsCombo = false;
    bool macroIsAttack = false;
    bool macroStartedInAir = false;

    uint32_t frameTick = 0;
};

CpuTacticalState g_cpuState[2];

// Per-character verified game-data fields not stored in fighters/<abbr>.tsv:
// overheadAct (Dustloop IsOverhead -> BBScript), aaDir/aaBtn (Dustloop AntiAir),
// accelMinX/accelMaxX (BurstDD_Cancel/BurstDD_Easy), crushReach (NmlAtkGuardCrush),
// airDash (BBScript AirDashCount).
struct RuntimeCharTactics {
    char abbr[4] = {};
    char overheadAct[32] = {};
    int aaDir = 0;
    int aaBtn = 0;
    int accelMinX = 0;
    int accelMaxX = 0;
    int crushReach = 0;
    int airDash = 1;
};

RuntimeCharTactics g_charTactics[48];
int g_charTacticsCount = 0;
std::map<std::string, FighterPlan> g_fighterPlans;

inline void ClearMacro(CpuTacticalState& st) {
    st.macroLen = 0;
    st.macroIdx = 0;
    st.macroIsCombo = false;
    st.macroIsAttack = false;
}

inline void ClearActiveCombo(CpuTacticalState& st) {
    // Preserve the pending step's press distance for the replay drop log
    // before the per-step records are wiped.
    if (st.replayPlaying && st.activeCombo == st.replayPlaying &&
        st.comboStepIdx < st.activeCombo->steps.size() && st.comboStepIdx < 32) {
        st.replayMissedStepDx = st.stepPressDx[st.comboStepIdx];
    }
    st.activeCombo = nullptr;
    st.comboStepIdx = 0;
    st.comboLastHitCount = 0;
    st.comboLastHitAction = -1;
    st.comboLastPuppetAction = -1;
    st.comboDealtDamage = 0;
    st.lastStepFiredAct[0] = '\0';
    st.lastStepFiredTick = 0;
    for (auto& v : st.stepPressDx) v = -1;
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

void QueueDash(CpuTacticalState& st, bool facingRight, bool isCombo = false) {
    ClearMacro(st);
    const uint16_t fwd = RelDir(6, facingRight);
    st.macroSteps[0] = fwd;
    st.macroSteps[1] = 5;
    st.macroSteps[2] = fwd;
    st.macroSteps[3] = fwd;
    st.macroLen = 4;
    st.macroIdx = 0;
    st.macroIsCombo = isCombo;
}

void QueueVolante(CpuTacticalState& st, bool facingRight) {
    // Nirvana activates while D is held. Volante is 421 + release D.
    ClearMacro(st);
    std::fill_n(st.macroSteps, 16, 5 | kBtnD);
    st.macroSteps[16] = RelDir(4, facingRight) | kBtnD;
    st.macroSteps[17] = 2 | kBtnD;
    st.macroSteps[18] = RelDir(1, facingRight) | kBtnD;
    st.macroSteps[19] = RelDir(1, facingRight);
    st.macroLen = 20;
    st.macroIsAttack = true;
    st.macroStartedInAir = false;
}

bool QueueComboMotion(CpuTacticalState& st, bool facingRight, const ComboStep& step) {
    ClearMacro(st);
    const std::string& m = step.motion;
    if (m == "J") {
        const uint16_t upFwd = RelDir(static_cast<uint16_t>(step.dir), facingRight);
        st.macroSteps[0] = 5;
        st.macroSteps[1] = upFwd;
        st.macroSteps[2] = upFwd;
        st.macroLen = 3;
        st.macroIsCombo = true;
        return true;
    }
    if (m == "HJ") {
        const uint16_t upFwd = RelDir(static_cast<uint16_t>(step.dir), facingRight);
        st.macroSteps[0] = 2;
        st.macroSteps[1] = upFwd;
        st.macroSteps[2] = upFwd;
        st.macroLen = 3;
        st.macroIsCombo = true;
        return true;
    }
    int len = 0;
    if (m == "22" && (st.lastInput & kDirMask) == 2) {
        st.macroSteps[len++] = 5;
    }
    for (char ch : m) {
        if (ch < '1' || ch > '9') return false;
        const uint16_t d = RelDir(static_cast<uint16_t>(ch - '0'), facingRight);
        // Repeated directions stay consecutive: strict motions (e.g. 22C
        // Sekkajin, INPUT_STRICT_22) reject a neutral frame between them.
        // Only the 66 double-tap dash needs the release between taps.
        if (m == "66" && len > 0 && st.macroSteps[len - 1] == d) {
            if (len >= 11) return false;
            st.macroSteps[len++] = 5;
        }
        if (len >= 12) return false;
        st.macroSteps[len++] = d;
    }
    if (len == 0) return false;
    st.macroSteps[len - 1] |= static_cast<uint16_t>(step.button);
    st.macroLen = len;
    st.macroIsCombo = true;
    return true;
}

// Down-charge routes (2[8]X): while every step from the current one up to
// the next "28" step is a down-direction normal, sync/wait frames must keep
// holding down instead of returning to neutral (which resets the charge).
// The verifier only credits charge from the starter confirm onward.
bool ComboChargePending(const CpuTacticalState& st) {
    if (!st.activeCombo) return false;
    const auto& steps = st.activeCombo->steps;
    for (size_t i = st.comboStepIdx; i < steps.size(); ++i) {
        const ComboStep& s = steps[i];
        if (s.motion == "28") return true;
        if (s.motion != "N" || s.dir < 1 || s.dir > 3) return false;
    }
    return false;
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
    return (p.size() >= 2 && p[1] == L':') || (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\');
}

std::wstring ToLowerW(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

bool EndsWithW(const std::wstring& s, const std::wstring& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool StartsWithW(const std::wstring& s, const std::wstring& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool StartsWithA(const char* s, const char* prefix) {
    return s && prefix && strncmp(s, prefix, strlen(prefix)) == 0;
}

bool EqualsA(const char* s, const char* target) {
    return s && target && strcmp(s, target) == 0;
}

// The same Mai Assault input can execute the plain or the _EX state.
bool ComboStateMatches(const char* action, const std::string& state) {
    if (EqualsA(action, state.c_str())) return true;
    const size_t n = state.size();
    if (n > 3 && state.compare(n - 3, 3, "_EX") == 0) {
        return strlen(action) == n - 3 && strncmp(action, state.c_str(), n - 3) == 0;
    }
    return strncmp(action, state.c_str(), n) == 0 && EqualsA(action + n, "_EX");
}

inline int32_t ReadI32(const uint8_t* p, uintptr_t off) {
    return *reinterpret_cast<const int32_t*>(p + off);
}

inline uint32_t ReadU32(const uint8_t* p, uintptr_t off) {
    return *reinterpret_cast<const uint32_t*>(p + off);
}

inline int8_t ReadI8(const uint8_t* p, uintptr_t off) {
    return *reinterpret_cast<const int8_t*>(p + off);
}

inline uint8_t ReadU8(const uint8_t* p, uintptr_t off) {
    return *(p + off);
}

// Reads a BBCF script/gauge slot directly from CharData (proven via BBCF.exe 0x580c40 & 0x5c3eb0):
// SLOT_4..11 at 0x1E9C0 + (slot-4)*4; SLOT_31..35 at 0x2010C + (slot-31)*0x24.
inline int32_t ReadScriptSlot(const uint8_t* p, int slot) {
    if (slot >= 4 && slot <= 11) {
        return ReadI32(p, kOffScriptSlotsBase + static_cast<uintptr_t>(slot - 4) * 4);
    }
    if (slot >= 31 && slot <= 35) {
        return ReadI32(p, kOffGaugeSlotBase + static_cast<uintptr_t>(slot - 31) * kGaugeSlotStride);
    }
    return 0;
}

inline const char* ReadActionName(const uint8_t* p) {
    return reinterpret_cast<const char*>(p + kOffCurrentAction);
}

inline const char* ReadCharAbbr(const uint8_t* p) {
    return reinterpret_cast<const char*>(p + kOffCharAbbr);
}

inline uint32_t ReadActiveHitboxes(const uint8_t* p) {
    const uint32_t cnt = ReadU32(p, kOffHitboxCount);
    if (cnt == 0) return 0;
    return ((ReadU32(p, kOffStateBitflags) & 0x600u) == 0u) ? cnt : 0u;
}

inline uint16_t PulseButton(const CpuTacticalState& st, uint16_t dir, uint16_t btn) {
    return (st.lastInput & btn) ? dir : static_cast<uint16_t>(dir | btn);
}

LoaderConfig LoadConfigLocked() {
    LoaderConfig cfg;
    if (g_iniPath.empty()) return cfg;
    const wchar_t* p = g_iniPath.c_str();
    cfg.enabled = GetPrivateProfileIntW(L"CPU_AI", L"Enabled", 1, p) != 0;
    cfg.disableInOnline = GetPrivateProfileIntW(L"CPU_AI", L"DisableInOnline", 1, p) != 0;
    cfg.disableInReplay = GetPrivateProfileIntW(L"CPU_AI", L"DisableInReplay", 1, p) != 0;
    cfg.logEnabled = GetPrivateProfileIntW(L"CPU_AI", L"Log", 1, p) != 0;
    cfg.enableOverlayUI = GetPrivateProfileIntW(L"CPU_AI", L"EnableOverlayUI", 1, p) != 0;
    cfg.showHudToast = GetPrivateProfileIntW(L"CPU_AI", L"ShowHudToast", 1, p) != 0;
    cfg.menuHotkey = GetPrivateProfileIntW(L"CPU_AI", L"MenuHotkey", VK_F9, p);
    cfg.enableGhostStyle = GetPrivateProfileIntW(L"CPU_AI", L"EnableGhostStyle", 1, p) != 0;
    cfg.ghostStyleWeight = GetPrivateProfileIntW(L"CPU_AI", L"GhostStyleWeight", 35, p);
    cfg.ghostStyleWeight = (std::max)(0, (std::min)(100, cfg.ghostStyleWeight));
    if (cfg.menuHotkey != VK_F8 && cfg.menuHotkey != VK_F9 && cfg.menuHotkey != VK_F10 &&
        cfg.menuHotkey != VK_INSERT && cfg.menuHotkey != VK_HOME) {
        cfg.menuHotkey = VK_F9;
    }
    cfg.enableCpuVsCpu = GetPrivateProfileIntW(L"CPU_AI", L"EnableCpuVsCpu", 0, p) != 0;
    cfg.cpuVsCpuP1Role = GetPrivateProfileIntW(L"CPU_AI", L"CpuVsCpuP1Role", kRoleModded, p) == kRoleVanilla ? kRoleVanilla : kRoleModded;
    cfg.cpuVsCpuP2Role = GetPrivateProfileIntW(L"CPU_AI", L"CpuVsCpuP2Role", kRoleModded, p) == kRoleVanilla ? kRoleVanilla : kRoleModded;

    wchar_t buf[MAX_PATH] = {};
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
    WritePrivateProfileStringW(L"CPU_AI", L"ModDir", cfg.modDir.c_str(), g_iniPath.c_str());
    WriteIntIni(L"DisableInOnline", cfg.disableInOnline ? 1 : 0);
    WriteIntIni(L"DisableInReplay", cfg.disableInReplay ? 1 : 0);
    WriteIntIni(L"EnableOverlayUI", cfg.enableOverlayUI ? 1 : 0);
    WriteIntIni(L"ShowHudToast", cfg.showHudToast ? 1 : 0);
    WriteIntIni(L"MenuHotkey", cfg.menuHotkey);
    WriteIntIni(L"EnableGhostStyle", cfg.enableGhostStyle ? 1 : 0);
    WriteIntIni(L"GhostStyleWeight", (std::max)(0, (std::min)(100, cfg.ghostStyleWeight)));
    WriteIntIni(L"EnableCpuVsCpu", cfg.enableCpuVsCpu ? 1 : 0);
    WriteIntIni(L"CpuVsCpuP1Role", cfg.cpuVsCpuP1Role);
    WriteIntIni(L"CpuVsCpuP2Role", cfg.cpuVsCpuP2Role);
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
    if (kGameStateGuardRva + 1 > imgSize ||
        kGameStateSingletonRva + kP2ControllerIdOffset + sizeof(int32_t) > imgSize) {
        return false;
    }
    if ((*reinterpret_cast<const uint8_t*>(base + kGameStateGuardRva) & 1u) == 0u) return false;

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

void ApplyOrRestoreCpuVsCpuFlags(bool wantActive, bool logEnabled) {
    uintptr_t base = 0;
    DWORD imgSize = 0;
    if (!IsHostBbcfExe(base, imgSize)) return;
    if (kGameStateGuardRva + 1 > imgSize ||
        kGameStateSingletonRva + kPlayerMatchInfoBaseOffset + 2 * kPlayerMatchInfoStride > imgSize) {
        return;
    }
    if ((*reinterpret_cast<const uint8_t*>(base + kGameStateGuardRva) & 1u) == 0u) return;

    const uintptr_t s = base + kGameStateSingletonRva;
    auto* isHuman0 = reinterpret_cast<int32_t*>(s + kPlayerMatchInfoBaseOffset + kPlayerMatchInfoIsHumanOffset);
    auto* isHuman1 = reinterpret_cast<int32_t*>(s + kPlayerMatchInfoBaseOffset + kPlayerMatchInfoStride + kPlayerMatchInfoIsHumanOffset);
    __try {
        if (wantActive) {
            if (!g_cpuVsCpuApplied) {
                g_savedMatchInfoIsHuman[0] = *isHuman0;
                g_savedMatchInfoIsHuman[1] = *isHuman1;
                g_cpuVsCpuApplied = true;
                if (logEnabled) WriteLog(L"[CpuVsCpu] Engaged");
            }
            *isHuman0 = 0;
            *isHuman1 = 0;
        } else if (g_cpuVsCpuApplied) {
            *isHuman0 = g_savedMatchInfoIsHuman[0];
            *isHuman1 = g_savedMatchInfoIsHuman[1];
            g_cpuVsCpuApplied = false;
            if (logEnabled) WriteLog(L"[CpuVsCpu] Restored");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void ApplySurgicalDllOverride(const uint8_t* selfConst, uint16_t outWord) {
    if (!selfConst) return;
    uint8_t* self = const_cast<uint8_t*>(selfConst);
    __try {
        *reinterpret_cast<int32_t*>(self + kOffCpuActiveSkillIdx) = -1;
        *reinterpret_cast<int32_t*>(self + kOffCpuThinkCooldown) = 60;
        *reinterpret_cast<int32_t*>(self + kOffCpuHesitation) = 0;
        *reinterpret_cast<int32_t*>(self + kOffCpuMacroActive) = 1;

        const int32_t holdUntil = *reinterpret_cast<const int32_t*>(self + kOffCpuFrameCounter) + 2;
        auto* held = reinterpret_cast<int32_t*>(self + kOffCpuHeldButtons);
        auto* mash = reinterpret_cast<int32_t*>(self + kOffCpuMashButtons);
        held[0] = (outWord & kBtnA) ? holdUntil : 0;
        held[1] = (outWord & kBtnB) ? holdUntil : 0;
        held[2] = (outWord & kBtnC) ? holdUntil : 0;
        held[3] = (outWord & kBtnD) ? holdUntil : 0;
        held[4] = 0;
        held[5] = 0;
        for (int i = 0; i < 6; ++i) mash[i] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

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
    if (ReadI32(p1, kOffMaxHP) <= 0 || ReadI32(p2, kOffMaxHP) <= 0) return;

    if (hp1 > 0 && hp2 > 0) {
        g_roundAlreadyScored = false;
        return;
    }
    if (!g_roundAlreadyScored) {
        g_roundAlreadyScored = true;
        g_cVcTotalRounds++;
        if (hp1 > 0 && hp2 <= 0) g_cVcP1Wins++;
        else if (hp2 > 0 && hp1 <= 0) g_cVcP2Wins++;
        else g_cVcDraws++;
        if (cfg.logEnabled) {
            WriteLog(L"[CpuVsCpu] Round #%d | Score P1=%d P2=%d Draw=%d",
                     g_cVcTotalRounds, g_cVcP1Wins, g_cVcP2Wins, g_cVcDraws);
        }
    }
}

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
        const int parsed = sscanf_s(line, "%3s\t%31s\t%d\t%d\t%d\t%d\t%d\t%d",
                                    ct.abbr, static_cast<unsigned>(sizeof(ct.abbr)),
                                    ovBuf, static_cast<unsigned>(sizeof(ovBuf)),
                                    &ct.aaDir, &ct.aaBtn, &ct.accelMinX, &ct.accelMaxX, &ct.crushReach, &ct.airDash);
        if (parsed >= 7) {
            if (strcmp(ovBuf, "-") != 0) strncpy_s(ct.overheadAct, ovBuf, _TRUNCATE);
            if (ct.accelMaxX <= ct.accelMinX || ct.accelMinX < 0) ct.accelMaxX = 0;
            if (parsed < 8) ct.airDash = (EqualsA(ct.abbr, "tg") || EqualsA(ct.abbr, "ph")) ? 0 : 1;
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

// A starter is a counter hit when the remembered enemy action is an attack
// still inside its startup+active window. Recovery hits are not counters and
// moves missing from the plan are never assumed counterable. FighterMove
// lastActive is the ABSOLUTE last active frame (startup+activeSpan-1) when
// the plan could derive it, or 0 when unknown (fall back to the first
// active frame only).
bool EnemyCounterableAtConfirm(const FighterPlan* plan, const std::string& act, int actTime) {
    if (!plan || act.empty()) return false;
    const FighterMove* mv = plan->Move(act.c_str());
    if (!mv || mv->button == 0 || mv->startup <= 0) return false;
    if (actTime <= 0) return false;
    const int lastCounterable = mv->lastActive > 0 ? mv->lastActive : mv->startup;
    return actTime <= lastCounterable;
}

const FighterPlan* FindFighterPlan(const char* abbr) {
    if (!abbr || !abbr[0]) return nullptr;
    auto it = g_fighterPlans.find(abbr);
    return it == g_fighterPlans.end() ? nullptr : &it->second;
}

GhostCoverage ProfileCoverage(const FighterPlan* plan, const char* opponent) {
    if (!plan) return {};
    const auto& profile = plan->ghostProfile;
    const auto match = profile.matchups.find(opponent);
    return {!profile.moveScores.empty() || !profile.transitionScores.empty(), profile.replays,
            profile.dated, match == profile.matchups.end() ? 0 : match->second};
}

void LoadFighterPlans() {
    for (auto& st : g_cpuState) {
        ClearActiveCombo(st);
        st.fighterPlan = nullptr;
    }
    g_fighterPlans.clear();
    const auto cfg = GetConfigCopy();
    const auto modRoot = IsAbsolutePathW(cfg.modDir) ? cfg.modDir : g_exeDir + L"\\" + cfg.modDir;
    std::unordered_map<std::string, GhostProfile> ghostProfiles;
    std::ifstream ghostFile((modRoot + L"\\ghost_profiles.tsv").c_str());
    if (ghostFile) ReadGhostProfiles(ghostFile, ghostProfiles);
    const auto dir = modRoot + L"\\fighters\\";
    WIN32_FIND_DATAW entry{};
    HANDLE h = FindFirstFileW((dir + L"??.tsv").c_str(), &entry);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const wchar_t* name = entry.cFileName;
        if (wcslen(name) != 6 || name[0] < L'a' || name[0] > L'z' || name[1] < L'a' || name[1] > L'z') continue;
        const char code[] = {static_cast<char>(name[0]), static_cast<char>(name[1]), '\0'};
        std::ifstream file((dir + name).c_str());
        FighterPlan plan;
        if (file && plan.Read(file)) {
            const auto ghost = ghostProfiles.find(code);
            if (ghost != ghostProfiles.end()) plan.ghostProfile = ghost->second;
            g_fighterPlans.emplace(code, std::move(plan));
        }
    } while (FindNextFileW(h, &entry));
    FindClose(h);
}

bool HasComboAction(const CpuTacticalState& st, const char* action) {
    for (int i = 0; i < st.comboActionCount; ++i) {
        if (strcmp(st.comboActions[i], action) == 0) return true;
    }
    return false;
}

bool HasEnemyProjectileThreat(const uint8_t* enemy, int32_t selfX, int32_t selfY, bool& outChildOverhead,
                              int32_t maxDx = 280000) {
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
                const int32_t cy = ReadI32(child, kOffPosY);
                const auto dx = std::abs(static_cast<int64_t>(cx) - selfX);
                const auto dy = std::abs(static_cast<int64_t>(cy) - selfY);
                if (dx < maxDx && dy < 280000) {
                    threat = true;
                    if (ReadI8(child, kOffAtkMidLevel) > 0 && ReadI8(child, kOffAtkLowLevel) <= 0) {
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

// Main-child (puppet) action name and state-change counter, or "" when no plausible child entity exists.
bool ReadChildAction(const uint8_t* self, const char*& outAct, int32_t* outStateChange = nullptr) {
    outAct = "";
    if (outStateChange) *outStateChange = -1;
    __try {
        const uint8_t* child = *reinterpret_cast<const uint8_t* const*>(self + kOffMainChildEntity);
        const uintptr_t pv = reinterpret_cast<uintptr_t>(child);
        if (pv < 0x100000u || pv > 0x7FFF0000u || (pv & 3u) != 0u) return false;
        outAct = ReadActionName(child);
        if (outStateChange) *outStateChange = ReadI32(child, kOffStateChangedCount);
        return outAct != nullptr && outAct[0] != '\0';
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outAct = "";
        if (outStateChange) *outStateChange = -1;
        return false;
    }
}

// A puppet-segment combo route may only be selected when the puppet entity
// exists, is actionable (not dying, not in hitstun) and is positioned next
// to the opponent (the verifier assumes a nominal adjacent puppet).
bool SelfPuppetReady(const uint8_t* self, int32_t enemyX) {
    __try {
        const uint8_t* child = *reinterpret_cast<const uint8_t* const*>(self + kOffMainChildEntity);
        const uintptr_t pv = reinterpret_cast<uintptr_t>(child);
        if (pv < 0x100000u || pv > 0x7FFF0000u || (pv & 3u) != 0u) return false;
        const char* act = ReadActionName(child);
        if (!StartsWithA(act, "Nirvana") && !StartsWithA(act, "IGAct") && !StartsWithA(act, "AN_") &&
            !StartsWithA(act, "Minerva")) return false;
        if (strstr(act, "Die") != nullptr) return false;
        if (ReadI32(child, kOffHitstun) > 0) return false;
        const int32_t cx = ReadI32(child, kOffPosX);
        const int32_t cdx = (cx >= enemyX) ? (cx - enemyX) : (enemyX - cx);
        return cdx <= 200000;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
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
        StartsWithA(act, "Wait") || StartsWithA(act, "Appeal") || StartsWithA(act, "ThrowReject")) {
        return false;
    }
    return true;
}

bool IsEnemyGuardCrushed(const char* act) {
    return StartsWithA(act, "CmnActGuardCrush") || StartsWithA(act, "CmnActStagger") ||
           StartsWithA(act, "CmnActCrumple");
}

bool IsEnemyNonAttackState(const uint8_t* enemy, const FighterMove* enemyMove,
                           int enemyMoveFrame, bool enemyHitboxSeen) {
    const char* act = ReadActionName(enemy);
    if (!act || act[0] == '\0') return true;
    if (StartsWithA(act, "Appeal") || StartsWithA(act, "CmnActAppeal") ||
        StartsWithA(act, "CmnActThrowReject") || StartsWithA(act, "ThrowReject") ||
        IsEnemyGuardCrushed(act)) {
        return true;
    }
    if (enemyHitboxSeen || ReadActiveHitboxes(enemy) > 0 || ReadI32(enemy, kOffTypeOfAttack) != 0) {
        return false;
    }
    // Non-hitbox installs, resource charges, stances, item equips, or command dashes with no attack data:
    // do not freeze in crouch guard indefinitely once startup frames pass without any hitbox.
    if (enemyMoveFrame >= 14 &&
        (!enemyMove || (enemyMove->damage == 0 && enemyMove->lastActive == 0 && !enemyMove->isCmdThrow))) {
        return true;
    }
    return false;
}

bool IsEnemyKnockedDownOrWaking(const char* act) {
    return StartsWithA(act, "CmnActDown") || StartsWithA(act, "CmnActFDown") ||
           StartsWithA(act, "CmnActBDown") || StartsWithA(act, "CmnActUkemi") ||
           StartsWithA(act, "CmnActStandUp") || StartsWithA(act, "CmnActFStandUp") ||
           StartsWithA(act, "CmnActBStandUp") || StartsWithA(act, "CmnActBound");
}

bool IsEnemyWakingUp(const char* act) {
    return StartsWithA(act, "CmnActStandUp") || StartsWithA(act, "CmnActFStandUp") ||
           StartsWithA(act, "CmnActBStandUp") || EqualsA(act, "CmnActBDown2Stand") ||
           EqualsA(act, "CmnActFDown2Stand") || StartsWithA(act, "CmnActUkemi");
}

bool IsSelfGuardingAction(const char* act) {
    return StartsWithA(act, "CmnActGuard") || StartsWithA(act, "CmnActCrouchGuard") ||
           StartsWithA(act, "CmnActStandGuard") || StartsWithA(act, "CmnActAirGuard") ||
           StartsWithA(act, "CmnActHeavyGuard") || StartsWithA(act, "CmnActAirHeavyGuard");
}

bool IsSelfNeutralIdle(const char* act) {
    return EqualsA(act, "CmnActStand") || EqualsA(act, "CmnActCrouch") ||
           EqualsA(act, "CmnActFWalk") || EqualsA(act, "CmnActBWalk") ||
           StartsWithA(act, "CmnActStand2Crouch") || StartsWithA(act, "CmnActCrouch2Stand");
}

bool IsSelfGroundedActionable(const char* act, int32_t selfBlockstun = 0) {
    return IsSelfNeutralIdle(act) || StartsWithA(act, "CmnActJumpLanding") ||
           StartsWithA(act, "CmnActCrouchGuardEnd") || StartsWithA(act, "CmnActStandGuardEnd") ||
           (selfBlockstun == 0 && IsSelfGuardingAction(act));
}

bool IsNormalThrowAttempt(const char* act) {
    return EqualsA(act, "NmlAtkThrow") || EqualsA(act, "NmlAtkBackThrow") ||
           EqualsA(act, "NmlAtkAirThrow");
}

bool IsSelfThrowLocked(const char* act) {
    return EqualsA(act, "CmnActLockWait") || EqualsA(act, "CmnActAirLockWait") ||
           StartsWithA(act, "CmnActLock");
}

bool IsEnemyCrouching(const char* act) {
    return StartsWithA(act, "CmnActCrouch") || StartsWithA(act, "CmnActStand2Crouch") ||
           EqualsA(act, "NmlAtk2A") || EqualsA(act, "NmlAtk2B") ||
           EqualsA(act, "NmlAtk2C") || EqualsA(act, "NmlAtk3C");
}

bool MustStandGuard(const uint8_t* enemy, const FighterMove* enemyMove, bool childOverhead) {
    if (childOverhead) return true;
    const int8_t atkLow = ReadI8(enemy, kOffAtkLowLevel);
    const int8_t atkMid = ReadI8(enemy, kOffAtkMidLevel);
    if (atkMid > 0 && atkLow <= 0) return true;
    if (atkLow > 0 && atkMid <= 0) return false;

    if (enemyMove) {
        if (enemyMove->isOverhead) return true;
        if (enemyMove->isLow) return false;
    }

    const char* act = ReadActionName(enemy);
    if (ReadI32(enemy, kOffPosY) > 8000 || StartsWithA(act, "NmlAtkAIR") || StartsWithA(act, "Air")) {
        return true;
    }
    if (strstr(act, "Chudan") != nullptr || StartsWithA(act, "MidAssault")) return true;
    if (const RuntimeCharTactics* ect = FindCharTactics(ReadCharAbbr(enemy))) {
        if (ect->overheadAct[0] != '\0' && EqualsA(act, ect->overheadAct)) return true;
    }
    return false;
}

bool IsOpponentLockedForUnbaitableBurst(const uint8_t* enemy, int32_t dx) {
    const int32_t atkType = ReadI32(enemy, kOffTypeOfAttack);
    const int32_t actTime = ReadI32(enemy, kOffActionTime);
    const int32_t enemyY = ReadI32(enemy, kOffPosY);
    const uint32_t hitboxes = ReadU32(enemy, kOffHitboxCount);
    const char* act = ReadActionName(enemy);
    if (!act || act[0] == '\0' || StartsWithA(act, "CmnAct")) return false;
    if (atkType == 2 && actTime >= 4 && actTime <= 20 && dx < 285000) return true;
    if (enemyY > 40000 && hitboxes > 0 && StartsWithA(act, "NmlAtkAIR") && dx < 255000) return true;
    if (hitboxes > 0 && dx < 260000 &&
        (EqualsA(act, "NmlAtk3C") || EqualsA(act, "NmlAtk6C") ||
         EqualsA(act, "NmlAtk2D") || EqualsA(act, "NmlAtk6D") || EqualsA(act, "NmlAtk5D"))) {
        return true;
    }
    return false;
}

void SetTelMode(const char* modeStr) {
    std::lock_guard<std::mutex> lock(g_telMutex);
    strncpy_s(g_liveTel.lastMode, modeStr, _TRUNCATE);
    if (g_telCurPlayer == 0) strncpy_s(g_liveTel.p1LastMode, modeStr, _TRUNCATE);
    else strncpy_s(g_liveTel.p2LastMode, modeStr, _TRUNCATE);
}

void LogInitOnce();

// --- Training combo-replay helpers -------------------------------------------
bool ReplayRouteAffordable(const GeneratedCombo& c, int32_t heat, int32_t odMeter, bool puppetReady) {
    if (c.heat * 100 > heat) return false;
    if (FighterPlan::RouteUsesOD(c) && odMeter < kFullBurstGauge) return false;
    if (FighterPlan::RouteUsesPuppet(c) && !puppetReady) return false;
    return true;
}

int ReplayRouteIndexOf(const FighterPlan& plan, const GeneratedCombo* c) {
    if (!c) return -1;
    for (size_t i = 0; i < plan.combos.size(); ++i) {
        if (&plan.combos[i] == c) return static_cast<int>(i);
    }
    return -1;
}

// "5B > 2C > 236B ... | 1234dmg 50H CH" (truncated to the buffer).
void ReplayDescribeRoute(char* buf, size_t cap, const GeneratedCombo& c) {
    if (!buf || cap == 0) return;
    buf[0] = '\0';
    char tail[48];
    sprintf_s(tail, " | %d dmg %dH%s%s%s", c.damage, c.heat, c.counter ? " CH" : "", c.corner ? " CORNER" : "", c.minerva ? " MINERVA" : "");
    const size_t room = cap - 1 - strlen(tail);
    strncat_s(buf, cap, c.starter.c_str(), room);
    for (const auto& s : c.steps) {
        if (strlen(buf) >= room) break;
        strncat_s(buf, cap, " > ", room - strlen(buf));
        strncat_s(buf, cap, s.state.c_str(), room - strlen(buf));
    }
    strncat_s(buf, cap, tail, _TRUNCATE);
}

uint16_t EnhanceCpuInput(
    int playerIndex,
    int gameMode,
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

    if (!cfg.enabled || slotRole == kRoleVanilla) {
        st.previousEnemyHeat = -1;
        st.enemySuperThisAction = false;
        st.waitingForTickThrow = false;
        ClearActiveCombo(st);
        st.flowODBuffer = 0;
        ClearMacro(st);
        if (st.wasDllOverride) {
            YieldToSuperchargedBbScript(self, true, false);
            st.wasDllOverride = false;
        }
        if (slotRole == kRoleVanilla) {
            SetTelMode("VANILLA CPU");
            if (cpuVsCpuActive && playerIndex == 0 && SafeReadCpuMacroActive(self) == 0) {
                return sendInput(5);
            }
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
    // The corner proof clamps pushback against the wall behind the opponent.
    constexpr int32_t nearWallX = kCornerBoundX - kCornerNearX;
    const bool opponentCornered = facingRight ? (enemyX > selfX && enemyX >= nearWallX)
                                             : (enemyX < selfX && enemyX <= -nearWallX);
    const bool selfCornered = facingRight ? (selfX < enemyX && selfX <= -nearWallX)
                                          : (selfX > enemyX && selfX >= nearWallX);
    const int64_t forwardWallGap = kCornerBoundX - (facingRight ? int64_t(enemyX) : -int64_t(enemyX));
    const int wallGap = static_cast<int>((std::max<int64_t>)(0, (std::min<int64_t>)(2 * kCornerBoundX, forwardWallGap)));

    const bool sameSide = st.hasPrevEnemyX && st.enemyWasOnRight == enemyOnRight;
    const int32_t distanceChange = sameSide ? dx - st.previousDistance : 0;
    const int32_t enemyVelX = sameSide ? enemyX - st.prevEnemyX : 0;
    const int32_t enemyVelY = st.hasPrevEnemyX ? enemyY - st.prevEnemyY : 0;
    if (st.hasPrevEnemyX && !sameSide && !st.macroIsCombo) ClearMacro(st);
    st.prevEnemyX = enemyX;
    st.prevEnemyY = enemyY;
    st.previousDistance = dx;
    st.enemyWasOnRight = enemyOnRight;
    st.hasPrevEnemyX = true;
    const int32_t closingSpeed = enemyOnRight ? -enemyVelX : enemyVelX;
    const int retreatPerFrame = (std::min)(18000, (std::max)(0, -closingSpeed));
    const int32_t pokeDistance = dx + retreatPerFrame * 9;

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
    const int flowPoints = ReadI32(self, kOffActiveFlowPoints);
    const bool flowActive = ReadI32(self, kOffActiveFlowTimer) > 0;
    const int32_t selfSuperflash = ReadI32(self, kOffSuperflashTime);
    const int32_t selfHitCount = ReadI32(self, kOffHitCount);
    const int32_t selfComboDmgTaken = ReadI32(self, kOffComboDamage);
    const char* selfAct = ReadActionName(self);
    const char* selfAbbr = ReadCharAbbr(self);
    const char* selfChildAct = "";
    int32_t selfChildStateChange = -1;
    ReadChildAction(self, selfChildAct, &selfChildStateChange);

    const int32_t enemyStateChange = ReadI32(enemy, kOffStateChangedCount);
    const int32_t enemyActionTime = ReadI32(enemy, kOffActionTime);
    const int32_t enemyHitstop = ReadI32(enemy, kOffHitstop);
    const int32_t enemyHitstun = ReadI32(enemy, kOffHitstun);
    const int32_t enemyBlockstun = ReadI32(enemy, kOffBlockstun);
    const int32_t enemyHP = ReadI32(enemy, kOffCurrentHP);
    const int32_t enemyMaxHP = ReadI32(enemy, kOffMaxHP);
    const int32_t enemyBarrier = ReadI32(enemy, kOffBarrier);
    const int32_t enemyHitCount = ReadI32(enemy, kOffHitCount);
    const int32_t enemyInvuln = ReadI32(enemy, kOffInvulnBitfield);
    // Proven in BBCF.exe 0x5975c0 (OBJ_CBase::slot_19): CharData+0x998 resets to 0xBBDF9
    // at rest (all attribute bits 0x08/10/20/40/80/100/8000/10000/80000 = 1, master gate 0x06 = 0)!
    // Every attribute bit MUST be gated by master invuln bits (0x02 | 0x04, proven at 0x573f1a).
    const int32_t activeInvulnAttributes = (enemyInvuln & 0x06) ? enemyInvuln : 0;
    const int32_t enemyGuardPoint = ReadI32(enemy, kOffGuardPoint);
    const bool enemyThrowInvuln = (activeInvulnAttributes & (0x0040 | 0x8000)) != 0;
    const bool enemyHeadOrAirInvuln = (activeInvulnAttributes & (0x0008 | 0x10000)) != 0;
    const bool enemyProjInvuln = (activeInvulnAttributes & (0x0100 | 0x80000)) != 0;
    const int32_t enemyIgnoresBurst = ReadI32(enemy, kOffAttackIgnoresBurst);
    const int32_t enemyChipPct = ReadI32(enemy, kOffChipPct);
    const bool enemyEngineCanChip = (ReadU8(enemy, kOffCanChipDamage) != 0) ||
        (enemyChipPct > 0 && enemyChipPct != 0x7fffffff);
    const int32_t enemyMoveSuperflash = ReadI32(enemy, kOffMoveSuperflashTime);
    const int32_t enemySuperflash = ReadI32(enemy, kOffSuperflashTime);
    const int32_t enemyAtkType = ReadI32(enemy, kOffTypeOfAttack);
    const uint32_t enemyHitboxes = ReadActiveHitboxes(enemy);
    const char* enemyAct = ReadActionName(enemy);
    const char* enemyAbbr = ReadCharAbbr(enemy);

    const FighterPlan* selfPlan = FindFighterPlan(selfAbbr);
    const FighterPlan* enemyPlan = FindFighterPlan(enemyAbbr);
    const GhostStyle ghostSettings{cfg.enableGhostStyle && selfPlan ? &selfPlan->ghostProfile : nullptr,
                                   cfg.ghostStyleWeight};
    const GhostStyle* ghostStyle = ghostSettings.profile ? &ghostSettings : nullptr;
    // The training replay driver owns this slot's inputs (Training, modded
    // role; P2 dummy slot, or any slot when not in CPU-vs-CPU). Sections
    // that would otherwise spend OD/Flow or hijack confirm follow-ups are
    // skipped for owned slots so queued routes play deterministically.
    const bool replayOwnsSlot = gameMode == kGameModeTraining && g_replayControl.enabled &&
                                slotRole == kRoleModded && (playerIndex == 1 || !cpuVsCpuActive);
    const FighterMove* enemyMove = enemyPlan ? enemyPlan->Move(enemyAct) : nullptr;
    const FighterMove* selfMove = selfPlan ? selfPlan->Move(selfAct) : nullptr;

    // Latch the opponent's pre-hit action; SelectCombo uses it on confirm.
    const std::string prevFrameEnemyAct(st.prevFrameEnemyAct);
    const int prevFrameEnemyActTime = st.prevFrameEnemyActTime;
    if (enemyAct) strncpy_s(st.prevFrameEnemyAct, enemyAct, _TRUNCATE);
    st.prevFrameEnemyActTime = enemyActionTime;
    const RuntimeCharTactics* selfCT = FindCharTactics(selfAbbr);
    const char* hitCredit = reinterpret_cast<const char*>(enemy + kOffHitByAction);

    if (st.fighterPlan != selfPlan) {
        st.fighterPlan = selfPlan;
        ClearActiveCombo(st);
        st.replayDesired = nullptr;
        st.replayPlaying = nullptr;
        st.replayDesiredIdx = -1;
        st.replayNextIdx = 0;
        st.replaySentStarter = false;
        st.replayWaitFrames = 0;
        st.replayCooldown = 0;
        st.replaySawStarter = false;
        st.replayCompleted = 0;
        st.replayDropped = 0;
        st.replayWhiffed = 0;
        st.replaySkipped = 0;
        st.replayPlayingSkipped = false;
        st.replayRouteDesc[0] = '\0';
        st.replayOutcome[0] = '\0';
        st.flowODBuffer = 0;
        st.iadFrames = 0;
        st.shimmyFrames = 0;
        st.selfWakeupFrames = 120;
    }
    // Track fresh wakeups (after the plan-change reset above): reset while
    // knocked down/waking, then count grounded-actionable frames. The
    // wakeup-reversal branch below only fires inside this short window.
    if (IsEnemyKnockedDownOrWaking(selfAct)) {
        st.selfWakeupFrames = 0;
    } else if (IsSelfGroundedActionable(selfAct, selfBlockstun)) {
        if (st.selfWakeupFrames < 120) st.selfWakeupFrames++;
    } else {
        st.selfWakeupFrames = 120;
    }
    if (strncmp(st.trackedEnemyAbbr, enemyAbbr, 3) != 0) {
        strncpy_s(st.trackedEnemyAbbr, enemyAbbr, _TRUNCATE);
        st.oppCrouchSamples = 0;
        st.oppStandSamples = 0;
        st.oppWakeupReversals = 0;
        st.cheapestWakeupReversal = 10001;
        st.previousEnemyHeat = -1;
        st.enemySuperThisAction = false;
        st.oppWakeupMashes = 0;
        st.oppWakeupJumps = 0;
        st.oppWakeupCalm = 0;
        st.oppPostBlockMashes = 0;
        st.oppThrowTechs = 0;
        st.oppBarrierUses = 0;
        st.recentThrowAttemptFrames = 0;
        st.wakeupSampled = false;
        st.blockExitSampled = true;
    }

    const int effectiveEnemyMoveFrame =
        (enemyStateChange != st.lastEnemyStateChange || enemyActionTime < st.lastEnemyActionTime)
            ? enemyActionTime
            : (st.enemyMoveFrame + (enemyHitstop == 0 ? (enemyActionTime - st.lastEnemyActionTime) : 0));
    const bool effectiveEnemyHitboxSeen =
        (enemyStateChange == st.lastEnemyStateChange && st.enemyHitboxSeen) || (enemyHitboxes > 0);

    const int enemyHeat = ReadI32(enemy, kOffHeatMeter);
    const int heatSpent = st.previousEnemyHeat - enemyHeat;
    const bool rawEnemyAttack = IsEnemyAttacking(enemy);
    const bool flashing = enemySuperflash > 0 || enemyMoveSuperflash > 0;
    const bool accel = StartsWithA(enemyAct, "BurstDD"); // Exceed Accel uses Overdrive, not Heat.
    int superCost = 0;
    if (StartsWithA(enemyAct, "Astral")) superCost = 10000;
    else if (enemyMove && enemyMove->heat >= 50) superCost = enemyMove->heat * 100;
    else if (StartsWithA(enemyAct, "Ultimate") || StartsWithA(enemyAct, "BloodWeapon")) {
        superCost = enemyMove && enemyMove->heat > 0 ? enemyMove->heat * 100 : 5000;
    }

    // The attack type can outlive its action. For unmapped moves use it only with
    // evidence of an attack, never as a forecast based on available Heat alone.
    if (!enemyMove && !superCost && rawEnemyAttack && !accel &&
        (enemyAtkType == 3 || enemyAtkType == 5) && (flashing || heatSpent >= 5000)) {
        superCost = enemyAtkType == 5 ? 10000 : 5000;
    }
    if (enemyStateChange != st.lastEnemyStateChange || enemyActionTime < st.lastEnemyActionTime || !rawEnemyAttack) {
        st.enemySuperThisAction = false;
    }
    if (superCost && (enemyHeat >= superCost || heatSpent >= superCost || flashing || enemyHitboxes)) {
        st.enemySuperThisAction = true;
    }
    const bool enemyInSuperOrFlash = st.enemySuperThisAction || accel || (flashing && StartsWithA(enemyAct, "CmnActOverDrive"));
    const bool unfundedSuper = superCost > 0 && !enemyInSuperOrFlash;

    bool enemyChildOverhead = false;
    const int32_t projThreatDx = (selfHP > 0 && selfHP <= 1800) ? 340000 : 280000;
    const bool enemyProjectileThreat = HasEnemyProjectileThreat(enemy, selfX, selfY, enemyChildOverhead, projThreatDx);
    const bool enemyHarmlessNonAttack = !enemyInSuperOrFlash && !enemyProjectileThreat &&
        IsEnemyNonAttackState(enemy, enemyMove, effectiveEnemyMoveFrame, effectiveEnemyHitboxSeen);
    const bool enemyAttackAction = rawEnemyAttack && !enemyHarmlessNonAttack && !unfundedSuper;
    const bool enemyAttacking = enemyAttackAction || enemyProjectileThreat || enemyInSuperOrFlash;
    const bool backingAway = EqualsA(enemyAct, "CmnActBWalk") || (retreatPerFrame > 0 && IsSelfNeutralIdle(enemyAct));

    // Rapid Cancel detection (50 Heat spent right after block).
    const bool spentAfterBlock = !enemyInSuperOrFlash && st.previousEnemyHeat >= 5000 && heatSpent >= 4900 && heatSpent <= 5100 &&
        (st.blockedCurrentEnemyState || st.prevSelfBlockstun > 0 || selfBlockstun > 0);
    st.previousEnemyHeat = enemyHeat;
    if (spentAfterBlock) {
        st.cancelledEnemyState = st.lastEnemyStateChange;
        st.cancelWatchFrames = 4;
        st.waitingForTickThrow = false;
        st.shimmyFrames = 0;
        if (!st.macroIsCombo) ClearMacro(st);
    } else if (st.cancelWatchFrames > 0 && !selfHitstop && !enemyHitstop) {
        --st.cancelWatchFrames;
    }
    if (st.cancelledEnemyState != enemyStateChange || !enemyAttackAction || enemyActionTime < st.lastEnemyActionTime) {
        st.cancelledEnemyState = -1;
    }
    if (backingAway && !enemyAttacking) st.cancelWatchFrames = 0;

    const bool enemyGuardCrushed = IsEnemyGuardCrushed(enemyAct);
    const bool enemyEvading = StartsWithA(enemyAct, "CmnActBDash") || StartsWithA(enemyAct, "CmnActBackStep");
    const bool avoidStrike = enemyEvading || (activeInvulnAttributes & (0x0038 | 0x0080)) != 0 ||
        (enemyGuardPoint > 0);
    const int32_t enemyPendingLunge = (enemyMove && !st.enemyHitboxSeen && enemyHitboxes == 0)
        ? (std::max)(0, enemyMove->fwdMove)
        : 0;
    const int32_t enemyTrueReach = (enemyMove && enemyMove->reach > 0)
        ? (enemyMove->reach * 5 / 4 + enemyPendingLunge)
        : 0;
    const bool beyondNormal = enemyMove && !enemyMove->isProj && (enemyMove->button || enemyMove->lastActive > 0) &&
        enemyY == 0 && !enemyProjectileThreat && !enemyInSuperOrFlash && dx > enemyTrueReach + 45000;
    const bool groundedThrowTarget = enemyY == 0 && !enemyAttacking && !enemyEvading && !enemyGuardCrushed &&
        (IsSelfNeutralIdle(enemyAct) || IsSelfGuardingAction(enemyAct)) &&
        !StartsWithA(enemyAct, "CmnActJump") && !IsEnemyKnockedDownOrWaking(enemyAct);

    const bool hasAnyBarrier = (selfBarrier > 0);
    const bool healthyBarrierGauge = (selfBarrier > 2500);
    const bool selfODActive = (selfODLeft > 0);
    const bool odAnimation = StartsWithA(selfAct, "CmnActOverDrive") || StartsWithA(selfAct, "CmnActAirOverDrive");
    const int availableBurst = selfODActive || odAnimation ? 0 : selfOD;
    const bool burstReady = availableBurst >= kFullBurstGauge;
    const int32_t enemyOD = ReadI32(enemy, kOffOverdriveMeter);
    const bool selfLowHP = (selfMaxHP > 0 && selfHP * 100 <= selfMaxHP * 35);
    const bool running = StartsWithA(selfAct, "CmnActFDash") && !StartsWithA(selfAct, "CmnActFDashStop");

    if (!cpuVsCpuActive || playerIndex == 0) {
        std::lock_guard<std::mutex> lock(g_telMutex);
        g_liveTel.inMatch = true;
        g_liveTel.activeOnCpu = true;
        g_liveTel.cpuVsCpuActive = cpuVsCpuActive;
        g_liveTel.onlineBypass = false;
        g_liveTel.cpuPlayerNum = cpuVsCpuActive ? 3 : (playerIndex + 1);
        g_liveTel.gameMode = gameMode;
        strncpy_s(g_liveTel.selfAbbr, selfAbbr, 4);
        strncpy_s(g_liveTel.enemyAbbr, enemyAbbr, 4);
        g_liveTel.selfGhost = ProfileCoverage(selfPlan, enemyAbbr);
        if (cpuVsCpuActive) g_liveTel.enemyGhost = ProfileCoverage(enemyPlan, selfAbbr);
        g_liveTel.selfHP = selfHP;
        g_liveTel.selfMaxHP = (selfMaxHP > 0) ? selfMaxHP : 10000;
        g_liveTel.selfHeat = selfHeat;
        g_liveTel.selfOD = selfOD;
        g_liveTel.selfBarrier = selfBarrier;
        g_liveTel.selfFlowPoints = flowPoints;
        g_liveTel.selfFlowActive = flowActive;
        g_liveTel.enemyHP = enemyHP;
        g_liveTel.enemyMaxHP = (enemyMaxHP > 0) ? enemyMaxHP : 10000;
        g_liveTel.enemyHeat = enemyHeat;
        g_liveTel.enemyOD = ReadI32(enemy, kOffOverdriveMeter);
        g_liveTel.enemyBarrier = enemyBarrier;
        g_liveTel.dx = dx;
        {
            const int32_t aSelf = selfX < 0 ? -selfX : selfX;
            const int32_t aEnemy = enemyX < 0 ? -enemyX : enemyX;
            if (aSelf > g_liveTel.maxAbsSelfX) g_liveTel.maxAbsSelfX = aSelf;
            if (aEnemy > g_liveTel.maxAbsEnemyX) g_liveTel.maxAbsEnemyX = aEnemy;
        }
        g_liveTel.enemyHitstun = enemyHitstun;
        g_liveTel.enemyBlockstun = enemyBlockstun;
        g_liveTel.enemyHitCount = enemyHitCount;
        g_liveTel.p1RoundWins = g_cVcP1Wins;
        g_liveTel.p2RoundWins = g_cVcP2Wins;
        g_liveTel.drawRounds = g_cVcDraws;
        g_liveTel.totalRounds = g_cVcTotalRounds;
    }

    if (selfStateChange != st.lastSelfStateChange) {
        st.lastSelfStateChange = selfStateChange;
        st.hitCountBeforeAction = st.previousEnemyHitCount;
        st.confirmedThisAction = false;
        st.lastConfirmedFrame = -1;
        st.usedSwordFollowup = false;
        st.actionStartTick = st.frameTick - static_cast<uint32_t>((std::max)(0, selfActionTime));
        st.startedFacingRight = facingRight;
        // Ground starters such as Ragna 6D and Inferno Divider can leave
        // the floor before they hit. Latch the move's origin at entry.
        st.startedGrounded = selfMove ? !selfMove->isAir : selfY == 0;
        st.startedVsAir = enemyY > 0;
        st.startedVsCrouch = IsEnemyCrouching(enemyAct) || (enemyHitstun > 0 && st.enemyWasCrouching);
        st.pressureHitBlocked = false;
        if (enemyBlockstun > 0 && !IsSelfNeutralIdle(selfAct)) st.blockStringHits++;
    }
    if (enemyHitstun <= 0) {
        st.enemyWasCrouching = IsEnemyCrouching(enemyAct);
        if (enemyHitCount == 0) {
            st.startedVsAir = enemyY > 0;
            st.startedVsCrouch = st.enemyWasCrouching;
        }
    }
    if (enemyHitCount < st.previousEnemyHitCount) {
        st.hitCountBeforeAction = 0;
        st.confirmedThisAction = false;
        st.lastConfirmedFrame = -1;
    }
    const bool swordAction = selfMove && !selfMove->swordObject.empty();
    if (enemyHitCount > st.hitCountBeforeAction &&
        (strncmp(hitCredit, selfAct, 32) == 0 || (swordAction && StartsWithA(hitCredit, selfMove->swordObject.c_str())) ||
         (!swordAction && selfHitstop > 0 && selfHitstun == 0 && selfBlockstun == 0))) {
        if (!st.confirmedThisAction) st.confirmDistance = dx;
        if (enemyHitCount > st.previousEnemyHitCount) st.lastConfirmedFrame = selfActionTime;
        st.confirmedThisAction = true;
    }
    const bool finalContact = !selfMove || !selfMove->finalHitFrame || st.lastConfirmedFrame >= selfMove->finalHitFrame - 1;

    const bool airDamage = enemyY > 0 && (strstr(enemyAct, "Damage") || StartsWithA(enemyAct, "CmnActFDown") ||
        StartsWithA(enemyAct, "CmnActBDown") || StartsWithA(enemyAct, "CmnActVDown"));
    const bool opponentEscaped = IsEnemyWakingUp(enemyAct) || StartsWithA(enemyAct, "CmnActAirUkemi") ||
        StartsWithA(enemyAct, "CmnActBurst") || StartsWithA(enemyAct, "CmnActAirBurst");
    // A grounded contact can already have a hit credit and a damage pose
    // while hitstop is freezing the opponent's first hitstun frame.
    const bool frozenHit = enemyHitstop > 0 && st.confirmedThisAction && StartsWithA(enemyAct, "CmnAct") && strstr(enemyAct, "Damage");
    const bool comboLive = enemyHitCount > 0 && (enemyHitstun > 0 || airDamage || frozenHit) &&
        enemyBlockstun == 0 && !opponentEscaped;
    // An active route also stays alive while the opponent is still airborne
    // in a down/damage pose with hitstun momentarily reading zero; the
    // playback loop decides from hit credit whether the next step connects.
    const bool routeLive = st.activeCombo && enemyY > 0 && enemyHitCount > 0 &&
        enemyBlockstun == 0 && !opponentEscaped;

    const auto stepHit = [&](const ComboStep& step) {
        if (enemyHitCount <= st.comboLastHitCount || opponentEscaped || enemyBlockstun > 0) return false;
        if (FighterPlan::IsPuppetStepState(step.state)) return strncmp(hitCredit, step.state.c_str(), 32) == 0;
        if (selfStateChange == st.comboLastHitAction || !ComboStateMatches(selfAct, step.state)) return false;
        return st.confirmedThisAction || (selfMove && selfMove->isProj && selfChildAct[0] &&
                                          strncmp(hitCredit, selfChildAct, 32) == 0);
    };

    if (!comboLive || selfBlockstun > 0 || selfHitstun > 0) st.flowODBuffer = 0;
    if ((!comboLive && !routeLive) || selfBlockstun > 0 || selfHitstun > 0 ||
        enemyHitCount < st.previousEnemyHitCount || selfHP <= 0 || enemyHP <= 0) {
        // A lethal hit can clear the route before the playback loop runs.
        if (enemyHP <= 0 && st.replayPlaying && st.replayPlaying == st.activeCombo &&
            st.comboStepIdx + 1 == st.activeCombo->steps.size() && stepHit(st.activeCombo->steps.back())) {
            st.replayLastStepIdx = st.activeCombo->steps.size();
        }
        ClearActiveCombo(st);
        if (st.macroIsCombo) ClearMacro(st);
        st.comboActionCount = 0;
    }
    st.previousEnemyHitCount = enemyHitCount;

    if (enemyBlockstun == 0) st.blockStringHits = 0;
    if (enemyBlockstun > st.prevEnemyBlockstun && enemyBlockstun > 0) {
        st.barrierOnLastBlock = false;
        st.enemyGuardMeter++;
        st.enemyGuardDecayTimer = 240;
        st.blockExitSampled = false;
        if (swordAction ? selfActionTime >= selfMove->startup : (selfY == 0 && !IsSelfNeutralIdle(selfAct))) {
            st.pressureHitBlocked = true;
        }
    }
    if (enemyBlockstun > 0 && st.previousEnemyBarrier > enemyBarrier) {
        st.barrierOnLastBlock = true;
        st.oppBarrierUses = (std::min)(99, st.oppBarrierUses + 1);
    }
    st.previousEnemyBarrier = enemyBarrier;
    st.prevEnemyBlockstun = enemyBlockstun;
    if (st.enemyGuardDecayTimer > 0 && --st.enemyGuardDecayTimer == 0) st.enemyGuardMeter = 0;
    if (enemyHitstun > 0) {
        st.enemyGuardMeter = 0;
        st.enemyGuardDecayTimer = 0;
    }
    if (selfHitstun > 0 || selfBlockstun > 0 || enemyHitstun > 0 || selfY != 0 || !groundedThrowTarget) {
        st.waitingForTickThrow = false;
    }

    if (enemyBlockstun > 0) st.enemyPostBlockFrames = 0;
    else if (enemyHitstop == 0 && st.enemyPostBlockFrames < 60) st.enemyPostBlockFrames++;
    if (IsEnemyKnockedDownOrWaking(enemyAct)) {
        st.enemyPostWakeupFrames = 0;
        st.wakeupSampled = false;
    } else if (st.enemyPostWakeupFrames < 60) {
        st.enemyPostWakeupFrames++;
    }

    // Live opponent habit profiling across the match.
    if (dx < 400000 && enemyY == 0 && !rawEnemyAttack && enemyHitstun == 0) {
        if (IsEnemyCrouching(enemyAct) || StartsWithA(enemyAct, "CmnActCrouchGuard")) {
            if (st.oppCrouchSamples < 240) st.oppCrouchSamples++;
            else if (st.oppStandSamples > 0) st.oppStandSamples--;
        } else if (StartsWithA(enemyAct, "CmnActStandGuard") || EqualsA(enemyAct, "CmnActStand") ||
                   EqualsA(enemyAct, "CmnActBWalk")) {
            if (st.oppStandSamples < 240) st.oppStandSamples++;
            else if (st.oppCrouchSamples > 0) st.oppCrouchSamples--;
        }
    }
    if (!st.wakeupSampled && st.enemyPostWakeupFrames >= 1 && st.enemyPostWakeupFrames <= 8) {
        if (enemyAttackAction && !accel && ((enemyMove && enemyMove->isInvuln) || enemyInSuperOrFlash ||
            (activeInvulnAttributes & 0x38) != 0)) {
            st.oppWakeupReversals++;
            const int cost = enemyMove ? (std::max)(superCost, enemyMove->heat * 100) : superCost;
            st.cheapestWakeupReversal = (std::min)(st.cheapestWakeupReversal, cost);
            st.wakeupSampled = true;
        } else if (enemyAttackAction) {
            st.oppWakeupMashes++;
            st.wakeupSampled = true;
        } else if (StartsWithA(enemyAct, "CmnActJump")) {
            st.oppWakeupJumps++;
            st.wakeupSampled = true;
        } else if (st.enemyPostWakeupFrames == 8) {
            st.oppWakeupCalm++;
            st.wakeupSampled = true;
        }
    }
    if (!st.blockExitSampled && enemyBlockstun == 0) {
        if (enemyHitstun > 0 || enemyHP <= 0 || IsEnemyKnockedDownOrWaking(enemyAct) || IsSelfThrowLocked(enemyAct)) {
            // They did not get a free block exit to judge.
            st.blockExitSampled = true;
        } else if (enemyHitstop == 0 && st.enemyPostBlockFrames <= 6 && (enemyAttackAction || st.enemyPostBlockFrames == 6)) {
            // One vote per release. Two mashes justify a frame trap, and even
            // a long mashing streak can be unlearned in three quiet exits.
            if (enemyAttackAction) st.oppPostBlockMashes = (std::min)(4, st.oppPostBlockMashes + 1);
            else st.oppPostBlockMashes = (std::max)(0, st.oppPostBlockMashes - 1);
            st.blockExitSampled = true;
        }
    }
    if (st.recentThrowAttemptFrames > 0) {
        st.recentThrowAttemptFrames--;
        if (StartsWithA(selfAct, "CmnActThrowReject") || StartsWithA(enemyAct, "CmnActThrowReject") ||
            StartsWithA(enemyAct, "ThrowReject")) {
            st.oppThrowTechs++;
            st.recentThrowAttemptFrames = 0;
        }
    }
    const bool oppPrefersStandGuard = st.oppStandSamples >= 24 &&
        st.oppStandSamples * 100 > (st.oppCrouchSamples + st.oppStandSamples) * 58;
    const bool oppSpamsWakeupDP = enemyHeat >= st.cheapestWakeupReversal && st.oppWakeupReversals >= 1 &&
        st.oppWakeupReversals * 2 >= st.oppWakeupCalm + 1;
    const bool oppMashesPostBlock = st.oppPostBlockMashes >= 2;

    const bool blockedContact = selfBlockstun > 0 && selfBlockstun > st.prevSelfBlockstun;
    const bool ibFlowGain = st.prevFlowPoints >= 0 && flowPoints - st.prevFlowPoints >= 700;
    st.prevFlowPoints = flowPoints;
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
        st.ibBlockedCurrentEnemyState = blockedContact && ibFlowGain;
        st.ibPrimedForEnemyState = false;
        st.hitByCurrentEnemyState = selfHitstun > 0;
        st.enemyZeroHitboxStreak = 0;
    } else {
        if (selfHitstun > 0) st.hitByCurrentEnemyState = true;
        if (enemyHitboxes > 0) {
            st.enemyHitboxSeen = true;
            st.enemyZeroHitboxStreak = 0;
        } else if (st.enemyHitboxSeen && enemyHitstop == 0 && selfHitstop == 0) {
            st.enemyZeroHitboxStreak++;
        } else {
            st.enemyZeroHitboxStreak = 0;
        }
        if (blockedContact) {
            st.enemyHitboxSeen = true;
            st.blockedCurrentEnemyState = true;
            if (st.ibPrimedForEnemyState || ibFlowGain) {
                st.ibBlockedCurrentEnemyState = true;
                st.ibPrimedForEnemyState = false;
            }
        }
    }

    if (st.ibCooldownFrames > 0) st.ibCooldownFrames--;
    if (st.neutralDashCooldown > 0) st.neutralDashCooldown--;
    if (st.neutralPokeCooldown > 0) st.neutralPokeCooldown--;
    if (st.odCancelCooldown > 0) st.odCancelCooldown--;
    if (st.throwCooldown > 0) st.throwCooldown--;
    if (st.flowMixupCooldown > 0) st.flowMixupCooldown--;
    if (st.rcCooldown > 0) st.rcCooldown--;
    if (st.caCooldown > 0) st.caCooldown--;
    if (st.iadCooldown > 0) st.iadCooldown--;
    if (st.projCooldown > 0) st.projCooldown--;
    if (st.shimmyFrames > 0) st.shimmyFrames--;

    auto finishOverride = [&](uint16_t outWord, const char* modeStr) -> uint16_t {
        ApplySurgicalDllOverride(self, outWord);
        st.wasDllOverride = true;
        const uint16_t d = outWord & kDirMask;
        st.prevSentBack = (d == backStand || d == backCrouch);
        SetTelMode(modeStr);
        return sendInput(outWord);
    };

    auto finishBbScript = [&](bool turboZero, const char* modeStr) -> uint16_t {
        YieldToSuperchargedBbScript(self, st.wasDllOverride, turboZero);
        st.wasDllOverride = false;
        st.prevSentBack = false;
        SetTelMode(modeStr);
        if (cpuVsCpuActive && playerIndex == 0 && SafeReadCpuMacroActive(self) == 0) {
            return sendInput(5);
        }
        return sendInput(orig);
    };

    const auto poke = [&](uint16_t dir, uint16_t button, int cooldown, const char* label) {
        const uint16_t word = PulseButton(st, dir, button);
        if (word == dir) return finishOverride(dir, "RELEASE BUTTON");
        st.neutralPokeCooldown = cooldown;
        return finishOverride(word, label);
    };

    const auto execMove = [&](const FighterMove* m, int cooldown, const char* label, bool needsConfirm = false) -> uint16_t {
        if (m->motion == "N") {
            return poke(RelDir(static_cast<uint16_t>(m->dir), facingRight),
                        static_cast<uint16_t>(m->button), cooldown, label);
        }
        ComboStep step;
        step.state = m->state;
        step.motion = m->motion;
        step.dir = m->dir;
        step.button = m->button;
        step.minFrame = 1;
        if (QueueComboMotion(st, facingRight, step)) {
            st.macroIsCombo = needsConfirm;
            st.macroIsAttack = !needsConfirm;
            st.macroStartedInAir = selfY > 0;
            st.neutralPokeCooldown = cooldown;
            return finishOverride(st.macroSteps[st.macroIdx++], label);
        }
        return finishOverride(5, "RELEASE BUTTON");
    };

    // -------------------------------------------------------------------------
    // 0. FRAME-1 THROW TECH
    // -------------------------------------------------------------------------
    const bool normalThrow = IsNormalThrowAttempt(enemyAct);
    const bool throwInRecovery = normalThrow && enemyMove && enemyMove->lastActive > 0 &&
        st.enemyMoveFrame > enemyMove->lastActive && !enemyHitboxes;
    const bool knownActive = enemyMove && enemyMove->lastActive > 0 && st.enemyMoveFrame <= enemyMove->lastActive;
    const bool knownBlock = enemyMove && st.blockedCurrentEnemyState && enemyMove->onBlock != 999;
    const bool knownPlusOnBlock = knownBlock && enemyMove->onBlock > (st.ibBlockedCurrentEnemyState ? 3 : 0);
    const bool knownWindow = enemyMove && (enemyMove->lastFrame > 0 || knownBlock);
    int window = 0;
    if (knownWindow && !knownActive) {
        window = enemyMove->lastFrame ? enemyMove->lastFrame - st.enemyMoveFrame + 1 : 120;
        if (knownBlock) {
            int blockAdv = -enemyMove->onBlock - (std::max)(0, st.framesOutOfBlock - 1);
            if (st.ibBlockedCurrentEnemyState) {
                // Instant Block cuts blockstun by 3..6F; with known lastFrame the
                // remaining enemy frames already measure the true punish window.
                blockAdv = enemyMove->lastFrame > 0 ? window : (blockAdv + 3);
            }
            window = (std::min)(window, blockAdv);
        }
    }
    const bool enemyInRecoveryAfterHitbox = !knownActive && !knownPlusOnBlock &&
        !avoidStrike && selfHitstop == 0 && enemyHitstop == 0 &&
        (st.enemyHitboxSeen || throwInRecovery) && enemyHitboxes == 0 &&
        (enemyMove && enemyMove->lastActive > 0 ? true : (st.enemyZeroHitboxStreak >= 2)) &&
        !enemyProjectileThreat && selfBlockstun == 0;
    const bool recoveryCancelled = st.cancelWatchFrames > 0 ||
        (st.cancelledEnemyState >= 0 && st.cancelledEnemyState == enemyStateChange);
    const bool whiffRecovery = window > 0 && !recoveryCancelled && enemyInRecoveryAfterHitbox && rawEnemyAttack &&
        !st.blockedCurrentEnemyState && !st.hitByCurrentEnemyState && !enemyInSuperOrFlash && !flashing &&
        enemyMove->lastActive > 0 && !enemyMove->isProj && enemyY == 0 && enemyHitstun == 0 && enemyBlockstun == 0;
    const bool blockRecovery = window > 0 && !recoveryCancelled && knownBlock && enemyInRecoveryAfterHitbox && rawEnemyAttack &&
        !flashing && !enemyInSuperOrFlash && enemyY == 0 && enemyHitstun == 0 && enemyBlockstun == 0;
    // Project enemy movement through this particular input and startup. Do
    // not add the neutral poke's fixed nine-frame backwalk lookahead.
    const auto contactDistanceFor = [&](const FighterMove& move) -> int64_t {
        const int drift = enemyOnRight ? enemyVelX : -enemyVelX;
        return dx + static_cast<int64_t>(drift) * move.FramesToContact(st.lastInput);
    };
    {
        const bool inThrowLock = IsSelfThrowLocked(selfAct);
        // A throw execution is no longer an attempt. Without a known active
        // window, use the live hitbox or the defender's actual throw lock.
        const bool enemyThrowingClose = normalThrow && !throwInRecovery && dx < 260000 &&
            (enemyHitboxes || (enemyMove && enemyMove->lastActive > 0)) &&
            (EqualsA(enemyAct, "NmlAtkAirThrow") == (selfY > 0)) &&
            enemyHitstun == 0 && selfHitstun == 0 && selfBlockstun == 0;
        if (inThrowLock || enemyThrowingClose) {
            ClearMacro(st);
            ClearActiveCombo(st);
            st.iadFrames = 0;
            st.shimmyFrames = 0;
            st.throwTechPulse++;
            const uint16_t techWord = (st.throwTechPulse & 1) ? static_cast<uint16_t>(5 | kBtnThrow) : 5;
            return finishOverride(techWord, "THROW REJECT");
        }
        st.throwTechPulse = 0;
    }

    // -------------------------------------------------------------------------
    // 1. HITSTUN SURVIVAL -> SMART BLUE BURST (WIN-FIRST) & ANTI-TRAP AIR TECH
    // -------------------------------------------------------------------------
    if (selfHitstun > 0) {
        ClearMacro(st);
        st.iadFrames = 0;
        st.shimmyFrames = 0;
        st.brakeHoldFrames = 0;
        const bool enemyBurstSafe = (enemySuperflash > 0) || (enemyMoveSuperflash > 0) ||
            (selfSuperflash > 0) || ((enemyInvuln & 0x200) != 0) ||
            (enemyIgnoresBurst != 0) || (enemyMove && enemyMove->ignoresBurst);
        // Never die with a full Burst gauge: escape lethal combos immediately on any
        // committed hit, regardless of enemy HP or Active Flow status.
        const bool lethalBurstEmergency = (selfHP > 0) &&
            (selfHP <= 2500 || (selfMaxHP > 0 && selfHP * 100 <= selfMaxHP * 25)) &&
            (selfHitCount >= 3);
        const bool committedForLethalBurst = IsOpponentLockedForUnbaitableBurst(enemy, dx) ||
            (dx < 260000 && enemyHitboxes > 0 && !StartsWithA(enemyAct, "CmnAct"));
        // Mid-combo Burst: break heavy combos and corner carry before dropping into chip range.
        const bool heavyComboThreat =
            ((selfComboDmgTaken >= 1800 && selfHitCount >= 4) ||
             (selfHitCount >= 5) ||
             (selfCornered && selfHitCount >= 3 && selfComboDmgTaken >= 1200)) &&
            (selfMaxHP <= 0 || selfHP * 100 < selfMaxHP * 75);
        if (burstReady && !enemyBurstSafe &&
            ((lethalBurstEmergency && committedForLethalBurst) ||
             (heavyComboThreat && enemyHP > 1000 && IsOpponentLockedForUnbaitableBurst(enemy, dx)))) {
            return finishOverride(static_cast<uint16_t>(5 | kBtnBurstOD), "BLUE BURST");
        }
        if (selfY == 0 && !IsEnemyKnockedDownOrWaking(selfAct) && !StartsWithA(selfAct, "CmnActAir")) {
            return finishOverride(MustStandGuard(enemy, enemyMove, enemyChildOverhead) ? backStand : backCrouch,
                                  "GUARD: GROUNDED HITSTUN");
        }
        uint16_t techDir = backStand;
        if (selfX < -750000) techDir = 6;
        else if (selfX > 750000) techDir = 4;
        else if (((st.frameTick / 12u) + static_cast<uint32_t>(selfHitCount)) % 3u == 0u) techDir = 5;
        return finishOverride(static_cast<uint16_t>(techDir | kBtnA), "AIR TECH");
    }

    // A missed active hitbox buys only the remaining recovery. Resolve that
    // opening before neutral dash macros, Flow spending and ordinary pokes.
    const bool atWhiffRange = knownActive && beyondNormal && enemyHitboxes > 0 && !recoveryCancelled && !avoidStrike &&
        !st.blockedCurrentEnemyState && !st.hitByCurrentEnemyState && enemyMove->lastFrame > enemyMove->lastActive &&
        selfHitstop == 0 && enemyHitstop == 0 && selfBlockstun == 0 && enemyHitstun == 0;
    if ((whiffRecovery || blockRecovery || atWhiffRange) && !replayOwnsSlot && selfPlan && !st.activeCombo && selfY == 0 &&
        selfHP > 0 && enemyHP > 0 && (running || IsSelfGroundedActionable(selfAct))) {
        const FighterMove* bestNormal = nullptr;
        int bestNormalDamage = -1;
        bool bestNormalConverts = false;
        const FighterMove* bestSpecial = nullptr;
        int bestSpecialDamage = -1;
        bool bestSpecialConverts = false;
        const FighterMove* bestPaid = nullptr;
        int bestPaidDamage = -1;
        int furthest = 0;
        const bool crouching = IsEnemyCrouching(enemyAct);
        const bool puppetReady = SelfPuppetReady(self, enemyX);
        const int budget = atWhiffRange ? enemyMove->lastFrame - enemyMove->lastActive : window;
        for (const auto& entry : selfPlan->moves) {
            const FighterMove& m = entry.second;
            if (!m.button || m.isAir || m.isFollowup || (crouching && m.whiffsCrouching)) continue;
            if (m.heat * 100 > selfHeat) continue;
            if (m.heat > 0 && m.heat != 50) continue;
            if (m.isCmdThrow && (activeInvulnAttributes & 0x40) != 0) continue;
            if (m.FramesToContact(st.lastInput) > budget) continue;
            const bool isNormal = m.motion == "N" && !m.isCmdThrow;
            const int lunge = isNormal ? 0 : (std::max)(0, m.fwdMove);
            if (m.heat == 0) furthest = (std::max)(furthest, m.reach + lunge);
            const int64_t atHit = contactDistanceFor(m);
            if (dx && facingRight != enemyOnRight) continue;
            const int64_t effDx = (std::max)(int64_t(0), int64_t(dx) - lunge);
            const int64_t effAtHit = (std::max)(int64_t(0), atHit - lunge);
            if (!m.InRange(effDx) || !m.InRange(effAtHit) || atHit < 0) continue;
            const auto* route = selfPlan->SelectCombo(m.state, crouching, selfHeat, enemyHP, flowActive,
                puppetReady, burstReady, false, opponentCornered, effAtHit, wallGap, selfLowHP);
            // A projectile-attribute normal (e.g. Nine 5B) can hit inside
            // its verified box. Don't assume extra projectile travel or
            // choose a zero-damage stance/setup when it has no conversion.
            if (m.isProj && (effDx > m.reach || effAtHit > m.reach ||
                (!route && (m.rangeUse != RangeUse::None || m.reachY <= 0)))) continue;
            if (!route && m.damage <= 0) continue;
            const int damage = route ? route->damage : m.damage;
            const bool converts = route != nullptr;
            if (m.heat == 0 && isNormal) {
                if (!bestNormal || (converts != bestNormalConverts ? converts :
                        damage > bestNormalDamage || (damage == bestNormalDamage && m.startup < bestNormal->startup))) {
                    bestNormal = &m;
                    bestNormalDamage = damage;
                    bestNormalConverts = converts;
                }
            } else if (m.heat == 0) {
                if (!bestSpecial || (converts != bestSpecialConverts ? converts :
                        damage > bestSpecialDamage || (damage == bestSpecialDamage && m.startup < bestSpecial->startup))) {
                    bestSpecial = &m;
                    bestSpecialDamage = damage;
                    bestSpecialConverts = converts;
                }
            } else if (!bestPaid || damage > bestPaidDamage || (damage == bestPaidDamage && m.startup < bestPaid->startup)) {
                bestPaid = &m;
                bestPaidDamage = damage;
            }
        }
        // Prefer reliable 1-frame-input normals when they convert into a route;
        // escalate to meterless specials/cmd-throws when no normal reaches, when
        // they convert over a stray normal, or when they cleanly out-damage/kill.
        const FighterMove* bestFree = bestNormal;
        int bestFreeDamage = bestNormalDamage;
        bool bestFreeConverts = bestNormalConverts;
        if (bestSpecial) {
            const int normEff = bestNormal ? (flowActive ? bestNormalDamage * 11 / 10 : bestNormalDamage) : 0;
            const int specEff = flowActive ? bestSpecialDamage * 11 / 10 : bestSpecialDamage;
            const bool specKills = specEff >= enemyHP && normEff < enemyHP;
            if (!bestNormal || specKills ||
                (!bestNormalConverts && bestSpecialConverts && !bestSpecial->isInvuln &&
                 bestSpecialDamage >= bestNormalDamage + 800)) {
                bestFree = bestSpecial;
                bestFreeDamage = bestSpecialDamage;
                bestFreeConverts = bestSpecialConverts;
            }
        }
        // Spend 50 Heat on a super punish only when it kills cleanly (and free does not),
        // when no free punish reaches and the super lands heavy damage, or when the super
        // dramatically out-damages a non-converting free poke.
        const FighterMove* best = bestFree;
        if (bestPaid) {
            const int paidEff = flowActive ? bestPaidDamage * 11 / 10 : bestPaidDamage;
            const int freeEff = bestFree ? (flowActive ? bestFreeDamage * 11 / 10 : bestFreeDamage) : 0;
            const bool paidKills = paidEff >= enemyHP && freeEff < enemyHP;
            if (paidKills || (!bestFree && (bestPaidDamage >= 1600 || (selfHeat >= 8500 && bestPaidDamage >= 1200))) ||
                (bestFree && !bestFreeConverts && bestPaidDamage >= bestFreeDamage + 1200)) {
                best = bestPaid;
            }
        }
        if (best || whiffRecovery) {
            ClearMacro(st);
            st.iadFrames = 0;
            if (atWhiffRange) return finishOverride(MustStandGuard(enemy, enemyMove, false) ? backStand : backCrouch, "SPACE: WAIT FOR WHIFF");
            if (best) return execMove(best, 4, whiffRecovery ? "WHIFF PUNISH" : "BLOCK PUNISH");
            if (furthest > 0 && dx > furthest) {
                if (budget >= 18 && !running && !EqualsA(selfAbbr, "tg") && dx > furthest + 55000 && st.neutralDashCooldown == 0) {
                    st.neutralDashCooldown = 5;
                    QueueDash(st, enemyOnRight);
                    return finishOverride(st.macroSteps[st.macroIdx++], "PUNISH: DASH INTO RANGE");
                }
                return finishOverride(fwdStand, "PUNISH: STEP INTO RANGE");
            }
            return finishOverride(backCrouch, "PUNISH: NO STRIKE FITS");
        }
    }

    // Airborne whiffed-DP / recovery chase: when opponent whiffed an invuln or long-recovery
    // rising move and is falling helplessly, close distance underneath for a guaranteed punish!
    if (!replayOwnsSlot && selfPlan && !st.activeCombo && selfY == 0 && enemyY > 0 &&
        enemyInRecoveryAfterHitbox && rawEnemyAttack && !st.blockedCurrentEnemyState &&
        !st.hitByCurrentEnemyState && !enemyInSuperOrFlash && !enemyProjectileThreat &&
        enemyMove && (enemyMove->isInvuln || (enemyMove->lastActive > 0 && enemyMove->lastFrame > enemyMove->lastActive + 12)) &&
        selfHP > 0 && enemyHP > 0 && (running || IsSelfGroundedActionable(selfAct))) {
        if (dx > 165000) {
            if (!running && !EqualsA(selfAbbr, "tg") && dx > 250000 && st.neutralDashCooldown == 0) {
                st.neutralDashCooldown = 5;
                QueueDash(st, enemyOnRight);
                return finishOverride(st.macroSteps[st.macroIdx++], "PUNISH: CHASE WHIFFED DP");
            }
            return finishOverride(fwdStand, "PUNISH: POSITION UNDER DP");
        }
    }

    // -------------------------------------------------------------------------
    // 2. UNBURSTABLE LETHAL & EXPIRING OVERDRIVE / EXCEED ACCEL CASHOUT
    // -------------------------------------------------------------------------
    const bool playingRoute = st.activeCombo && st.comboStepIdx < st.activeCombo->steps.size();
    if (!playingRoute && !replayOwnsSlot && selfBlockstun == 0 && selfY == 0 && selfHP > 0 && enemyHP > 0 &&
        !enemyProjectileThreat && !enemyInSuperOrFlash && st.cancelWatchFrames == 0 &&
        st.cancelledEnemyState != enemyStateChange) {
        const int32_t effectiveAccelDist = (comboLive || odAnimation) ? dx : pokeDistance;
        const bool inAccelRange = selfCT && selfCT->accelMaxX > 0 && dx >= selfCT->accelMinX &&
            effectiveAccelDist <= selfCT->accelMaxX && enemyY == 0;
        const bool hittable = comboLive && inAccelRange && !avoidStrike;
        const bool normalHit = comboLive && selfMove && selfMove->button && st.confirmedThisAction && finalContact && selfHitstop <= 2;
        const bool enoughForEA = hittable && enemyHitstun >= 10;

        if (st.flowODBuffer > 0 && enoughForEA && (odAnimation || (normalHit && !selfODActive))) {
            if (!odAnimation) --st.flowODBuffer;
            return finishOverride(5 | kBtnBurstOD, "LETHAL: OD INTO EXCEED ACCEL");
        }
        st.flowODBuffer = 0;

        const int eaLethalThreshold = flowActive ? 2400 : 1850;
        const bool lethalEAOpportunity = enoughForEA && enemyHP <= eaLethalThreshold;
        const bool expiringODCashout = selfODActive && selfODLeft > 0 && selfODLeft <= 35 && enoughForEA;
        // A route that already plans its own OD activation must not be
        // pre-empted by generic OD-cancel / Exceed Accel conversions.
        const bool activeRouteUsesOD = st.activeCombo && FighterPlan::RouteUsesOD(*st.activeCombo);
        if (!activeRouteUsesOD && selfODActive && (lethalEAOpportunity || expiringODCashout) && enoughForEA &&
            (normalHit || odAnimation || (IsSelfGroundedActionable(selfAct) && enemyHitstun >= 20))) {
            ClearMacro(st);
            ClearActiveCombo(st);
            const auto input = odAnimation ? static_cast<uint16_t>(5 | kBtnBurstOD) : PulseButton(st, 5, kBtnBurstOD);
            return finishOverride(input, lethalEAOpportunity ? "LETHAL: EXCEED ACCEL" : "OD CASHOUT: EXCEED ACCEL");
        }

        // Cancel confirmed grounded hit into OD -> Exceed Accel ONLY to close out a round
        // cleanly: either normal combo won't kill, OR opponent has Burst ready and Exceed
        // Accel's unburstable lethal guarantees the win without letting them Burst out.
        if (!activeRouteUsesOD && burstReady && st.odCancelCooldown == 0 &&
            normalHit && hittable && enemyHitstun >= 16 && enemyHP <= eaLethalThreshold) {
            int target = st.startedVsAir ? 2 : static_cast<int>(st.startedVsCrouch);
            if (target == 1 && selfMove->whiffsCrouching) target = 0;
            const auto* bestRoute = selfPlan ? selfPlan->Combo(selfMove->state, target, selfHeat, false, opponentCornered) : nullptr;
            const int routeDmg = bestRoute ? bestRoute->DamageAfterStarter(selfMove->damage, flowActive) : 0;
            const bool enemyCanBurstCombo = enemyOD >= kFullBurstGauge && (!bestRoute || bestRoute->steps.size() >= 2);
            if (routeDmg < enemyHP || enemyCanBurstCombo) {
                const auto input = PulseButton(st, 5, kBtnBurstOD);
                if (input != 5) {
                    ClearMacro(st);
                    ClearActiveCombo(st);
                    st.odCancelCooldown = 45;
                    st.flowODBuffer = 8;
                }
                return finishOverride(input, "LETHAL: OD CANCEL TO EA");
            }
        }
    } else {
        st.flowODBuffer = 0;
    }

    // -------------------------------------------------------------------------
    // 3. CONFIRMED HIT CONVERSION (SMART RESOURCE COMBOS + HIT CANCELS)
    // -------------------------------------------------------------------------
    if (!replayOwnsSlot && swordAction && !st.usedSwordFollowup && selfHitstop <= 2 && selfBlockstun == 0 &&
        !enemyInSuperOrFlash && !enemyProjectileThreat && !avoidStrike && selfHP > 0 && enemyHP > 0 &&
        selfActionTime >= selfMove->startup) {
        const bool hit = comboLive && st.confirmedThisAction;
        // A selected route takes precedence over the generic second-sword
        // press: peek at the same selection the combo block below will
        // make, and only salvage with the second sword when no route
        // fits this confirm (blocked sword pressure keeps its press).
        bool routeTakesOver = st.activeCombo != nullptr;
        if (!routeTakesOver && hit && selfMove->swordObject != "NY_SwordDChain") {
            int swTarget = st.startedVsAir ? 2 : static_cast<int>(st.startedVsCrouch);
            if (swTarget == 1 && selfMove->whiffsCrouching) swTarget = 0;
            routeTakesOver = selfPlan->SelectCombo(
                selfMove->state, swTarget, selfHeat, enemyHP, flowActive,
                SelfPuppetReady(self, enemyX), burstReady,
                EnemyCounterableAtConfirm(enemyPlan, prevFrameEnemyAct, prevFrameEnemyActTime),
                opponentCornered, st.confirmDistance, wallGap, selfLowHP) != nullptr;
        }
        if (selfMove->swordObject != "NY_SwordDChain" && !routeTakesOver && (hit || (st.pressureHitBlocked && enemyBlockstun > 0))) {
            const auto input = PulseButton(st, 5, kBtnD);
            st.usedSwordFollowup = input != 5;
            return finishOverride(input, "SWORD SUMMONER: SECOND SWORD");
        }
        if (selfMove->swordObject == "NY_SwordDChain" && hit && selfY == 0 && enemyY == 0) {
            const auto* ender = selfPlan->RangedMove(RangeUse::Ender, dx, 0, 0, false);
            if (ender && enemyHitstun >= ender->startup + static_cast<int>(ender->motion.size()) - 1) {
                st.usedSwordFollowup = true;
                return execMove(ender, 5, "SWORD CONFIRM: SICKLE STORM", true);
            }
        }
    }
    if (comboLive && selfPlan && selfBlockstun == 0 && selfHP > 0 && enemyHP > 0) {
        const auto useGroundEnder = [&](const FighterMove& from, const FighterMove& ender, int minFrame) {
            st.confirmEnder.starter = from.state;
            st.confirmEnder.finisher = ender.state;
            st.confirmEnder.steps = {{ender.state, "N", ender.dir, ender.button, minFrame}};
            st.activeCombo = &st.confirmEnder;
            st.comboStepIdx = 0;
            st.comboLastHitCount = enemyHitCount;
            st.comboLastHitAction = selfStateChange;
            for (auto& v : st.stepPressDx) v = -1;
        };
        const bool isJumpPre = StartsWithA(selfAct, "CmnActJumpPre");
        const bool isAirborneJump =
            (StartsWithA(selfAct, "CmnActJump") && !isJumpPre && !StartsWithA(selfAct, "CmnActJumpLanding")) ||
            StartsWithA(selfAct, "CmnActAirJump");
        const bool neutralTakeoff = selfY > 0 && EqualsA(selfAct, "_NEUTRAL");

        // Post-Rapid-Cancel the route legitimately passes through neutral:
        // the RC step itself completes on entering neutral, and the follow-up
        // attack is pressed from there. Neither moment may clear the route.
        // (Micro-dash steps get the same exemption for their degraded path.)
        const bool rcStepPending = st.activeCombo &&
            ((st.comboStepIdx < st.activeCombo->steps.size() &&
              (st.activeCombo->steps[st.comboStepIdx].motion == "RC" ||
               st.activeCombo->steps[st.comboStepIdx].motion == "LK" ||
               st.activeCombo->steps[st.comboStepIdx].motion == "66" ||
               st.activeCombo->steps[st.comboStepIdx].motion == "OD" ||
               FighterPlan::IsPuppetStepState(st.activeCombo->steps[st.comboStepIdx].state))) ||
             (st.comboStepIdx > 0 && st.comboStepIdx <= st.activeCombo->steps.size() &&
              (st.activeCombo->steps[st.comboStepIdx - 1].motion == "RC" ||
               st.activeCombo->steps[st.comboStepIdx - 1].motion == "LK" ||
               st.activeCombo->steps[st.comboStepIdx - 1].motion == "66" ||
               st.activeCombo->steps[st.comboStepIdx - 1].motion == "OD" ||
               FighterPlan::IsPuppetStepState(st.activeCombo->steps[st.comboStepIdx - 1].state))));
        // Landing follow-ups pass through neutral idle on touchdown (the
        // route continues grounded from there), so they get the same
        // clear exemption as RC/dash/OD/puppet steps. The exemption also
        // covers the frame where the air move has just ended but the
        // step index has not advanced past it yet (next step lands).
        bool landingStepPending = false;
        if (st.activeCombo && st.comboStepIdx > 0 && st.comboStepIdx < st.activeCombo->steps.size()) {
            const FighterMove* curMove = selfPlan->Move(st.activeCombo->steps[st.comboStepIdx].state.c_str());
            const FighterMove* prevMove = selfPlan->Move(st.activeCombo->steps[st.comboStepIdx - 1].state.c_str());
            landingStepPending = curMove && !curMove->isAir && prevMove && prevMove->isAir;
            if (!landingStepPending && curMove && curMove->isAir && st.comboStepIdx + 1 < st.activeCombo->steps.size()) {
                const FighterMove* nextMove = selfPlan->Move(st.activeCombo->steps[st.comboStepIdx + 1].state.c_str());
                landingStepPending = nextMove && !nextMove->isAir;
            }
        }
        if (st.activeCombo && IsSelfNeutralIdle(selfAct) && !rcStepPending && !landingStepPending) {
            ClearActiveCombo(st);
            if (st.macroIsCombo) ClearMacro(st);
        }

        // A confirmed starter begins a fresh route selected with lethal & Active-Flow meter awareness.
        if (!st.activeCombo && st.startedGrounded && selfMove && st.confirmedThisAction) {
            int target = st.startedVsAir ? 2 : static_cast<int>(st.startedVsCrouch);
            if (target == 1 && selfMove->whiffsCrouching) target = 0;
            const bool counterHit = EnemyCounterableAtConfirm(enemyPlan, prevFrameEnemyAct, prevFrameEnemyActTime);
            const bool puppetReadyNow = SelfPuppetReady(self, enemyX);
            // confirmDistance is contact-time separation; SelectCombo's
            // contact gate ranges over the activation spacing it could
            // have come from (contact .. contact + starter fwdMove).
            st.activeCombo = selfPlan->SelectCombo(
                selfMove->state, target, selfHeat, enemyHP, flowActive,
                puppetReadyNow, burstReady, counterHit, opponentCornered, st.confirmDistance, wallGap, selfLowHP);
            if (!st.activeCombo && !replayOwnsSlot && selfY == 0 && enemyY == 0 &&
                selfMove->lastActive > 0 && selfActionTime <= selfMove->lastActive && !IsEnemyKnockedDownOrWaking(enemyAct)) {
                if (const auto* ender = selfPlan->HitCancelEnder(*selfMove, dx, enemyHitstun,
                        st.startedVsCrouch || IsEnemyCrouching(enemyAct))) {
                    useGroundEnder(*selfMove, *ender, (std::max)(1, selfMove->startup - 1));
                }
            }
            // Training replay: play the exact route the checker queued
            // (when the confirm actually matches it) instead of the
            // tactical pick, so the user sees that route's real behavior.
            if (replayOwnsSlot && !g_replayControl.paused &&
                st.replayDesired && st.replayDesired->starter == selfMove->state &&
                st.replayDesired->target == target && st.replayDesired->heat * 100 <= selfHeat &&
                (!st.replayDesired->counter || counterHit) &&
                (!st.replayDesired->corner || opponentCornered) &&
                st.replayDesired->FitsContactRange(st.confirmDistance, selfMove->fwdMove, wallGap) &&
                (!st.replayDesired->minerva || puppetReadyNow) &&
                ReplayRouteAffordable(*st.replayDesired, selfHeat, availableBurst, puppetReadyNow)) {
                st.activeCombo = st.replayDesired;
            }
            // Replay Minerva attempt confirmed without Minerva in position:
            // abort cleanly (same rationale as CH/corner aborts).
            if (replayOwnsSlot && st.replaySentStarter && st.replayDesired &&
                st.replayDesired->minerva && !puppetReadyNow &&
                st.replayDesired->starter == selfMove->state) {
                st.activeCombo = nullptr;
                st.replaySentStarter = false;
                st.replayDesired = nullptr;
                strncpy_s(st.replayOutcome, "minerva route skipped (not ready)", _TRUNCATE);
                st.replayCooldown = 30;
            }
            // Replay corner attempt confirmed away from the wall: abort
            // cleanly (same rationale as the CH abort below).
            if (replayOwnsSlot && st.replaySentStarter && st.replayDesired &&
                st.replayDesired->corner && !opponentCornered &&
                st.replayDesired->starter == selfMove->state) {
                st.activeCombo = nullptr;
                st.replaySentStarter = false;
                st.replayDesired = nullptr;
                strncpy_s(st.replayOutcome, "corner route skipped (opponent not cornered)", _TRUNCATE);
                st.replayCooldown = 30;
            }
            // Replay CH attempt confirmed without the latch: abort cleanly
            // instead of letting the tactical pick play a lookalike route
            // (which reads as "doing a CH combo without a counter hit").
            if (replayOwnsSlot && st.replaySentStarter && st.replayDesired &&
                st.replayDesired->counter && !counterHit &&
                st.replayDesired->starter == selfMove->state) {
                st.activeCombo = nullptr;
                st.replaySentStarter = false;
                st.replayDesired = nullptr;
                strncpy_s(st.replayOutcome, "CH route skipped (no counter hit)", _TRUNCATE);
                st.replayCooldown = 30;
            }
            if (replayOwnsSlot && st.replaySentStarter && st.replayDesired &&
                st.replayDesired->starter == selfMove->state && st.activeCombo != st.replayDesired) {
                // The starter hit, but the queued conversion no longer fits
                // its position, posture or resources. This wasn't a whiff.
                st.replayPlaying = st.replayDesired;
                st.replayPlayingSkipped = true;
                st.replayLastStepIdx = 0;
                st.replayContactDistance = st.confirmDistance;
                st.replaySentStarter = false;
                st.activeCombo = nullptr;
            }
            if (replayOwnsSlot && st.replaySentStarter && st.activeCombo && st.activeCombo != st.replayDesired) {
                // A different move or posture confirmed. It cannot verify
                // the queued attempt, even if it has a playable route.
                st.activeCombo = nullptr;
                st.replaySentStarter = false;
                st.replayDesired = nullptr;
                st.replayCooldown = 30;
                strncpy_s(st.replayOutcome, "skipped (different starter or target)", _TRUNCATE);
            }
            if (replayOwnsSlot && st.replaySentStarter && st.activeCombo) {
                st.replayPlaying = st.activeCombo;
                st.replayPlayingSkipped = false;
                st.replayContactDistance = st.confirmDistance;
                st.replayLastStepIdx = 0;
                st.replaySentStarter = false;
                st.replayWaitFrames = 0;
            }
            if (st.activeCombo) {
                st.comboStepIdx = 0;
                st.comboLastHitCount = enemyHitCount;
                st.comboLastHitAction = selfStateChange;
                st.comboLastPuppetAction = -1;
                st.comboDealtDamage = (st.activeCombo->stepDamage.size() > 1) ? st.activeCombo->stepDamage[0] : st.activeCombo->damage;
                st.lastStepFiredAct[0] = '\0';
                st.lastStepFiredTick = 0;
                for (auto& v : st.stepPressDx) v = -1;
                ClearMacro(st);
            }
        }

        if (st.activeCombo) {
            // A move can change reaction on a later hit (Ragna 6C launches
            // on hit two). Wait for hit credit in that window; reaching the
            // animation frame with only the first hit's credit is not enough.
            if (st.confirmedThisAction && !finalContact) {
                return finishOverride(ComboChargePending(st) ? 2 : 5, "COMBO WAIT FINAL HIT");
            }
            while (st.comboStepIdx < st.activeCombo->steps.size()) {
                const ComboStep& cur = st.activeCombo->steps[st.comboStepIdx];
                const bool curIsJump = (cur.motion == "J" || cur.motion == "HJ");
                bool reached;
                if (FighterPlan::IsPuppetStepState(cur.state)) {
                    reached = stepHit(cur);
                    if (reached) {
                        st.comboLastHitCount = enemyHitCount;
                        st.comboLastPuppetAction = selfChildStateChange;
                    } else if (selfChildStateChange != st.comboLastPuppetAction && EqualsA(selfChildAct, cur.state.c_str())) {
                        return finishOverride(5, "COMBO WAIT PUPPET HIT");
                    } else if (strstr(selfChildAct, "Die")) {
                        ClearActiveCombo(st);
                        ClearMacro(st);
                        return finishBbScript(true, "NATIVE COMBO");
                    }
                } else if (cur.motion == "LK") {
                    // Resume only in the neutral state that the next attack needs.
                    const auto* next = st.comboStepIdx + 1 < st.activeCombo->steps.size()
                        ? selfPlan->Move(st.activeCombo->steps[st.comboStepIdx + 1].state.c_str()) : nullptr;
                    reached = next && next->isAir ? isAirborneJump && selfY > 0
                                                 : selfY == 0 && IsSelfNeutralIdle(selfAct);
                } else if (cur.motion == "66" && st.comboStepIdx > 0 &&
                           (st.activeCombo->steps[st.comboStepIdx - 1].motion == "LK" ||
                            st.activeCombo->steps[st.comboStepIdx - 1].motion == "RC")) {
                    // A run after recovery (link) or from neutral after a
                    // Rapid Cancel starts from neutral. Leaving the
                    // previous attack or taking a walk step is not a dash.
                    reached = running && selfY == 0;
                } else if (cur.motion == "RC" || cur.motion == "66" || cur.motion == "OD") {
                    // The RC completes when the cancelled move's action ends
                    // (the game returns the character to neutral); the
                    // micro-dash completes when the pre-dash move's action
                    // ends (the game is now dashing).
                    const std::string& prevState = st.comboStepIdx > 0
                        ? st.activeCombo->steps[st.comboStepIdx - 1].state
                        : st.activeCombo->starter;
                    reached = !ComboStateMatches(selfAct, prevState);
                    if (cur.motion == "OD" && reached && !selfODActive && !odAnimation) {
                        // Returning to neutral is not proof that OD activated.
                        ClearActiveCombo(st);
                        ClearMacro(st);
                        return replayOwnsSlot ? finishOverride(5, "COMBO OD MISSED") : finishBbScript(true, "NATIVE COMBO");
                    }
                } else if (curIsJump) {
                    // The _NEUTRAL takeoff report only completes the first
                    // jump of a route; later jumps need a real jump action.
                    bool firstJump = true;
                    for (size_t j = 0; j < st.comboStepIdx; ++j) {
                        const auto& prior = st.activeCombo->steps[j];
                        if (prior.motion == "J" || prior.motion == "HJ") { firstJump = false; break; }
                    }
                    reached = selfY > 0 && (isAirborneJump ||
                        (neutralTakeoff && st.lastStepFiredAct[0] && firstJump));
                } else {
                    reached = stepHit(cur);
                    if (reached) {
                        st.comboLastHitCount = enemyHitCount;
                        st.comboLastHitAction = selfStateChange;
                    } else if (selfStateChange != st.comboLastHitAction && ComboStateMatches(selfAct, cur.state)) {
                        // Already entered the attack. Don't re-press it, spend
                        // RC/OD, or count the finisher until a new hit registers.
                        return finishOverride(ComboChargePending(st) ? 2 : 5, "COMBO WAIT HIT");
                    }
                }
                if (!reached) break;
                st.comboStepIdx++;
                if (st.replayPlaying && st.activeCombo == st.replayPlaying) {
                    st.replayLastStepIdx = st.comboStepIdx;
                }
                if (st.comboStepIdx < st.activeCombo->stepDamage.size()) {
                    st.comboDealtDamage += st.activeCombo->stepDamage[st.comboStepIdx];
                }
                st.lastStepFiredAct[0] = '\0';
                if (st.macroIsCombo) ClearMacro(st);
            }

            if (st.comboStepIdx < st.activeCombo->steps.size()) {
                const ComboStep& step = st.activeCombo->steps[st.comboStepIdx];
                const bool stepIsJump = (step.motion == "J" || step.motion == "HJ");
                if (stepIsJump && isJumpPre) {
                    if (st.macroIsCombo) ClearMacro(st);
                    return finishOverride(5, "COMBO JUMP SYNC");
                }
                if (st.macroIsCombo && st.macroIdx < st.macroLen) {
                    return finishOverride(st.macroSteps[st.macroIdx++], "COMBO MOTION");
                }

                if (step.motion == "OD") {
                    // Hold the Overdrive activation press (A+B+C+D) from the
                    // first recovery frame until the game leaves the current
                    // move's action (entered the OD pose / next action).
                    const std::string& prevState = st.comboStepIdx > 0
                        ? st.activeCombo->steps[st.comboStepIdx - 1].state
                        : st.activeCombo->starter;
                    if (burstReady && ComboStateMatches(selfAct, prevState) && selfBlockstun == 0 &&
                        selfHitstop == 0 && selfActionTime >= step.minFrame) {
                        return finishOverride(static_cast<uint16_t>(5 | kBtnBurstOD), "COMBO OVERDRIVE");
                    }
                    return finishOverride(5, "COMBO OD SYNC");
                }

                if (step.motion == "RC") {
                    // Hold the Rapid Cancel press (A+B+C) from the first
                    // recovery frame until the game leaves the cancelled
                    // move's action. Waiting out hitstop keeps the press on
                    // real recovery frames instead of relying on buffering.
                    const std::string& prevState = st.comboStepIdx > 0
                        ? st.activeCombo->steps[st.comboStepIdx - 1].state
                        : st.activeCombo->starter;
                    if (ComboStateMatches(selfAct, prevState) && selfBlockstun == 0 &&
                        selfHitstop == 0 && selfActionTime >= step.minFrame) {
                        return finishOverride(static_cast<uint16_t>(5 | kBtnA | kBtnB | kBtnC), "COMBO RAPID CANCEL");
                    }
                    return finishOverride(5, "COMBO RC SYNC");
                }

                if (step.motion == "LK") {
                    // Link: hold neutral until the previous move recovers; the
                    // step completes when its action ends (see above).
                    return finishOverride(5, "COMBO LINK WAIT");
                }

                // RC and recovery links continue from neutral; a dash
                // follow-up needs the run's attack-cancel frame.
                const bool afterRC = st.comboStepIdx > 0 &&
                    st.activeCombo->steps[st.comboStepIdx - 1].motion == "RC";
                const bool afterLink = st.comboStepIdx > 0 &&
                    st.activeCombo->steps[st.comboStepIdx - 1].motion == "LK";
                const bool afterDash = st.comboStepIdx > 0 &&
                    st.activeCombo->steps[st.comboStepIdx - 1].motion == "66";
                const bool afterRunLink = afterDash && st.comboStepIdx > 1 &&
                    st.activeCombo->steps[st.comboStepIdx - 2].motion == "LK";
                const bool prevIsPuppet = st.comboStepIdx > 0 &&
                    FighterPlan::IsPuppetStepState(st.activeCombo->steps[st.comboStepIdx - 1].state);
                const bool prevIsOD = st.comboStepIdx > 0 &&
                    st.activeCombo->steps[st.comboStepIdx - 1].motion == "OD";
                const FighterMove* stepMoveNow = selfPlan->Move(step.state.c_str());
                const FighterMove* prevStepMoveNow = st.comboStepIdx > 0
                    ? selfPlan->Move(st.activeCombo->steps[st.comboStepIdx - 1].state.c_str())
                    : nullptr;
                bool ready;
                if (FighterPlan::IsPuppetStepState(step.state)) {
                    // Puppet commands can be given from neutral (re-command
                    // after a previous puppet attack) as well as buffered
                    // during the main character's current move.
                    ready = (st.confirmedThisAction || IsSelfNeutralIdle(selfAct)) &&
                        selfHitstop <= 2 && selfActionTime >= step.minFrame;
                } else if (prevIsOD) {
                    // Buffered super input right after entering the OD pose:
                    // fire as soon as the pre-OD move's action has ended.
                    const std::string& preODState = st.comboStepIdx >= 2
                        ? st.activeCombo->steps[st.comboStepIdx - 2].state
                        : st.activeCombo->starter;
                    ready = !EqualsA(selfAct, preODState.c_str());
                } else if (prevIsPuppet) {
                    // Main-character follow-up after a puppet hit: press as
                    // soon as the main character is actionable again.
                    ready = IsSelfNeutralIdle(selfAct) || selfY > 0;
                } else if (stepMoveNow && !stepMoveNow->isAir && prevStepMoveNow && prevStepMoveNow->isAir) {
                    // Grounded follow-up after an air segment: the verifier
                    // charged the fall time plus the air move's remaining
                    // recovery, so press only once landed and actionable;
                    // while still falling, sync-wait (route stays live).
                    ready = selfY == 0 && IsSelfNeutralIdle(selfAct) && selfHitstop <= 2;
                } else if (step.motion == "66") {
                    // Three input samples (6, release, 6): finish the tap
                    // near the end of hitstop, as for an attack motion.
                    // From neutral (after a link or an RC) there is no
                    // confirmed hit to buffer against: press from idle.
                    ready = (afterLink || afterRC)
                        ? selfY == 0 && IsSelfNeutralIdle(selfAct) && selfHitstop == 0
                        : st.confirmedThisAction && selfHitstop <= 4 &&
                          selfActionTime >= step.minFrame;
                } else if (afterLink) {
                    ready = stepMoveNow && (stepMoveNow->isAir ? isAirborneJump && selfY > 0
                                                             : selfY == 0 && IsSelfNeutralIdle(selfAct));
                } else if (afterRC) {
                    ready = IsSelfNeutralIdle(selfAct) || selfY > 0;
                } else if (afterDash) {
                    // Keep the run held until the verifier's attack frame.
                    // Releasing forward here would start a run skid.
                    if (running && selfActionTime < 8) {
                        return finishOverride(RelDir(6, facingRight), "COMBO DASH ADVANCE");
                    }
                    ready = (running && selfActionTime >= 8) || (!afterRunLink && IsSelfNeutralIdle(selfAct));
                } else {
                    // Put the button in the last two frames of hitstop. A
                    // six-direction super must start five samples earlier
                    // than a normal, especially on the last active frame.
                    const int lead = stepIsJump ? 0 : static_cast<int>(step.motion.size()) - 1 +
                        (step.motion == "22" && (st.lastInput & kDirMask) == 2 ? 1 : 0);
                    const bool afterJump = st.comboStepIdx > 0 &&
                        (st.activeCombo->steps[st.comboStepIdx - 1].motion == "J" ||
                         st.activeCombo->steps[st.comboStepIdx - 1].motion == "HJ");
                    bool firstJump = true;
                    if (afterJump) {
                        for (size_t j = 0; j + 1 < st.comboStepIdx; ++j) {
                            const auto& prior = st.activeCombo->steps[j];
                            if (prior.motion == "J" || prior.motion == "HJ") { firstJump = false; break; }
                        }
                    }
                    const bool jumpTakeoff = afterJump && neutralTakeoff && firstJump;
                    ready = isAirborneJump || jumpTakeoff
                        ? (selfY > 0 && (selfActionTime >= step.minFrame || (jumpTakeoff && step.minFrame == 1)))
                        : (!afterJump && st.confirmedThisAction && selfHitstop <= 2 + lead &&
                           selfActionTime >= step.minFrame);
                }
                if (!ready) {
                    return finishOverride(static_cast<uint16_t>(ComboChargePending(st) ? 2 : 5), "COMBO SYNC");
                }

                if (step.motion == "N") {
                    if (!replayOwnsSlot && st.activeCombo != &st.confirmEnder && selfY == 0 && enemyY == 0 &&
                        selfMove && stepMoveNow && st.confirmedThisAction && selfMove->lastActive > 0 &&
                        selfActionTime <= selfMove->lastActive && !IsEnemyKnockedDownOrWaking(enemyAct)) {
                        const auto* ender = selfPlan->GroundedConfirmEnder(*st.activeCombo, st.comboStepIdx,
                            *selfMove, *stepMoveNow, dx, enemyHitstun, st.startedVsCrouch || IsEnemyCrouching(enemyAct), wallGap);
                        if (ender) {
                            // Keep tracking the replacement until it actually hits.
                            // Training Replay always attempts its exact queued route.
                            useGroundEnder(*selfMove, *ender, step.minFrame);
                            if (st.comboStepIdx < 32) st.stepPressDx[st.comboStepIdx] = dx;
                            return finishOverride(PulseButton(st, RelDir(ender->dir, facingRight), ender->button), "COMBO REACHABLE ENDER");
                        }
                    }
                    if (st.comboStepIdx < 32) st.stepPressDx[st.comboStepIdx] = dx;
                    return finishOverride(
                        PulseButton(st, RelDir(step.dir, facingRight), static_cast<uint16_t>(step.button)),
                        "COMBO STEP");
                }
                if (strcmp(st.lastStepFiredAct, selfAct) != 0 || st.frameTick - st.lastStepFiredTick >= 9) {
                    if (QueueComboMotion(st, facingRight, step)) {
                        strncpy_s(st.lastStepFiredAct, selfAct, _TRUNCATE);
                        st.lastStepFiredTick = st.frameTick;
                        if (st.comboStepIdx < 32) st.stepPressDx[st.comboStepIdx] = dx;
                        return finishOverride(st.macroSteps[st.macroIdx++], "COMBO MOTION");
                    }
                }
                return finishOverride(static_cast<uint16_t>(ComboChargePending(st) ? 2 : 5), "COMBO SYNC");
            }

            if (!IsSelfNeutralIdle(selfAct)) {
                return finishOverride(5, "COMBO FINISH");
            }
        }
    }

    // -------------------------------------------------------------------------
    // TRAINING COMBO REPLAY: drive this slot through queued route attempts
    // (approach -> starter -> confirmed route -> outcome) so the user can
    // watch verified routes play out in training. The combo-execution
    // block above owns playback while a route is active; this driver owns
    // everything between attempts. Training + modded CPU slot only.
    // -------------------------------------------------------------------------
    if (replayOwnsSlot && selfPlan && !selfPlan->combos.empty()) {
        const int replayTotal = static_cast<int>(selfPlan->combos.size());
        const auto publishReplay = [&](const char* status) {
            g_replayControl.active = true;
            strncpy_s(g_replayControl.charAbbr, selfAbbr, 4);
            g_replayControl.routeIndex = st.replayDesiredIdx;
            g_replayControl.routeTotal = replayTotal;
            strncpy_s(g_replayControl.routeDesc, st.replayRouteDesc, _TRUNCATE);
            strncpy_s(g_replayControl.status, status, _TRUNCATE);
            strncpy_s(g_replayControl.outcome, st.replayOutcome, _TRUNCATE);
            g_replayControl.completed = st.replayCompleted;
            g_replayControl.dropped = st.replayDropped;
            g_replayControl.whiffed = st.replayWhiffed;
            g_replayControl.skipped = st.replaySkipped;
        };
        char statusBuf[96];

        // Overlay transport: abort the current attempt immediately.
        if (g_replayControl.requestRestart > 0 || g_replayControl.requestNext > 0 || g_replayControl.requestPrev > 0) {
            const int reqNext = g_replayControl.requestNext;
            const int reqPrev = g_replayControl.requestPrev;
            g_replayControl.requestRestart = 0;
            g_replayControl.requestNext = 0;
            g_replayControl.requestPrev = 0;
            ClearActiveCombo(st);
            ClearMacro(st);
            st.replayPlaying = nullptr;
            st.replayPlayingSkipped = false;
            st.replayDesired = nullptr;
            st.replaySentStarter = false;
            st.replayWaitFrames = 0;
            if (reqNext > 0) {
                st.replayNextIdx = st.replayDesiredIdx >= 0 ? st.replayDesiredIdx + 1 : st.replayNextIdx + 1;
                if (st.replayNextIdx >= replayTotal) st.replayNextIdx = 0;
            } else if (reqPrev > 0) {
                st.replayNextIdx = st.replayDesiredIdx > 0 ? st.replayDesiredIdx - 1 : 0;
            } else {
                st.replayDesiredIdx = -1;
                st.replayNextIdx = 0;
            }
            st.replayCooldown = 15;
        }

        // Outcome tracking for the route that was playing.
        if (st.replayPlaying) {
            if (st.activeCombo == st.replayPlaying) {
                st.replayLastStepIdx = st.comboStepIdx;
                sprintf_s(statusBuf, "playing step %zu/%zu", st.comboStepIdx, st.replayPlaying->steps.size());
                publishReplay(statusBuf);
                return finishOverride(5, "REPLAY PLAYING");
            }
            if (st.replayLastStepIdx >= st.replayPlaying->steps.size()) {
                st.replayCompleted++;
                sprintf_s(st.replayOutcome, "COMPLETED (%d planned dmg)", st.replayPlaying->damage);
            } else if (st.replayPlayingSkipped) {
                // The starter hit, but position/resources refused the queued
                // conversion at confirm. Not a mid-route drop.
                st.replaySkipped++;
                sprintf_s(st.replayOutcome, "SKIPPED (contact dx=%d, route %d..%d)", st.replayContactDistance,
                          st.replayPlaying->minContact, st.replayPlaying->maxContact);
                if (cfg.logEnabled) {
                    WriteLog(L"[ComboReplay] P%d %.4S %.32S: %S; self=%.32S opponent=%.32S startDx=%d confirmDx=%d stepDx=%d dx=%d y=%d/%d hits=%d stun=%d",
                             playerIndex + 1, selfAbbr, st.replayPlaying->starter.c_str(), st.replayOutcome,
                             selfAct, enemyAct, st.replayStartDistance, st.replayContactDistance, st.replayMissedStepDx, dx, selfY, enemyY, enemyHitCount, enemyHitstun);
                }
            } else {
                st.replayDropped++;
                const auto& missed = st.replayPlaying->steps[st.replayLastStepIdx];
                sprintf_s(st.replayOutcome, "DROPPED on %zu/%zu: %.32s", st.replayLastStepIdx + 1,
                          st.replayPlaying->steps.size(), missed.state.c_str());
                if (cfg.logEnabled) {
                    WriteLog(L"[ComboReplay] P%d %.4S %.32S: %S; self=%.32S opponent=%.32S startDx=%d confirmDx=%d stepDx=%d dx=%d y=%d/%d hits=%d stun=%d",
                             playerIndex + 1, selfAbbr, st.replayPlaying->starter.c_str(), st.replayOutcome,
                             selfAct, enemyAct, st.replayStartDistance, st.replayContactDistance, st.replayMissedStepDx, dx, selfY, enemyY, enemyHitCount, enemyHitstun);
                }
            }
            st.replayPlaying = nullptr;
            st.replayPlayingSkipped = false;
            st.replayDesired = nullptr;
            st.replayCooldown = 45;
        }

        // Starter sent but not confirmed yet (blocked / whiffed / dummy moved).
        bool replayFallthrough = false;
        if (st.replaySentStarter) {
            if (st.replayDesired && ComboStateMatches(selfAct, st.replayDesired->starter)) st.replaySawStarter = true;
            const bool blocked = st.replaySawStarter && st.pressureHitBlocked && enemyBlockstun > 0;
            const auto* starter = st.replayDesired ? selfPlan->Move(st.replayDesired->starter.c_str()) : nullptr;
            const bool recoveredMiss = st.replaySawStarter && starter && !starter->isProj && !st.replayDesired->minerva &&
                IsSelfNeutralIdle(selfAct) && selfY == 0 && enemyHitCount == 0 && enemyHitstun == 0;
            if (st.macroIsAttack && st.macroIdx < st.macroLen) {
                replayFallthrough = true; // motion-macro starter still playing out below
            } else if (blocked || recoveredMiss || ++st.replayWaitFrames > 110) {
                st.replayWhiffed++;
                const char* reason = blocked ? "blocked" : st.replaySawStarter ? "missed" : "starter not entered";
                sprintf_s(st.replayOutcome, "NO CONFIRM (%s)", reason);
                if (cfg.logEnabled && st.replayDesired) {
                    WriteLog(L"[ComboReplay] P%d %.4S %.32S: %S; startDx=%d endDx=%d self=%.32S opponent=%.32S",
                             playerIndex + 1, selfAbbr, st.replayDesired->starter.c_str(), st.replayOutcome,
                             st.replayStartDistance, dx, selfAct, enemyAct);
                }
                st.replaySentStarter = false;
                st.replayDesired = nullptr;
                st.replayCooldown = 30;
            } else {
                publishReplay("waiting for confirm");
                return finishOverride(5, "REPLAY WAIT CONFIRM");
            }
        }

        if (!replayFallthrough) {
            if (g_replayControl.paused) {
                publishReplay("paused");
                return finishOverride(5, "REPLAY PAUSED");
            }
            if (st.replayCooldown > 0) {
                st.replayCooldown--;
                publishReplay(st.replayOutcome[0] ? st.replayOutcome : "cooldown");
                return finishOverride(5, "REPLAY COOLDOWN");
            }
            const bool selfReady = selfY == 0 && selfBlockstun == 0 && selfHitstun == 0 && selfHitstop == 0 &&
                (IsSelfNeutralIdle(selfAct) || (whiffRecovery && (running || IsSelfGroundedActionable(selfAct))));
            const bool neutralTarget = !rawEnemyAttack && ((IsSelfNeutralIdle(enemyAct) && !backingAway) ||
                (enemyY > 0 && StartsWithA(enemyAct, "CmnActJump") && !IsEnemyKnockedDownOrWaking(enemyAct)));
            const bool interruptWindow = !cpuVsCpuActive && enemyMove && !enemyMove->isInvuln && enemyAttackAction &&
                !st.enemyHitboxSeen && !enemyHitboxes && st.enemyMoveFrame < enemyMove->startup;
            const bool usableTarget = enemyHitstun == 0 && enemyBlockstun == 0 && enemyHitstop == 0 && !avoidStrike &&
                !enemyInSuperOrFlash && !enemyProjectileThreat && (neutralTarget || whiffRecovery || interruptWindow);
            if (selfReady && usableTarget && selfHP > 0 && enemyHP > 0) {
                const int posture = (enemyY > 0) ? 2 : (IsEnemyCrouching(enemyAct) ? 1 : 0);
                const bool puppetReadyNow = SelfPuppetReady(self, enemyX);
                const GeneratedCombo* picked = nullptr;
                const FighterMove* starterMove = nullptr;
                int low = 0, high = 0;
                int64_t spacing = dx, walkNeeded = 0;
                int pickedIdx = -1;
                for (int i = 0; i < replayTotal; ++i) {
                    int idx = st.replayNextIdx + i;
                    if (idx >= replayTotal) {
                        if (!g_replayControl.loop) break;
                        idx -= replayTotal;
                    }
                    const GeneratedCombo& c = selfPlan->combos[idx];
                    if (c.target != posture) continue;
                    if (wallGap < c.minWallRoom) continue;
                    if (c.counter != interruptWindow) continue;
                    if (c.corner && !opponentCornered) continue;
                    if (c.minerva && !puppetReadyNow) continue;
                    if (!ReplayRouteAffordable(c, selfHeat, availableBurst, puppetReadyNow)) continue;
                    const auto* m = selfPlan->Move(c.starter.c_str());
                    if (!m || (posture == 1 && m->whiffsCrouching)) continue;
                    const int lo = (std::max)(m->nearReach, c.minContact);
                    // Legacy plans have no verified interval; use the old nominal approach distance.
                    const int hi = c.maxContact ? (std::min)(m->reach, c.maxContact - (c.corner ? wallGap : 0))
                                                : (std::min)(m->reach, (std::max)(lo, (std::min)(120000, m->reach * 3 / 4)));
                    if (lo > hi || (c.corner && c.maxContact && c.nominalContact > hi)) continue;
                    const int startup = m->FramesToContact(st.lastInput);
                    if (posture == 2 && (enemyY > m->reachY || enemyY + int64_t(enemyVelY) * startup > m->reachY ||
                                         enemyY + int64_t(enemyVelY) * startup <= 0)) continue;
                    const bool opening = whiffRecovery || interruptWindow;
                    const int64_t atHit = opening || EqualsA(enemyAct, "CmnActFWalk") || posture == 2 ? contactDistanceFor(*m) : dx;
                    const int64_t position = dx < lo || dx > hi ? dx : atHit;
                    const int64_t walk = (std::max<int64_t>)({0, lo - position, position - hi});
                    if (opening) {
                        const int deadline = whiffRecovery ? window : enemyMove->startup - st.enemyMoveFrame - 1;
                        // A repositioning input takes at least one sample. Recheck
                        // the distance and deadline after each step; never spend
                        // the movement frame and the attack frame twice.
                        if (startup + (walk != 0) > deadline) continue;
                        if (picked && (walk > walkNeeded || (walk == walkNeeded && c.damage <= picked->damage))) continue;
                    } else if (picked && hi <= high) continue;
                    picked = &c;
                    starterMove = m;
                    low = lo;
                    high = hi;
                    spacing = position;
                    walkNeeded = walk;
                    pickedIdx = idx;
                    // With a still human dummy, preserve the requested route order.
                    // Against a live CPU, space for a reachable starter and pick a
                    // conversion only after its recovery window is known.
                    if (!cpuVsCpuActive && (!opening || walk == 0)) break;
                }
                if (picked) {
                    if (picked != st.replayDesired) {
                        st.replayDesired = picked;
                        st.replayDesiredIdx = pickedIdx;
                        st.replayBestGap = -1;
                        st.replayStalledFrames = 0;
                        ReplayDescribeRoute(st.replayRouteDesc, sizeof(st.replayRouteDesc), *picked);
                    }
                    if (walkNeeded > 0) {
                        // Collision or a moving dummy can make a narrow band
                        // unreachable. Try another recording rather than swing
                        // from outside the band or walk against the pushbox forever.
                        if (st.replayBestGap < 0 || walkNeeded < st.replayBestGap) {
                            st.replayBestGap = walkNeeded;
                            st.replayStalledFrames = 0;
                        } else if (++st.replayStalledFrames >= 30) {
                            st.replayDesired = nullptr;
                            st.replayNextIdx = pickedIdx + 1;
                            publishReplay("could not reach starter range; repositioning");
                            return finishOverride(5, "REPLAY RESET SPACING");
                        }
                        sprintf_s(statusBuf, "spacing: dx=%d, need %d..%d", dx, low, high);
                        publishReplay(statusBuf);
                        return finishOverride(spacing > high ? fwdStand : backStand, spacing > high ? "REPLAY APPROACH" : "REPLAY BACK UP");
                    }
                    st.replayBestGap = -1;
                    st.replayStalledFrames = 0;
                    if ((dx && facingRight != enemyOnRight) || (cpuVsCpuActive && !whiffRecovery)) {
                        sprintf_s(statusBuf, "in range %d..%d; waiting for %s", low, high,
                                  facingRight != enemyOnRight ? "turnaround" : "a whiff");
                        publishReplay(statusBuf);
                        return finishOverride(5, "REPLAY WAIT OPENING");
                    }
                    // This input starts an attack from neutral. Only the
                    // follow-ups belong to a confirmed combo; the starter's
                    // motion must survive frames with no opponent hitstun.
                    const auto input = execMove(starterMove, 0, "REPLAY STARTER");
                    st.replaySentStarter = starterMove->motion != "N" || (input & starterMove->button) != 0;
                    if (st.replaySentStarter) {
                        st.replayNextIdx = pickedIdx + 1;
                        st.replayStartDistance = dx;
                        st.replaySawStarter = false;
                        st.replayMissedStepDx = -1;
                    }
                    st.replayWaitFrames = 0;
                    publishReplay(st.replaySentStarter ? "starter sent" : "releasing starter button");
                    return input;
                }
            }
            if (enemyAttacking || selfBlockstun > 0) {
                publishReplay(whiffRecovery ? "no route fits this recovery" : "waiting for recovery");
                const bool stand = selfY > 0 || MustStandGuard(enemy, enemyMove, enemyChildOverhead);
                return finishOverride((stand ? backStand : backCrouch) | (selfY > 0 && hasAnyBarrier ? kBtnBarrier : 0), "REPLAY GUARD");
            }
            sprintf_s(statusBuf, "waiting for usable target (dx=%d height=%d)", dx, enemyY);
            publishReplay(statusBuf);
            return finishOverride(5, "REPLAY WAIT");
        }
    } else if (g_replayControl.active) {
        g_replayControl.active = false;
    }

    // -------------------------------------------------------------------------
    // 4. ACTIVE MACRO & STATE-DRIVEN INSTANT AIR DASH (IAD) PLAYBACK
    // -------------------------------------------------------------------------
    if (st.macroIdx < st.macroLen) {
        const int32_t dashAbortRange = (enemyTrueReach > 0) ? (enemyTrueReach + 55000) : 320000;
        const bool abortAttackMacro = st.macroIsAttack && (selfBlockstun > 0 || selfHitstun > 0 ||
            (selfY > 0) != st.macroStartedInAir || enemyInSuperOrFlash || enemyProjectileThreat ||
            (enemyHitboxes > 0 && !beyondNormal && dx < dashAbortRange));
        const bool abortNeutral = !st.macroIsCombo && !st.macroIsAttack &&
            (selfY > 0 || StartsWithA(selfAct, "CmnActJump") || enemyInSuperOrFlash || enemyProjectileThreat ||
             (enemyAttacking && !beyondNormal && !enemyInRecoveryAfterHitbox &&
              (enemyHitboxes > 0 || dx < dashAbortRange)));
        if (abortAttackMacro || abortNeutral) {
            ClearMacro(st);
        } else if (st.macroIsCombo && selfHitstop > 1) {
            return finishOverride(st.macroSteps[st.macroIdx], "COMBO DASH (HITSTOP)");
        } else {
            return finishOverride(st.macroSteps[st.macroIdx++],
                                  st.macroIsCombo ? "COMBO DASH" : (st.macroIsAttack ? "SPECIAL MOTION" : "DASH IN"));
        }
    }

    const bool startupImminent = !enemyMove || enemyMove->startup <= 0 ||
        st.enemyMoveFrame >= enemyMove->startup - 5 || selfBlockstun > 0;
    if (st.iadFrames > 0) {
        // Only exempt the projectile startup that prompted this jump. A new
        // move, imminent hit, or active projectile still calls for defense.
        const bool jumpingOverStartup = st.iadProjectileState >= 0 && st.iadProjectileState == enemyStateChange &&
            enemyMove && enemyMove->isProj && !startupImminent && !st.enemyHitboxSeen && !enemyHitboxes;
        if (selfBlockstun > 0 || selfHitstun > 0 || enemyInSuperOrFlash || enemyProjectileThreat ||
            (enemyAttacking && !beyondNormal && dx < 310000 && !jumpingOverStartup)) {
            st.iadFrames = 0;
        } else {
            st.iadFrames--;
            if (selfY == 0) {
                return finishOverride(RelDir(9, enemyOnRight), "IAD PREJUMP");
            }
            st.iadFrames = 0;
            if (!StartsWithA(selfAct, "CmnActAirFDash")) {
                QueueDash(st, enemyOnRight, false);
                st.macroIsAttack = true;
                st.macroStartedInAir = true;
                return finishOverride(st.macroSteps[st.macroIdx++], "IAD AIR DASH");
            }
        }
    }

    if ((enemyHitstun > 0 || comboLive) && !opponentEscaped && selfBlockstun == 0 && enemyBlockstun == 0 && selfPlan) {
        st.brakeHoldFrames = 0;
        if (selfY == 0 && IsSelfGroundedActionable(selfAct) && enemyHitstun >= 5) {
            st.comboActionCount = 0;
            if (enemyY == 0) {
                int maxReach = 0;
                if (const auto* m = selfPlan->Starter(dx, enemyHitstun, st.startedVsCrouch, selfHeat, false, 0, &maxReach, false, 0, opponentCornered)) {
                    return finishOverride(PulseButton(st, RelDir(m->dir, facingRight), m->button), "COMBO PICKUP");
                }
                if (dx > maxReach && enemyHitstun >= 10 && !EqualsA(selfAbbr, "tg")) {
                    QueueDash(st, facingRight, true);
                    return finishOverride(st.macroSteps[st.macroIdx++], "COMBO DASH PICKUP");
                }
            }
            return finishBbScript(true, "NATIVE COMBO PICKUP");
        }

        if (!StartsWithA(selfAct, "CmnAct") && st.comboActionCount < kComboActionLimit && !HasComboAction(st, selfAct)) {
            strncpy_s(st.comboActions[st.comboActionCount++], selfAct, _TRUNCATE);
        }
        if (selfMove && selfMove->button && selfMove->motion == "N" && !st.confirmedThisAction) {
            return finishOverride(5, "WAIT HIT CONFIRM");
        }
        if (selfMove && selfMove->isAir && selfMove->button && selfMove->motion == "N" &&
            selfY > 0 && !st.activeCombo && st.confirmedThisAction) {
            const FighterMove* airLink = nullptr;
            int bestAirScore = -100000;
            for (const auto& name : selfMove->hitCancels) {
                const auto* next = selfPlan->Move(name.c_str());
                if (!next || !next->isAir || !next->button || next->motion != "N" ||
                    HasComboAction(st, name.c_str()) || dx > next->reach + 45000) continue;
                if (enemyY == 0 && next->startup > enemyHitstun + 2) continue;
                int score = (std::min)(next->damage, 1800) - next->startup * 12;
                if (ghostStyle) score += ghostStyle->TransitionBias(*selfMove, *next);
                if (score > bestAirScore) {
                    bestAirScore = score;
                    airLink = next;
                }
            }
            if (airLink) {
                if (selfHitstop > 2) return finishOverride(5, "AIR HITSTOP SYNC");
                return finishOverride(PulseButton(st, RelDir(airLink->dir, facingRight), airLink->button), "AIR HIT CANCEL");
            }
            // Finish air-to-air chains into a reachable meterless air special (e.g. Es j.623C)!
            if (enemyY > 30000) {
                const FighterMove* airSpec = nullptr;
                int bestSpecScore = -100000;
                for (const auto& name : selfMove->hitCancels) {
                    const auto* next = selfPlan->Move(name.c_str());
                    if (!next || !next->isAir || !next->button || next->motion == "N" || next->heat > 0 ||
                        next->damage <= 0 || HasComboAction(st, name.c_str()) || dx > next->reach + 45000) continue;
                    int score = next->damage + (next->isHKD ? 300 : 0) - next->startup * 10;
                    if (ghostStyle) score += ghostStyle->TransitionBias(*selfMove, *next);
                    if (score > bestSpecScore) {
                        bestSpecScore = score;
                        airSpec = next;
                    }
                }
                if (airSpec) {
                    const int lead = static_cast<int>(airSpec->motion.size()) - 1;
                    if (selfHitstop > 2 + lead) return finishOverride(5, "AIR HITSTOP SYNC");
                    return execMove(airSpec, 4, "AIR HIT CANCEL: SPECIAL", true);
                }
            }
        }
        if (selfMove && selfMove->button && selfMove->motion == "N" && selfY == 0 && enemyY == 0 && !st.activeCombo) {
            const FighterMove* link = nullptr;
            int bestScore = -100000;
            for (const auto& name : selfMove->hitCancels) {
                const auto* next = selfPlan->Move(name.c_str());
                const int64_t nextDx = next ? (std::max)(int64_t(0), int64_t(dx) - (std::max)(0, next->fwdMove)) : dx;
                if (!next || next->isAir || !next->button || next->motion != "N" || !next->InRange(nextDx) || HasComboAction(st, name.c_str())) continue;
                const auto* route = selfPlan->Combo(name, st.startedVsCrouch, selfHeat, false, opponentCornered);
                if (st.startedVsCrouch && next->whiffsCrouching && !route) continue;
                if (next->startup > enemyHitstun + 2) continue;
                int score = (route ? 1000 + route->damage / 4 : 0) + (std::min)(next->damage, 1800) / 8 - next->startup * 5;
                if (ghostStyle) score += ghostStyle->TransitionBias(*selfMove, *next);
                if (score > bestScore) {
                    bestScore = score;
                    link = next;
                }
            }
            if (link) {
                if (selfHitstop > 2) return finishOverride(5, "HITSTOP SYNC");
                return finishOverride(PulseButton(st, RelDir(link->dir, facingRight), link->button), "HIT CANCEL");
            }
            // Tip-range / overhead confirm fallback: cancel stray grounded hits (e.g. Es 5C at dx=350k,
            // 6A overhead, 3C sweep) into a verified reachable special or lethal 50-Heat super!
            if (const auto* spec = selfPlan->SpecialHitCancelEnder(
                    *selfMove, dx, enemyHitstun, st.startedVsCrouch || IsEnemyCrouching(enemyAct),
                    selfHeat, enemyHP, flowActive, st.lastInput)) {
                const int lead = static_cast<int>(spec->motion.size()) - 1;
                if (selfHitstop > 2 + lead) return finishOverride(5, "HITSTOP SYNC");
                return execMove(spec, 4, "HIT CANCEL: SPECIAL", true);
            }
        }
        return finishBbScript(true, "NATIVE COMBO");
    }

    // Fresh wakeup vs a committed, imminent grounded strike: answer with
    // the invulnerable reversal instead of sitting in guard. Gated to the
    // first actionable frames and to strikes whose startup ends soon, so
    // an empty/delayed bait (no committed strike) never draws the DP, and
    // a strike that is still far from active is handled by the interrupt
    // and guard sections below.
    if (!replayOwnsSlot && selfPlan && st.selfWakeupFrames >= 1 && st.selfWakeupFrames <= 4 &&
        selfY == 0 && enemyY == 0 && selfBlockstun == 0 && selfHitstop == 0 && enemyHitboxes == 0 &&
        !enemyInSuperOrFlash && !enemyProjectileThreat && !avoidStrike && !normalThrow &&
        IsSelfGroundedActionable(selfAct, selfBlockstun) && enemyAttackAction && enemyMove &&
        !enemyMove->isCmdThrow && !enemyMove->isProj && !enemyMove->isInvuln && enemyMove->startup > 0) {
        const int remaining = enemyMove->startup - st.enemyMoveFrame - 1;
        if (remaining >= 0 && remaining <= 14) {
            if (const auto* rev = selfPlan->Reversal(dx, selfHeat)) {
                if (rev->startup <= remaining + 8) {
                    ClearMacro(st);
                    st.iadFrames = 0;
                    st.shimmyFrames = 0;
                    return execMove(rev, 10, "WAKEUP REVERSAL");
                }
            } else if (burstReady && st.odCancelCooldown == 0 && dx <= 260000 &&
                       (selfCornered || (selfMaxHP > 0 && selfHP * 100 <= selfMaxHP * 70))) {
                // Frame-1 fully invulnerable raw Overdrive reversal for characters
                // without an available DP: freezes the meaty for a full punish!
                const auto input = PulseButton(st, 5, kBtnBurstOD);
                if (input != 5) {
                    ClearMacro(st);
                    st.iadFrames = 0;
                    st.shimmyFrames = 0;
                    st.odCancelCooldown = 45;
                }
                return finishOverride(input, "WAKEUP OVERDRIVE");
            }
        }
    }

    // -------------------------------------------------------------------------
    // 5. IRONCLAD CHIP/BLOCKSTUN DEFENSE, PUNISHES, INTERRUPTS & ANTI-AIRS
    // -------------------------------------------------------------------------
    const bool standGuardNeeded = (selfY > 0) || MustStandGuard(enemy, enemyMove, enemyChildOverhead);
    const uint16_t idealGuardDir = standGuardNeeded ? backStand : backCrouch;
    const uint16_t ibNeutralDir = standGuardNeeded ? 5 : 2;

    // Never Barrier-pushback a heavily unsafe non-cancellable move (-10 or worse),
    // EXCEPT when mandatory survival Barrier (chip-kill, super, guard crush, air-unblockable) applies.
    const bool enemyUnsafeOnBlock = enemyMove && enemyMove->onBlock != 999 && enemyMove->onBlock <= -10 &&
        enemyMove->blockCancels.empty();

    const bool airUnblockable = (selfY > 0) &&
        ((ReadI8(enemy, kOffAtkAirLevel) > 0) ||
         (enemyY == 0 && enemyAttackAction && (!enemyMove || enemyMove->isAirUnblock)) ||
         enemyInSuperOrFlash || enemyProjectileThreat);
    // Comprehensive BBCF chip-damage detection: live engine CanChipDamage (0x661) &
    // ChipPercentage (0x4CC), BBScript AttackDefaults (dealsChip), specials, Drives, projectiles, supers.
    const bool enemyMoveCanChip = (enemyAtkType >= 2) || enemyEngineCanChip || enemyInSuperOrFlash || enemyProjectileThreat ||
        (enemyMove && (enemyMove->dealsChip || enemyMove->motion != "N" || enemyMove->isProj || enemyMove->heat > 0 || enemyMove->button == kBtnD)) ||
        (enemyAttackAction && !StartsWithA(enemyAct, "NmlAtk") && !StartsWithA(enemyAct, "CmnAct"));
    // At <= 1000 HP any normal->special/Drive cancel can chip-kill on frame 1 of contact;
    // hold Barrier through any active threat or blockstun so chip can never sneak through.
    const bool criticalChipHP = (selfHP > 0 && selfHP <= 1000);
    const bool chipKillDanger = (selfHP > 0 && selfHP <= 1800 && enemyMoveCanChip) ||
        (criticalChipHP && (enemyAttacking || selfBlockstun > 0));
    const bool guardCrushThreat = StartsWithA(enemyAct, "NmlAtkGuardCrush") && (dx < 260000);
    const bool lowHpSuperDanger = enemyInSuperOrFlash && (selfHP > 0 && selfHP <= 3000);
    // Survival Barrier uses ANY remaining Barrier gauge (> 0), NEVER refusing at <= 2000!
    const bool mustUseBarrier = hasAnyBarrier && (airUnblockable || chipKillDanger || guardCrushThreat || lowHpSuperDanger);

    // Counter Assault (6 + A + B, 50 Heat in blockstun): blow opponent away to escape
    // chip-kill pressure with low/empty Barrier, imminent Danger State, or sustained corner lockdown.
    if (!replayOwnsSlot && selfBlockstun >= 3 && selfY == 0 && dx <= 240000 &&
        selfHeat >= 5000 && !enemyInSuperOrFlash && st.caCooldown == 0) {
        const bool chipCrisisCA = (selfHP > 0 && selfHP <= 1800 && selfBarrier <= 2000);
        const bool barrierCrisisCA = (selfBarrier <= 1500 && st.defendedHits >= 2 && !enemyUnsafeOnBlock);
        const bool cornerEscapeCA = (selfCornered && st.defendedHits >= 3 && !enemyUnsafeOnBlock &&
            (selfMaxHP <= 0 || selfHP * 100 <= selfMaxHP * 60));
        if (chipCrisisCA || barrierCrisisCA || cornerEscapeCA) {
            const uint16_t caWord = PulseButton(st, fwdStand, kBtnA | kBtnB);
            if ((caWord & (kBtnA | kBtnB)) == (kBtnA | kBtnB)) {
                st.caCooldown = 90;
                ClearMacro(st);
                return finishOverride(caWord, "DEFENSE: COUNTER ASSAULT");
            }
            return finishOverride(idealGuardDir | (hasAnyBarrier ? kBtnBarrier : 0), "DEFENSE: PREPARE CA");
        }
    }

    // Mandatory survival Barrier in blockstun takes priority over everything else.
    if (selfBlockstun > 0 && mustUseBarrier) {
        return finishOverride(idealGuardDir | kBtnBarrier,
                              chipKillDanger ? "BARRIER: PREVENT CHIP"
                                             : (selfY > 0 ? "AIR BARRIER" : "MANDATORY BARRIER"));
    }

    // Proactive Barrier Pushback: start on hit 2 when cornered, hit 3 midscreen (only on safe strings).
    const int pushbackMinHits = selfCornered ? 2 : 3;
    if (st.defendedHits >= pushbackMinHits && selfBlockstun > 0 && selfY == 0 && dx <= 260000 &&
        healthyBarrierGauge && !enemyUnsafeOnBlock) {
        return finishOverride(idealGuardDir | kBtnBarrier, "BARRIER: PUSHBACK");
    }

    if (recoveryCancelled) {
        return finishOverride(idealGuardDir | (mustUseBarrier ? kBtnBarrier : 0), "GUARD: RAPID CANCEL");
    }

    // Guard-Crush / Stagger / Crumple cashout: immediately strike for a guaranteed full combo (never throw!).
    if (enemyGuardCrushed && selfPlan && selfY == 0 && enemyY == 0 && selfBlockstun == 0 && selfHitstop == 0 &&
        (IsSelfGroundedActionable(selfAct) || running)) {
        int maxReach = 0;
        if (const auto* m = selfPlan->Starter(dx, 13, IsEnemyCrouching(enemyAct), selfHeat, false, 0, &maxReach)) {
            return poke(RelDir(m->dir, facingRight), m->button, 3, "PUNISH: GUARD CRUSH");
        }
        if (dx > maxReach && !running && !EqualsA(selfAbbr, "tg") && st.neutralDashCooldown == 0) {
            st.neutralDashCooldown = 5;
            QueueDash(st, enemyOnRight);
            return finishOverride(st.macroSteps[st.macroIdx++], "DASH: GUARD CRUSH");
        }
        return finishOverride(fwdStand, "ADVANCE: GUARD CRUSH");
    }

    const bool guardReleased = st.defendedHits > 0 && selfBlockstun == 0 && selfHitstop == 0 &&
        selfY == 0 && IsSelfGuardingAction(selfAct);
    const bool afterPressure = st.defendedHits >= 1 && IsSelfGroundedActionable(selfAct, selfBlockstun) &&
        selfY == 0 && enemyY == 0 && selfBlockstun == 0 && selfHitstop == 0 && enemyHitstop == 0 &&
        enemyBlockstun == 0 && enemyHitstun == 0 && !enemyProjectileThreat && !enemyInSuperOrFlash &&
        !avoidStrike && !knownActive && !knownPlusOnBlock;
    if (afterPressure && selfPlan && !enemyHitboxes &&
        (enemyInRecoveryAfterHitbox || window >= 2 || beyondNormal || !enemyAttackAction)) {
        const int counterBudget = enemyAttackAction ? (std::min)(15, (std::max)(10, window + 8)) : 12;
        int outerReach = 0;
        if (const auto* m = selfPlan->Starter(dx, counterBudget, IsEnemyCrouching(enemyAct),
                                              selfHeat, true, retreatPerFrame, &outerReach, false, 0,
                                              opponentCornered, ghostStyle)) {
            return poke(RelDir(m->dir, facingRight), m->button, 3, "RETAKE TURN");
        }
        if (dx > outerReach && !running && !EqualsA(selfAbbr, "tg") && st.neutralDashCooldown == 0 && dx > 220000) {
            st.neutralDashCooldown = 5;
            QueueDash(st, enemyOnRight);
            return finishOverride(st.macroSteps[st.macroIdx++], "RETAKE TURN: DASH IN");
        }
        int32_t jabReach = 175000;
        if (const auto* m2a = selfPlan->Move("NmlAtk2A")) jabReach = m2a->reach;
        if (dx > jabReach) return finishOverride(fwdStand, "STEP IN AFTER BLOCK");
    }

    // Attack first: counter-hit interrupt any slower non-invul grounded startup — including slow
    // projectiles (e.g. Ragna 26F 236D Dead Spike!), fake special resets, overheads, and command grabs!
    const bool enemyCanBeInterrupted = enemyAttackAction && enemyMove && enemyMove->startup > 0 && !enemyMove->isInvuln &&
        (enemyMove->lastActive > 0 || enemyMove->damage > 0 || enemyMove->isCmdThrow ||
         enemyMove->isProj || enemyMove->isOverhead) &&
        !normalThrow && !StartsWithA(enemyAct, "ThrowExe") && !StartsWithA(enemyAct, "AirThrowExe");
    const int interruptStartup = enemyCanBeInterrupted
        ? enemyMove->startup
        : (StartsWithA(enemyAct, "NmlAtkGuardCrush") ? 20 : 0);
    if (selfPlan && interruptStartup > 0 && st.enemyMoveFrame >= 1 && !st.enemyHitboxSeen && enemyHitboxes == 0 &&
        selfY == 0 && enemyY == 0 && selfHitstop == 0 && enemyHitstop == 0 && selfBlockstun == 0 &&
        !avoidStrike && !enemyInSuperOrFlash && !enemyProjectileThreat &&
        (IsSelfGroundedActionable(selfAct, selfBlockstun) || guardReleased || running)) {
        const int gap = interruptStartup - st.enemyMoveFrame - 1;
        if (gap > 0) {
            if (const auto* m = selfPlan->Starter(dx, gap, IsEnemyCrouching(enemyAct), selfHeat, false, retreatPerFrame)) {
                return poke(RelDir(m->dir, facingRight), m->button, 4, "ATTACK FIRST: INTERRUPT");
            }
            // Projectile-invulnerable reaction punish (e.g. Op22023/Op22019 projinv moves):
            // blow straight through the opponent's fireball startup!
            if (enemyMove && enemyMove->isProj && st.enemyMoveFrame <= 10) {
                if (const auto* pi = selfPlan->ProjInvPunish(dx, gap + 8, selfHeat)) {
                    return execMove(pi, 6, "ATTACK FIRST: PROJ-INV PUNISH");
                }
            }
            // Foot-invulnerable low-crush counter (e.g. Es 6A) against slower low startup when
            // no faster normal interrupt beat it!
            if (enemyMove && enemyMove->isLow && enemyMove->startup >= 12 && st.enemyMoveFrame <= 4) {
                if (const auto* lc = selfPlan->LowCrush(dx, enemyMove->startup + 2, selfHeat)) {
                    return execMove(lc, 5, "ATTACK FIRST: LOW CRUSH");
                }
            }
            // If opponent starts a slow projectile (>=22F, e.g. Dead Spike) outside grounded poke reach,
            // Instant Air Dash over the projectile to land an air combo starter on their recovery!
            if (enemyMove && enemyMove->isProj && enemyMove->startup >= 22 && st.enemyMoveFrame <= 7 &&
                selfCT && selfCT->airDash > 0 && st.iadCooldown == 0 && dx >= 200000 && dx <= 410000) {
                st.iadFrames = 14;
                st.iadProjectileState = enemyStateChange;
                st.iadCooldown = 50;
                return finishOverride(RelDir(9, enemyOnRight), "ATTACK FIRST: IAD OVER PROJ");
            }
        }
    }

    // Unblockable Command-Throw Evade: never sit in crouch guard against an un-interruptible grounded command grab!
    if (enemyAttackAction && enemyMove && enemyMove->isCmdThrow && selfY == 0 && enemyY == 0 && selfBlockstun == 0 &&
        !st.enemyHitboxSeen && st.enemyMoveFrame <= enemyMove->startup + 2 &&
        dx <= enemyMove->reach + 75000 && (IsSelfGroundedActionable(selfAct) || IsSelfGuardingAction(selfAct) || running)) {
        ClearMacro(st);
        return finishOverride(RelDir(9, enemyOnRight), "EVADE: JUMP CMD THROW");
    }

    // Fast grounded zoning attacks (e.g. Nu/Lambda sword drives) stop air
    // approaches in their registered lane before the generic anti-air pick.
    if (selfPlan && selfY == 0 && enemyY > 0 && selfBlockstun == 0 &&
        selfHitstop == 0 && !enemyHitboxes && !avoidStrike && !enemyInSuperOrFlash && !enemyProjectileThreat &&
        IsSelfGroundedActionable(selfAct) && st.neutralPokeCooldown == 0) {
        const int angle = enemyY > dx ? 2 : 6;
        if (const auto* sword = selfPlan->RangedMove(RangeUse::Zoning, dx, enemyY, closingSpeed, false, angle)) {
            if (!sword->isOverhead && sword->startup <= 16) {
                return execMove(sword, 8, "SWORD SUMMONER: AIR APPROACH");
            }
        }
    }
    const bool airborneSpecial = enemyAttackAction && enemyMove && !enemyMove->isInvuln && !enemyMove->isProj &&
        !StartsWithA(enemyAct, "NmlAtkAIR");
    if (selfPlan && selfY == 0 && selfBlockstun == 0 && !avoidStrike &&
        !enemyProjectileThreat && !enemyInSuperOrFlash &&
        (IsSelfGroundedActionable(selfAct, selfBlockstun) || running) &&
        enemyY >= (airborneSpecial ? 1 : 45000) && enemyY <= (airborneSpecial ? 440000 : 325000) &&
        closingSpeed >= (airborneSpecial ? -1200 : -400) && enemyHitboxes == 0 &&
        (!enemyAttackAction || !st.enemyHitboxSeen) &&
        (!enemyAttackAction || StartsWithA(enemyAct, "CmnActAirFDash") || StartsWithA(enemyAct, "NmlAtkAIR") || airborneSpecial) &&
        (st.neutralPokeCooldown == 0 || airborneSpecial)) {
        // Deadline-aware pick: a descending opponent reaches the ground in
        // roughly enemyY/|velY| frames, and a leaping/air special (e.g. Ragna
        // Blood Scythe 214D / j.214D) becomes active at startup - enemyMoveFrame.
        // Normal AAs must beat both deadlines; an invuln meterless DP can still
        // beat a late airborne special cleanly when normal AAs would trade.
        const int landDeadline = enemyVelY < -1000
            ? (std::max)(8, (std::min)(40, static_cast<int>(enemyY / -enemyVelY) + 6))
            : 40;
        const int specialHitDeadline = (airborneSpecial && enemyMove->startup > 0)
            ? (enemyMove->startup - st.enemyMoveFrame - 1)
            : 40;
        const int aaDeadline = (std::min)(landDeadline, specialHitDeadline);
        const bool puppetReadyNow = SelfPuppetReady(self, enemyX);
        const int clampedClose = (std::max)(-18000, (std::min)(18000, closingSpeed));
        const auto aaInReach = [&](const FighterMove& m) -> bool {
            const int effReach = m.reach + (std::max)(0, m.fwdMove);
            const int64_t projDx = (std::max)(int64_t(0), int64_t(dx) - static_cast<int64_t>(clampedClose) * m.startup);
            const bool hitsNowOrIncoming = dx <= effReach ||
                (clampedClose > 1000 && projDx <= effReach && dx <= effReach + 95000);
            const bool heightOk = m.reachY == 0 ? (enemyY <= 325000) : (enemyY <= m.reachY);
            return hitsNowOrIncoming && projDx <= effReach + 45000 && heightOk;
        };
        const FighterMove* aa = nullptr;
        int aaScore = -1000000000;
        if (aaDeadline > 0) {
            for (const auto& c : selfPlan->combos) {
                if (c.target != 2 || c.heat * 100 > selfHeat) continue;
                if (c.counter || (c.corner && !opponentCornered) || (c.minerva && !puppetReadyNow)) continue;
                if ((!puppetReadyNow && FighterPlan::RouteUsesPuppet(c)) || (!burstReady && FighterPlan::RouteUsesOD(c))) continue;
                const auto* m = selfPlan->Move(c.starter.c_str());
                if (m && !m->isAir && m->button && m->motion == "N" && aaInReach(*m) && m->startup <= aaDeadline) {
                    const int score = c.damage + (m->isHeadInv ? 400 : 0) - m->startup * 20 - m->heat * 2;
                    if (score > aaScore) { aaScore = score; aa = m; }
                }
            }
            if (!aa) {
                for (const auto& entry : selfPlan->moves) {
                    const auto& m = entry.second;
                    if (!m.isAir && m.isAntiAir && m.button && m.heat == 0 && aaInReach(m) && m.startup <= aaDeadline) {
                        const int score = m.damage + (m.isHeadInv ? 400 : 0) - m.startup * 20;
                        if (score > aaScore) { aaScore = score; aa = &m; }
                    }
                }
            }
            if (!aa && selfCT && selfCT->aaBtn) {
                for (const auto& entry : selfPlan->moves) {
                    const auto& m = entry.second;
                    if (!m.isAir && m.motion == "N" && m.dir == selfCT->aaDir && m.button == selfCT->aaBtn &&
                        aaInReach(m) && m.startup <= aaDeadline) {
                        aa = &m;
                        break;
                    }
                }
            }
        }
        if (aa) return execMove(aa, 12, "ATTACK FIRST: ANTI-AIR");
        // Late-startup or mid-range airborne special (e.g. Blood Scythe): blow right
        // through it with an invulnerable meterless DP anti-air if no normal AA fits!
        if (airborneSpecial && specialHitDeadline >= 0 && specialHitDeadline <= 16) {
            if (const auto* rev = selfPlan->Reversal(dx, 0)) {
                if (aaInReach(*rev) && rev->FramesToContact(st.lastInput) <= landDeadline + 6) {
                    return execMove(rev, 12, "ATTACK FIRST: ANTI-AIR DP");
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 6. REACTIVE DEFENSE, ZERO-BARRIER SURVIVAL & TACTICAL INSTANT BLOCK
    // -------------------------------------------------------------------------
    const bool superStillDangerous = enemyInSuperOrFlash &&
        (enemySuperflash > 0 || enemyMoveSuperflash > 0 || enemyHitboxes > 0 ||
         !st.enemyHitboxSeen || st.enemyZeroHitboxStreak < 10 || selfBlockstun > 0);
    if (superStillDangerous) {
        ClearMacro(st);
        st.brakeHoldFrames = 0;
        // If blocking a super with empty Barrier will chip-kill us, pop Frame-1 invuln Overdrive!
        if (!replayOwnsSlot && selfY == 0 && selfBlockstun == 0 && IsSelfGroundedActionable(selfAct) &&
            chipKillDanger && selfBarrier <= 300 && burstReady && st.odCancelCooldown == 0 && dx <= 280000) {
            const auto input = PulseButton(st, 5, kBtnBurstOD);
            if (input != 5) st.odCancelCooldown = 45;
            return finishOverride(input, "SURVIVAL: DEFENSIVE OD");
        }
        return finishOverride(idealGuardDir | (mustUseBarrier ? kBtnBarrier : 0), "GUARD: SUPER");
    }

    // Barrier Brake only when dashing into an active or imminent in-range threat.
    const bool inRunSkid = StartsWithA(selfAct, "CmnActFDashStop");
    const int32_t startupGuardRange = (enemyTrueReach > 0 && !enemyProjectileThreat)
        ? (enemyTrueReach + 45000)
        : 285000;
    const bool dashThreat = enemyProjectileThreat ||
        (enemyAttacking && !beyondNormal && !enemyInRecoveryAfterHitbox && startupImminent &&
         (enemyHitboxes > 0 ? dx < (enemyTrueReach > 0 ? enemyTrueReach + 90000 : 480000) : dx < startupGuardRange));
    if (healthyBarrierGauge || mustUseBarrier) {
        if (st.brakeHoldFrames > 0) {
            st.brakeHoldFrames--;
            return finishOverride(idealGuardDir | kBtnBarrier, "BARRIER BRAKE");
        }
        if ((running || inRunSkid) && dashThreat) {
            st.brakeHoldFrames = running ? 1 : 0;
            return finishOverride(idealGuardDir | kBtnBarrier, "BARRIER BRAKE");
        }
    } else if ((running || inRunSkid) && dashThreat) {
        return finishOverride(idealGuardDir, "DASH GUARD");
    }

    const bool enemyActiveStartupThreat = enemyAttackAction && !beyondNormal && !enemyInRecoveryAfterHitbox &&
        (st.enemyHitboxSeen
            ? (dx < (enemyTrueReach > 0 ? enemyTrueReach + 65000 : 380000))
            : (startupImminent && dx < startupGuardRange));
    const bool enemyThreatInRange =
        enemyProjectileThreat ||
        (selfBlockstun > 0) ||
        (enemyHitboxes > 0 && !beyondNormal && dx < (enemyTrueReach > 0 ? enemyTrueReach + 90000 : 480000)) ||
        enemyActiveStartupThreat ||
        (enemyY > 15000 && enemyAttackAction && !enemyInRecoveryAfterHitbox && dx < 350000);
    if (enemyThreatInRange) {
        if (mustUseBarrier) {
            return finishOverride(idealGuardDir | kBtnBarrier,
                                  chipKillDanger ? "BARRIER: PREVENT CHIP"
                                                 : (selfY > 0 ? "AIR BARRIER" : "MANDATORY BARRIER"));
        }
        // Zero-Barrier chip-kill emergency: blocking will kill us, so escape with Frame-1
        // invulnerable Overdrive or an invulnerable reversal DP rather than dying to chip!
        if (!replayOwnsSlot && selfY == 0 && selfBlockstun == 0 && IsSelfGroundedActionable(selfAct) &&
            chipKillDanger && selfBarrier <= 300) {
            if (burstReady && st.odCancelCooldown == 0 && dx <= 280000) {
                const auto input = PulseButton(st, 5, kBtnBurstOD);
                if (input != 5) {
                    ClearMacro(st);
                    st.odCancelCooldown = 45;
                }
                return finishOverride(input, "SURVIVAL: DEFENSIVE OD");
            }
            if (selfPlan && !enemyInSuperOrFlash && enemyMove && !enemyMove->isInvuln && enemyHitboxes == 0) {
                if (const auto* rev = selfPlan->Reversal(dx, selfHeat)) {
                    ClearMacro(st);
                    return execMove(rev, 10, "SURVIVAL: REVERSAL");
                }
            }
        }
        // Tactical Instant Block: only attempt at healthy HP (>2200) on non-projectile,
        // single-hit punishable-band moves (-2..-10 on block, startup >= 8) where cutting
        // blockstun by 3..6F converts a safe/barely-minus move into a guaranteed block punish!
        if (!mustUseBarrier && selfHP > 2200 && selfY == 0 && selfBlockstun == 0 && !enemyProjectileThreat &&
            enemyMove && enemyMove->startup >= 8 && !enemyMove->isCmdThrow &&
            enemyMove->onBlock != 999 && enemyMove->onBlock <= -2 && enemyMove->onBlock >= -10 &&
            !st.enemyHitboxSeen && enemyHitboxes == 0 &&
            st.enemyMoveFrame == enemyMove->startup - 4 &&
            st.prevSentBack && st.ibCooldownFrames == 0) {
            st.ibCooldownFrames = 8;
            st.ibPrimedForEnemyState = true;
            return finishOverride(ibNeutralDir, "INSTANT BLOCK PRIME");
        }
        return finishOverride(idealGuardDir, standGuardNeeded ? "STAND GUARD" : "CROUCH GUARD");
    }

    // -------------------------------------------------------------------------
    // 7. ALWAYS-ON ADAPTIVE OFFENSE, RAPID CANCEL, SHIMMY & MIXUP ENGINE
    // -------------------------------------------------------------------------
    const bool oppWakeupMashHeavy = st.oppWakeupMashes >= 1 && st.oppWakeupMashes >= st.oppWakeupCalm;
    const bool oppWakeupJumpHeavy = st.oppWakeupJumps >= 1 && st.oppWakeupJumps >= st.oppWakeupCalm;
    const bool enemyDangerState = (enemyBarrier == 0);
    const uint16_t smartThrowDir = selfCornered ? backStand : fwdStand;
    const int32_t trueThrowRange = EqualsA(selfAbbr, "tg") ? 216000 : 160000;
    const bool opponentGuardingOrConditioned = (st.enemyGuardMeter >= 2 || IsSelfGuardingAction(enemyAct));
    const bool canThrow =
        (opponentGuardingOrConditioned || enemyGuardPoint > 0) &&
        groundedThrowTarget &&
        (enemyBlockstun == 0) &&
        (enemyGuardPoint > 0 || st.enemyPostBlockFrames >= 6) &&
        (st.enemyPostWakeupFrames >= (oppWakeupJumpHeavy ? 14 : 6)) &&
        !enemyThrowInvuln &&
        (pokeDistance <= trueThrowRange) &&
        (st.throwCooldown == 0);

    if (selfPlan && selfY == 0 && selfBlockstun == 0 && selfHitstop <= 2 && selfHP > 0 && enemyHP > 0) {
        bool hasSafeBlockCancel = false;
        if (selfMove && st.pressureHitBlocked && !selfMove->blockCancels.empty()) {
            const bool enemyCrouchBlockCheck = IsEnemyCrouching(enemyAct) || StartsWithA(enemyAct, "CmnActCrouchGuard");
            for (const auto& name : selfMove->blockCancels) {
                const auto* next = selfPlan->Move(name.c_str());
                if (!next || next->isAir || !next->button || next->heat > 0 || next->isInvuln || next->isCmdThrow) continue;
                if (enemyCrouchBlockCheck && next->whiffsCrouching) continue;
                const int64_t nextDx = (std::max)(int64_t(0), int64_t(dx) - (std::max)(0, next->fwdMove));
                if (!next->InRange(nextDx)) continue;
                if (next->isProj || (next->onBlock != 999 && next->onBlock >= -5)) {
                    hasSafeBlockCancel = true;
                    break;
                }
            }
        }
        // Offensive Rapid Cancel (50 Heat): erase heavily-unsafe blocked recovery (-11+)
        // whenever no safe meterless cancel exists (or spend excess meter >= 85% on close
        // unsafe strings) to turn punishable recovery into +frame point-blank mixups!
        const bool rcWorthwhile = selfMove && selfMove->onBlock != 999 && !hasSafeBlockCancel &&
            (selfMove->onBlock <= -11 || (selfHeat >= 8500 && selfMove->onBlock <= -5 && dx <= 220000));
        if (enemyBlockstun >= 7 && enemyY == 0 && st.pressureHitBlocked &&
            rcWorthwhile && selfHeat >= 5000 && st.rcCooldown == 0) {
            const auto input = PulseButton(st, 5, kBtnA | kBtnB | kBtnC);
            if (input != 5) st.rcCooldown = 90;
            return finishOverride(input, "PRESSURE: RAPID CANCEL");
        }

        // Active anti-throw-tech shimmy walk-back to bait and whiff-punish opponent throw attempts.
        if (st.shimmyFrames > 0 && groundedThrowTarget && IsSelfGroundedActionable(selfAct)) {
            return finishOverride(backStand, "SHIMMY: BAIT THROW");
        }

        // Crush Trigger (25 Heat): crack stubborn turtles who aren't Barrier-blocking (or are
        // nearly out of Barrier) into a full Guard-Crush combo! Never wasted on hit 1.
        const bool canCrushCancel = enemyBlockstun > 0 && enemyY == 0 && selfMove && selfMove->button &&
            selfMove->motion == "N" && st.pressureHitBlocked;
        const bool canCrushIdle = groundedThrowTarget && IsSelfGroundedActionable(selfAct) &&
            (IsSelfGuardingAction(enemyAct) || st.enemyPostBlockFrames <= 6);
        const bool wantCrush = (st.enemyGuardMeter >= 2 && !oppMashesPostBlock) ||
            (enemyBarrier <= 1500 && st.enemyGuardMeter >= 1 && !oppMashesPostBlock);
        if (wantCrush && selfCT && selfCT->crushReach > 0 &&
            pokeDistance <= selfCT->crushReach && selfHeat >= 2500 && st.flowMixupCooldown == 0 &&
            !avoidStrike && !st.waitingForTickThrow &&
            (canCrushCancel || canCrushIdle) && (!st.barrierOnLastBlock || enemyBarrier <= 1500)) {
            const auto input = PulseButton(st, 5, kBtnA | kBtnB);
            if (input != 5) {
                st.flowMixupCooldown = 45;
                st.waitingForTickThrow = false;
            }
            return finishOverride(input, "PRESSURE: CRUSH TRIGGER");
        }

        // Tick-throw / Adaptive Shimmy / Untechable Command-Throw mixup after blocked jab.
        const bool jab = EqualsA(selfAct, "NmlAtk5A") || EqualsA(selfAct, "NmlAtk2A");
        if (jab && st.pressureHitBlocked && groundedThrowTarget && enemyBlockstun > 0 &&
            st.enemyGuardMeter >= 2 && st.throwCooldown == 0 && !oppMashesPostBlock &&
            pokeDistance <= trueThrowRange + 45000 && IsSelfGuardingAction(enemyAct)) {
            st.waitingForTickThrow = true;
        }
        if (st.waitingForTickThrow) {
            if (canThrow && IsSelfGroundedActionable(selfAct)) {
                st.waitingForTickThrow = false;
                // Adaptation: if opponent has teched 2+ throws, blow up their throw-tech with an untechable
                // Command Throw (if available) or a micro-walk Shimmy into whiff-punish!
                if (st.oppThrowTechs >= 2 && ((st.oppThrowTechs + st.frameTick) & 1u) != 0u) {
                    if (const auto* cmdGrab = selfPlan->CommandThrow(dx, 26, selfHeat)) {
                        st.throwCooldown = 45;
                        st.enemyGuardMeter = 0;
                        return execMove(cmdGrab, 10, "ADAPT: CMD THROW VS TECH");
                    }
                    st.shimmyFrames = 5;
                    st.throwCooldown = 35;
                    return finishOverride(backStand, "SHIMMY: BAIT THROW");
                }
                st.throwCooldown = 35;
                st.enemyGuardMeter = 0;
                st.recentThrowAttemptFrames = 22;
                return finishOverride(static_cast<uint16_t>(smartThrowDir | kBtnThrow),
                                      selfCornered ? "TICK BACK THROW" : "TICK THROW");
            }
            if ((jab || IsSelfGroundedActionable(selfAct)) && pokeDistance <= trueThrowRange + 45000 &&
                st.enemyPostBlockFrames <= 10) {
                return finishOverride(dx > trueThrowRange ? fwdStand : backCrouch, "TICK THROW: WAIT");
            }
            st.waitingForTickThrow = false;
        }

        // Unblockable Command Throw mixup against conditioned blockers on characters with command grabs.
        if (groundedThrowTarget && enemyBlockstun == 0 && opponentGuardingOrConditioned &&
            st.enemyPostBlockFrames >= 6 && st.enemyPostWakeupFrames >= 6 &&
            ((activeInvulnAttributes & 0x40) == 0) && st.throwCooldown == 0 &&
            !oppMashesPostBlock && IsSelfGroundedActionable(selfAct)) {
            if (const auto* cmdGrab = selfPlan->CommandThrow(dx, 26, selfHeat)) {
                st.throwCooldown = 45;
                st.enemyGuardMeter = 0;
                return execMove(cmdGrab, 10, "MIXUP: COMMAND THROW");
            }
        }

        // Throw mixup against conditioned/guarding opponents (back-throw when own back is to wall!).
        if (canThrow && IsSelfGroundedActionable(selfAct, selfBlockstun)) {
            if (st.lastInput & kBtnThrow) return finishOverride(smartThrowDir, "RELEASE FOR THROW");
            st.throwCooldown = 55;
            st.enemyGuardMeter = 0;
            st.neutralPokeCooldown = 6;
            st.recentThrowAttemptFrames = 22;
            return finishOverride(static_cast<uint16_t>(smartThrowDir | kBtnThrow),
                                  selfCornered ? "BACK THROW TO CORNER" : "MIXUP: THROW");
        }

        // Adaptive Okizeme: dash close, bait wakeup DPs if opponent abuses reversals, else high/low/meaty!
        if (IsEnemyKnockedDownOrWaking(enemyAct)) {
            const bool down = EqualsA(enemyAct, "CmnActBDownLoop") || EqualsA(enemyAct, "CmnActFDownLoop");
            if (down && enemyY == 0 && st.projCooldown == 0 && IsSelfNeutralIdle(selfAct)) {
                if (EqualsA(selfAbbr, "ca") && dx >= 400000 && dx <= 1200000) {
                    st.projCooldown = 100;
                    QueueVolante(st, facingRight);
                    return finishOverride(st.macroSteps[st.macroIdx++], "NIRVANA: VOLANTE");
                }
                if (EqualsA(selfAbbr, "mi") && dx >= 220000 && dx <= 440000) {
                    // 4D opens the Sharin in Normal Mode and fires bits in Active Mode.
                    // Unlike 5D it won't toggle an already deployed set of bits off.
                    const auto input = PulseButton(st, RelDir(4, facingRight), kBtnD);
                    if (input & kBtnD) st.projCooldown = 60;
                    return finishOverride(input, "OKI: SHARIN");
                }
                if (const auto* setup = selfPlan->RangedMove(RangeUse::Setup, dx, 0, 0, false)) {
                    if (setup->motion != "N" || !(st.lastInput & setup->button)) st.projCooldown = 90;
                    return execMove(setup, 6, "KNOCKDOWN SETUP");
                }
                // Safe mid/far knockdown install/buff (e.g. Es 214D Type: Enhancer when SLOT_31 == 0).
                if (dx >= 340000) {
                    if (const auto* buff = selfPlan->BuffMove(selfHeat)) {
                        if (ReadScriptSlot(self, buff->buffsSlot) == 0) {
                            st.projCooldown = 120;
                            return execMove(buff, 8, "OKI: INSTALL BUFF");
                        }
                    }
                }
            }
            if (dx > 185000 && IsSelfGroundedActionable(selfAct) && st.neutralDashCooldown == 0 && !EqualsA(selfAbbr, "tg")) {
                st.neutralDashCooldown = 5;
                QueueDash(st, facingRight);
                return finishOverride(st.macroSteps[st.macroIdx++], "OKI: DASH CLOSE");
            }
            if (dx <= 215000 && IsEnemyWakingUp(enemyAct) && oppSpamsWakeupDP) {
                return finishOverride(idealGuardDir, "OKI: BAIT REVERSAL");
            }
            if (dx <= 185000 && IsEnemyWakingUp(enemyAct) && IsSelfGroundedActionable(selfAct) &&
                ((activeInvulnAttributes & 0x38) == 0) && st.neutralPokeCooldown == 0) {
                const bool wantOkiHigh = !oppWakeupMashHeavy && !oppWakeupJumpHeavy &&
                    (enemyDangerState || !oppPrefersStandGuard) && st.flowMixupCooldown == 0;
                if (wantOkiHigh) {
                    if (const auto* high = selfPlan->Overhead(dx, 30, selfHeat, 0, selfCT ? selfCT->overheadAct : nullptr)) {
                        st.flowMixupCooldown = 35;
                        return execMove(high, 3, "OKI: OVERHEAD");
                    }
                }
                const int meatyMaxStartup = (oppWakeupMashHeavy || oppWakeupJumpHeavy) ? 10 : 14;
                if (const auto* m = selfPlan->Starter(dx, meatyMaxStartup, IsEnemyCrouching(enemyAct), selfHeat, true,
                                                      0, nullptr, oppPrefersStandGuard, 0, opponentCornered,
                                                      ghostStyle)) {
                    return poke(RelDir(m->dir, facingRight), m->button, 3,
                                oppWakeupMashHeavy ? "OKI: ANTI-MASH MEATY"
                                                   : (oppWakeupJumpHeavy ? "OKI: CATCH JUMP MEATY"
                                                                         : (oppPrefersStandGuard ? "OKI: LOW MEATY" : "OKI: MEATY")));
                }
            }
            if (dx > 140000 && IsSelfGroundedActionable(selfAct)) return finishOverride(fwdStand, "OKI: WALK TIGHT");
        }

        // Verified blockstring cancels + Adaptive Frame-Trap Staggers & High/Low Pressure Mixups.
        if (enemyBlockstun > 0) {
            if (IsSelfGroundedActionable(selfAct)) {
                if (st.neutralPokeCooldown == 0) {
                    const bool enemyCrouchBlock = IsEnemyCrouching(enemyAct) || StartsWithA(enemyAct, "CmnActCrouchGuard");
                    if (enemyCrouchBlock && !oppMashesPostBlock && st.flowMixupCooldown == 0) {
                        if (const auto* high = selfPlan->Overhead(pokeDistance, 28, selfHeat, 0, selfCT ? selfCT->overheadAct : nullptr)) {
                            st.flowMixupCooldown = 35;
                            return execMove(high, 3, "PRESSURE: OVERHEAD MIXUP");
                        }
                    }
                    if (const auto* m = selfPlan->Starter(pokeDistance, 12, IsEnemyCrouching(enemyAct), selfHeat, true,
                                                          0, nullptr, oppPrefersStandGuard || !enemyCrouchBlock,
                                                          0, opponentCornered, ghostStyle)) {
                        return poke(RelDir(m->dir, facingRight), m->button, 3, "PRESSURE: CONTINUE");
                    }
                }
                return finishOverride(dx > trueThrowRange ? fwdStand : 5, "PRESSURE: STAY IN");
            }
            if (selfMove && st.pressureHitBlocked && st.blockStringHits < 4 && selfHitstop <= 2 && !avoidStrike) {
                // Adaptation vs post-block mashers: hold gatling until 2F of blockstun remain to open a
                // tight 3-4F counter-hit frame trap into full combo!
                if (oppMashesPostBlock && enemyBlockstun > 3 && selfActionTime < selfMove->lastActive + 4) {
                    return finishOverride(5, "PRESSURE: FRAME TRAP DELAY");
                }
                // Against passive blockers, occasionally stagger after a safe light/medium
                // hit so we keep point-blank pressure instead of pushing ourselves out.
                const bool selfUnsafeNow = selfMove->onBlock != 999 && selfMove->onBlock <= -5;
                if (!oppMashesPostBlock && !selfUnsafeNow && selfMove->onBlock != 999 && selfMove->onBlock >= -2 &&
                    st.blockStringHits == 1 && dx <= trueThrowRange + 35000 && !enemyDangerState &&
                    ((st.frameTick / 8u + static_cast<uint32_t>(st.enemyGuardMeter)) & 3u) == 0u) {
                    return finishOverride(5, "PRESSURE: STAGGER RESET");
                }
                const bool enemyCrouchBlock = IsEnemyCrouching(enemyAct) || StartsWithA(enemyAct, "CmnActCrouchGuard");
                // A minus normal (e.g. Es 5B -9, 2B -9, 5C -7) is completely safe to gatling into
                // on hits 1-2 as long as it has its own safe block-cancel exit (e.g. ShotB / ShotA / 5D)!
                const auto normalHasSafeExit = [&](const FighterMove* mv) -> bool {
                    if (!mv || mv->blockCancels.empty()) return false;
                    for (const auto& exitName : mv->blockCancels) {
                        const auto* ex = selfPlan->Move(exitName.c_str());
                        if (!ex || ex->isAir || !ex->button || ex->heat > 0 || ex->isInvuln || ex->isCmdThrow) continue;
                        if (ex->isProj || (ex->onBlock != 999 && ex->onBlock >= -5)) return true;
                    }
                    return false;
                };
                const FighterMove* best = nullptr;
                int bestScore = -100000;
                for (const auto& name : selfMove->blockCancels) {
                    const auto* next = selfPlan->Move(name.c_str());
                    if (!next || next->isAir || !next->button || next->heat > 0 || next->isInvuln || next->isCmdThrow ||
                        (enemyCrouchBlock && next->whiffsCrouching)) continue;
                    const int64_t nextDx = (std::max)(int64_t(0), int64_t(dx) - (std::max)(0, next->fwdMove));
                    if (!next->InRange(nextDx)) continue;
                    const bool isSpecialCancel = next->motion != "N";
                    const bool isOverheadMix = next->isOverhead && enemyCrouchBlock && !oppMashesPostBlock &&
                        st.flowMixupCooldown == 0 && (next->onBlock == 999 || next->onBlock >= -8);
                    const bool isSafeSpecialEnder = isSpecialCancel && (next->isProj || (next->onBlock != 999 && next->onBlock >= -5));
                    const bool isSafeSetupNormal = !isSpecialCancel &&
                        (next->rangeUse == RangeUse::Setup || next->spawnsDelayedHit) &&
                        next->onBlock != 999 && next->onBlock >= -6 && !oppMashesPostBlock &&
                        next->startup <= enemyBlockstun + 12;
                    const bool isChainableNormal = !isSpecialCancel && st.blockStringHits < 3 &&
                        next->startup <= enemyBlockstun + 4 &&
                        (((next->onBlock != 999 && next->onBlock >= -10) || (next->onBlock == 999 && next->startup <= 8)) &&
                         normalHasSafeExit(next));
                    if (!isOverheadMix && !isSafeSpecialEnder && !isSafeSetupNormal && !isChainableNormal &&
                        (next->startup > enemyBlockstun + 3 || next->onBlock == 999 || next->onBlock < -4)) {
                        continue;
                    }
                    if (isSpecialCancel && !isSafeSpecialEnder && !isOverheadMix) continue;
                    if (isSpecialCancel && next->FramesToContact(st.lastInput) > enemyBlockstun + 6 && !next->isProj) continue;
                    int score = (next->onBlock != 999 ? next->onBlock * 20 : (next->isProj ? -20 : -50));
                    if (isChainableNormal && next->onBlock != 999 && next->onBlock < -4) {
                        // Don't over-penalize mid-string cancellable normals (5B/2B/5C) that have a safe exit.
                        score = (std::max)(score, -55);
                        if (next->button > selfMove->button && next->damage > selfMove->damage) score += 110;
                    }
                    if (next->preferredPoke) score += 45;
                    if (isOverheadMix) score += 220;
                    if (!enemyCrouchBlock && next->isLow) score += 140;
                    if (isSafeSetupNormal) score += 95;
                    if (selfUnsafeNow && isSafeSpecialEnder) score += 200; // Make unsafe normals safe on block!
                    if (st.blockStringHits >= 3 && isSafeSpecialEnder) score += 130;
                    if (oppMashesPostBlock && next->startup >= enemyBlockstun + 2 && next->startup <= enemyBlockstun + 4) {
                        score += 160; // Natural frame-trap gap
                    }
                    // Replay style may shape safe gatlings, but cannot weaken
                    // the explicit crouch-block overhead mixup bonus.
                    if (ghostStyle && !isOverheadMix) {
                        score += ghostStyle->TransitionBias(*selfMove, *next);
                    }
                    if (score > bestScore) {
                        bestScore = score;
                        best = next;
                    }
                }
                if (best) {
                    if (best->isOverhead) st.flowMixupCooldown = 35;
                    return execMove(best, 3,
                                    best->isOverhead ? "PRESSURE: GATLING OVERHEAD"
                                                     : (best->motion != "N" ? "PRESSURE: SAFE SPECIAL" : "BLOCK CANCEL"));
                }
            }
            const bool recoverUnsafeClose = selfMove && selfMove->onBlock != 999 && selfMove->onBlock <= -4 && dx <= 360000;
            return finishOverride(recoverUnsafeClose ? static_cast<uint16_t>(idealGuardDir | (mustUseBarrier ? kBtnBarrier : 0)) : 5,
                                  "PRESSURE: RECOVER");
        }
    }

    // -------------------------------------------------------------------------
    // 8. MULTI-MODAL NEUTRAL (POKES / HIGH-LOW / IAD / ZONING / APPROACH)
    // -------------------------------------------------------------------------
    const bool lateWhiffTail = enemyInRecoveryAfterHitbox && !st.blockedCurrentEnemyState &&
        knownWindow && window <= 4;
    const bool freeToFollow = (!enemyAttacking || enemyInRecoveryAfterHitbox) &&
        ((backingAway && IsSelfGuardingAction(selfAct)) || inRunSkid);
    const bool groundOpening = selfHP > 0 && enemyHP > 0 && selfY == 0 && enemyY == 0 &&
        selfBlockstun == 0 && enemyBlockstun == 0 && enemyHitstun == 0 &&
        (!enemyAttacking || beyondNormal || enemyInRecoveryAfterHitbox) &&
        !avoidStrike && !IsEnemyKnockedDownOrWaking(enemyAct) &&
        selfHitstop == 0 && (running || IsSelfGroundedActionable(selfAct, selfBlockstun) || guardReleased || freeToFollow);

    if (selfPlan && groundOpening) {
        const bool crouching = IsEnemyCrouching(enemyAct) || StartsWithA(enemyAct, "CmnActCrouchGuard");
        int outerReach = 0;
        const uint32_t pokeSalt = (st.frameTick / 4u) ^ static_cast<uint32_t>(st.oppCrouchSamples + st.oppStandSamples);
        const bool targetStandGuard = !crouching && (IsSelfGuardingAction(enemyAct) || oppPrefersStandGuard);
        const auto* move = selfPlan->Starter(
            dx, 18, IsEnemyCrouching(enemyAct), selfHeat, true, retreatPerFrame, &outerReach,
            targetStandGuard, pokeSalt, opponentCornered, ghostStyle);

        // Safe full-screen install/buff (e.g. Es 214D Type: Enhancer when SLOT_31 == 0)
        // takes priority over long-range fireball zoning so subsequent projectiles are enhanced!
        if (!lateWhiffTail && !backingAway && !running && IsSelfNeutralIdle(selfAct) && dx >= 750000 &&
            st.projCooldown == 0 && st.neutralPokeCooldown == 0 && !enemyAttacking && !enemyProjectileThreat) {
            if (const auto* buff = selfPlan->BuffMove(selfHeat)) {
                if (ReadScriptSlot(self, buff->buffsSlot) == 0) {
                    st.projCooldown = 120;
                    return execMove(buff, 8, "NEUTRAL: INSTALL BUFF");
                }
            }
        }

        if (!lateWhiffTail && (dx >= 350000 || !move) && (!enemyAttacking || beyondNormal)) {
            const bool mixHigh = crouching && st.flowMixupCooldown == 0 && !enemyAttacking;
            if (const auto* shot = selfPlan->RangedMove(RangeUse::Zoning, dx, 0, closingSpeed, false,
                                                       mixHigh ? 4 : 5, ghostStyle)) {
                // A slow projectile never preempts an in-range poke starter.
                if (!move || shot->startup < 22) {
                    if (st.neutralPokeCooldown == 0) {
                        if (shot->isOverhead && !(st.lastInput & shot->button)) st.flowMixupCooldown = 35;
                        return execMove(shot, 8, "RANGED PRESSURE");
                    }
                    return finishOverride(backingAway ? fwdStand : 5, "HOLD FIRING RANGE");
                }
            }
        }

        // 1. Grounded & IAD Overhead mixups against crouching opponents (mix IAD at mid-range even
        //    on characters with a grounded overhead like Es so they use their strong j.B/j.C air game!).
        if (!lateWhiffTail && crouching && !enemyAttacking &&
            st.flowMixupCooldown == 0 && st.neutralPokeCooldown == 0) {
            const bool canIAD = selfCT && selfCT->airDash > 0 && IsSelfNeutralIdle(selfAct) &&
                st.iadCooldown == 0 && dx >= 175000 && dx <= 365000;
            const bool preferIADNow = canIAD && dx >= 225000 && (((st.frameTick / 12u) & 1u) != 0u);
            if (!preferIADNow) {
                if (const auto* high = selfPlan->Overhead(dx, 30, selfHeat, retreatPerFrame,
                                                          selfCT ? selfCT->overheadAct : nullptr)) {
                    if (high->motion != "N" || !(st.lastInput & high->button)) st.flowMixupCooldown = 35;
                    return execMove(high, 3, "MIXUP: OVERHEAD");
                }
            }
            if (canIAD && !enemyHeadOrAirInvuln) {
                st.iadFrames = 14;
                st.iadProjectileState = -1;
                st.iadCooldown = 55;
                st.flowMixupCooldown = 35;
                return finishOverride(RelDir(9, enemyOnRight), "MIXUP: IAD OVERHEAD");
            }
        }
        // Proactive mid-range IAD jump-in when outside grounded poke range or vs a conditioned turtle.
        if (!lateWhiffTail && !crouching && !enemyAttacking && !backingAway && !enemyHeadOrAirInvuln &&
            selfCT && selfCT->airDash > 0 && IsSelfNeutralIdle(selfAct) &&
            st.iadCooldown == 0 && st.neutralPokeCooldown == 0 &&
            dx >= 235000 && dx <= 345000 &&
            ((!move && IsSelfGuardingAction(enemyAct)) || st.enemyGuardMeter >= 2)) {
            st.iadFrames = 14;
            st.iadProjectileState = -1;
            st.iadCooldown = 75;
            return finishOverride(RelDir(9, enemyOnRight), "MIXUP: IAD JUMP-IN");
        }
        if (!lateWhiffTail && move && st.neutralPokeCooldown == 0) {
            return poke(RelDir(move->dir, facingRight), move->button, 2,
                        move->isLow ? "ATTACK: LOW STARTER" : "ATTACK IN RANGE");
        }
        if (!move || dx > outerReach * 4 / 5) {
            const int gap = dx - outerReach;
            // Control mid-long neutral with fast meterless fireballs when outside poke range & not chasing backwalk.
            if (!backingAway && !running && IsSelfNeutralIdle(selfAct) && dx >= 450000 && !enemyProjInvuln &&
                gap > 75000 && st.projCooldown == 0 && st.neutralPokeCooldown == 0 && !enemyAttacking) {
                if (const auto* proj = selfPlan->Projectile(dx, selfHeat)) {
                    st.projCooldown = 55;
                    return execMove(proj, 6, "NEUTRAL: PROJECTILE COVER");
                }
            }
            if (!running && IsSelfGroundedActionable(selfAct, selfBlockstun) && !EqualsA(selfAbbr, "tg") &&
                st.neutralDashCooldown == 0 &&
                (gap > (st.oppBarrierUses >= 3 ? 40000 : 65000) || (gap > 15000 && distanceChange >= 0))) {
                st.neutralDashCooldown = 6;
                QueueDash(st, enemyOnRight);
                return finishOverride(st.macroSteps[st.macroIdx++], "DASH TO RANGE");
            }
            return finishOverride(fwdStand, "ADVANCE TO RANGE");
        }
        return finishOverride(dx > trueThrowRange ? fwdStand : 5, "STAY ON OFFENSE");
    }

    if (selfY > 0 && selfBlockstun == 0) {
        const bool airDashOrJump = StartsWithA(selfAct, "CmnActJump") || StartsWithA(selfAct, "CmnActAirDash") ||
            StartsWithA(selfAct, "CmnActAirFDash");
        if (airDashOrJump && !avoidStrike && !enemyInSuperOrFlash && !enemyProjectileThreat) {
            const bool vsAir = (enemyY > 35000);
            if (selfPlan && EqualsA(selfAbbr, "ny") && selfHitstop == 0 && selfHP > 0 && enemyHP > 0 && !enemyHitboxes) {
                if (IsEnemyCrouching(enemyAct) && !enemyAttacking && st.flowMixupCooldown == 0) {
                    if (const auto* crescent = selfPlan->RangedMove(RangeUse::AirMix, dx, enemyY - selfY, closingSpeed, true)) {
                        st.flowMixupCooldown = 35;
                        return execMove(crescent, 8, "CRESCENT SABER");
                    }
                }
                const int drop = selfY - enemyY;
                const int angle = drop <= 0 ? 5 : (drop > dx / 2 ? 2 : 6);
                if (const auto* sword = selfPlan->RangedMove(RangeUse::Zoning, dx, -drop, closingSpeed, true, angle)) {
                    if (st.neutralPokeCooldown == 0) return poke(RelDir(sword->dir, facingRight), sword->button, 8, "AIR SWORD SUMMONER");
                    return finishOverride(5, "HOLD FIRING RANGE");
                }
            }
            if (vsAir && selfY > 40000 && enemyY > 40000 && dx <= 155000 &&
                std::abs(selfY - enemyY) <= 125000 && enemyHitstun == 0 && enemyBlockstun == 0 &&
                enemyHitboxes == 0 && !enemyThrowInvuln &&
                !IsEnemyKnockedDownOrWaking(enemyAct) && st.throwCooldown == 0) {
                const auto input = PulseButton(st, 5, kBtnThrow);
                if (input != 5) st.throwCooldown = 35;
                return finishOverride(input, "AIR THROW");
            }
            if ((vsAir && dx <= 250000) || (!vsAir && dx <= 260000 && selfY <= 195000)) {
                if (selfPlan) {
                    if (const auto* airMv = selfPlan->AirAttack(dx, enemyY - selfY, vsAir)) {
                        return finishOverride(
                            PulseButton(st, RelDir(static_cast<uint16_t>(airMv->dir), facingRight),
                                        static_cast<uint16_t>(airMv->button)),
                            vsAir ? "AIR-TO-AIR" : "AIR OVERHEAD / JUMP-IN");
                    }
                }
                return finishOverride(PulseButton(st, 5, kBtnC), "JUMP-IN j.C");
            }
        }
        const bool airThreat = enemyInSuperOrFlash || enemyProjectileThreat ||
            (enemyAttacking && !enemyInRecoveryAfterHitbox && dx < 420000);
        return finishOverride(airThreat ? backStand : fwdStand, airThreat ? "AIR GUARD" : "AIR ADVANCE");
    }

    // Close the standing-neutral defensive hole: if an opponent started an attack inside
    // reach that we could not interrupt (e.g. invuln reversal or out of interrupt reach),
    // pre-hold guard instead of idling at neutral 5.
    if (selfY == 0 && selfHP > 0 && enemyHP > 0 && selfBlockstun == 0 &&
        enemyAttacking && !beyondNormal && !enemyInRecoveryAfterHitbox) {
        return finishOverride(idealGuardDir | (mustUseBarrier ? kBtnBarrier : 0), "GUARD: INCOMING");
    }

    if (selfPlan && !StartsWithA(selfAct, "CmnAct") && (!selfMove || !selfMove->button)) {
        return finishBbScript(false, "NATIVE ACTION");
    }
    return finishOverride(5, "NEUTRAL");
}

void __fastcall HookedConsumeInput(void* inputSlot, void*) {
    if (inputSlot != nullptr) {
        const uintptr_t addr = reinterpret_cast<uintptr_t>(inputSlot);
        if (g_lastSeenSlot != 0) {
            if (addr == g_lastSeenSlot + kInputSlotStride) g_slotBase = g_lastSeenSlot;
            else if (g_lastSeenSlot == addr + kInputSlotStride) g_slotBase = addr;
        }
        g_lastSeenSlot = addr;

        int playerIndex = -1;
        if (g_slotBase != 0) {
            if (addr == g_slotBase) playerIndex = 0;
            else if (addr == g_slotBase + kInputSlotStride) playerIndex = 1;
        }

        if (playerIndex == 0 || playerIndex == 1) {
            int gameMode = -1, gameState = -1;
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
                    for (auto& st : g_cpuState) st = CpuTacticalState{};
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
                        ClearActiveCombo(g_cpuState[playerIndex]);
                        ApplyOrRestoreCpuVsCpuFlags(false, cfg.logEnabled);
                        if (playerIndex == 0) {
                            std::lock_guard<std::mutex> lock(g_telMutex);
                            g_liveTel.inMatch = true;
                            g_liveTel.activeOnCpu = false;
                            g_liveTel.cpuVsCpuActive = false;
                            g_liveTel.onlineBypass = true;
                        }
                    } else if (p1 != nullptr && p2 != nullptr) {
                        const bool allowCpuVsCpu = cfg.enabled && cfg.enableCpuVsCpu &&
                            (gameMode == kGameModeVersus || gameMode == kGameModeTraining);
                        ApplyOrRestoreCpuVsCpuFlags(allowCpuVsCpu, cfg.logEnabled);
                        if (allowCpuVsCpu && playerIndex == 0) UpdateCpuVsCpuRoundScoreboard(cfg, p1, p2);

                        const int32_t myCtrl = (playerIndex == 0) ? ctrl0 : ctrl1;
                        const int32_t myPType = (playerIndex == 0) ? pType0 : pType1;
                        bool isCpu = false;
                        if (allowCpuVsCpu) isCpu = true;
                        else if (gameMode == kGameModeArcade || gameMode == kGameModeVersus) isCpu = (myPType != 1);
                        else if (gameMode == kGameModeTraining) {
                            // The replay checker drives the P2 dummy slot
                            // even when the dummy is scripted (non-CPU),
                            // which never raises g_trainingCpuActive and
                            // would otherwise leave the slot on vanilla
                            // dummy inputs no matter the replay settings.
                            const bool replayDummySlot = g_replayControl.enabled && playerIndex == 1;
                            isCpu = g_trainingCpuActive[playerIndex] || replayDummySlot;
                        }
                        else isCpu = (myCtrl != humanSide);

                        if (isCpu) {
                            int slotRole = allowCpuVsCpu
                                ? ((playerIndex == 0) ? cfg.cpuVsCpuP1Role : cfg.cpuVsCpuP2Role)
                                : kRoleModded;
                            if (gameMode == kGameModeTraining && g_replayControl.enabled && playerIndex == 1) {
                                slotRole = kRoleModded;
                            }
                            const uint8_t* self = (playerIndex == 0) ? p1 : p2;
                            const uint8_t* enemy = (playerIndex == 0) ? p2 : p1;
                            if (!g_loggedLiveForMatch[playerIndex] && cfg.logEnabled) {
                                g_loggedLiveForMatch[playerIndex] = true;
                                WriteLog(L"[Live] P%d role=%S mode=%d self=%.4S enemy=%.4S",
                                         playerIndex + 1, slotRole == kRoleVanilla ? "Vanilla" : "Modded",
                                         gameMode, ReadCharAbbr(self), ReadCharAbbr(enemy));
                            }
                            auto* packedWord = reinterpret_cast<uint16_t*>(inputSlot);
                            *packedWord = EnhanceCpuInput(playerIndex, gameMode, slotRole, allowCpuVsCpu, self, enemy, *packedWord);

                            if (allowCpuVsCpu && playerIndex == 0 && slotRole == kRoleVanilla) {
                                std::lock_guard<std::mutex> lock(g_telMutex);
                                g_liveTel.inMatch = true;
                                g_liveTel.activeOnCpu = true;
                                g_liveTel.cpuVsCpuActive = true;
                                g_liveTel.cpuPlayerNum = 3;
                                g_liveTel.gameMode = gameMode;
                                strncpy_s(g_liveTel.selfAbbr, ReadCharAbbr(p1), 4);
                                strncpy_s(g_liveTel.enemyAbbr, ReadCharAbbr(p2), 4);
                                g_liveTel.enemyGhost = ProfileCoverage(FindFighterPlan(g_liveTel.enemyAbbr), g_liveTel.selfAbbr);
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

// x86 relative branches are modulo 2^32. Computing them through signed
// intptr_t can overflow when the v9 4 GB patch lets either module load above
// 2 GB, even though the encoded branch is still valid.
int32_t RelativeDisplacement(uintptr_t nextInstruction, uintptr_t target) {
    const uint32_t bits = static_cast<uint32_t>(target) - static_cast<uint32_t>(nextInstruction);
    int32_t result = 0;
    memcpy(&result, &bits, sizeof(result));
    return result;
}

bool InstallConsumeInputHook() {
    uintptr_t base = 0;
    DWORD imgSize = 0;
    if (!IsHostBbcfExe(base, imgSize) || kConsumeInputRva + 16 > imgSize) return false;

    auto* target = reinterpret_cast<uint8_t*>(base + kConsumeInputRva);
    static constexpr uint8_t kExpected[kConsumeInputStolenBytes] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x3C};
    if (memcmp(target, kExpected, kConsumeInputStolenBytes) != 0) return false;

    g_trampolineMem = reinterpret_cast<uint8_t*>(
        VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!g_trampolineMem) return false;

    memcpy(g_trampolineMem, kExpected, kConsumeInputStolenBytes);
    g_trampolineMem[kConsumeInputStolenBytes] = 0xE9;
    const int32_t jmpBackRel = RelativeDisplacement(
        reinterpret_cast<uintptr_t>(g_trampolineMem + kConsumeInputStolenBytes + 5),
        reinterpret_cast<uintptr_t>(target + kConsumeInputStolenBytes));
    *reinterpret_cast<int32_t*>(g_trampolineMem + kConsumeInputStolenBytes + 1) = jmpBackRel;
    g_origConsumeInput = reinterpret_cast<ConsumeInput_t>(g_trampolineMem);

    DWORD oldProt = 0;
    if (!VirtualProtect(target, kConsumeInputStolenBytes, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
    target[0] = 0xE9;
    *reinterpret_cast<int32_t*>(target + 1) = RelativeDisplacement(
        reinterpret_cast<uintptr_t>(target + 5), reinterpret_cast<uintptr_t>(&HookedConsumeInput));
    target[5] = 0x90;
    VirtualProtect(target, kConsumeInputStolenBytes, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), target, kConsumeInputStolenBytes);
    FlushInstructionCache(GetCurrentProcess(), g_trampolineMem, 16);
    return true;
}

bool InstallTrainingCpuFlagHook() {
    uintptr_t base = 0;
    DWORD imgSize = 0;
    if (!IsHostBbcfExe(base, imgSize) || kTrainingCpuCallSiteRva + 5 > imgSize) return false;

    auto* callSite = reinterpret_cast<uint8_t*>(base + kTrainingCpuCallSiteRva);
    if (callSite[0] != 0xE8) return false;
    int32_t origRel = *reinterpret_cast<const int32_t*>(callSite + 1);
    const uintptr_t callNext = base + kTrainingCpuCallSiteRva + 5;
    const uintptr_t origTarget = callNext + static_cast<uint32_t>(origRel);
    if (origTarget != base + kTrainingCpuTargetRva) return false;

    g_origGetTrainingCpuInput = reinterpret_cast<GetTrainingCpuInput_t>(origTarget);
    DWORD oldProt = 0;
    if (!VirtualProtect(callSite, 5, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
    *reinterpret_cast<int32_t*>(callSite + 1) = RelativeDisplacement(
        callNext, reinterpret_cast<uintptr_t>(&HookedGetTrainingCpuInput));
    VirtualProtect(callSite, 5, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), callSite, 5);
    return true;
}

bool TryResolveRedirectW(const std::wstring& requestedPath, std::wstring& outRedirectPath) {
    if (requestedPath.empty()) return false;
    std::wstring norm = requestedPath;
    for (wchar_t& c : norm) if (c == L'/') c = L'\\';
    std::wstring lower = ToLowerW(norm);

    size_t slash = lower.find_last_of(L'\\');
    std::wstring baseName = (slash == std::wstring::npos) ? lower : lower.substr(slash + 1);
    if (!StartsWithW(baseName, L"char_") || !EndsWithW(baseName, L"_scr.pac")) return false;
    if (lower.find(L"bbcf_cpu_ai\\") != std::wstring::npos) return false;

    const LoaderConfig cfg = ReloadConfigFromIni();
    if (!cfg.enabled) return false;

    int gameMode = -1, gameState = -1;
    const uint8_t* p1 = nullptr;
    const uint8_t* p2 = nullptr;
    int32_t ctrl0 = 0, ctrl1 = 0, humanSide = 0, pType0 = 1, pType1 = 1;
    if (TryReadGameState(gameMode, gameState, p1, p2, ctrl0, ctrl1, humanSide, pType0, pType1)) {
        if (cfg.disableInOnline && gameMode == kGameModeOnline) return false;
        if (cfg.disableInReplay && gameMode == kGameModeReplayTheater) return false;
    }

    std::wstring modRoot = IsAbsolutePathW(cfg.modDir) ? cfg.modDir : (g_exeDir + L"\\" + cfg.modDir);
    std::wstring candidate = modRoot + L"\\data\\Char\\" + baseName;
    DWORD attrs = GetFileAttributesW(candidate.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return false;
    }
    outRedirectPath = candidate;
    if (cfg.logEnabled) WriteLog(L"[Redirect] %s -> %s", baseName.c_str(), candidate.c_str());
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
            WriteLog(L"[Init] bbcf_cpu_ai_loader v%S | IAT A=%d W=%d | Consume=%d Training=%d UI=%d | tactics=%d plans=%zu",
                     BBCF_CPU_AI_VERSION, g_iatOkA ? 1 : 0, g_iatOkW ? 1 : 0,
                     g_consumeHookOk ? 1 : 0, g_trainingHookOk ? 1 : 0, g_overlayHookOk ? 1 : 0,
                     g_charTacticsCount, g_fighterPlans.size());
        }
    });
}

HANDLE WINAPI HookedCreateFileA(
    LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
    LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition,
    DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    LogInitOnce();
    if (lpFileName != nullptr && dwCreationDisposition == OPEN_EXISTING && (dwDesiredAccess & GENERIC_WRITE) == 0) {
        std::wstring redirected;
        if (TryResolveRedirectW(AnsiToWide(lpFileName), redirected)) {
            std::string ansiRedir = WideToAnsi(redirected);
            return g_origCreateFileA(ansiRedir.c_str(), dwDesiredAccess, dwShareMode, lpSecurityAttributes,
                                     dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
        }
    }
    return g_origCreateFileA(lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes,
                             dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

HANDLE WINAPI HookedCreateFileW(
    LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
    LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition,
    DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    LogInitOnce();
    if (lpFileName != nullptr && dwCreationDisposition == OPEN_EXISTING && (dwDesiredAccess & GENERIC_WRITE) == 0) {
        std::wstring redirected;
        if (TryResolveRedirectW(lpFileName, redirected)) {
            return g_origCreateFileW(redirected.c_str(), dwDesiredAccess, dwShareMode, lpSecurityAttributes,
                                     dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
        }
    }
    return g_origCreateFileW(lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes,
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
        if (_stricmp(reinterpret_cast<const char*>(base + desc->Name), dllName) != 0) continue;
        auto* origThunk = reinterpret_cast<IMAGE_THUNK_DATA*>(
            base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
        auto* iatThunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->FirstThunk);
        for (; origThunk->u1.AddressOfData != 0; ++origThunk, ++iatThunk) {
            if (IMAGE_SNAP_BY_ORDINAL(origThunk->u1.Ordinal)) continue;
            auto* byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + origThunk->u1.AddressOfData);
            if (strcmp(reinterpret_cast<const char*>(byName->Name), funcName) != 0) continue;
            DWORD oldProt = 0;
            if (!VirtualProtect(&iatThunk->u1.Function, sizeof(void*), PAGE_READWRITE, &oldProt)) return false;
            if (outOrig && !*outOrig) *outOrig = reinterpret_cast<void*>(iatThunk->u1.Function);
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
    g_realDinput = LoadLibraryW((std::wstring(sysDir, len) + L"\\dinput8.dll").c_str());
    if (!g_realDinput) return false;
    g_origDirectInput8Create = reinterpret_cast<DirectInput8Create_t>(GetProcAddress(g_realDinput, "DirectInput8Create"));
    return g_origDirectInput8Create != nullptr;
}

bool IsGhostWorker() {
    wchar_t worker[8] = {};
    const DWORD len = GetEnvironmentVariableW(L"BBCF_IM_WORKER", worker, 8);
    return len > 0 && len < 8 && _wtoi(worker) > 0;
}

void InitLoader() {
    // Leave Improvement Mod's Ghost recording and test helpers alone.
    // DirectInput still forwards to the system DLL.
    if (IsGhostWorker()) return;

    g_exeDir = GetModuleDirW(GetModuleHandleW(nullptr));
    g_iniPath = g_exeDir + L"\\bbcf_cpu_ai.ini";
    g_logPath = g_exeDir + L"\\BBCF_CPU_AI\\loader.log";

    ReloadConfigFromIni();
    LoadCharTacticsTable();
    LoadFighterPlans();

    HMODULE exeMod = GetModuleHandleW(nullptr);
    g_iatOkA = PatchModuleIAT(exeMod, "KERNEL32.dll", "CreateFileA",
                              reinterpret_cast<void*>(&HookedCreateFileA), reinterpret_cast<void**>(&g_origCreateFileA));
    g_iatOkW = PatchModuleIAT(exeMod, "KERNEL32.dll", "CreateFileW",
                              reinterpret_cast<void*>(&HookedCreateFileW), reinterpret_cast<void**>(&g_origCreateFileW));
    g_consumeHookOk = InstallConsumeInputHook();
    g_trainingHookOk = InstallTrainingCpuFlagHook();
    g_overlayHookOk = InstallOverlayUIHook();
}

} // namespace

void WriteLog(const wchar_t* fmt, ...) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logPath.empty()) return;
    size_t slash = g_logPath.find_last_of(L"\\/");
    if (slash != std::wstring::npos) CreateDirectoryW(g_logPath.substr(0, slash).c_str(), nullptr);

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
    if (dos->e_lfanew <= 0 || dos->e_lfanew > 0x100000) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(outBase + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) return false;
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
    if (saveToIni) SaveConfigLocked(cfg);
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

extern "C" HRESULT WINAPI DirectInput8Create(
    HINSTANCE hinst, DWORD dwVersion, REFIID riidltf, LPVOID* ppvOut, LPUNKNOWN punkOuter) {
    LogInitOnce();
    if (!EnsureRealDinputLoaded()) return E_FAIL;
    return g_origDirectInput8Create(hinst, dwVersion, riidltf, ppvOut, punkOuter);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        InitLoader();
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        ShutdownOverlayUI();
    }
    return TRUE;
}
