#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <string>

enum CpuSlotRole : int {
    kRoleModded = 0,
    kRoleVanilla = 1
};

struct LoaderConfig {
    bool enabled = true;
    bool disableInOnline = true;
    bool disableInReplay = true;
    bool logEnabled = true;

    bool enableOverlayUI = true;
    bool showHudToast = true;
    int menuHotkey = VK_F9;

    // Optional replay-conditioned choice style. The profile is an offline
    // aggregate of recorded human choices and never replaces verified routes
    // or defensive reactions.
    bool enableGhostStyle = true;
    int ghostStyleWeight = 35; // 0..100, influence on eligible action scoring

    // CPU vs CPU mode (Versus / Training): 0 = Modded AI, 1 = Vanilla CPU.
    bool enableCpuVsCpu = false;
    int cpuVsCpuP1Role = kRoleModded;
    int cpuVsCpuP2Role = kRoleModded;

    std::wstring modDir = L"BBCF_CPU_AI";
};

struct GhostCoverage {
    bool loaded = false;
    int replays = 0;
    int dated = 0;
    int vsOpponent = 0;
};

struct LiveMatchTelemetry {
    bool inMatch = false;
    bool activeOnCpu = false;
    bool cpuVsCpuActive = false;
    bool onlineBypass = false;
    int cpuPlayerNum = 0; // 1, 2, or 3 (both in CPU vs CPU)
    int gameMode = -1;

    char selfAbbr[8] = {};
    char enemyAbbr[8] = {};
    GhostCoverage selfGhost, enemyGhost;
    int32_t selfHP = 0;
    int32_t selfMaxHP = 10000;
    int32_t selfHeat = 0;      // 0..10000
    int32_t selfOD = 0;        // 0..100000
    int32_t selfBarrier = 10000;
    int32_t selfFlowPoints = 0;
    bool selfFlowActive = false;

    int32_t enemyHP = 0;
    int32_t enemyMaxHP = 10000;
    int32_t enemyHeat = 0;
    int32_t enemyOD = 0;
    int32_t enemyBarrier = 10000;
    int32_t dx = 0;
    int32_t enemyHitstun = 0;
    int32_t enemyBlockstun = 0;
    int32_t enemyHitCount = 0;
    // Session maxima of |posX| for stage-bound derivation (wall contact pins
    // the exact clamp value; used to enable corner-verified routes later).
    int32_t maxAbsSelfX = 0;
    int32_t maxAbsEnemyX = 0;

    char lastMode[48] = "Standby";
    char p1LastMode[48] = "Standby";
    char p2LastMode[48] = "Standby";

    int p1RoundWins = 0;
    int p2RoundWins = 0;
    int drawRounds = 0;
    int totalRounds = 0;
};

// Training-mode combo route replay (overlay-driven checker, runtime only,
// never persisted to the INI). The loader cpp owns the instance; the overlay
// writes the control fields, the per-slot drivers publish status fields.
struct ComboReplayControl {
    bool enabled = false;
    bool paused = false;
    bool loop = true;
    int requestNext = 0;
    int requestPrev = 0;
    int requestRestart = 0;
    // Status (written by the game thread when a replay driver is active).
    bool active = false;
    char charAbbr[8] = {};
    int routeIndex = -1;
    int routeTotal = 0;
    char routeDesc[96] = {};
    char status[96] = {};
    char outcome[64] = {};
    int completed = 0;
    int dropped = 0;
    int whiffed = 0;
    int skipped = 0; // starter hit, but the queued route was refused at confirm
};

extern ComboReplayControl g_replayControl;

LoaderConfig GetConfigCopy();
void SetConfigAndApply(const LoaderConfig& cfg, bool saveToIni);
LoaderConfig ReloadConfigFromIni();
LiveMatchTelemetry GetLiveTelemetry();
void ResetCpuVsCpuScoreboard();
bool IsHostBbcfExe(uintptr_t& outBase, DWORD& outImageSize);
void WriteLog(const wchar_t* fmt, ...);
