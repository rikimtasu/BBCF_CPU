#pragma once

// Installs the BBCF.exe EndScene call-site hook (0x3B8BA) for the in-game Dear ImGui config UI (F2).
// Zero conflict with BBCF-Improvement-Mod (which wraps IDirect3DDevice9Ex via Direct3DCreate9Ex).
bool InstallOverlayUIHook();
void ShutdownOverlayUI();
