#include "overlay_ui.h"
#include "ai_config.h"
#include "version.h"

#include <d3d9.h>
#include <cstdio>
#include <cstring>
#include <cwchar>

#include "imgui/imgui.h"
#include "imgui/imgui_impl_dx9.h"
#include "imgui/imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

// Verified BBCF.exe (Steam x86) EndScene call-site:
//   0x3B8B4: 8B 46 30          mov eax, [esi+30h]
//   0x3B8B7: 50                push eax
//   0x3B8B8: 8B 08             mov ecx, [eax]
//   0x3B8BA: FF 91 A8 00 00 00 call dword ptr [ecx+0A8h]  ; IDirect3DDevice9::EndScene()
constexpr uintptr_t kEndSceneSigRva = 0x3B8B4;
constexpr uintptr_t kEndSceneCallRva = 0x3B8BA;
constexpr size_t kEndSceneCallPatchLen = 6;

using Reset_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using ResetEx_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*);

bool g_overlayInstalled = false;
bool g_imguiInitialized = false;
bool g_uiOpen = false;
bool g_hotkeyPrevDown = false;
DWORD g_firstRenderTick = 0;
DWORD g_saveNoticeTick = 0;

const char* HotkeyName(int vk) {
    switch (vk) {
        case VK_F8: return "F8";
        case VK_F9: return "F9";
        case VK_F10: return "F10";
        case VK_INSERT: return "Insert";
        case VK_HOME: return "Home";
        default: return "F9";
    }
}

IDirect3DDevice9* g_device = nullptr;
HWND g_gameHwnd = nullptr;
WNDPROC g_origWndProc = nullptr;
ImGuiContext* g_imguiCtx = nullptr;

Reset_t g_origReset = nullptr;
ResetEx_t g_origResetEx = nullptr;
void** g_hookedVtbl = nullptr;

bool g_reentrantGuard = false;

void ApplyTheme() {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 5.0f;
    s.FrameRounding = 3.0f;
    s.GrabRounding = 3.0f;
    s.ScrollbarRounding = 3.0f;
    s.WindowPadding = ImVec2(10.0f, 8.0f);
    s.FramePadding = ImVec2(6.0f, 3.0f);
    s.ItemSpacing = ImVec2(8.0f, 5.0f);
    s.WindowBorderSize = 1.0f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.07f, 0.09f, 0.13f, 0.93f);
    c[ImGuiCol_TitleBg] = ImVec4(0.09f, 0.16f, 0.27f, 0.96f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.11f, 0.26f, 0.45f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.24f, 0.56f, 0.86f, 0.65f);
    c[ImGuiCol_FrameBg] = ImVec4(0.12f, 0.16f, 0.23f, 0.90f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.28f, 0.42f, 0.95f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.22f, 0.38f, 0.58f, 1.00f);
    c[ImGuiCol_CheckMark] = ImVec4(0.38f, 0.82f, 1.00f, 1.00f);
    c[ImGuiCol_SliderGrab] = ImVec4(0.30f, 0.72f, 0.98f, 1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.45f, 0.86f, 1.00f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.15f, 0.34f, 0.56f, 0.88f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.48f, 0.76f, 0.95f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.28f, 0.58f, 0.88f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.15f, 0.34f, 0.56f, 0.75f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.22f, 0.48f, 0.76f, 0.90f);
    c[ImGuiCol_Separator] = ImVec4(0.24f, 0.50f, 0.78f, 0.45f);
}

LRESULT CALLBACK HookedWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (g_imguiInitialized && g_uiOpen && g_imguiCtx != nullptr) {
        ImGuiContext* prevCtx = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(g_imguiCtx);
        ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam);
        const ImGuiIO& io = ImGui::GetIO();
        const bool blockMouse = io.WantCaptureMouse &&
                                (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST);
        const LoaderConfig curCfg = GetConfigCopy();
        const bool blockKey = io.WantCaptureKeyboard &&
                              (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_CHAR) &&
                              wParam != VK_F1 && wParam != VK_F2 && static_cast<int>(wParam) != curCfg.menuHotkey;
        ImGui::SetCurrentContext(prevCtx);
        if (blockMouse || blockKey) {
            return TRUE;
        }
    }
    return CallWindowProcW(g_origWndProc, hWnd, msg, wParam, lParam);
}

HRESULT STDMETHODCALLTYPE HookedReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pParams) {
    if (g_imguiInitialized && g_imguiCtx != nullptr) {
        ImGuiContext* prevCtx = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(g_imguiCtx);
        ImGui_ImplDX9_InvalidateDeviceObjects();
        ImGui::SetCurrentContext(prevCtx);
    }
    HRESULT hr = g_origReset(dev, pParams);
    if (SUCCEEDED(hr) && g_imguiInitialized && g_imguiCtx != nullptr) {
        ImGuiContext* prevCtx = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(g_imguiCtx);
        ImGui_ImplDX9_CreateDeviceObjects();
        ImGui::SetCurrentContext(prevCtx);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookedResetEx(IDirect3DDevice9Ex* dev, D3DPRESENT_PARAMETERS* pParams, D3DDISPLAYMODEEX* pMode) {
    if (g_imguiInitialized && g_imguiCtx != nullptr) {
        ImGuiContext* prevCtx = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(g_imguiCtx);
        ImGui_ImplDX9_InvalidateDeviceObjects();
        ImGui::SetCurrentContext(prevCtx);
    }
    HRESULT hr = g_origResetEx(dev, pParams, pMode);
    if (SUCCEEDED(hr) && g_imguiInitialized && g_imguiCtx != nullptr) {
        ImGuiContext* prevCtx = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(g_imguiCtx);
        ImGui_ImplDX9_CreateDeviceObjects();
        ImGui::SetCurrentContext(prevCtx);
    }
    return hr;
}

void HookDeviceResetVtable(IDirect3DDevice9* dev) {
    if (!dev || g_hookedVtbl != nullptr) return;
    void** vtbl = *reinterpret_cast<void***>(dev);
    if (!vtbl) return;

    DWORD oldProt = 0;
    if (VirtualProtect(&vtbl[16], sizeof(void*), PAGE_READWRITE, &oldProt)) {
        g_origReset = reinterpret_cast<Reset_t>(vtbl[16]);
        vtbl[16] = reinterpret_cast<void*>(&HookedReset);
        VirtualProtect(&vtbl[16], sizeof(void*), oldProt, &oldProt);
    }

    // Check if device implements IDirect3DDevice9Ex before hooking vtbl[132] (ResetEx)
    IDirect3DDevice9Ex* devEx = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(IDirect3DDevice9Ex), reinterpret_cast<void**>(&devEx))) && devEx) {
        void** vtblEx = *reinterpret_cast<void***>(devEx);
        if (vtblEx && VirtualProtect(&vtblEx[132], sizeof(void*), PAGE_READWRITE, &oldProt)) {
            g_origResetEx = reinterpret_cast<ResetEx_t>(vtblEx[132]);
            vtblEx[132] = reinterpret_cast<void*>(&HookedResetEx);
            VirtualProtect(&vtblEx[132], sizeof(void*), oldProt, &oldProt);
        }
        devEx->Release();
    }
    g_hookedVtbl = vtbl;
}

bool EnsureImGuiInitialized(IDirect3DDevice9* dev) {
    if (g_imguiInitialized) return true;
    if (!dev) return false;

    D3DDEVICE_CREATION_PARAMETERS cp{};
    if (FAILED(dev->GetCreationParameters(&cp)) || !cp.hFocusWindow) {
        return false;
    }

    g_device = dev;
    g_gameHwnd = cp.hFocusWindow;
    g_firstRenderTick = GetTickCount();

    ImGuiContext* prevCtx = ImGui::GetCurrentContext();
    g_imguiCtx = ImGui::CreateContext();
    ImGui::SetCurrentContext(g_imguiCtx);

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // Don't clutter BBCF folder with imgui.ini
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ApplyTheme();

    ImGui_ImplWin32_Init(g_gameHwnd);
    ImGui_ImplDX9_Init(g_device);
    ImGui::SetCurrentContext(prevCtx);

    g_origWndProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(g_gameHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&HookedWndProc)));

    HookDeviceResetVtable(dev);
    g_imguiInitialized = true;
    const LoaderConfig initCfg = GetConfigCopy();
    WriteLog(L"[OverlayUI] Dear ImGui initialized on HWND=0x%p (Press %S to open/close)", g_gameHwnd, HotkeyName(initCfg.menuHotkey));
    return true;
}

void DrawStartupToast(DWORD now, int menuHotkey) {
    if (g_uiOpen || g_firstRenderTick == 0) return;
    const DWORD elapsed = now - g_firstRenderTick;
    if (elapsed > 6500) return;

    float alpha = 0.90f;
    if (elapsed > 5000) {
        alpha = 0.90f * (1.0f - static_cast<float>(elapsed - 5000) / 1500.0f);
    }

    ImGui::SetNextWindowPos(ImVec2(14.0f, 14.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(alpha);
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##CpuAiToast", nullptr, flags)) {
        ImGui::TextColored(ImVec4(0.42f, 0.85f, 1.0f, 1.0f), "BBCF CPU AI v" BBCF_CPU_AI_VERSION);
        ImGui::SameLine();
        ImGui::Text("Press [%s]", HotkeyName(menuHotkey));
    }
    ImGui::End();
}

void DrawGhostCoverage(const char* code, const char* opponent, const GhostCoverage& coverage) {
    if (!coverage.loaded) {
        ImGui::Text("%s: no preferences loaded", code);
    } else if (!coverage.replays) {
        ImGui::Text("%s: preferences loaded; coverage unknown", code);
    } else {
        ImGui::Text("%s: %d replays, %d dated, %d vs %s", code, coverage.replays,
                    coverage.dated, coverage.vsOpponent, opponent);
        if (coverage.vsOpponent < 20) ImGui::TextDisabled("Limited matchup data (under 20 replays)");
        if (coverage.dated * 10LL < coverage.replays * 9LL) ImGui::TextDisabled("Under 90%% of replays dated");
    }
}

void DrawConfigWindow(DWORD now) {
    if (!g_uiOpen) return;

    LoaderConfig cfg = GetConfigCopy();
    const LiveMatchTelemetry tel = GetLiveTelemetry();
    bool changed = false;

    ImGui::SetNextWindowSize(ImVec2(410.0f, 360.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(32.0f, 44.0f), ImGuiCond_FirstUseEver);

    char winTitle[96];
    sprintf_s(winTitle, "BBCF CPU AI [%s]###CpuAiCfg", HotkeyName(cfg.menuHotkey));

    if (ImGui::Begin(winTitle, &g_uiOpen)) {
        if (tel.onlineBypass) {
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "STATUS: ONLINE / REPLAY BYPASS");
        } else if (tel.cpuVsCpuActive) {
            ImGui::TextColored(ImVec4(0.98f, 0.75f, 0.25f, 1.0f),
                               "STATUS: CPU vs CPU (%s vs %s) | Rounds %d-%d",
                               tel.selfAbbr, tel.enemyAbbr, tel.p1RoundWins, tel.p2RoundWins);
        } else if (tel.activeOnCpu) {
            ImGui::TextColored(ImVec4(0.32f, 0.95f, 0.52f, 1.0f),
                               "STATUS: ACTIVE on P%d (%s vs %s) | Mode=%d",
                               tel.cpuPlayerNum, tel.selfAbbr, tel.enemyAbbr, tel.gameMode);
        } else {
            ImGui::TextColored(ImVec4(0.72f, 0.80f, 0.90f, 1.0f),
                               "STATUS: STANDBY (Enter VS/Arcade/Training vs CPU)");
        }

        if (tel.activeOnCpu) {
            ImGui::Separator();
            if (tel.cpuVsCpuActive) {
                ImGui::Text("P1 (%s): HP %d/%d | Heat %d%% | OD %d%% | Bar %d%%",
                            tel.selfAbbr, tel.selfHP, tel.selfMaxHP, tel.selfHeat / 100, tel.selfOD / 1000, tel.selfBarrier / 100);
                ImGui::TextColored(ImVec4(0.45f, 0.90f, 1.0f, 1.0f), "  P1 AI: %s", tel.p1LastMode);
                ImGui::Text("P2 (%s): HP %d/%d | Heat %d%% | OD %d%% | Bar %d%%",
                            tel.enemyAbbr, tel.enemyHP, tel.enemyMaxHP, tel.enemyHeat / 100, tel.enemyOD / 1000, tel.enemyBarrier / 100);
                ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.45f, 1.0f), "  P2 AI: %s", tel.p2LastMode);
            } else {
                ImGui::Text("CPU: HP %d/%d | Heat %d%% | OD %d%% | Bar %d%%",
                            tel.selfHP, tel.selfMaxHP, tel.selfHeat / 100, tel.selfOD / 1000, tel.selfBarrier / 100);
                ImGui::Text("FLOW: %s (%d/10000)",
                            tel.selfFlowActive ? "ACTIVE" : "Building", tel.selfFlowPoints);
                ImGui::Text("OPP: HP %d/%d | dx=%d | Hit=%d Blk=%d Combo=%d",
                            tel.enemyHP, tel.enemyMaxHP, tel.dx, tel.enemyHitstun, tel.enemyBlockstun, tel.enemyHitCount);
                ImGui::TextColored(ImVec4(0.95f, 0.88f, 0.45f, 1.0f), "ACTION: %s", tel.lastMode);
            }
            ImGui::Text("WALL PROBE: max|selfX|=%d max|oppX|=%d", tel.maxAbsSelfX, tel.maxAbsEnemyX);
        }

        ImGui::Separator();
        changed |= ImGui::Checkbox("Enable CPU AI Mod", &cfg.enabled);

        if (ImGui::CollapsingHeader("Replay-Inspired Ghost Style", ImGuiTreeNodeFlags_DefaultOpen)) {
            changed |= ImGui::Checkbox("Use replay-learned preferences", &cfg.enableGhostStyle);
            ImGui::SetNextItemWidth(180.0f);
            changed |= ImGui::SliderInt("Style influence", &cfg.ghostStyleWeight, 0, 100, "%d%%");
            if (tel.activeOnCpu && !tel.onlineBypass && cfg.enabled && cfg.enableGhostStyle && cfg.ghostStyleWeight) {
                if (!tel.cpuVsCpuActive || cfg.cpuVsCpuP1Role == kRoleModded)
                    DrawGhostCoverage(tel.selfAbbr, tel.enemyAbbr, tel.selfGhost);
                if (tel.cpuVsCpuActive && cfg.cpuVsCpuP2Role == kRoleModded)
                    DrawGhostCoverage(tel.enemyAbbr, tel.selfAbbr, tel.enemyGhost);
            }
            ImGui::TextWrapped("Replay data biases eligible legal moves and confirms. Defensive reactions and combo validation stay in control.");
        }

        if (ImGui::CollapsingHeader("CPU vs CPU Mode (VS / Training)", ImGuiTreeNodeFlags_DefaultOpen)) {
            changed |= ImGui::Checkbox("Enable CPU vs CPU (P1 & P2 both AI)", &cfg.enableCpuVsCpu);
            static const char* kRoleLabels[] = {"Modded AI", "Vanilla CPU"};
            ImGui::SetNextItemWidth(145.0f);
            changed |= ImGui::Combo("P1", &cfg.cpuVsCpuP1Role, kRoleLabels, 2);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(145.0f);
            changed |= ImGui::Combo("P2", &cfg.cpuVsCpuP2Role, kRoleLabels, 2);

            if (ImGui::Button("Modded vs Vanilla")) {
                cfg.enableCpuVsCpu = true;
                cfg.cpuVsCpuP1Role = kRoleModded;
                cfg.cpuVsCpuP2Role = kRoleVanilla;
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Modded vs Modded")) {
                cfg.enableCpuVsCpu = true;
                cfg.cpuVsCpuP1Role = kRoleModded;
                cfg.cpuVsCpuP2Role = kRoleModded;
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Reset Score")) {
                ResetCpuVsCpuScoreboard();
            }
            if (tel.totalRounds > 0) {
                const float p1Pct = (100.0f * static_cast<float>(tel.p1RoundWins)) / static_cast<float>(tel.totalRounds);
                ImGui::TextColored(ImVec4(0.42f, 0.95f, 0.62f, 1.0f),
                                   "Score: P1 %d - %d P2 (Draws %d, Total %d | P1 %.1f%%)",
                                   tel.p1RoundWins, tel.p2RoundWins, tel.drawRounds, tel.totalRounds, p1Pct);
            }
        }

        if (ImGui::CollapsingHeader("Combo Replay (Training)", ImGuiTreeNodeFlags_DefaultOpen)) {
            ComboReplayControl& rep = g_replayControl;
            changed |= ImGui::Checkbox("Replay verified routes on the dummy CPU", &rep.enabled);
            ImGui::SameLine();
            changed |= ImGui::Checkbox("Paused", &rep.paused);
            ImGui::SameLine();
            changed |= ImGui::Checkbox("Loop", &rep.loop);
            if (rep.active) {
                ImGui::Text("Route %d/%d (%s): %s", rep.routeIndex + 1, rep.routeTotal, rep.charAbbr, rep.routeDesc);
                ImGui::TextColored(ImVec4(0.45f, 0.90f, 1.0f, 1.0f), "%s", rep.status);
                if (rep.outcome[0] != '\0') {
                    ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.40f, 1.0f), "Last: %s", rep.outcome);
                }
                ImGui::Text("Completed %d | Dropped %d | No-confirm %d | Skipped %d", rep.completed, rep.dropped, rep.whiffed, rep.skipped);
            } else {
                ImGui::TextColored(ImVec4(0.72f, 0.80f, 0.90f, 1.0f),
                                   tel.gameMode == 6 ? "Waiting for the P2 dummy slot..." : "Enable in Training mode (P2 dummy slot).");
            }
            if (ImGui::Button("Prev Route")) rep.requestPrev++;
            ImGui::SameLine();
            if (ImGui::Button("Next Route")) rep.requestNext++;
            ImGui::SameLine();
            if (ImGui::Button("Restart")) rep.requestRestart++;
            ImGui::TextWrapped(
                "P2 positions for the route before pressing its starter. With CPU vs CPU on, "
                "P2 waits for P1 to miss an attack and picks a route that fits the remaining recovery. "
                "For a stationary target, turn CPU vs CPU off and stand, crouch, or jump as P1. "
                "Heat and Burst must cover the chosen route.");
        }

        if (ImGui::CollapsingHeader("Safety, Hotkey & INI")) {
            static const int kHotkeys[] = {VK_F9, VK_F8, VK_F10, VK_INSERT, VK_HOME};
            static const char* kHotkeyLabels[] = {"F9 (Default)", "F8", "F10", "Insert", "Home"};
            int hkIdx = 0;
            for (int i = 0; i < 5; ++i) {
                if (cfg.menuHotkey == kHotkeys[i]) hkIdx = i;
            }
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::Combo("Menu Hotkey", &hkIdx, kHotkeyLabels, 5)) {
                cfg.menuHotkey = kHotkeys[hkIdx];
                changed = true;
            }
            changed |= ImGui::Checkbox("Auto-Disable in Online", &cfg.disableInOnline);
            changed |= ImGui::Checkbox("Auto-Disable in Replay Theater", &cfg.disableInReplay);
            changed |= ImGui::Checkbox("Startup Toast Notification", &cfg.showHudToast);
            changed |= ImGui::Checkbox("Write loader.log", &cfg.logEnabled);
        }

        ImGui::Separator();

        if (ImGui::Button("Save to bbcf_cpu_ai.ini")) {
            SetConfigAndApply(cfg, true);
            g_saveNoticeTick = now;
            changed = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Reload INI")) {
            ReloadConfigFromIni();
            changed = false;
        }
        ImGui::SameLine();
        char closeLbl[32];
        sprintf_s(closeLbl, "Close [%s]", HotkeyName(cfg.menuHotkey));
        if (ImGui::Button(closeLbl)) {
            g_uiOpen = false;
        }

        if (g_saveNoticeTick != 0 && (now - g_saveNoticeTick) < 2500) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "Saved!");
        }
    }
    ImGui::End();

    if (changed) {
        SetConfigAndApply(cfg, false);
    }
}

HRESULT STDMETHODCALLTYPE HookedEndSceneCall(IDirect3DDevice9* dev) {
    if (dev != nullptr && !g_reentrantGuard) {
        g_reentrantGuard = true;
        const LoaderConfig cfg = GetConfigCopy();
        if (cfg.enableOverlayUI && EnsureImGuiInitialized(dev)) {
            const bool isFocused = (GetForegroundWindow() == g_gameHwnd);
            const bool hkDown = isFocused && ((GetAsyncKeyState(cfg.menuHotkey) & 0x8000) != 0);
            if (hkDown && !g_hotkeyPrevDown) {
                g_uiOpen = !g_uiOpen;
            }
            g_hotkeyPrevDown = hkDown;

            const DWORD now = GetTickCount();
            const bool wantToast = cfg.showHudToast && !g_uiOpen && g_firstRenderTick != 0 && (now - g_firstRenderTick) <= 6500;
            if (g_uiOpen || wantToast) {
                ImGuiContext* prevCtx = ImGui::GetCurrentContext();
                ImGui::SetCurrentContext(g_imguiCtx);

                ImGuiIO& io = ImGui::GetIO();
                io.MouseDrawCursor = g_uiOpen;

                ImGui_ImplDX9_NewFrame();
                ImGui_ImplWin32_NewFrame();
                ImGui::NewFrame();

                if (wantToast) {
                    DrawStartupToast(now, cfg.menuHotkey);
                }
                if (g_uiOpen) {
                    DrawConfigWindow(now);
                }

                ImGui::EndFrame();
                ImGui::Render();
                ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());

                ImGui::SetCurrentContext(prevCtx);
            }
        }
        g_reentrantGuard = false;
    }

    // Forward straight to device->EndScene() (which executes BBCF-Improvement-Mod's wrapper + real d3d9 EndScene)
    return dev->EndScene();
}

} // namespace

bool InstallOverlayUIHook() {
    if (g_overlayInstalled) return true;
    uintptr_t base = 0;
    DWORD imgSize = 0;
    if (!IsHostBbcfExe(base, imgSize)) return false;
    if (kEndSceneCallRva + kEndSceneCallPatchLen > imgSize) return false;

    static constexpr uint8_t kExpectedSig[12] = {
        0x8B, 0x46, 0x30,             // mov eax, [esi+30h]
        0x50,                         // push eax
        0x8B, 0x08,                   // mov ecx, [eax]
        0xFF, 0x91, 0xA8, 0x00, 0x00, 0x00 // call dword ptr [ecx+0A8h]
    };
    const auto* sigPtr = reinterpret_cast<const uint8_t*>(base + kEndSceneSigRva);
    if (memcmp(sigPtr, kExpectedSig, sizeof(kExpectedSig)) != 0) {
        return false;
    }

    auto* patchPtr = reinterpret_cast<uint8_t*>(base + kEndSceneCallRva);
    DWORD oldProt = 0;
    if (!VirtualProtect(patchPtr, kEndSceneCallPatchLen, PAGE_EXECUTE_READWRITE, &oldProt)) {
        return false;
    }

    patchPtr[0] = 0xE8; // CALL rel32 -> HookedEndSceneCall (__stdcall, pops pushed dev!)
    const intptr_t rel = reinterpret_cast<intptr_t>(&HookedEndSceneCall) -
                         reinterpret_cast<intptr_t>(patchPtr + 5);
    *reinterpret_cast<int32_t*>(patchPtr + 1) = static_cast<int32_t>(rel);
    patchPtr[5] = 0x90; // NOP 6th byte

    VirtualProtect(patchPtr, kEndSceneCallPatchLen, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), patchPtr, kEndSceneCallPatchLen);
    g_overlayInstalled = true;
    return true;
}

void ShutdownOverlayUI() {
    if (g_origWndProc && g_gameHwnd && IsWindow(g_gameHwnd)) {
        SetWindowLongPtrW(g_gameHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_origWndProc));
        g_origWndProc = nullptr;
    }
    if (g_imguiInitialized && g_imguiCtx != nullptr) {
        ImGuiContext* prevCtx = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(g_imguiCtx);
        ImGui_ImplDX9_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext(g_imguiCtx);
        ImGui::SetCurrentContext(prevCtx);
        g_imguiCtx = nullptr;
        g_imguiInitialized = false;
    }
}
