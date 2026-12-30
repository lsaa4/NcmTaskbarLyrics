#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <string>

enum class DockAlign : int {
    RightOfCenter = 0, // 靠右贴近系统托盘（Mac 菜单栏经典位）
    Center = 1,        // 任务栏正中央
    LeftAfterIcons = 2 // 紧跟左侧应用图标之后
};

enum class LyricDisplayMode : int {
    OriginalOnly = 0,       // 极简单行原词
    OriginalWithTrans = 1,  // 原词 + 中文翻译（同屏柔和分隔）
    TransPreferred = 2      // 有中文翻译时优先显示翻译
};

enum class FullscreenBehavior : int {
    ShowAlways = 0,       // 全屏窗口化时保持置顶显示（可悬停切歌）
    ShowClickThrough = 1, // 全屏窗口化时保持显示且鼠标穿透（游戏防误触）
    AutoHide = 2          // 全屏时自动隐藏
};

struct AppConfig {
    DockAlign align = DockAlign::RightOfCenter;
    LyricDisplayMode displayMode = LyricDisplayMode::OriginalOnly;
    FullscreenBehavior fullscreenBehavior = FullscreenBehavior::ShowAlways;
    int fontSizePx = 13;        // 12 = 小, 13 = 标准(32px任务栏最佳), 15 = 大
    int maxWidthPx = 380;       // 280 = 紧凑, 380 = 适中, 520 = 宽屏
    bool onlyNetEase = true;    // 默认优先/仅跟随网易云音乐
    bool autoHideWhenPaused = false;
    bool visible = true;

    static std::wstring GetAppDataDir() {
        wchar_t path[MAX_PATH] = {};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, path))) {
            std::wstring dir = std::wstring(path) + L"\\NcmTaskbarLyrics";
            CreateDirectoryW(dir.c_str(), nullptr);
            return dir;
        }
        return L".";
    }

    static std::wstring GetCacheDir() {
        std::wstring dir = GetAppDataDir() + L"\\cache";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }

    static std::wstring GetConfigPath() {
        return GetAppDataDir() + L"\\config.ini";
    }

    void Load() {
        std::wstring path = GetConfigPath();
        align = static_cast<DockAlign>(GetPrivateProfileIntW(L"UI", L"Align", 0, path.c_str()));
        if ((int)align < 0 || (int)align > 2) align = DockAlign::RightOfCenter;

        displayMode = static_cast<LyricDisplayMode>(GetPrivateProfileIntW(L"UI", L"DisplayMode", 0, path.c_str()));
        if ((int)displayMode < 0 || (int)displayMode > 2) displayMode = LyricDisplayMode::OriginalOnly;

        fullscreenBehavior = static_cast<FullscreenBehavior>(GetPrivateProfileIntW(L"UI", L"FullscreenBehavior", 0, path.c_str()));
        if ((int)fullscreenBehavior < 0 || (int)fullscreenBehavior > 2) fullscreenBehavior = FullscreenBehavior::ShowAlways;

        fontSizePx = GetPrivateProfileIntW(L"UI", L"FontSizePx", 13, path.c_str());
        if (fontSizePx < 10 || fontSizePx > 22) fontSizePx = 13;

        maxWidthPx = GetPrivateProfileIntW(L"UI", L"MaxWidthPx", 380, path.c_str());
        if (maxWidthPx < 180 || maxWidthPx > 720) maxWidthPx = 380;

        onlyNetEase = GetPrivateProfileIntW(L"Playback", L"OnlyNetEase", 1, path.c_str()) != 0;
        autoHideWhenPaused = GetPrivateProfileIntW(L"UI", L"AutoHideWhenPaused", 0, path.c_str()) != 0;
    }

    void Save() const {
        std::wstring path = GetConfigPath();
        WritePrivateProfileStringW(L"UI", L"Align", std::to_wstring((int)align).c_str(), path.c_str());
        WritePrivateProfileStringW(L"UI", L"DisplayMode", std::to_wstring((int)displayMode).c_str(), path.c_str());
        WritePrivateProfileStringW(L"UI", L"FullscreenBehavior", std::to_wstring((int)fullscreenBehavior).c_str(), path.c_str());
        WritePrivateProfileStringW(L"UI", L"FontSizePx", std::to_wstring(fontSizePx).c_str(), path.c_str());
        WritePrivateProfileStringW(L"UI", L"MaxWidthPx", std::to_wstring(maxWidthPx).c_str(), path.c_str());
        WritePrivateProfileStringW(L"Playback", L"OnlyNetEase", onlyNetEase ? L"1" : L"0", path.c_str());
        WritePrivateProfileStringW(L"UI", L"AutoHideWhenPaused", autoHideWhenPaused ? L"1" : L"0", path.c_str());
    }

    static bool IsAutoStartEnabled() {
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
            return false;
        }
        wchar_t val[MAX_PATH * 2] = {};
        DWORD sz = sizeof(val);
        DWORD type = 0;
        bool exists = (RegQueryValueExW(hKey, L"NcmTaskbarLyrics", nullptr, &type, reinterpret_cast<LPBYTE>(val), &sz) == ERROR_SUCCESS);
        RegCloseKey(hKey);
        return exists;
    }

    static bool SetAutoStart(bool enable) {
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
            return false;
        }
        bool ok = false;
        if (enable) {
            wchar_t exePath[MAX_PATH] = {};
            GetModuleFileNameW(nullptr, exePath, MAX_PATH);
            std::wstring cmd = std::wstring(L"\"") + exePath + L"\"";
            ok = (RegSetValueExW(hKey, L"NcmTaskbarLyrics", 0, REG_SZ,
                reinterpret_cast<const BYTE*>(cmd.c_str()),
                static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS);
        } else {
            LONG rc = RegDeleteValueW(hKey, L"NcmTaskbarLyrics");
            ok = (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND);
        }
        RegCloseKey(hKey);
        return ok;
    }
};
