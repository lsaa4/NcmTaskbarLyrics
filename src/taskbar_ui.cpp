#include "taskbar_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

TaskbarLyricsUI* g_activeUiInstance = nullptr;

constexpr wchar_t kWndClassName[] = L"NcmTaskbarLyricsOverlayWnd";
constexpr UINT kTimerRenderId = 1;
constexpr UINT kTrayCallbackMsg = WM_APP + 101;

// Context menu command IDs
enum MenuCmd : UINT {
    CMD_INFO_HEADER = 1001,
    CMD_TOGGLE_PLAY = 1002,
    CMD_PREV_TRACK = 1003,
    CMD_NEXT_TRACK = 1004,
    CMD_OPEN_NCM = 1005,

    CMD_SYNC_RESET = 1010,
    CMD_OFFSET_MINUS_2S = 1011,
    CMD_OFFSET_PLUS_2S = 1012,
    CMD_OFFSET_MINUS_HALF = 1013,
    CMD_OFFSET_PLUS_HALF = 1014,

    CMD_ALIGN_RIGHT = 1020,
    CMD_ALIGN_CENTER = 1021,
    CMD_ALIGN_LEFT = 1022,

    CMD_MODE_ORIGINAL = 1030,
    CMD_MODE_WITH_TRANS = 1031,
    CMD_MODE_TRANS_PREF = 1032,

    CMD_FONT_SMALL = 1040,
    CMD_FONT_MEDIUM = 1041,
    CMD_FONT_LARGE = 1042,

    CMD_WIDTH_COMPACT = 1050,
    CMD_WIDTH_MEDIUM = 1051,
    CMD_WIDTH_WIDE = 1052,

    CMD_FS_SHOW = 1055,
    CMD_FS_CLICKTHROUGH = 1056,
    CMD_FS_AUTOHIDE = 1057,

    CMD_TOGGLE_VISIBLE = 1060,
    CMD_TOGGLE_ONLY_NCM = 1061,
    CMD_TOGGLE_HIDE_PAUSED = 1062,
    CMD_TOGGLE_AUTOSTART = 1063,
    CMD_OPEN_CACHE_DIR = 1064,
    CMD_EXIT = 1099
};

template <typename T>
void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

bool PointInRectF(float x, float y, const D2D1_RECT_F& r) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

bool IsWindowsShellOverlayProcess(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return false;

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return false;

    wchar_t path[MAX_PATH] = {};
    DWORD sz = MAX_PATH;
    bool isShell = false;
    if (QueryFullProcessImageNameW(hProc, 0, path, &sz)) {
        const wchar_t* name = wcsrchr(path, L'\\');
        name = name ? (name + 1) : path;
        static const wchar_t* kShellExes[] = {
            L"explorer.exe",
            L"ShellExperienceHost.exe",
            L"StartMenuExperienceHost.exe",
            L"SearchHost.exe",
            L"SearchApp.exe",
            L"Widgets.exe",
            L"WidgetService.exe",
            L"TextInputHost.exe",
            L"ScreenClippingHost.exe"
        };
        for (const wchar_t* s : kShellExes) {
            if (_wcsicmp(name, s) == 0) {
                isShell = true;
                break;
            }
        }
    }
    CloseHandle(hProc);
    return isShell;
}

} // namespace

TaskbarLyricsUI::TaskbarLyricsUI(HINSTANCE hInstance, AppConfig& config, SmtcClient& smtc, LyricEngine& lyrics)
    : m_hInst(hInstance), m_config(config), m_smtc(smtc), m_lyrics(lyrics) {}

TaskbarLyricsUI::~TaskbarLyricsUI() {
    Destroy();
}

bool TaskbarLyricsUI::Create() {
    if (!InitGraphics()) return false;

    m_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = &TaskbarLyricsUI::WndProcStatic;
    wc.hInstance = m_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWndClassName;
    RegisterClassExW(&wc);

    DWORD exStyle = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    m_hwnd = CreateWindowExW(
        exStyle, kWndClassName, L"网易云任务栏歌词",
        WS_POPUP,
        0, 0, m_wndW, m_wndH,
        nullptr, nullptr, m_hInst, this);
    if (!m_hwnd) return false;

    CreateTrayIcon();
    g_activeUiInstance = this;
    m_fgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                               nullptr, &TaskbarLyricsUI::WinEventProcStatic,
                               0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    m_reorderHook = SetWinEventHook(EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER,
                                    nullptr, &TaskbarLyricsUI::WinEventProcStatic,
                                    0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    m_captureHook = SetWinEventHook(EVENT_SYSTEM_CAPTURESTART, EVENT_SYSTEM_CAPTURESTART,
                                    nullptr, &TaskbarLyricsUI::WinEventProcStatic,
                                    0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    m_lastFrameTick = GetTickCount64();
    UpdateTaskbarGeometryAndVisibility();

    // 30ms (~33fps) smooth low-CPU animation tick
    SetTimer(m_hwnd, kTimerRenderId, 30, nullptr);
    return true;
}

void TaskbarLyricsUI::Destroy() {
    if (m_fgHook) {
        UnhookWinEvent(m_fgHook);
        m_fgHook = nullptr;
    }
    if (m_reorderHook) {
        UnhookWinEvent(m_reorderHook);
        m_reorderHook = nullptr;
    }
    if (m_captureHook) {
        UnhookWinEvent(m_captureHook);
        m_captureHook = nullptr;
    }
    if (g_activeUiInstance == this) {
        g_activeUiInstance = nullptr;
    }
    if (m_hwnd) {
        KillTimer(m_hwnd, kTimerRenderId);
        RemoveTrayIcon();
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_trayIcon) {
        DestroyIcon(m_trayIcon);
        m_trayIcon = nullptr;
    }
    ReleaseGraphics();
}

bool TaskbarLyricsUI::InitGraphics() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &m_d2dFactory))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&m_dwriteFactory)))) {
        return false;
    }
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&m_wicFactory)))) {
        return false;
    }
    RecreateTextFormat();
    return m_textFormat != nullptr;
}

void TaskbarLyricsUI::ReleaseGraphics() {
    SafeRelease(m_rt);
    SafeRelease(m_wicBitmap);
    SafeRelease(m_textFormat);
    SafeRelease(m_smallFormat);
    SafeRelease(m_wicFactory);
    SafeRelease(m_dwriteFactory);
    SafeRelease(m_d2dFactory);

    if (m_dibBitmap) {
        DeleteObject(m_dibBitmap);
        m_dibBitmap = nullptr;
        m_dibBits = nullptr;
    }
    if (m_memDC) {
        DeleteDC(m_memDC);
        m_memDC = nullptr;
    }
    m_rtWidth = 0;
    m_rtHeight = 0;
}

void TaskbarLyricsUI::RecreateTextFormat() {
    SafeRelease(m_textFormat);
    SafeRelease(m_smallFormat);
    if (!m_dwriteFactory) return;

    float fontSize = static_cast<float>(m_config.fontSizePx) * m_dpiScale;
    // Clamp font size proportionally so it never clips inside 32px slim taskbar
    float maxSafeFont = std::max(11.0f, static_cast<float>(m_wndH) * 0.48f);
    fontSize = std::min(fontSize, maxSafeFont);

    const wchar_t* fontName = L"Microsoft YaHei UI";
    m_dwriteFactory->CreateTextFormat(
        fontName, nullptr,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        fontSize,
        L"zh-cn",
        &m_textFormat);
    if (m_textFormat) {
        m_textFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_textFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_textFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }

    float smallSize = std::max(10.0f, fontSize * 0.84f);
    m_dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr,
        DWRITE_FONT_WEIGHT_MEDIUM,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        smallSize,
        L"en-us",
        &m_smallFormat);
    if (m_smallFormat) {
        m_smallFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_smallFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_smallFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

bool TaskbarLyricsUI::EnsureRenderTarget(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (m_rt && m_rtWidth == width && m_rtHeight == height) return true;

    SafeRelease(m_rt);
    SafeRelease(m_wicBitmap);
    if (m_dibBitmap) {
        DeleteObject(m_dibBitmap);
        m_dibBitmap = nullptr;
        m_dibBits = nullptr;
    }
    if (!m_memDC) {
        HDC screenDC = GetDC(nullptr);
        m_memDC = CreateCompatibleDC(screenDC);
        ReleaseDC(nullptr, screenDC);
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    m_dibBitmap = CreateDIBSection(m_memDC, &bmi, DIB_RGB_COLORS, &m_dibBits, nullptr, 0);
    if (!m_dibBitmap || !m_dibBits) return false;
    SelectObject(m_memDC, m_dibBitmap);

    if (FAILED(m_wicFactory->CreateBitmap(
            static_cast<UINT>(width), static_cast<UINT>(height),
            GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &m_wicBitmap))) {
        return false;
    }

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);

    if (FAILED(m_d2dFactory->CreateWicBitmapRenderTarget(m_wicBitmap, props, &m_rt))) {
        return false;
    }

    m_rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    m_rtWidth = width;
    m_rtHeight = height;
    return true;
}

HICON TaskbarLyricsUI::CreateAppTrayIcon() {
    // Draw a crisp 32x32 NetEase-inspired crimson circle + clean white musical note
    constexpr int S = 32;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = S;
    bmi.bmiHeader.biHeight = -S;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC screenDC = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(screenDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HBITMAP hMask = CreateBitmap(S, S, 1, 1, nullptr);
    ReleaseDC(nullptr, screenDC);
    if (!hColor || !bits) return LoadIconW(nullptr, IDI_APPLICATION);

    uint32_t* px = static_cast<uint32_t*>(bits);
    std::memset(px, 0, S * S * sizeof(uint32_t));

    // Anti-aliased red circle badge
    float cx = 15.5f, cy = 15.5f, radius = 14.0f;
    for (int y = 0; y < S; ++y) {
        for (int x = 0; x < S; ++x) {
            float dx = x - cx, dy = y - cy;
            float dist = std::sqrt(dx * dx + dy * dy);
            float alpha = std::clamp(radius - dist + 0.6f, 0.0f, 1.0f);
            if (alpha > 0.0f) {
                uint8_t a = static_cast<uint8_t>(alpha * 255.0f);
                uint8_t r = static_cast<uint8_t>(232 * alpha);
                uint8_t g = static_cast<uint8_t>(52 * alpha);
                uint8_t b = static_cast<uint8_t>(56 * alpha);
                px[y * S + x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
    }

    // Crisp white beamed eighth note inside
    auto blendWhite = [&](int x, int y, float strength) {
        if (x < 0 || x >= S || y < 0 || y >= S) return;
        uint32_t dst = px[y * S + x];
        uint8_t da = (dst >> 24) & 0xFF;
        uint8_t dr = (dst >> 16) & 0xFF;
        uint8_t dg = (dst >> 8) & 0xFF;
        uint8_t db = dst & 0xFF;
        uint8_t nr = static_cast<uint8_t>(dr + (255 - dr) * strength);
        uint8_t ng = static_cast<uint8_t>(dg + (255 - dg) * strength);
        uint8_t nb = static_cast<uint8_t>(db + (255 - db) * strength);
        px[y * S + x] = (da << 24) | (nr << 16) | (ng << 8) | nb;
    };

    // Stems
    for (int y = 9; y <= 21; ++y) { blendWhite(13, y, 1.0f); blendWhite(14, y, 1.0f); }
    for (int y = 7; y <= 19; ++y) { blendWhite(21, y, 1.0f); blendWhite(22, y, 1.0f); }
    // Top beam
    for (int x = 13; x <= 22; ++x) {
        int yTop = static_cast<int>(std::round(9.0f - (x - 13) * 0.22f));
        blendWhite(x, yTop, 1.0f);
        blendWhite(x, yTop + 1, 1.0f);
        blendWhite(x, yTop + 2, 0.85f);
    }
    // Two note heads
    auto drawDot = [&](float hx, float hy, float hr) {
        for (int y = static_cast<int>(hy - 4); y <= static_cast<int>(hy + 4); ++y) {
            for (int x = static_cast<int>(hx - 4); x <= static_cast<int>(hx + 4); ++x) {
                float d = std::sqrt((x - hx) * (x - hx) + (y - hy) * (y - hy));
                float a = std::clamp(hr - d + 0.5f, 0.0f, 1.0f);
                if (a > 0.0f) blendWhite(x, y, a);
            }
        }
    };
    drawDot(11.5f, 21.5f, 2.8f);
    drawDot(19.5f, 19.5f, 2.8f);

    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = hColor;
    ii.hbmMask = hMask;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(hColor);
    DeleteObject(hMask);
    return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}

void TaskbarLyricsUI::CreateTrayIcon() {
    if (!m_trayIcon) {
        m_trayIcon = CreateAppTrayIcon();
    }
    ZeroMemory(&m_nid, sizeof(m_nid));
    m_nid.cbSize = sizeof(m_nid);
    m_nid.hWnd = m_hwnd;
    m_nid.uID = 1;
    m_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    m_nid.uCallbackMessage = kTrayCallbackMsg;
    m_nid.hIcon = m_trayIcon;
    wcsncpy_s(m_nid.szTip, L"网易云任务栏歌词（右键设置 · 滚轮校准进度）", _TRUNCATE);
    m_trayAdded = (Shell_NotifyIconW(NIM_ADD, &m_nid) == TRUE);
}

void TaskbarLyricsUI::RemoveTrayIcon() {
    if (m_trayAdded) {
        Shell_NotifyIconW(NIM_DELETE, &m_nid);
        m_trayAdded = false;
    }
}

void TaskbarLyricsUI::UpdateTrayTooltip(const std::wstring& text) {
    if (!m_trayAdded || text == m_lastTooltip) return;
    m_lastTooltip = text;
    m_nid.uFlags = NIF_TIP;
    wcsncpy_s(m_nid.szTip, text.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &m_nid);
}

void TaskbarLyricsUI::ShowNotificationBalloon(const std::wstring& title, const std::wstring& msg) {
    if (!m_trayAdded) return;
    NOTIFYICONDATAW bn = m_nid;
    bn.uFlags = NIF_INFO;
    bn.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    wcsncpy_s(bn.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(bn.szInfo, msg.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &bn);
}

bool TaskbarLyricsUI::IsSystemLightTaskbar() {
    HKEY hKey = nullptr;
    DWORD light = 0;
    DWORD sz = sizeof(light);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        RegQueryValueExW(hKey, L"SystemUsesLightTheme", nullptr, nullptr, reinterpret_cast<LPBYTE>(&light), &sz);
        RegCloseKey(hKey);
    }
    return light != 0;
}

bool TaskbarLyricsUI::IsFullscreenAppActive() const {
    // Only hide on genuine exclusive D3D fullscreen games or presentation mode.
    // Avoid QUNS_BUSY, which Windows triggers when opening taskbar sidebars / notification flyouts.
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&state))) {
        if (state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE) {
            return true;
        }
    }

    HWND fg = GetForegroundWindow();
    if (!fg || fg == m_hwnd || fg == m_taskbarHwnd || !IsWindowVisible(fg)) return false;

    // Ignore desktop, taskbar, and Windows shell flyouts / sidebars / Start / Widgets
    wchar_t cls[96] = {};
    GetClassNameW(fg, cls, 96);
    static const wchar_t* kIgnoredClasses[] = {
        L"Progman",
        L"WorkerW",
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"Windows.UI.Core.CoreWindow",
        L"Xaml_WindowedPopupClass",
        L"NotifyIconOverflowWindow",
        L"TopLevelWindowForOverflowXamlIsland",
        L"MultitaskingViewFrame",
        L"TaskListThumbnailWnd"
    };
    for (const wchar_t* ic : kIgnoredClasses) {
        if (wcscmp(cls, ic) == 0) return false;
    }
    if (IsWindowsShellOverlayProcess(fg)) return false;

    // Tool windows / non-app overlays should never trigger fullscreen hide
    LONG_PTR exStyle = GetWindowLongPtrW(fg, GWL_EXSTYLE);
    if (exStyle & WS_EX_TOOLWINDOW) return false;

    RECT fgRect{};
    if (!GetWindowRect(fg, &fgRect)) return false;

    HMONITOR mon = MonitorFromWindow(m_taskbarHwnd ? m_taskbarHwnd : fg, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return false;

    return fgRect.left <= mi.rcMonitor.left &&
           fgRect.top <= mi.rcMonitor.top &&
           fgRect.right >= mi.rcMonitor.right &&
           fgRect.bottom >= mi.rcMonitor.bottom;
}

void TaskbarLyricsUI::UpdateTaskbarGeometryAndVisibility() {
    m_taskbarHwnd = FindWindowW(L"Shell_TrayWnd", nullptr);
    bool fsActive = IsFullscreenAppActive();
    m_isOverFullscreen = fsActive;

    bool allowOverFullscreen = (m_config.fullscreenBehavior != FullscreenBehavior::AutoHide);
    bool taskbarVisible = (m_taskbarHwnd != nullptr && IsWindowVisible(m_taskbarHwnd));

    if (!m_taskbarHwnd || (!taskbarVisible && !(allowOverFullscreen && fsActive))) {
        if (m_actuallyVisible) {
            ShowWindow(m_hwnd, SW_HIDE);
            m_actuallyVisible = false;
        }
        return;
    }

    RECT trayRect{};
    if (!GetWindowRect(m_taskbarHwnd, &trayRect) || (trayRect.right - trayRect.left) <= 0 || (trayRect.bottom - trayRect.top) <= 0) {
        if ((m_taskbarRect.right - m_taskbarRect.left) > 0 && (m_taskbarRect.bottom - m_taskbarRect.top) > 0) {
            trayRect = m_taskbarRect;
        } else {
            return;
        }
    }

    int tbW = trayRect.right - trayRect.left;
    int tbH = trayRect.bottom - trayRect.top;

    // Check if taskbar is horizontal (top/bottom) and not auto-hidden off-screen
    HMONITOR mon = MonitorFromWindow(m_taskbarHwnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    bool isAutoHidden = !fsActive && ((trayRect.bottom <= mi.rcMonitor.top + 3) || (trayRect.top >= mi.rcMonitor.bottom - 3));
    bool isHorizontal = (tbW > tbH) && (tbH >= 20 && tbH <= 120);

    bool hideForFullscreen = fsActive && (m_config.fullscreenBehavior == FullscreenBehavior::AutoHide);
    bool shouldShow = m_config.visible && isHorizontal && !isAutoHidden && !hideForFullscreen;
    if (shouldShow && m_config.autoHideWhenPaused && (!m_snap.hasSession || !m_snap.isPlaying)) {
        shouldShow = false;
    }
    if (shouldShow && !m_snap.hasSession) {
        // Hide gracefully when NetEase isn't playing anything (keeps taskbar spotless)
        shouldShow = false;
    }

    if (!shouldShow) {
        if (m_actuallyVisible) {
            ShowWindow(m_hwnd, SW_HIDE);
            m_actuallyVisible = false;
        }
        return;
    }

    // Apply or clear hardware click-through style when overlaying a borderless fullscreen game
    bool wantClickThrough = fsActive && (m_config.fullscreenBehavior == FullscreenBehavior::ShowClickThrough);
    LONG_PTR curEx = GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
    bool hasClickThrough = (curEx & WS_EX_TRANSPARENT) != 0;
    if (wantClickThrough != hasClickThrough) {
        SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, wantClickThrough ? (curEx | WS_EX_TRANSPARENT) : (curEx & ~WS_EX_TRANSPARENT));
        if (wantClickThrough) {
            m_mouseInside = false;
            m_hoverBtn = ButtonId::None;
            m_pressedBtn = ButtonId::None;
        }
    }

    // Detect theme & DPI changes
    bool light = IsSystemLightTaskbar();
    // Query taskbar DPI via user32 GetDpiForWindow when available
    UINT dpi = 96;
    if (HMODULE hUser32 = GetModuleHandleW(L"user32.dll")) {
        using FnGetDpiForWindow = UINT(WINAPI*)(HWND);
        auto fn = reinterpret_cast<FnGetDpiForWindow>(reinterpret_cast<void*>(GetProcAddress(hUser32, "GetDpiForWindow")));
        if (fn) dpi = fn(m_taskbarHwnd);
    }
    float newScale = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
    bool needFontRefresh = (std::fabs(newScale - m_dpiScale) > 0.01f) || (tbH != m_wndH);
    m_isLightTaskbar = light;
    m_dpiScale = newScale;
    m_taskbarRect = trayRect;

    // Compute safe horizontal zone between left taskbar icons (ReBarWindow32) and right system tray (TrayNotifyWnd)
    int safeLeft = trayRect.left + static_cast<int>(160 * m_dpiScale);
    int safeRight = trayRect.right - static_cast<int>(220 * m_dpiScale);

    HWND hRebar = FindWindowExW(m_taskbarHwnd, nullptr, L"ReBarWindow32", nullptr);
    if (hRebar) {
        RECT r{};
        if (GetWindowRect(hRebar, &r) && r.right > trayRect.left) {
            safeLeft = r.right + static_cast<int>(14 * m_dpiScale);
        }
    }
    HWND hNotify = FindWindowExW(m_taskbarHwnd, nullptr, L"TrayNotifyWnd", nullptr);
    if (hNotify) {
        RECT r{};
        if (GetWindowRect(hNotify, &r) && r.left < trayRect.right) {
            safeRight = r.left - static_cast<int>(10 * m_dpiScale);
        }
    }

    // Handle centered taskbar icons case gracefully: if icons are centered, ReBarWindow32 may cover center
    int availW = safeRight - safeLeft;
    if (availW < static_cast<int>(140 * m_dpiScale)) {
        // Fallback: place in the left empty margin or right empty margin of taskbar
        safeLeft = trayRect.left + static_cast<int>(60 * m_dpiScale);
        availW = std::max(140, safeRight - safeLeft);
    }

    int desiredW = std::min(static_cast<int>(m_config.maxWidthPx * m_dpiScale), availW);
    desiredW = std::max(desiredW, std::min(static_cast<int>(180 * m_dpiScale), availW));

    int targetX = safeRight - desiredW;
    if (m_config.align == DockAlign::Center) {
        int centerX = trayRect.left + (tbW - desiredW) / 2;
        targetX = std::clamp(centerX, safeLeft, std::max(safeLeft, safeRight - desiredW));
    } else if (m_config.align == DockAlign::LeftAfterIcons) {
        targetX = safeLeft;
    } else {
        // RightOfCenter (Mac menu bar classic right side next to system tray)
        targetX = std::max(safeLeft, safeRight - desiredW);
    }

    int targetY = trayRect.top;
    bool geomChanged = (targetX != m_wndX || targetY != m_wndY || desiredW != m_wndW || tbH != m_wndH);
    m_wndX = targetX;
    m_wndY = targetY;
    m_wndW = desiredW;
    m_wndH = tbH;

    if (needFontRefresh) {
        RecreateTextFormat();
    }

    if (!m_actuallyVisible) {
        SetWindowPos(m_hwnd, HWND_TOPMOST, m_wndX, m_wndY, m_wndW, m_wndH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        m_actuallyVisible = true;
    } else if (geomChanged) {
        SetWindowPos(m_hwnd, HWND_TOPMOST, m_wndX, m_wndY, m_wndW, m_wndH, SWP_NOACTIVATE);
    } else {
        EnsureTopmostOverTaskbar();
    }
}

void TaskbarLyricsUI::EnsureTopmostOverTaskbar() {
    if (!m_actuallyVisible || !m_taskbarHwnd || m_contextMenuOpen) return;
    HWND fg = (m_config.fullscreenBehavior != FullscreenBehavior::AutoHide) ? GetForegroundWindow() : nullptr;
    if (fg == m_hwnd) fg = nullptr;

    // Walk windows above m_hwnd; if Shell_TrayWnd or a borderless fullscreen foreground window
    // appears above us, immediately re-assert HWND_TOPMOST without stealing focus.
    HWND walk = GetWindow(m_hwnd, GW_HWNDPREV);
    int steps = 0;
    while (walk && steps < 256) {
        if (walk == m_taskbarHwnd || (fg && walk == fg)) {
            SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            return;
        }
        walk = GetWindow(walk, GW_HWNDPREV);
        ++steps;
    }
}

void TaskbarLyricsUI::OnTimerTick() {
    uint64_t now = GetTickCount64();
    float dt = (m_lastFrameTick > 0 && now >= m_lastFrameTick)
        ? std::min(0.1f, static_cast<float>(now - m_lastFrameTick) / 1000.0f)
        : 0.03f;
    m_lastFrameTick = now;

    // 1. Poll SMTC snapshot
    m_snap = m_smtc.GetSnapshot();

    // 2. Request lyrics whenever trackVersion changes
    if (m_snap.hasSession && m_snap.trackVersion != m_lastRequestedTrackVer) {
        m_lastRequestedTrackVer = m_snap.trackVersion;
        m_lyricOffsetMs = 0;
        m_lastLyricLineIdx = -999;
        m_marqueeOffset = 0.0f;
        m_lyrics.RequestTrack(m_snap.trackVersion, m_snap.title, m_snap.artist, m_snap.ncmSongIdHint);

        std::wstring tip = L"正在播放: " + m_snap.title;
        if (!m_snap.artist.empty()) tip += L" - " + m_snap.artist;
        UpdateTrayTooltip(tip);
    } else if (!m_snap.hasSession) {
        UpdateTrayTooltip(L"网易云任务栏歌词（等待网易云播放…）");
    }

    // 3. Query active lyric line
    int64_t effectivePosMs = m_snap.positionMs + (m_snap.hasNativeTimeline ? m_lyricOffsetMs : 0);
    if (effectivePosMs < 0) effectivePosMs = 0;
    m_lyric = m_lyrics.QueryAt(effectivePosMs, m_snap.trackVersion);

    // 4. Periodically check taskbar bounds, fullscreen state, theme
    if (now - m_lastGeomCheckTick >= 220) {
        m_lastGeomCheckTick = now;
        UpdateTaskbarGeometryAndVisibility();
    } else if (m_actuallyVisible) {
        // Lightweight per-frame Z-order guard (<1us) so clicking taskbar/sidebars never flickers
        EnsureTopmostOverTaskbar();
    }

    if (!m_actuallyVisible) return;

    // 5. Smooth hover fade (Mac menu bar capsule feel)
    // Double-check cursor bounds so hover state stays responsive and never sticks
    if (m_mouseInside && !m_contextMenuOpen) {
        POINT pt{};
        if (GetCursorPos(&pt)) {
            ScreenToClient(m_hwnd, &pt);
            if (pt.y < 0 || pt.y > m_wndH ||
                static_cast<float>(pt.x) < m_hitLeft - 6.0f ||
                static_cast<float>(pt.x) > m_hitRight + 6.0f) {
                m_mouseInside = false;
                m_hoverBtn = ButtonId::None;
                m_pressedBtn = ButtonId::None;
            }
        }
    }
    float targetHover = (m_mouseInside || m_contextMenuOpen) ? 1.0f : 0.0f;
    float hoverSpeed = 8.5f;
    if (m_hoverAlpha < targetHover) {
        m_hoverAlpha = std::min(targetHover, m_hoverAlpha + dt * hoverSpeed);
    } else if (m_hoverAlpha > targetHover) {
        m_hoverAlpha = std::max(targetHover, m_hoverAlpha - dt * hoverSpeed);
    }

    RenderFrame();
}

void TaskbarLyricsUI::ComputeButtonRects(float width, float height,
                                         D2D1_RECT_F& rPrev, D2D1_RECT_F& rPlay, D2D1_RECT_F& rNext) const {
    float btnW = std::round(24.0f * m_dpiScale);
    float btnH = std::min(height - 6.0f * m_dpiScale, std::round(22.0f * m_dpiScale));
    float gap = std::round(2.0f * m_dpiScale);
    float top = std::round((height - btnH) * 0.5f);
    float rightEdge = (m_hitRight > m_hitLeft + btnW * 3.0f)
        ? (m_hitRight - 4.0f * m_dpiScale)
        : (width - 6.0f * m_dpiScale);

    rNext = D2D1::RectF(rightEdge - btnW, top, rightEdge, top + btnH);
    rPlay = D2D1::RectF(rNext.left - gap - btnW, top, rNext.left - gap, top + btnH);
    rPrev = D2D1::RectF(rPlay.left - gap - btnW, top, rPlay.left - gap, top + btnH);
}

TaskbarLyricsUI::ButtonId TaskbarLyricsUI::HitTestButton(int x, int y) const {
    if (m_hoverAlpha < 0.25f) return ButtonId::None;
    D2D1_RECT_F rPrev, rPlay, rNext;
    ComputeButtonRects(static_cast<float>(m_wndW), static_cast<float>(m_wndH), rPrev, rPlay, rNext);
    float fx = static_cast<float>(x);
    float fy = static_cast<float>(y);
    if (PointInRectF(fx, fy, rPrev)) return ButtonId::Prev;
    if (PointInRectF(fx, fy, rPlay)) return ButtonId::PlayPause;
    if (PointInRectF(fx, fy, rNext)) return ButtonId::Next;
    return ButtonId::None;
}

std::wstring TaskbarLyricsUI::FormatTimeMs(int64_t ms) {
    if (ms < 0) ms = 0;
    int64_t totalSec = ms / 1000;
    int64_t mins = totalSec / 60;
    int64_t secs = totalSec % 60;
    wchar_t buf[32] = {};
    swprintf_s(buf, L"%02lld:%02lld", static_cast<long long>(mins), static_cast<long long>(secs));
    return buf;
}

void TaskbarLyricsUI::RenderFrame() {
    if (!EnsureRenderTarget(m_wndW, m_wndH) || !m_rt || !m_textFormat) return;

    uint64_t now = GetTickCount64();
    float w = static_cast<float>(m_wndW);
    float h = static_cast<float>(m_wndH);
    float s = m_dpiScale;

    // Decide what text to show according to displayMode
    std::wstring displayText;
    if (m_lyric.hasLyrics) {
        if (m_config.displayMode == LyricDisplayMode::TransPreferred && !m_lyric.transText.empty()) {
            displayText = m_lyric.transText;
        } else if (m_config.displayMode == LyricDisplayMode::OriginalWithTrans && !m_lyric.transText.empty()) {
            displayText = m_lyric.primaryText + L"  ·  " + m_lyric.transText;
        } else {
            displayText = m_lyric.primaryText;
        }
    } else if (m_lyric.loading) {
        displayText = m_snap.title + (m_snap.artist.empty() ? L"" : (L" - " + m_snap.artist));
    } else if (m_lyric.instrumental) {
        displayText = L"纯音乐 · " + m_snap.title;
    } else {
        displayText = m_snap.title + (m_snap.artist.empty() ? L"" : (L" - " + m_snap.artist));
    }

    // Track lyric line changes for gentle fade-up transition & marquee reset
    if (displayText != m_lastDisplayedText || m_lyric.lineIndex != m_lastLyricLineIdx) {
        m_lastDisplayedText = displayText;
        m_lastLyricLineIdx = m_lyric.lineIndex;
        m_lineChangeTick = now;
        m_marqueeOffset = 0.0f;
    }

    float lineAgeSec = static_cast<float>(now - m_lineChangeTick) / 1000.0f;
    float fadeT = EaseOutCubic(lineAgeSec / 0.22f);
    float slideY = (1.0f - fadeT) * (3.5f * s);

    // Measure text width using DirectWrite
    IDWriteTextLayout* layout = nullptr;
    float textWidth = 0.0f;
    if (!displayText.empty()) {
        m_dwriteFactory->CreateTextLayout(
            displayText.c_str(), static_cast<UINT32>(displayText.size()),
            m_textFormat, 4096.0f, h, &layout);
        if (layout) {
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED(layout->GetMetrics(&metrics))) {
                textWidth = metrics.widthIncludingTrailingWhitespace;
            }
        }
    }

    // Layout horizontal bounds with silky-smooth right-anchored expansion (zero jump on hover!)
    D2D1_RECT_F rPrev, rPlay, rNext;
    ComputeButtonRects(w, h, rPrev, rPlay, rNext);

    bool showSeekToast = (now < m_seekToastUntilTick) && !m_seekToastText.empty();
    float toastW = showSeekToast ? (72.0f * s) : 0.0f;
    float ha = EaseOutCubic(m_hoverAlpha);

    float padL = 10.0f * s;
    float padR = 8.0f * s;
    float iconSpace = 18.0f * s;
    float fullButtonsW = (24.0f * 3.0f + 2.0f * 2.0f + 10.0f) * s;
    float activeButtonsW = fullButtonsW * ha;
    float extraRightW = std::max(padR, activeButtonsW) + (showSeekToast ? (toastW + 6.0f * s) : 0.0f);

    float maxCapsuleW = w - 4.0f * s;
    float maxTextW = std::max(28.0f * s, maxCapsuleW - padL - iconSpace - extraRightW);
    float desiredTextW = std::min(textWidth, maxTextW);
    float minCapsuleW = (ha > 0.01f) ? (fullButtonsW + iconSpace + padL + 72.0f * s) : (iconSpace + padL + padR + 24.0f * s);
    float capsuleW = std::clamp(padL + iconSpace + desiredTextW + extraRightW, std::min(minCapsuleW, maxCapsuleW), maxCapsuleW);

    float capsuleLeft = 2.0f * s;
    float capsuleRight = w - 2.0f * s;
    if (m_config.align == DockAlign::RightOfCenter) {
        capsuleRight = w - 2.0f * s;
        capsuleLeft = std::max(2.0f * s, capsuleRight - capsuleW);
    } else if (m_config.align == DockAlign::Center) {
        capsuleLeft = std::max(2.0f * s, (w - capsuleW) * 0.5f);
        capsuleRight = std::min(w - 2.0f * s, capsuleLeft + capsuleW);
    } else {
        capsuleLeft = 2.0f * s;
        capsuleRight = std::min(w - 2.0f * s, capsuleLeft + capsuleW);
    }

    // Recompute transport buttons aligned to the right inside the active capsule
    {
        float btnW = std::round(24.0f * s);
        float btnH = std::min(h - 6.0f * s, std::round(22.0f * s));
        float gap = std::round(2.0f * s);
        float top = std::round((h - btnH) * 0.5f);
        float rightEdge = capsuleRight - 4.0f * s;
        rNext = D2D1::RectF(rightEdge - btnW, top, rightEdge, top + btnH);
        rPlay = D2D1::RectF(rNext.left - gap - btnW, top, rNext.left - gap, top + btnH);
        rPrev = D2D1::RectF(rPlay.left - gap - btnW, top, rPlay.left - gap, top + btnH);
    }

    m_hitLeft = capsuleLeft;
    m_hitRight = capsuleRight;

    float leftPad = capsuleLeft + padL;
    float textLeft = leftPad + iconSpace;
    float textRight = capsuleRight - extraRightW;
    float textClipW = std::max(24.0f * s, textRight - textLeft);

    // Smooth marquee when text is wider than clip box
    float overflow = textWidth - textClipW;
    if (overflow > 4.0f) {
        constexpr float kStartDelay = 1.0f;
        constexpr float kScrollSpeed = 36.0f; // px/s
        float scrollDur = overflow / (kScrollSpeed * s);
        float cycle = kStartDelay + scrollDur + 1.2f;
        float t = std::fmod(std::max(0.0f, lineAgeSec), cycle);
        if (t <= kStartDelay) {
            m_marqueeOffset = 0.0f;
        } else if (t <= kStartDelay + scrollDur) {
            m_marqueeOffset = (t - kStartDelay) * (kScrollSpeed * s);
        } else {
            m_marqueeOffset = overflow;
        }
    } else {
        m_marqueeOffset = 0.0f;
    }

    // Colors adapting to Windows 11 dark/light taskbar (force high-contrast dark glass over fullscreen games)
    bool useLight = m_isLightTaskbar && !m_isOverFullscreen;
    D2D1_COLOR_F textColor = useLight
        ? D2D1::ColorF(0.09f, 0.10f, 0.13f, (m_snap.isPlaying ? 0.92f : 0.58f) * fadeT)
        : D2D1::ColorF(0.96f, 0.97f, 0.99f, (m_snap.isPlaying ? 0.96f : 0.62f) * fadeT);
    D2D1_COLOR_F shadowColor = useLight
        ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.35f * fadeT)
        : D2D1::ColorF(0.0f, 0.0f, 0.0f, (m_isOverFullscreen ? 0.55f : 0.32f) * fadeT);
    D2D1_COLOR_F iconColor = useLight
        ? D2D1::ColorF(0.14f, 0.15f, 0.18f, m_snap.isPlaying ? 0.85f : 0.52f)
        : D2D1::ColorF(0.94f, 0.95f, 0.98f, m_snap.isPlaying ? 0.90f : 0.55f);

    m_rt->BeginDraw();
    m_rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    // 1. Subtle Mac-style frosted hover pill (or sleek translucent dark pill over borderless fullscreen games)
    {
        D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
            D2D1::RectF(capsuleLeft, 2.5f * s, capsuleRight, h - 2.5f * s),
            6.5f * s, 6.5f * s);

        if (m_isOverFullscreen) {
            float bgAlpha = 0.52f + 0.18f * ha;
            D2D1_COLOR_F pillBg = D2D1::ColorF(0.06f, 0.07f, 0.10f, bgAlpha);
            D2D1_COLOR_F pillBorder = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f + 0.08f * ha);
            ID2D1SolidColorBrush* bFill = nullptr;
            ID2D1SolidColorBrush* bStroke = nullptr;
            m_rt->CreateSolidColorBrush(pillBg, &bFill);
            m_rt->CreateSolidColorBrush(pillBorder, &bStroke);
            if (bFill) m_rt->FillRoundedRectangle(pill, bFill);
            if (bStroke) m_rt->DrawRoundedRectangle(pill, bStroke, 1.0f * s);
            SafeRelease(bFill);
            SafeRelease(bStroke);
        } else {
            float baseHitAlpha = 0.0045f; // ~1/255: invisible to the eye, solid for Win32 layered hit-testing
            float fillAlpha = (m_hoverAlpha > 0.01f)
                ? ((useLight ? 0.065f : 0.105f) * ha)
                : baseHitAlpha;
            D2D1_COLOR_F pillBg = useLight
                ? D2D1::ColorF(0.0f, 0.0f, 0.0f, fillAlpha)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, fillAlpha);

            ID2D1SolidColorBrush* bFill = nullptr;
            m_rt->CreateSolidColorBrush(pillBg, &bFill);
            if (bFill) m_rt->FillRoundedRectangle(pill, bFill);
            SafeRelease(bFill);

            if (m_hoverAlpha > 0.01f) {
                D2D1_COLOR_F pillBorder = useLight
                    ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.11f * ha)
                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.15f * ha);
                ID2D1SolidColorBrush* bStroke = nullptr;
                m_rt->CreateSolidColorBrush(pillBorder, &bStroke);
                if (bStroke) m_rt->DrawRoundedRectangle(pill, bStroke, 1.0f * s);
                SafeRelease(bStroke);
            }
        }
    }

    // 2. Minimalist vector musical note icon on the left
    {
        ID2D1SolidColorBrush* bIcon = nullptr;
        m_rt->CreateSolidColorBrush(iconColor, &bIcon);
        if (bIcon) {
            float ix = leftPad + 1.0f * s;
            float cy = h * 0.5f;
            if (m_snap.isPlaying) {
                // Sleek double-stem beamed eighth note
                float x1 = ix + 3.0f * s;
                float x2 = ix + 9.0f * s;
                float topY = cy - 4.8f * s;
                float botY = cy + 3.2f * s;
                m_rt->DrawLine(D2D1::Point2F(x1, topY + 1.2f * s), D2D1::Point2F(x1, botY), bIcon, 1.35f * s);
                m_rt->DrawLine(D2D1::Point2F(x2, topY), D2D1::Point2F(x2, botY - 1.0f * s), bIcon, 1.35f * s);
                m_rt->DrawLine(D2D1::Point2F(x1 - 0.4f * s, topY + 1.3f * s), D2D1::Point2F(x2 + 0.5f * s, topY + 0.1f * s), bIcon, 2.0f * s);
                m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x1 - 1.3f * s, botY + 0.4f * s), 2.1f * s, 1.6f * s), bIcon);
                m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x2 - 1.3f * s, botY - 0.6f * s), 2.1f * s, 1.6f * s), bIcon);
            } else {
                // Clean subtle paused glyph
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(ix + 2.0f * s, cy - 4.2f * s, ix + 4.4f * s, cy + 4.2f * s), 0.9f * s, 0.9f * s), bIcon);
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(ix + 6.6f * s, cy - 4.2f * s, ix + 9.0f * s, cy + 4.2f * s), 0.9f * s, 0.9f * s), bIcon);
            }
            SafeRelease(bIcon);
        }
    }

    // 3. Lyric text with smooth clipping and edge polish
    if (layout) {
        D2D1_RECT_F clipRect = D2D1::RectF(textLeft, 0.0f, textRight, h);
        m_rt->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        ID2D1SolidColorBrush* bShadow = nullptr;
        ID2D1SolidColorBrush* bText = nullptr;
        m_rt->CreateSolidColorBrush(shadowColor, &bShadow);
        m_rt->CreateSolidColorBrush(textColor, &bText);

        float drawX = textLeft - m_marqueeOffset;
        float drawY = slideY - 0.5f * s;
        if (bShadow) {
            m_rt->DrawTextLayout(D2D1::Point2F(drawX, drawY + 0.9f * s), layout, bShadow);
        }
        if (bText) {
            m_rt->DrawTextLayout(D2D1::Point2F(drawX, drawY), layout, bText);
        }

        SafeRelease(bShadow);
        SafeRelease(bText);
        m_rt->PopAxisAlignedClip();
    }

    // 4. Mini seek time toast when user scrolls mouse wheel to calibrate timeline
    if (showSeekToast && m_smallFormat) {
        float toastLeft = textRight + 4.0f * s;
        D2D1_RECT_F tr = D2D1::RectF(toastLeft, 5.0f * s, toastLeft + toastW, h - 5.0f * s);
        D2D1_COLOR_F bg = useLight
            ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f)
            : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f);
        D2D1_COLOR_F fg = useLight
            ? D2D1::ColorF(0.10f, 0.10f, 0.12f, 0.92f)
            : D2D1::ColorF(0.96f, 0.97f, 1.0f, 0.95f);
        ID2D1SolidColorBrush* bBg = nullptr;
        ID2D1SolidColorBrush* bFg = nullptr;
        m_rt->CreateSolidColorBrush(bg, &bBg);
        m_rt->CreateSolidColorBrush(fg, &bFg);
        if (bBg) m_rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 4.5f * s, 4.5f * s), bBg);
        if (bFg) m_rt->DrawTextW(m_seekToastText.c_str(), static_cast<UINT32>(m_seekToastText.size()), m_smallFormat, tr, bFg);
        SafeRelease(bBg);
        SafeRelease(bFg);
    }

    // 5. Mac-style hover transport controls (Prev / Play-Pause / Next)
    if (m_hoverAlpha > 0.05f) {
        float ha = EaseOutCubic(m_hoverAlpha);
        auto drawButtonBg = [&](const D2D1_RECT_F& r, ButtonId id) {
            if (m_hoverBtn != id && m_pressedBtn != id) return;
            float a = (m_pressedBtn == id) ? 0.24f : 0.15f;
            D2D1_COLOR_F c = useLight
                ? D2D1::ColorF(0.0f, 0.0f, 0.0f, a * ha)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, a * ha);
            ID2D1SolidColorBrush* b = nullptr;
            m_rt->CreateSolidColorBrush(c, &b);
            if (b) {
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(r, 4.5f * s, 4.5f * s), b);
                SafeRelease(b);
            }
        };

        auto drawTriangle = [&](D2D1_POINT_2F p1, D2D1_POINT_2F p2, D2D1_POINT_2F p3, ID2D1Brush* brush) {
            ID2D1PathGeometry* geo = nullptr;
            if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&geo)) && geo) {
                ID2D1GeometrySink* sink = nullptr;
                if (SUCCEEDED(geo->Open(&sink)) && sink) {
                    sink->BeginFigure(p1, D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(p2);
                    sink->AddLine(p3);
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                    SafeRelease(sink);
                    m_rt->FillGeometry(geo, brush);
                }
                SafeRelease(geo);
            }
        };

        D2D1_COLOR_F glyphCol = useLight
            ? D2D1::ColorF(0.10f, 0.11f, 0.14f, 0.90f * ha)
            : D2D1::ColorF(0.96f, 0.97f, 0.99f, 0.92f * ha);
        ID2D1SolidColorBrush* bGlyph = nullptr;
        m_rt->CreateSolidColorBrush(glyphCol, &bGlyph);

        if (bGlyph) {
            // Prev button
            drawButtonBg(rPrev, ButtonId::Prev);
            {
                float cx = (rPrev.left + rPrev.right) * 0.5f;
                float cy = (rPrev.top + rPrev.bottom) * 0.5f;
                m_rt->FillRectangle(D2D1::RectF(cx - 4.2f * s, cy - 3.8f * s, cx - 2.7f * s, cy + 3.8f * s), bGlyph);
                drawTriangle(
                    D2D1::Point2F(cx - 2.2f * s, cy),
                    D2D1::Point2F(cx + 3.8f * s, cy - 3.9f * s),
                    D2D1::Point2F(cx + 3.8f * s, cy + 3.9f * s),
                    bGlyph);
            }

            // Play / Pause button
            drawButtonBg(rPlay, ButtonId::PlayPause);
            {
                float cx = (rPlay.left + rPlay.right) * 0.5f;
                float cy = (rPlay.top + rPlay.bottom) * 0.5f;
                if (m_snap.isPlaying) {
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(
                        D2D1::RectF(cx - 3.6f * s, cy - 4.3f * s, cx - 1.1f * s, cy + 4.3f * s), 0.8f * s, 0.8f * s), bGlyph);
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(
                        D2D1::RectF(cx + 1.1f * s, cy - 4.3f * s, cx + 3.6f * s, cy + 4.3f * s), 0.8f * s, 0.8f * s), bGlyph);
                } else {
                    drawTriangle(
                        D2D1::Point2F(cx - 3.0f * s, cy - 4.4f * s),
                        D2D1::Point2F(cx + 4.4f * s, cy),
                        D2D1::Point2F(cx - 3.0f * s, cy + 4.4f * s),
                        bGlyph);
                }
            }

            // Next button
            drawButtonBg(rNext, ButtonId::Next);
            {
                float cx = (rNext.left + rNext.right) * 0.5f;
                float cy = (rNext.top + rNext.bottom) * 0.5f;
                drawTriangle(
                    D2D1::Point2F(cx - 3.8f * s, cy - 3.9f * s),
                    D2D1::Point2F(cx + 2.2f * s, cy),
                    D2D1::Point2F(cx - 3.8f * s, cy + 3.9f * s),
                    bGlyph);
                m_rt->FillRectangle(D2D1::RectF(cx + 2.7f * s, cy - 3.8f * s, cx + 4.2f * s, cy + 3.8f * s), bGlyph);
            }

            SafeRelease(bGlyph);
        }
    }

    HRESULT hrEnd = m_rt->EndDraw();
    SafeRelease(layout);
    if (FAILED(hrEnd)) return;

    // Copy WIC PBGRA bitmap into DIB section and present via UpdateLayeredWindow
    WICRect rcLock = {0, 0, m_rtWidth, m_rtHeight};
    IWICBitmapLock* lock = nullptr;
    if (SUCCEEDED(m_wicBitmap->Lock(&rcLock, WICBitmapLockRead, &lock)) && lock) {
        UINT stride = 0, bufSize = 0;
        BYTE* src = nullptr;
        if (SUCCEEDED(lock->GetStride(&stride)) && SUCCEEDED(lock->GetDataPointer(&bufSize, &src)) && src) {
            UINT dstStride = static_cast<UINT>(m_rtWidth * 4);
            BYTE* dst = static_cast<BYTE*>(m_dibBits);
            for (int y = 0; y < m_rtHeight; ++y) {
                std::memcpy(dst + y * dstStride, src + y * stride, dstStride);
            }
        }
        SafeRelease(lock);
    }

    POINT ptDst = {m_wndX, m_wndY};
    SIZE szWnd = {m_wndW, m_wndH};
    POINT ptSrc = {0, 0};
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(m_hwnd, nullptr, &ptDst, &szWnd, m_memDC, &ptSrc, 0, &bf, ULW_ALPHA);
}

void TaskbarLyricsUI::ShowContextMenu(POINT screenPt) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    // Header showing current track & timeline sync mode
    std::wstring header = m_snap.hasSession
        ? (L"♪ " + m_snap.title + (m_snap.artist.empty() ? L"" : (L" - " + m_snap.artist)))
        : L"♪ 网易云任务栏歌词（等待播放）";
    if (header.size() > 38) header = header.substr(0, 37) + L"…";
    AppendMenuW(menu, MF_STRING | MF_DISABLED, CMD_INFO_HEADER, header.c_str());

    std::wstring syncNote = m_snap.hasNativeTimeline
        ? L"同步状态：SMTC 原生时间轴（已精准同步）"
        : L"同步状态：本地时钟（切歌自动归零 · 滚轮可调）";
    AppendMenuW(menu, MF_STRING | MF_DISABLED, 0, syncNote.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING, CMD_TOGGLE_PLAY, m_snap.isPlaying ? L"暂停播放" : L"继续播放");
    AppendMenuW(menu, MF_STRING, CMD_PREV_TRACK, L"上一首");
    AppendMenuW(menu, MF_STRING, CMD_NEXT_TRACK, L"下一首");
    AppendMenuW(menu, MF_STRING, CMD_OPEN_NCM, L"显示 / 切换网易云窗口");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    // Sync / calibration submenu
    HMENU subSync = CreatePopupMenu();
    AppendMenuW(subSync, MF_STRING, CMD_SYNC_RESET, L"从头同步 (00:00)");
    AppendMenuW(subSync, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(subSync, MF_STRING, CMD_OFFSET_MINUS_2S, L"进度后退 2 秒（滚轮下滚）");
    AppendMenuW(subSync, MF_STRING, CMD_OFFSET_PLUS_2S, L"进度前进 2 秒（滚轮上滚）");
    AppendMenuW(subSync, MF_STRING, CMD_OFFSET_MINUS_HALF, L"微调 -0.5 秒（Ctrl + 滚轮）");
    AppendMenuW(subSync, MF_STRING, CMD_OFFSET_PLUS_HALF, L"微调 +0.5 秒（Ctrl + 滚轮）");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(subSync), L"歌词进度校准");

    // Position submenu
    HMENU subAlign = CreatePopupMenu();
    AppendMenuW(subAlign, MF_STRING | (m_config.align == DockAlign::RightOfCenter ? MF_CHECKED : 0),
                CMD_ALIGN_RIGHT, L"靠右贴近托盘（Mac 经典位）");
    AppendMenuW(subAlign, MF_STRING | (m_config.align == DockAlign::Center ? MF_CHECKED : 0),
                CMD_ALIGN_CENTER, L"任务栏居中");
    AppendMenuW(subAlign, MF_STRING | (m_config.align == DockAlign::LeftAfterIcons ? MF_CHECKED : 0),
                CMD_ALIGN_LEFT, L"紧跟左侧应用图标");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(subAlign), L"任务栏位置");

    // Display mode submenu
    HMENU subMode = CreatePopupMenu();
    AppendMenuW(subMode, MF_STRING | (m_config.displayMode == LyricDisplayMode::OriginalOnly ? MF_CHECKED : 0),
                CMD_MODE_ORIGINAL, L"极简单行原词");
    AppendMenuW(subMode, MF_STRING | (m_config.displayMode == LyricDisplayMode::OriginalWithTrans ? MF_CHECKED : 0),
                CMD_MODE_WITH_TRANS, L"原词 + 中文翻译");
    AppendMenuW(subMode, MF_STRING | (m_config.displayMode == LyricDisplayMode::TransPreferred ? MF_CHECKED : 0),
                CMD_MODE_TRANS_PREF, L"优先显示中文翻译");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(subMode), L"歌词语言样式");

    // Font size submenu
    HMENU subFont = CreatePopupMenu();
    AppendMenuW(subFont, MF_STRING | (m_config.fontSizePx <= 12 ? MF_CHECKED : 0), CMD_FONT_SMALL, L"精致小字 (12px)");
    AppendMenuW(subFont, MF_STRING | (m_config.fontSizePx == 13 ? MF_CHECKED : 0), CMD_FONT_MEDIUM, L"标准清晰 (13px · 推荐)");
    AppendMenuW(subFont, MF_STRING | (m_config.fontSizePx >= 15 ? MF_CHECKED : 0), CMD_FONT_LARGE, L"醒目大字 (15px)");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(subFont), L"字体大小");

    // Width submenu
    HMENU subWidth = CreatePopupMenu();
    AppendMenuW(subWidth, MF_STRING | (m_config.maxWidthPx <= 280 ? MF_CHECKED : 0), CMD_WIDTH_COMPACT, L"紧凑 (280px)");
    AppendMenuW(subWidth, MF_STRING | (m_config.maxWidthPx > 280 && m_config.maxWidthPx <= 400 ? MF_CHECKED : 0), CMD_WIDTH_MEDIUM, L"适中 (380px · 推荐)");
    AppendMenuW(subWidth, MF_STRING | (m_config.maxWidthPx > 400 ? MF_CHECKED : 0), CMD_WIDTH_WIDE, L"宽屏 (520px)");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(subWidth), L"歌词最大宽度");

    // Fullscreen game / video behavior submenu
    HMENU subFs = CreatePopupMenu();
    AppendMenuW(subFs, MF_STRING | (m_config.fullscreenBehavior == FullscreenBehavior::ShowAlways ? MF_CHECKED : 0),
                CMD_FS_SHOW, L"保持置顶显示（推荐 · 支持全屏窗口化游戏）");
    AppendMenuW(subFs, MF_STRING | (m_config.fullscreenBehavior == FullscreenBehavior::ShowClickThrough ? MF_CHECKED : 0),
                CMD_FS_CLICKTHROUGH, L"保持显示且鼠标穿透（游戏防误触）");
    AppendMenuW(subFs, MF_STRING | (m_config.fullscreenBehavior == FullscreenBehavior::AutoHide ? MF_CHECKED : 0),
                CMD_FS_AUTOHIDE, L"自动隐藏（纯无干扰模式）");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(subFs), L"全屏游戏 / 视频时");

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (m_config.visible ? MF_CHECKED : 0), CMD_TOGGLE_VISIBLE, L"显示任务栏歌词");
    AppendMenuW(menu, MF_STRING | (m_config.onlyNetEase ? MF_CHECKED : 0), CMD_TOGGLE_ONLY_NCM, L"仅跟随网易云音乐");
    AppendMenuW(menu, MF_STRING | (m_config.autoHideWhenPaused ? MF_CHECKED : 0), CMD_TOGGLE_HIDE_PAUSED, L"暂停时自动隐藏");
    AppendMenuW(menu, MF_STRING | (AppConfig::IsAutoStartEnabled() ? MF_CHECKED : 0), CMD_TOGGLE_AUTOSTART, L"开机自启动");
    AppendMenuW(menu, MF_STRING, CMD_OPEN_CACHE_DIR, L"打开本地歌词缓存目录");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_EXIT, L"退出");

    m_contextMenuOpen = true;
    SetForegroundWindow(m_hwnd);
    UINT cmd = static_cast<UINT>(TrackPopupMenuEx(
        menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
        screenPt.x, screenPt.y, m_hwnd, nullptr));
    m_contextMenuOpen = false;
    DestroyMenu(menu);

    if (cmd != 0) {
        HandleMenuCommand(cmd);
    }
}

void TaskbarLyricsUI::HandleMenuCommand(UINT cmdId) {
    auto applySeekDelta = [&](int64_t deltaMs) {
        if (m_snap.hasNativeTimeline) {
            m_lyricOffsetMs += deltaMs;
            wchar_t buf[32] = {};
            swprintf_s(buf, L"%+.1fs", static_cast<double>(m_lyricOffsetMs) / 1000.0);
            m_seekToastText = buf;
        } else {
            m_smtc.AdjustLocalPositionMs(deltaMs);
            m_snap = m_smtc.GetSnapshot();
            m_seekToastText = FormatTimeMs(m_snap.positionMs);
            if (m_snap.durationMs > 0) {
                m_seekToastText += L" / " + FormatTimeMs(m_snap.durationMs);
            }
        }
        m_seekToastUntilTick = GetTickCount64() + 1800;
    };

    switch (cmdId) {
        case CMD_TOGGLE_PLAY: m_smtc.SendCommand(MediaCommand::TogglePlayPause); break;
        case CMD_PREV_TRACK:  m_smtc.SendCommand(MediaCommand::SkipPrevious); break;
        case CMD_NEXT_TRACK:  m_smtc.SendCommand(MediaCommand::SkipNext); break;
        case CMD_OPEN_NCM:    SmtcClient::ToggleNetEaseWindow(); break;

        case CMD_SYNC_RESET:
            m_lyricOffsetMs = 0;
            m_smtc.ResetLocalPosition();
            m_seekToastText = L"00:00";
            m_seekToastUntilTick = GetTickCount64() + 1500;
            break;
        case CMD_OFFSET_MINUS_2S:   applySeekDelta(-2000); break;
        case CMD_OFFSET_PLUS_2S:    applySeekDelta(2000); break;
        case CMD_OFFSET_MINUS_HALF: applySeekDelta(-500); break;
        case CMD_OFFSET_PLUS_HALF:  applySeekDelta(500); break;

        case CMD_ALIGN_RIGHT:  m_config.align = DockAlign::RightOfCenter; m_config.Save(); UpdateTaskbarGeometryAndVisibility(); break;
        case CMD_ALIGN_CENTER: m_config.align = DockAlign::Center; m_config.Save(); UpdateTaskbarGeometryAndVisibility(); break;
        case CMD_ALIGN_LEFT:   m_config.align = DockAlign::LeftAfterIcons; m_config.Save(); UpdateTaskbarGeometryAndVisibility(); break;

        case CMD_MODE_ORIGINAL:   m_config.displayMode = LyricDisplayMode::OriginalOnly; m_config.Save(); break;
        case CMD_MODE_WITH_TRANS: m_config.displayMode = LyricDisplayMode::OriginalWithTrans; m_config.Save(); break;
        case CMD_MODE_TRANS_PREF: m_config.displayMode = LyricDisplayMode::TransPreferred; m_config.Save(); break;

        case CMD_FONT_SMALL:  m_config.fontSizePx = 12; m_config.Save(); RecreateTextFormat(); break;
        case CMD_FONT_MEDIUM: m_config.fontSizePx = 13; m_config.Save(); RecreateTextFormat(); break;
        case CMD_FONT_LARGE:  m_config.fontSizePx = 15; m_config.Save(); RecreateTextFormat(); break;

        case CMD_WIDTH_COMPACT: m_config.maxWidthPx = 280; m_config.Save(); UpdateTaskbarGeometryAndVisibility(); break;
        case CMD_WIDTH_MEDIUM:  m_config.maxWidthPx = 380; m_config.Save(); UpdateTaskbarGeometryAndVisibility(); break;
        case CMD_WIDTH_WIDE:    m_config.maxWidthPx = 520; m_config.Save(); UpdateTaskbarGeometryAndVisibility(); break;

        case CMD_FS_SHOW:         m_config.fullscreenBehavior = FullscreenBehavior::ShowAlways; m_config.Save(); UpdateTaskbarGeometryAndVisibility(); break;
        case CMD_FS_CLICKTHROUGH: m_config.fullscreenBehavior = FullscreenBehavior::ShowClickThrough; m_config.Save(); UpdateTaskbarGeometryAndVisibility(); break;
        case CMD_FS_AUTOHIDE:     m_config.fullscreenBehavior = FullscreenBehavior::AutoHide; m_config.Save(); UpdateTaskbarGeometryAndVisibility(); break;

        case CMD_TOGGLE_VISIBLE:
            m_config.visible = !m_config.visible;
            UpdateTaskbarGeometryAndVisibility();
            break;
        case CMD_TOGGLE_ONLY_NCM:
            m_config.onlyNetEase = !m_config.onlyNetEase;
            m_config.Save();
            m_smtc.SetOnlyNetEase(m_config.onlyNetEase);
            break;
        case CMD_TOGGLE_HIDE_PAUSED:
            m_config.autoHideWhenPaused = !m_config.autoHideWhenPaused;
            m_config.Save();
            UpdateTaskbarGeometryAndVisibility();
            break;
        case CMD_TOGGLE_AUTOSTART:
            AppConfig::SetAutoStart(!AppConfig::IsAutoStartEnabled());
            break;
        case CMD_OPEN_CACHE_DIR:
            ShellExecuteW(nullptr, L"open", AppConfig::GetCacheDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case CMD_EXIT:
            PostQuitMessage(0);
            break;
        default:
            break;
    }
}

void CALLBACK TaskbarLyricsUI::WinEventProcStatic(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                                  LONG idObject, LONG, DWORD, DWORD) {
    TaskbarLyricsUI* self = g_activeUiInstance;
    if (!self || !self->m_actuallyVisible || self->m_contextMenuOpen) return;
    if (event == EVENT_SYSTEM_FOREGROUND || event == EVENT_SYSTEM_CAPTURESTART) {
        // Clicking the taskbar, sidebar, or switching into a borderless fullscreen game:
        // immediately re-assert topmost and refresh fullscreen overlay style on next tick.
        self->m_lastGeomCheckTick = 0;
        self->EnsureTopmostOverTaskbar();
    } else if (event == EVENT_OBJECT_REORDER && idObject == OBJID_WINDOW) {
        if (hwnd == nullptr || hwnd == GetDesktopWindow() || hwnd == self->m_taskbarHwnd) {
            self->EnsureTopmostOverTaskbar();
        }
    }
}

LRESULT CALLBACK TaskbarLyricsUI::WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TaskbarLyricsUI* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<TaskbarLyricsUI*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<TaskbarLyricsUI*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->WndProc(msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT TaskbarLyricsUI::WndProc(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (m_msgTaskbarCreated != 0 && msg == m_msgTaskbarCreated) {
        CreateTrayIcon();
        UpdateTaskbarGeometryAndVisibility();
        return 0;
    }

    switch (msg) {
        case WM_NCHITTEST: {
            POINT pt = {static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            ScreenToClient(m_hwnd, &pt);
            if (static_cast<float>(pt.x) < m_hitLeft - 4.0f || static_cast<float>(pt.x) > m_hitRight + 4.0f) {
                return HTTRANSPARENT;
            }
            return HTCLIENT;
        }

        case WM_WINDOWPOSCHANGING: {
            auto* wp = reinterpret_cast<WINDOWPOS*>(lParam);
            if (wp && m_actuallyVisible && !m_contextMenuOpen && !(wp->flags & SWP_HIDEWINDOW)) {
                if (!(wp->flags & SWP_NOZORDER)) {
                    wp->hwndInsertAfter = HWND_TOPMOST;
                }
            }
            return 0;
        }

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_TIMER:
            if (wParam == kTimerRenderId) {
                OnTimerTick();
            }
            return 0;

        case WM_MOUSEMOVE: {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            m_mouseInside = true;
            if (!m_trackingMouse) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = m_hwnd;
                TrackMouseEvent(&tme);
                m_trackingMouse = true;
            }
            m_hoverBtn = HitTestButton(x, y);
            SetCursor(LoadCursorW(nullptr, m_hoverBtn != ButtonId::None ? IDC_HAND : IDC_ARROW));
            return 0;
        }

        case WM_MOUSELEAVE:
            m_mouseInside = false;
            m_trackingMouse = false;
            m_hoverBtn = ButtonId::None;
            m_pressedBtn = ButtonId::None;
            return 0;

        case WM_LBUTTONDOWN: {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            m_pressedBtn = HitTestButton(x, y);
            return 0;
        }

        case WM_LBUTTONUP: {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            ButtonId hit = HitTestButton(x, y);
            if (hit != ButtonId::None && hit == m_pressedBtn) {
                if (hit == ButtonId::Prev) m_smtc.SendCommand(MediaCommand::SkipPrevious);
                else if (hit == ButtonId::PlayPause) m_smtc.SendCommand(MediaCommand::TogglePlayPause);
                else if (hit == ButtonId::Next) m_smtc.SendCommand(MediaCommand::SkipNext);
            }
            m_pressedBtn = ButtonId::None;
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            if (HitTestButton(x, y) == ButtonId::None) {
                SmtcClient::ToggleNetEaseWindow();
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            bool fine = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            int64_t stepMs = (delta > 0 ? 1 : -1) * (fine ? 500 : 2000);
            if (m_snap.hasNativeTimeline) {
                m_lyricOffsetMs += stepMs;
                wchar_t buf[32] = {};
                swprintf_s(buf, L"%+.1fs", static_cast<double>(m_lyricOffsetMs) / 1000.0);
                m_seekToastText = buf;
            } else {
                m_smtc.AdjustLocalPositionMs(stepMs);
                m_snap = m_smtc.GetSnapshot();
                m_seekToastText = FormatTimeMs(m_snap.positionMs);
                if (m_snap.durationMs > 0) {
                    m_seekToastText += L"/" + FormatTimeMs(m_snap.durationMs);
                }
            }
            m_seekToastUntilTick = GetTickCount64() + 1800;
            return 0;
        }

        case WM_RBUTTONUP: {
            POINT pt{};
            GetCursorPos(&pt);
            ShowContextMenu(pt);
            return 0;
        }

        case kTrayCallbackMsg:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                POINT pt{};
                GetCursorPos(&pt);
                ShowContextMenu(pt);
            } else if (lParam == WM_LBUTTONUP) {
                m_config.visible = !m_config.visible;
                UpdateTaskbarGeometryAndVisibility();
            }
            return 0;

        case WM_SETTINGCHANGE:
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            UpdateTaskbarGeometryAndVisibility();
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}
