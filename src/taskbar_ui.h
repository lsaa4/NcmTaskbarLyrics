#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <shellapi.h>
#include <cstdint>
#include <string>

#include "config.h"
#include "lyric_engine.h"
#include "smtc_client.h"

class TaskbarLyricsUI {
public:
    TaskbarLyricsUI(HINSTANCE hInstance, AppConfig& config, SmtcClient& smtc, LyricEngine& lyrics);
    ~TaskbarLyricsUI();

    bool Create();
    void Destroy();
    void ShowNotificationBalloon(const std::wstring& title, const std::wstring& msg);

private:
    enum class ButtonId { None = 0, Prev = 1, PlayPause = 2, Next = 3 };

    static LRESULT CALLBACK HostWndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK BarWndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HostWndProc(UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT BarWndProc(UINT msg, WPARAM wParam, LPARAM lParam);

    bool InitGraphics();
    void ReleaseGraphics();
    bool EnsureRenderTarget(int width, int height);
    void RecreateTextFormat();

    bool EnsureBarWindowAttached(HWND trayHwnd);
    void DestroyBarWindow();

    void CreateTrayIcon();
    void RemoveTrayIcon();
    void UpdateTrayTooltip(const std::wstring& text);
    static HICON CreateAppTrayIcon();

    void OnTimerTick();
    void UpdateTaskbarGeometryAndVisibility();
    void EnsureTopOfTaskbarChildren();
    static bool IsSystemLightTaskbar();

    void RenderFrame();
    void ComputeButtonRects(float width, float height, D2D1_RECT_F& rPrev, D2D1_RECT_F& rPlay, D2D1_RECT_F& rNext) const;
    ButtonId HitTestButton(int x, int y) const;

    void ShowContextMenu(POINT screenPt);
    void HandleMenuCommand(UINT cmdId);

    static std::wstring FormatTimeMs(int64_t ms);

    HINSTANCE m_hInst = nullptr;
    HWND m_hostHwnd = nullptr; // Invisible top-level owner for tray icon, timers, context menu, Explorer restart recovery
    HWND m_hwnd = nullptr;     // Native WS_CHILD | WS_EX_LAYERED window embedded directly inside Shell_TrayWnd
    UINT m_msgTaskbarCreated = 0;
    AppConfig& m_config;
    SmtcClient& m_smtc;
    LyricEngine& m_lyrics;

    // Graphics resources
    ID2D1Factory* m_d2dFactory = nullptr;
    IDWriteFactory* m_dwriteFactory = nullptr;
    IWICImagingFactory* m_wicFactory = nullptr;
    IWICBitmap* m_wicBitmap = nullptr;
    ID2D1RenderTarget* m_rt = nullptr;
    IDWriteTextFormat* m_textFormat = nullptr;
    IDWriteTextFormat* m_smallFormat = nullptr;

    HDC m_memDC = nullptr;
    HBITMAP m_dibBitmap = nullptr;
    void* m_dibBits = nullptr;
    int m_rtWidth = 0;
    int m_rtHeight = 0;

    // Tray icon
    NOTIFYICONDATAW m_nid{};
    HICON m_trayIcon = nullptr;
    bool m_trayAdded = false;
    std::wstring m_lastTooltip;

    // Taskbar anchoring & theme state (m_childX / m_childY are relative to Shell_TrayWnd client origin)
    HWND m_taskbarHwnd = nullptr;
    RECT m_taskbarRect{};
    int m_childX = 0;
    int m_childY = 0;
    int m_wndW = 320;
    int m_wndH = 32;
    float m_dpiScale = 1.0f;
    bool m_isLightTaskbar = false;
    bool m_actuallyVisible = false;
    uint64_t m_lastGeomCheckTick = 0;

    // Playback & lyric animation state
    MediaSnapshot m_snap;
    ActiveLyricState m_lyric;
    uint64_t m_lastRequestedTrackVer = 0;
    int m_lastLyricLineIdx = -999;
    std::wstring m_lastDisplayedText;
    uint64_t m_lineChangeTick = 0;
    float m_marqueeOffset = 0.0f;
    uint64_t m_lastFrameTick = 0;

    // Hover & interaction state
    bool m_mouseInside = false;
    bool m_trackingMouse = false;
    float m_hoverAlpha = 0.0f; // 0..1 smooth animation
    float m_hitLeft = 0.0f;
    float m_hitRight = 320.0f;
    ButtonId m_hoverBtn = ButtonId::None;
    ButtonId m_pressedBtn = ButtonId::None;

    // Seek feedback toast & fine lyric offset
    int64_t m_lyricOffsetMs = 0; // extra offset when native timeline is active
    uint64_t m_seekToastUntilTick = 0;
    std::wstring m_seekToastText;
    bool m_contextMenuOpen = false;
};
