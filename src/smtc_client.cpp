#include "smtc_client.h"
#include "smtc_abi.h"

#include <algorithm>
#include <cwctype>
#include <vector>

namespace {

using FnRoInitialize = HRESULT(WINAPI*)(int);
using FnRoUninitialize = void(WINAPI*)();
using FnRoGetActivationFactory = HRESULT(WINAPI*)(HSTRING, REFIID, void**);
using FnWindowsCreateString = HRESULT(WINAPI*)(PCNZWCH, UINT32, HSTRING*);
using FnWindowsDeleteString = HRESULT(WINAPI*)(HSTRING);
using FnWindowsGetStringRawBuffer = PCWSTR(WINAPI*)(HSTRING, UINT32*);

struct WinRtFuncs {
    HMODULE hCombase = nullptr;
    FnRoInitialize RoInitialize = nullptr;
    FnRoUninitialize RoUninitialize = nullptr;
    FnRoGetActivationFactory RoGetActivationFactory = nullptr;
    FnWindowsCreateString WindowsCreateString = nullptr;
    FnWindowsDeleteString WindowsDeleteString = nullptr;
    FnWindowsGetStringRawBuffer WindowsGetStringRawBuffer = nullptr;

    bool Load() {
        hCombase = LoadLibraryW(L"combase.dll");
        if (!hCombase) return false;
        auto loadFn = [&](const char* name) -> void* {
            return reinterpret_cast<void*>(GetProcAddress(hCombase, name));
        };
        RoInitialize = reinterpret_cast<FnRoInitialize>(loadFn("RoInitialize"));
        RoUninitialize = reinterpret_cast<FnRoUninitialize>(loadFn("RoUninitialize"));
        RoGetActivationFactory = reinterpret_cast<FnRoGetActivationFactory>(loadFn("RoGetActivationFactory"));
        WindowsCreateString = reinterpret_cast<FnWindowsCreateString>(loadFn("WindowsCreateString"));
        WindowsDeleteString = reinterpret_cast<FnWindowsDeleteString>(loadFn("WindowsDeleteString"));
        WindowsGetStringRawBuffer = reinterpret_cast<FnWindowsGetStringRawBuffer>(loadFn("WindowsGetStringRawBuffer"));
        return RoInitialize && RoUninitialize && RoGetActivationFactory &&
               WindowsCreateString && WindowsDeleteString && WindowsGetStringRawBuffer;
    }

    std::wstring ToWString(HSTRING hs) const {
        if (!hs || !WindowsGetStringRawBuffer) return L"";
        UINT32 len = 0;
        PCWSTR raw = WindowsGetStringRawBuffer(hs, &len);
        if (!raw || len == 0) return L"";
        return std::wstring(raw, len);
    }

    HSTRING MakeHString(const wchar_t* s) const {
        HSTRING hs = nullptr;
        if (s && WindowsCreateString) {
            WindowsCreateString(s, static_cast<UINT32>(wcslen(s)), &hs);
        }
        return hs;
    }

    void FreeHString(HSTRING hs) const {
        if (hs && WindowsDeleteString) WindowsDeleteString(hs);
    }
};

template <typename T>
void SafeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

template <typename TResult>
bool AwaitAsyncOp(smtc_abi::IAsyncOperationRaw<TResult>* op, TResult* outResult, DWORD timeoutMs = 1500) {
    if (!op) return false;
    IAsyncInfo* info = nullptr;
    HRESULT hr = op->QueryInterface(smtc_abi::IID_IAsyncInfoRaw, reinterpret_cast<void**>(&info));
    if (FAILED(hr) || !info) return false;

    uint64_t start = GetTickCount64();
    AsyncStatus status = AsyncStatus::Started;
    while (true) {
        hr = info->get_Status(&status);
        if (FAILED(hr) || status != AsyncStatus::Started) break;
        if (GetTickCount64() - start > timeoutMs) {
            info->Cancel();
            SafeRelease(info);
            return false;
        }
        Sleep(4);
    }
    SafeRelease(info);

    if (status != AsyncStatus::Completed) return false;
    if (outResult) {
        hr = op->GetResults(outResult);
        return SUCCEEDED(hr);
    }
    return true;
}

std::wstring ToLowerW(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return s;
}

// Fallback: read NetEase Cloud Music main window title if SMTC hasn't populated title yet
bool ReadNetEaseWindowTitle(std::wstring& outTitle, std::wstring& outArtist) {
    HWND hwnd = FindWindowW(L"OrpheusBrowserHost", nullptr);
    if (!hwnd) return false;
    wchar_t buf[512] = {};
    int len = GetWindowTextW(hwnd, buf, 512);
    if (len <= 0) return false;
    std::wstring text(buf, len);
    if (text == L"网易云音乐" || text == L"NetEase Cloud Music") return false;
    size_t sep = text.rfind(L" - ");
    if (sep != std::wstring::npos && sep > 0) {
        outTitle = text.substr(0, sep);
        outArtist = text.substr(sep + 3);
    } else {
        outTitle = text;
        outArtist.clear();
    }
    return !outTitle.empty();
}

} // namespace

SmtcClient::SmtcClient() = default;

SmtcClient::~SmtcClient() {
    Stop();
}

void SmtcClient::Start(bool onlyNetEase) {
    if (m_running.load()) return;
    m_onlyNetEase.store(onlyNetEase);
    m_running.store(true);
    m_worker = std::thread(&SmtcClient::WorkerLoop, this);
}

void SmtcClient::Stop() {
    if (!m_running.exchange(false)) return;
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

void SmtcClient::SetOnlyNetEase(bool onlyNetEase) {
    m_onlyNetEase.store(onlyNetEase);
}

void SmtcClient::SendCommand(MediaCommand cmd) {
    std::lock_guard<std::mutex> lk(m_cmdMutex);
    m_cmdQueue.push(cmd);
}

void SmtcClient::AdjustLocalPositionMs(int64_t deltaMs) {
    std::lock_guard<std::mutex> lk(m_mutex);
    uint64_t now = GetTickCount64();
    if (!m_snapshot.hasNativeTimeline) {
        if (m_localWasPlaying && m_localLastTickMs > 0) {
            m_localPosMs += static_cast<int64_t>(now - m_localLastTickMs);
        }
        m_localLastTickMs = now;
        m_localPosMs += deltaMs;
        if (m_localPosMs < 0) m_localPosMs = 0;
        if (m_fallbackDurationMs > 0 && m_localPosMs > m_fallbackDurationMs) {
            m_localPosMs = m_fallbackDurationMs;
        }
        m_snapshot.positionMs = m_localPosMs;
        m_snapshot.snapshotTickMs = now;
    }
}

void SmtcClient::ResetLocalPosition() {
    std::lock_guard<std::mutex> lk(m_mutex);
    uint64_t now = GetTickCount64();
    m_localPosMs = 0;
    m_localLastTickMs = now;
    if (!m_snapshot.hasNativeTimeline) {
        m_snapshot.positionMs = 0;
        m_snapshot.snapshotTickMs = now;
    }
}

void SmtcClient::SetTrackDurationFallbackMs(int64_t durationMs) {
    std::lock_guard<std::mutex> lk(m_mutex);
    m_fallbackDurationMs = durationMs;
    if (!m_snapshot.hasNativeTimeline && durationMs > 0) {
        m_snapshot.durationMs = durationMs;
    }
}

MediaSnapshot SmtcClient::GetSnapshot() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    MediaSnapshot snap = m_snapshot;
    if (snap.hasSession && snap.isPlaying && snap.snapshotTickMs > 0) {
        uint64_t now = GetTickCount64();
        if (now >= snap.snapshotTickMs) {
            snap.positionMs += static_cast<int64_t>(now - snap.snapshotTickMs);
            if (snap.durationMs > 0 && snap.positionMs > snap.durationMs) {
                snap.positionMs = snap.durationMs;
            }
            snap.snapshotTickMs = now;
        }
    }
    return snap;
}

int64_t SmtcClient::CurrentUtcFileTime100ns() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER uli{};
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    return static_cast<int64_t>(uli.QuadPart);
}

bool SmtcClient::IsNetEaseAppId(const std::wstring& appId) {
    std::wstring low = ToLowerW(appId);
    return low.find(L"cloudmusic") != std::wstring::npos ||
           low.find(L"netease") != std::wstring::npos;
}

void SmtcClient::ToggleNetEaseWindow() {
    HWND hwnd = FindWindowW(L"OrpheusBrowserHost", nullptr);
    if (!hwnd) return;
    if (IsIconic(hwnd) || !IsWindowVisible(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
    } else if (GetForegroundWindow() == hwnd) {
        ShowWindow(hwnd, SW_MINIMIZE);
    } else {
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
    }
}

void SmtcClient::WorkerLoop() {
    WinRtFuncs rt;
    if (!rt.Load()) return;

    // RO_INIT_MULTITHREADED = 1
    HRESULT hrInit = rt.RoInitialize(1);
    bool shouldUninit = SUCCEEDED(hrInit);

    smtc_abi::ISessionManager* manager = nullptr;
    auto acquireManager = [&]() -> bool {
        SafeRelease(manager);
        HSTRING className = rt.MakeHString(L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager");
        if (!className) return false;
        smtc_abi::ISessionManagerStatics* statics = nullptr;
        HRESULT hr = rt.RoGetActivationFactory(className, smtc_abi::IID_ISessionManagerStatics, reinterpret_cast<void**>(&statics));
        rt.FreeHString(className);
        if (FAILED(hr) || !statics) return false;

        smtc_abi::IAsyncOperationRaw<smtc_abi::ISessionManager*>* reqOp = nullptr;
        hr = statics->RequestAsync(&reqOp);
        SafeRelease(statics);
        if (FAILED(hr) || !reqOp) return false;

        bool ok = AwaitAsyncOp(reqOp, &manager, 2500);
        SafeRelease(reqOp);
        return ok && manager != nullptr;
    };

    acquireManager();
    uint64_t lastRetryTick = GetTickCount64();

    while (m_running.load()) {
        if (!manager) {
            if (GetTickCount64() - lastRetryTick > 2000) {
                lastRetryTick = GetTickCount64();
                acquireManager();
            }
            Sleep(150);
            continue;
        }

        // Select best session (prioritize NetEase Cloud Music)
        smtc_abi::ISession* selectedSession = nullptr;
        std::wstring selectedAppId;
        bool selectedIsNcm = false;

        smtc_abi::IVectorViewRaw<smtc_abi::ISession*>* sessions = nullptr;
        if (SUCCEEDED(manager->GetSessions(&sessions)) && sessions) {
            uint32_t count = 0;
            if (SUCCEEDED(sessions->get_Size(&count))) {
                smtc_abi::ISession* fallbackSession = nullptr;
                std::wstring fallbackAppId;

                for (uint32_t i = 0; i < count; ++i) {
                    smtc_abi::ISession* s = nullptr;
                    if (FAILED(sessions->GetAt(i, &s)) || !s) continue;

                    HSTRING hApp = nullptr;
                    std::wstring appId;
                    if (SUCCEEDED(s->get_SourceAppUserModelId(&hApp)) && hApp) {
                        appId = rt.ToWString(hApp);
                        rt.FreeHString(hApp);
                    }

                    if (IsNetEaseAppId(appId)) {
                        SafeRelease(selectedSession);
                        selectedSession = s;
                        selectedAppId = appId;
                        selectedIsNcm = true;
                        break;
                    }

                    if (!m_onlyNetEase.load() && !fallbackSession) {
                        // Prefer a playing session as fallback
                        smtc_abi::IPlaybackInfo* pi = nullptr;
                        smtc_abi::PlaybackStatus st = smtc_abi::PlaybackStatus::Closed;
                        if (SUCCEEDED(s->GetPlaybackInfo(&pi)) && pi) {
                            pi->get_PlaybackStatus(&st);
                            SafeRelease(pi);
                        }
                        if (st == smtc_abi::PlaybackStatus::Playing) {
                            fallbackSession = s;
                            fallbackAppId = appId;
                            continue;
                        }
                    }
                    SafeRelease(s);
                }

                if (!selectedSession && !m_onlyNetEase.load()) {
                    if (fallbackSession) {
                        selectedSession = fallbackSession;
                        selectedAppId = fallbackAppId;
                    } else {
                        smtc_abi::ISession* cur = nullptr;
                        if (SUCCEEDED(manager->GetCurrentSession(&cur)) && cur) {
                            HSTRING hApp = nullptr;
                            if (SUCCEEDED(cur->get_SourceAppUserModelId(&hApp)) && hApp) {
                                selectedAppId = rt.ToWString(hApp);
                                rt.FreeHString(hApp);
                            }
                            selectedSession = cur;
                            selectedIsNcm = IsNetEaseAppId(selectedAppId);
                        }
                    }
                } else {
                    SafeRelease(fallbackSession);
                }
            }
            SafeRelease(sessions);
        }

        // Execute queued media commands on selected session
        {
            std::queue<MediaCommand> cmds;
            {
                std::lock_guard<std::mutex> lk(m_cmdMutex);
                std::swap(cmds, m_cmdQueue);
            }
            while (!cmds.empty() && selectedSession) {
                MediaCommand cmd = cmds.front();
                cmds.pop();

                smtc_abi::IAsyncOperationRaw<boolean>* op = nullptr;
                if (cmd == MediaCommand::TogglePlayPause) {
                    // Check playback status so pause/play works even when Toggle is disabled
                    smtc_abi::IPlaybackInfo* pi = nullptr;
                    smtc_abi::PlaybackStatus st = smtc_abi::PlaybackStatus::Closed;
                    if (SUCCEEDED(selectedSession->GetPlaybackInfo(&pi)) && pi) {
                        pi->get_PlaybackStatus(&st);
                        SafeRelease(pi);
                    }
                    HRESULT hr = selectedSession->TryTogglePlayPauseAsync(&op);
                    boolean res = 0;
                    bool ok = SUCCEEDED(hr) && op && AwaitAsyncOp(op, &res, 800) && res;
                    SafeRelease(op);
                    if (!ok) {
                        if (st == smtc_abi::PlaybackStatus::Playing) {
                            if (SUCCEEDED(selectedSession->TryPauseAsync(&op)) && op) {
                                AwaitAsyncOp(op, &res, 800);
                                SafeRelease(op);
                            }
                        } else {
                            if (SUCCEEDED(selectedSession->TryPlayAsync(&op)) && op) {
                                AwaitAsyncOp(op, &res, 800);
                                SafeRelease(op);
                            }
                        }
                    }
                } else if (cmd == MediaCommand::SkipNext) {
                    if (SUCCEEDED(selectedSession->TrySkipNextAsync(&op)) && op) {
                        boolean res = 0;
                        AwaitAsyncOp(op, &res, 800);
                        SafeRelease(op);
                    }
                } else if (cmd == MediaCommand::SkipPrevious) {
                    if (SUCCEEDED(selectedSession->TrySkipPreviousAsync(&op)) && op) {
                        boolean res = 0;
                        AwaitAsyncOp(op, &res, 800);
                        SafeRelease(op);
                    }
                }
            }
        }

        // Poll current state
        uint64_t nowTick = GetTickCount64();
        if (selectedSession) {
            bool isPlaying = false;
            smtc_abi::IPlaybackInfo* pi = nullptr;
            if (SUCCEEDED(selectedSession->GetPlaybackInfo(&pi)) && pi) {
                smtc_abi::PlaybackStatus st = smtc_abi::PlaybackStatus::Closed;
                if (SUCCEEDED(pi->get_PlaybackStatus(&st))) {
                    isPlaying = (st == smtc_abi::PlaybackStatus::Playing);
                }
                SafeRelease(pi);
            }

            std::wstring title, artist, album, ncmIdHint;
            smtc_abi::IAsyncOperationRaw<smtc_abi::IMediaProperties*>* mpOp = nullptr;
            if (SUCCEEDED(selectedSession->TryGetMediaPropertiesAsync(&mpOp)) && mpOp) {
                smtc_abi::IMediaProperties* props = nullptr;
                if (AwaitAsyncOp(mpOp, &props, 1000) && props) {
                    HSTRING hs = nullptr;
                    if (SUCCEEDED(props->get_Title(&hs)) && hs) { title = rt.ToWString(hs); rt.FreeHString(hs); }
                    if (SUCCEEDED(props->get_Artist(&hs)) && hs) { artist = rt.ToWString(hs); rt.FreeHString(hs); }
                    if (SUCCEEDED(props->get_AlbumTitle(&hs)) && hs) { album = rt.ToWString(hs); rt.FreeHString(hs); }

                    // Check Genres for InfLink-rs "NCM-{songId}" hint
                    smtc_abi::IVectorViewRaw<HSTRING>* genres = nullptr;
                    if (SUCCEEDED(props->get_Genres(&genres)) && genres) {
                        uint32_t gCount = 0;
                        if (SUCCEEDED(genres->get_Size(&gCount))) {
                            for (uint32_t gi = 0; gi < gCount; ++gi) {
                                HSTRING g = nullptr;
                                if (SUCCEEDED(genres->GetAt(gi, &g)) && g) {
                                    std::wstring gs = rt.ToWString(g);
                                    rt.FreeHString(g);
                                    if (gs.rfind(L"NCM-", 0) == 0 && gs.size() > 4) {
                                        ncmIdHint = gs.substr(4);
                                        break;
                                    }
                                }
                            }
                        }
                        SafeRelease(genres);
                    }
                    SafeRelease(props);
                }
                SafeRelease(mpOp);
            }

            if (title.empty() && selectedIsNcm) {
                ReadNetEaseWindowTitle(title, artist);
            }

            // Read TimelineProperties
            bool hasNativeTimeline = false;
            int64_t nativePosMs = 0;
            int64_t nativeDurMs = 0;
            smtc_abi::ITimelineProperties* tl = nullptr;
            if (SUCCEEDED(selectedSession->GetTimelineProperties(&tl)) && tl) {
                smtc_abi::TimeSpan startTs{}, endTs{}, posTs{};
                smtc_abi::DateTime lastUpd{};
                tl->get_StartTime(&startTs);
                tl->get_EndTime(&endTs);
                tl->get_Position(&posTs);
                tl->get_LastUpdatedTime(&lastUpd);
                SafeRelease(tl);

                // Valid timeline must have positive EndTime and a non-epoch LastUpdatedTime (> year 2000)
                constexpr int64_t kYear2000FileTime = 125911584000000000LL;
                if (endTs.Duration > 0 && lastUpd.UniversalTime > kYear2000FileTime) {
                    hasNativeTimeline = true;
                    nativeDurMs = endTs.Duration / 10000;
                    nativePosMs = posTs.Duration / 10000;
                    if (isPlaying) {
                        int64_t elapsedMs = (CurrentUtcFileTime100ns() - lastUpd.UniversalTime) / 10000;
                        if (elapsedMs > 0 && elapsedMs < 3600000) {
                            nativePosMs += elapsedMs;
                        }
                    }
                    if (nativePosMs < 0) nativePosMs = 0;
                    if (nativeDurMs > 0 && nativePosMs > nativeDurMs) nativePosMs = nativeDurMs;
                }
            }

            SafeRelease(selectedSession);

            std::wstring trackKey = title + L"\x1F" + artist + L"\x1F" + ncmIdHint;
            {
                std::lock_guard<std::mutex> lk(m_mutex);
                bool trackChanged = (!title.empty() && trackKey != m_lastTrackKey);
                if (trackChanged) {
                    m_lastTrackKey = trackKey;
                    m_localPosMs = 0;
                    m_localLastTickMs = nowTick;
                    m_fallbackDurationMs = 0;
                    m_snapshot.trackVersion++;
                } else if (!hasNativeTimeline) {
                    if (m_localWasPlaying && m_localLastTickMs > 0 && nowTick >= m_localLastTickMs) {
                        m_localPosMs += static_cast<int64_t>(nowTick - m_localLastTickMs);
                        if (m_fallbackDurationMs > 0 && m_localPosMs > m_fallbackDurationMs) {
                            m_localPosMs = m_fallbackDurationMs;
                        }
                    }
                    m_localLastTickMs = nowTick;
                }
                m_localWasPlaying = isPlaying;

                m_snapshot.hasSession = !title.empty();
                m_snapshot.isNetEase = selectedIsNcm;
                m_snapshot.isPlaying = isPlaying;
                m_snapshot.hasNativeTimeline = hasNativeTimeline;
                m_snapshot.appId = selectedAppId;
                m_snapshot.title = title;
                m_snapshot.artist = artist;
                m_snapshot.album = album;
                m_snapshot.ncmSongIdHint = ncmIdHint;
                m_snapshot.positionMs = hasNativeTimeline ? nativePosMs : m_localPosMs;
                m_snapshot.durationMs = hasNativeTimeline ? nativeDurMs : m_fallbackDurationMs;
                m_snapshot.snapshotTickMs = nowTick;
            }
        } else {
            // No active SMTC session
            std::lock_guard<std::mutex> lk(m_mutex);
            m_snapshot.hasSession = false;
            m_snapshot.isPlaying = false;
            m_snapshot.hasNativeTimeline = false;
            m_localWasPlaying = false;
            m_localLastTickMs = nowTick;
        }

        Sleep(120);
    }

    SafeRelease(manager);
    if (shouldUninit) {
        rt.RoUninitialize();
    }
    if (rt.hCombase) {
        FreeLibrary(rt.hCombase);
    }
}
