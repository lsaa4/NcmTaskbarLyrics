#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "config.h"
#include "lyric_engine.h"
#include "smtc_client.h"
#include "taskbar_ui.h"

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    // Single-instance guard
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\NcmTaskbarLyrics_SingleInstance_AF49");
    if (!hMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    // Per-Monitor V2 DPI awareness for razor-sharp text on all displays
    if (HMODULE hUser32 = GetModuleHandleW(L"user32.dll")) {
        using FnSetDpiCtx = BOOL(WINAPI*)(void*);
        auto fn = reinterpret_cast<FnSetDpiCtx>(reinterpret_cast<void*>(GetProcAddress(hUser32, "SetProcessDpiAwarenessContext")));
        if (fn) fn(reinterpret_cast<void*>(static_cast<intptr_t>(-4))); // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
        else SetProcessDPIAware();
    }

    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    AppConfig config;
    config.Load();

    SmtcClient smtc;
    LyricEngine lyrics;

    lyrics.Start([&smtc](uint64_t /*trackVer*/, int64_t durationMs) {
        if (durationMs > 0) {
            smtc.SetTrackDurationFallbackMs(durationMs);
        }
    });
    smtc.Start(config.onlyNetEase);

    TaskbarLyricsUI ui(hInstance, config, smtc, lyrics);
    if (ui.Create()) {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        ui.Destroy();
    }

    smtc.Stop();
    lyrics.Stop();

    if (SUCCEEDED(hrCom)) {
        CoUninitialize();
    }
    CloseHandle(hMutex);
    return 0;
}
