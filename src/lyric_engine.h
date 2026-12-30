#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct LyricLine {
    int64_t timeMs = 0;
    std::wstring text;
    std::wstring trans; // optional Chinese translation from tlyric
};

struct LyricTrackData {
    uint64_t trackVersion = 0;
    std::wstring songId;
    std::wstring title;
    std::wstring artist;
    int64_t durationMs = 0;
    bool loaded = false;
    bool loading = false;
    bool instrumental = false;
    std::vector<LyricLine> lines;
};

struct ActiveLyricState {
    bool hasLyrics = false;
    bool loading = false;
    bool instrumental = false;
    int lineIndex = -1;
    std::wstring primaryText;
    std::wstring transText;
    std::wstring nextText;
    float lineProgress = 0.0f; // 0..1 within current line
};

class LyricEngine {
public:
    LyricEngine();
    ~LyricEngine();

    void Start(std::function<void(uint64_t, int64_t)> onDurationFound);
    void Stop();

    void RequestTrack(uint64_t trackVersion,
                      const std::wstring& title,
                      const std::wstring& artist,
                      const std::wstring& songIdHint);

    ActiveLyricState QueryAt(int64_t positionMs, uint64_t expectedTrackVersion) const;
    LyricTrackData GetCurrentTrackData() const;

private:
    struct PendingReq {
        uint64_t trackVersion = 0;
        std::wstring title;
        std::wstring artist;
        std::wstring songIdHint;
    };

    void WorkerLoop();
    bool FindInLocalPlayingList(const std::wstring& title, const std::wstring& artist,
                                std::wstring& outSongId, int64_t& outDurationMs);
    bool SearchSongOnline(const std::wstring& title, const std::wstring& artist,
                          std::wstring& outSongId, int64_t& outDurationMs);
    bool FetchLyricJson(const std::wstring& songId, std::string& outJsonUtf8);
    static void ParseNetEaseLyricJson(const std::string& jsonUtf8,
                                      std::vector<LyricLine>& outLines,
                                      bool& outInstrumental);

    std::thread m_worker;
    std::atomic<bool> m_running{false};
    std::function<void(uint64_t, int64_t)> m_onDurationFound;

    mutable std::mutex m_reqMutex;
    std::condition_variable m_reqCv;
    bool m_hasPending = false;
    PendingReq m_pending;

    mutable std::mutex m_dataMutex;
    LyricTrackData m_current;
};
