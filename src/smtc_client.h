#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <queue>
#include <string>
#include <thread>

enum class MediaCommand {
    TogglePlayPause,
    SkipNext,
    SkipPrevious
};

struct MediaSnapshot {
    bool hasSession = false;
    bool isNetEase = false;
    bool isPlaying = false;
    bool hasNativeTimeline = false;

    std::wstring appId;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring ncmSongIdHint; // e.g. from InfLink-rs Genres "NCM-12345"

    int64_t positionMs = 0;
    int64_t durationMs = 0;
    uint64_t snapshotTickMs = 0; // GetTickCount64 when positionMs was sampled
    uint64_t trackVersion = 0;   // increments whenever track changes
};

class SmtcClient {
public:
    SmtcClient();
    ~SmtcClient();

    void Start(bool onlyNetEase);
    void Stop();

    void SetOnlyNetEase(bool onlyNetEase);
    void SendCommand(MediaCommand cmd);

    // Manual progress alignment when SMTC timeline is unavailable (e.g. native NCM 3.x)
    void AdjustLocalPositionMs(int64_t deltaMs);
    void ResetLocalPosition();
    void SetTrackDurationFallbackMs(int64_t durationMs);

    MediaSnapshot GetSnapshot() const;

    // Bring NetEase Cloud Music main window to foreground / minimize toggle
    static void ToggleNetEaseWindow();

private:
    void WorkerLoop();
    static int64_t CurrentUtcFileTime100ns();
    static bool IsNetEaseAppId(const std::wstring& appId);

    std::thread m_worker;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_onlyNetEase{true};

    mutable std::mutex m_mutex;
    MediaSnapshot m_snapshot;

    // Local high-precision clock fallback (used when player doesn't emit SMTC timeline)
    std::wstring m_lastTrackKey;
    int64_t m_localPosMs = 0;
    int64_t m_fallbackDurationMs = 0;
    uint64_t m_localLastTickMs = 0;
    bool m_localWasPlaying = false;

    std::mutex m_cmdMutex;
    std::queue<MediaCommand> m_cmdQueue;
};
