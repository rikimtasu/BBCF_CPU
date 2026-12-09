#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <string>

struct LoaderConfig {
    bool enabled = true;
    bool disableInOnline = true;
    bool disableInReplay = true;
    bool logEnabled = true;

    bool enableTacticalHook = true;
    bool enableOverlayUI = true;
    bool showHudToast = true;
    int menuHotkey = VK_F9; // Default F9 (zero conflict with BBCF-IM F1/F2!)

    // v3.6 Boss Offense, Combo & Aggressive Meter Usage
    bool enableComboSequencer = true;
    bool enableSaveMeterForKill = false; // false = spend EX/Super/OD aggressively on confirmed hits!
    int killHpBonusMargin = 0; // -500..+1000 fine tune on lethal threshold
    bool enableOkizeme = true;
    bool enableDashNeutral = true;
    bool enableSmartBurstTech = true;

    // v2 Defense & BBCF Mechanics
    bool enableIronDefense = true;
    bool enableInputReading = true;
    bool enableHitboxGate = true;
    bool enableBarrierBrake = true;
    bool enableBarrierGuard = true;
    bool enableInstantBlock = true;

    // v5.0 Real-Time Adaptive Opponent Habit Learning ("Mind-Reader")
    bool enableAdaptiveLearning = true;

    // v5.1 CPU vs CPU Mode & Engine Authority (BOTH P1 & P2 default to Boss CPU AI!)
    bool enableCpuVsCpu = false;
    int cpuVsCpuP1Role = 0;       // 0 = Boss Tactical, 1 = Human-Like, 2 = Vanilla Native CPU
    int cpuVsCpuP2Role = 0;       // Default: BOTH P1 & P2 use Boss Tactical CPU AI!
    bool enforceBossAuthority = true; // Sets CharData+0x1E6A8=1 & suppresses rogue native CPU buttons

    std::wstring profile = L"boss";
    std::wstring modDir = L"BBCF_CPU_AI";
};

enum CpuSlotRole : int {
    kRoleBoss = 0,
    kRoleHuman = 1,
    kRoleVanilla = 2
};

struct LiveMatchTelemetry {
    bool inMatch = false;
    bool activeOnCpu = false;
    bool cpuVsCpuActive = false;
    bool onlineBypass = false;
    int cpuPlayerNum = 0; // 1 or 2 (or 3 = BOTH P1 & P2 in CPU vs CPU)
    int gameMode = -1;
    int pType0 = 1;
    int pType1 = 1;

    char selfAbbr[8] = {};
    char enemyAbbr[8] = {};
    int32_t selfHP = 0;
    int32_t selfMaxHP = 10000;
    int32_t selfHeat = 0;      // 0..10000
    int32_t selfOD = 0;        // 0..100000
    int32_t selfODLeft = 0;
    int32_t selfBarrier = 10000;

    int32_t enemyHP = 0;
    int32_t enemyMaxHP = 10000;
    int32_t enemyHeat = 0;
    int32_t enemyOD = 0;
    int32_t enemyBarrier = 10000;
    int32_t dx = 0;
    int32_t enemyHitstun = 0;
    int32_t enemyBlockstun = 0;
    int32_t enemyHitCount = 0;

    bool lethalKillReady = false;
    bool meterSavedMode = false;
    char lastMode[48] = "Standby";
    char p1LastMode[48] = "Standby";
    char p2LastMode[48] = "Standby";

    // CPU vs CPU Benchmark Scoreboard
    int p1RoundWins = 0;
    int p2RoundWins = 0;
    int drawRounds = 0;
    int totalRounds = 0;

    // v5.0 Real-Time Adaptive Opponent Habit Profile (0..100%)
    int adaptSamples = 0;
    int adaptTurtlePct = 0;
    int adaptMashPct = 0;
    int adaptDpPct = 0;
    int adaptJumpPct = 0;
    int adaptZonePct = 0;
    int adaptRushPct = 0;
    int adaptThrowPct = 0;
    char adaptTopMove[32] = "-";
    int adaptTopMoveCount = 0;
    char adaptCounterPlan[64] = "Gathering opponent habits...";
};

LoaderConfig GetConfigCopy();
void SetConfigAndApply(const LoaderConfig& cfg, bool saveToIni);
LoaderConfig ReloadConfigFromIni();
LiveMatchTelemetry GetLiveTelemetry();
void ResetCpuVsCpuScoreboard();
void ResetAdaptiveHabits();
bool IsHostBbcfExe(uintptr_t& outBase, DWORD& outImageSize);
void WriteLog(const wchar_t* fmt, ...);
