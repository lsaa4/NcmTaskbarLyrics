#include "lyric_engine.h"
#include "config.h"

#include <winhttp.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <fstream>
#include <map>
#include <sstream>

namespace {

// --- UTF-8 / UTF-16 helpers ---
std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring TrimW(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && (iswspace(s[a]) || s[a] == 0xFEFF)) ++a;
    size_t b = s.size();
    while (b > a && (iswspace(s[b - 1]) || s[b - 1] == 0xFEFF)) --b;
    return s.substr(a, b - a);
}

std::wstring NormalizeMatchKey(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c == L' ' || c == L'\t' || c == L'\u3000' || c == L'-' || c == L'_' ||
            c == L'/' || c == L'\\' || c == L'(' || c == L')' || c == L'（' || c == L'）' ||
            c == L'\'' || c == L'\"' || c == L',' || c == L'、') {
            continue;
        }
        out.push_back(static_cast<wchar_t>(towlower(c)));
    }
    return out;
}

std::string UrlEncodeUtf8(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

// --- Minimal, rock-solid recursive-descent JSON parser ---
struct JsonVal {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool bVal = false;
    double nVal = 0.0;
    std::string sVal;
    std::vector<JsonVal> aVal;
    std::map<std::string, JsonVal> oVal;

    const JsonVal* Get(const std::string& key) const {
        if (type != Object) return nullptr;
        auto it = oVal.find(key);
        return it == oVal.end() ? nullptr : &it->second;
    }

    std::string AsString() const {
        if (type == String) return sVal;
        if (type == Number) {
            long long iv = static_cast<long long>(std::llround(nVal));
            return std::to_string(iv);
        }
        return "";
    }

    int64_t AsInt64(int64_t def = 0) const {
        if (type == Number) return static_cast<int64_t>(std::llround(nVal));
        if (type == String && !sVal.empty()) {
            try { return std::stoll(sVal); } catch (...) {}
        }
        return def;
    }

    bool AsBool(bool def = false) const {
        if (type == Bool) return bVal;
        return def;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& src) : s(src), pos(0) {}

    bool Parse(JsonVal& out) {
        SkipWs();
        return ParseValue(out, 0);
    }

private:
    const std::string& s;
    size_t pos;

    void SkipWs() {
        while (pos < s.size()) {
            unsigned char c = static_cast<unsigned char>(s[pos]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos;
            else break;
        }
    }

    static void AppendUtf8Codepoint(std::string& dst, uint32_t cp) {
        if (cp <= 0x7F) {
            dst.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            dst.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            dst.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0x10FFFF) {
            dst.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool ReadHex4(uint32_t& out) {
        if (pos + 4 > s.size()) return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s[pos++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (c - '0');
            else if (c >= 'a' && c <= 'f') v |= (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (c - 'A' + 10);
            else return false;
        }
        out = v;
        return true;
    }

    bool ParseString(std::string& out) {
        if (pos >= s.size() || s[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < s.size()) {
            char c = s[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= s.size()) return false;
                char e = s[pos++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!ReadHex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 <= s.size() && s[pos] == '\\' && s[pos + 1] == 'u') {
                            size_t saved = pos;
                            pos += 2;
                            uint32_t low = 0;
                            if (ReadHex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                            } else {
                                pos = saved;
                            }
                        }
                        AppendUtf8Codepoint(out, cp);
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ParseNumber(double& out) {
        size_t start = pos;
        if (pos < s.size() && s[pos] == '-') ++pos;
        while (pos < s.size() && (s[pos] >= '0' && s[pos] <= '9')) ++pos;
        if (pos < s.size() && s[pos] == '.') {
            ++pos;
            while (pos < s.size() && (s[pos] >= '0' && s[pos] <= '9')) ++pos;
        }
        if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E')) {
            ++pos;
            if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) ++pos;
            while (pos < s.size() && (s[pos] >= '0' && s[pos] <= '9')) ++pos;
        }
        if (pos == start) return false;
        try {
            out = std::stod(s.substr(start, pos - start));
            return true;
        } catch (...) {
            return false;
        }
    }

    bool ParseValue(JsonVal& out, int depth) {
        if (depth > 48) return false;
        SkipWs();
        if (pos >= s.size()) return false;
        char c = s[pos];
        if (c == '"') {
            out.type = JsonVal::String;
            return ParseString(out.sVal);
        }
        if (c == '{') {
            ++pos;
            out.type = JsonVal::Object;
            SkipWs();
            if (pos < s.size() && s[pos] == '}') { ++pos; return true; }
            while (pos < s.size()) {
                SkipWs();
                std::string key;
                if (!ParseString(key)) return false;
                SkipWs();
                if (pos >= s.size() || s[pos] != ':') return false;
                ++pos;
                JsonVal val;
                if (!ParseValue(val, depth + 1)) return false;
                out.oVal.emplace(std::move(key), std::move(val));
                SkipWs();
                if (pos < s.size() && s[pos] == ',') { ++pos; continue; }
                if (pos < s.size() && s[pos] == '}') { ++pos; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++pos;
            out.type = JsonVal::Array;
            SkipWs();
            if (pos < s.size() && s[pos] == ']') { ++pos; return true; }
            while (pos < s.size()) {
                JsonVal elem;
                if (!ParseValue(elem, depth + 1)) return false;
                out.aVal.push_back(std::move(elem));
                SkipWs();
                if (pos < s.size() && s[pos] == ',') { ++pos; continue; }
                if (pos < s.size() && s[pos] == ']') { ++pos; return true; }
                return false;
            }
            return false;
        }
        if (s.compare(pos, 4, "true") == 0) {
            pos += 4; out.type = JsonVal::Bool; out.bVal = true; return true;
        }
        if (s.compare(pos, 5, "false") == 0) {
            pos += 5; out.type = JsonVal::Bool; out.bVal = false; return true;
        }
        if (s.compare(pos, 4, "null") == 0) {
            pos += 4; out.type = JsonVal::Null; return true;
        }
        out.type = JsonVal::Number;
        return ParseNumber(out.nVal);
    }
};

// --- WinHTTP HTTPS GET ---
bool HttpGetUtf8(const std::wstring& host, const std::wstring& pathAndQuery, std::string& outBody) {
    outBody.clear();
    HINTERNET hSession = WinHttpOpen(
        L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) NcmTaskbarLyrics/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) return false;

    WinHttpSetTimeouts(hSession, 5000, 5000, 5000, 8000);

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect, L"GET", pathAndQuery.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    const wchar_t* headers = L"Referer: https://music.163.com/\r\nAccept: application/json\r\n";
    BOOL sent = WinHttpSendRequest(hRequest, headers, static_cast<DWORD>(wcslen(headers)),
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    bool ok = false;
    if (sent && WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
        if (statusCode == 200) {
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                std::string chunk(avail, '\0');
                DWORD readBytes = 0;
                if (!WinHttpReadData(hRequest, chunk.data(), avail, &readBytes) || readBytes == 0) break;
                outBody.append(chunk.data(), readBytes);
                if (outBody.size() > 2 * 1024 * 1024) break;
            }
            ok = !outBody.empty();
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

bool ReadFileUtf8(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 16 * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    out.resize(static_cast<size_t>(sz.QuadPart));
    DWORD readBytes = 0;
    BOOL ok = ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &readBytes, nullptr);
    CloseHandle(h);
    if (!ok) return false;
    out.resize(readBytes);
    return true;
}

bool WriteFileUtf8(const std::wstring& path, const std::string& data) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
    CloseHandle(h);
    return ok && written == data.size();
}

// Parse standard LRC text into timestamped lines
std::vector<std::pair<int64_t, std::wstring>> ParseLrcText(const std::wstring& lrc) {
    std::vector<std::pair<int64_t, std::wstring>> items;
    size_t start = 0;
    while (start <= lrc.size()) {
        size_t nl = lrc.find(L'\n', start);
        std::wstring rawLine = (nl == std::wstring::npos) ? lrc.substr(start) : lrc.substr(start, nl - start);
        if (!rawLine.empty() && rawLine.back() == L'\r') rawLine.pop_back();
        start = (nl == std::wstring::npos) ? lrc.size() + 1 : nl + 1;

        std::wstring line = TrimW(rawLine);
        if (line.empty()) continue;

        // Skip NetEase embedded JSON credit lines like {"t":0,"c":[{"tx":"作词: ..."}]}
        if (line.front() == L'{') continue;

        std::vector<int64_t> timestamps;
        size_t p = 0;
        while (p < line.size() && line[p] == L'[') {
            size_t close = line.find(L']', p + 1);
            if (close == std::wstring::npos) break;
            std::wstring tag = line.substr(p + 1, close - p - 1);

            // Try parsing mm:ss.xx or mm:ss:xx or mm:ss
            size_t colon = tag.find(L':');
            if (colon != std::wstring::npos && colon > 0) {
                bool allDigitsMin = true;
                for (size_t i = 0; i < colon; ++i) {
                    if (!iswdigit(tag[i])) { allDigitsMin = false; break; }
                }
                if (allDigitsMin) {
                    int64_t minutes = 0;
                    for (size_t i = 0; i < colon; ++i) minutes = minutes * 10 + (tag[i] - L'0');
                    std::wstring rest = tag.substr(colon + 1);
                    size_t dot = rest.find_first_of(L".:");
                    std::wstring secStr = (dot == std::wstring::npos) ? rest : rest.substr(0, dot);
                    std::wstring fracStr = (dot == std::wstring::npos) ? L"" : rest.substr(dot + 1);

                    bool validSec = !secStr.empty();
                    for (wchar_t c : secStr) if (!iswdigit(c)) validSec = false;
                    for (wchar_t c : fracStr) if (!iswdigit(c)) validSec = false;

                    if (validSec) {
                        int64_t sec = 0;
                        for (wchar_t c : secStr) sec = sec * 10 + (c - L'0');
                        int64_t ms = 0;
                        if (fracStr.size() == 1) ms = (fracStr[0] - L'0') * 100;
                        else if (fracStr.size() == 2) ms = ((fracStr[0] - L'0') * 10 + (fracStr[1] - L'0')) * 10;
                        else if (fracStr.size() >= 3) ms = (fracStr[0] - L'0') * 100 + (fracStr[1] - L'0') * 10 + (fracStr[2] - L'0');
                        timestamps.push_back((minutes * 60 + sec) * 1000 + ms);
                        p = close + 1;
                        continue;
                    }
                }
            }
            break;
        }

        if (timestamps.empty()) continue;
        std::wstring text = TrimW(line.substr(p));
        for (int64_t ts : timestamps) {
            items.emplace_back(ts, text);
        }
    }

    std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });
    return items;
}

int ScoreTrackMatch(const std::wstring& qTitle, const std::wstring& qArtist,
                    const std::wstring& cTitle, const std::wstring& cArtists) {
    std::wstring nqt = NormalizeMatchKey(qTitle);
    std::wstring nct = NormalizeMatchKey(cTitle);
    if (nqt.empty() || nct.empty()) return 0;

    int score = 0;
    if (nqt == nct) score += 100;
    else if (nct.find(nqt) != std::wstring::npos || nqt.find(nct) != std::wstring::npos) score += 50;
    else return 0;

    std::wstring nqa = NormalizeMatchKey(qArtist);
    std::wstring nca = NormalizeMatchKey(cArtists);
    if (!nqa.empty() && !nca.empty()) {
        if (nqa == nca) score += 80;
        else if (nca.find(nqa) != std::wstring::npos || nqa.find(nca) != std::wstring::npos) score += 45;
    }
    return score;
}

} // namespace

LyricEngine::LyricEngine() = default;

LyricEngine::~LyricEngine() {
    Stop();
}

void LyricEngine::Start(std::function<void(uint64_t, int64_t)> onDurationFound) {
    if (m_running.load()) return;
    m_onDurationFound = std::move(onDurationFound);
    m_running.store(true);
    m_worker = std::thread(&LyricEngine::WorkerLoop, this);
}

void LyricEngine::Stop() {
    if (!m_running.exchange(false)) return;
    m_reqCv.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

void LyricEngine::RequestTrack(uint64_t trackVersion,
                               const std::wstring& title,
                               const std::wstring& artist,
                               const std::wstring& songIdHint) {
    {
        std::lock_guard<std::mutex> lk(m_dataMutex);
        m_current = LyricTrackData{};
        m_current.trackVersion = trackVersion;
        m_current.title = title;
        m_current.artist = artist;
        m_current.loading = !title.empty();
    }
    {
        std::lock_guard<std::mutex> lk(m_reqMutex);
        m_pending = PendingReq{trackVersion, title, artist, songIdHint};
        m_hasPending = true;
    }
    m_reqCv.notify_one();
}

LyricTrackData LyricEngine::GetCurrentTrackData() const {
    std::lock_guard<std::mutex> lk(m_dataMutex);
    return m_current;
}

ActiveLyricState LyricEngine::QueryAt(int64_t positionMs, uint64_t expectedTrackVersion) const {
    std::lock_guard<std::mutex> lk(m_dataMutex);
    ActiveLyricState st;
    if (m_current.trackVersion != expectedTrackVersion) {
        st.loading = true;
        return st;
    }
    st.loading = m_current.loading;
    st.instrumental = m_current.instrumental;
    if (!m_current.loaded || m_current.lines.empty()) {
        return st;
    }

    st.hasLyrics = true;
    const auto& lines = m_current.lines;

    // Slight +80ms visual anticipation feels snappier on taskbar
    int64_t t = positionMs + 80;
    int idx = -1;
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        if (lines[i].timeMs <= t) idx = i;
        else break;
    }

    st.lineIndex = idx;
    if (idx < 0) {
        // Before first lyric timestamp -> show song title - artist gently
        st.primaryText = m_current.artist.empty()
            ? m_current.title
            : (m_current.title + L" - " + m_current.artist);
        st.lineProgress = 0.0f;
        return st;
    }

    st.primaryText = lines[idx].text;
    st.transText = lines[idx].trans;
    if (idx + 1 < static_cast<int>(lines.size())) {
        st.nextText = lines[idx + 1].text;
        int64_t span = lines[idx + 1].timeMs - lines[idx].timeMs;
        if (span > 100) {
            st.lineProgress = std::clamp(static_cast<float>(t - lines[idx].timeMs) / static_cast<float>(span), 0.0f, 1.0f);
        }
    } else {
        st.lineProgress = 1.0f;
    }

    // Blank interlude line -> display subtle music title cue
    if (st.primaryText.empty()) {
        st.primaryText = m_current.artist.empty()
            ? m_current.title
            : (m_current.title + L" - " + m_current.artist);
        st.transText.clear();
    }
    return st;
}

bool LyricEngine::FindInLocalPlayingList(const std::wstring& title, const std::wstring& artist,
                                         std::wstring& outSongId, int64_t& outDurationMs) {
    wchar_t localApp[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localApp))) return false;

    const std::wstring files[2] = {
        std::wstring(localApp) + L"\\Netease\\CloudMusic\\webdata\\file\\playingList",
        std::wstring(localApp) + L"\\Netease\\CloudMusic\\webdata\\file\\lastTimePlayingList"
    };

    int bestScore = 0;
    std::wstring bestId;
    int64_t bestDur = 0;

    for (const auto& f : files) {
        std::string raw;
        if (!ReadFileUtf8(f, raw) || raw.empty()) continue;

        JsonVal root;
        JsonParser parser(raw);
        if (!parser.Parse(root)) continue;

        const JsonVal* list = root.Get("list");
        if (!list || list->type != JsonVal::Array) continue;

        for (const auto& entry : list->aVal) {
            const JsonVal* track = entry.Get("track");
            if (!track || track->type != JsonVal::Object) track = &entry;

            const JsonVal* vName = track->Get("name");
            const JsonVal* vId = track->Get("id");
            if (!vName || !vId) continue;

            std::wstring cTitle = Utf8ToWide(vName->AsString());
            std::wstring cArtists;
            if (const JsonVal* arts = track->Get("artists"); arts && arts->type == JsonVal::Array) {
                for (const auto& a : arts->aVal) {
                    if (const JsonVal* an = a.Get("name")) {
                        if (!cArtists.empty()) cArtists += L" / ";
                        cArtists += Utf8ToWide(an->AsString());
                    }
                }
            }

            int score = ScoreTrackMatch(title, artist, cTitle, cArtists);
            if (score > bestScore) {
                bestScore = score;
                bestId = Utf8ToWide(vId->AsString());
                if (const JsonVal* dur = track->Get("duration")) {
                    bestDur = dur->AsInt64(0);
                }
            }
        }
        if (bestScore >= 140) break;
    }

    if (bestScore >= 90 && !bestId.empty()) {
        outSongId = bestId;
        outDurationMs = bestDur;
        return true;
    }
    return false;
}

bool LyricEngine::SearchSongOnline(const std::wstring& title, const std::wstring& artist,
                                   std::wstring& outSongId, int64_t& outDurationMs) {
    std::wstring query = artist.empty() ? title : (title + L" " + artist);
    std::string encoded = UrlEncodeUtf8(WideToUtf8(query));
    std::wstring path = L"/api/search/get/web?s=" + Utf8ToWide(encoded) + L"&type=1&limit=6&offset=0";

    std::string body;
    if (!HttpGetUtf8(L"music.163.com", path, body)) return false;

    JsonVal root;
    JsonParser parser(body);
    if (!parser.Parse(root)) return false;

    const JsonVal* res = root.Get("result");
    if (!res) return false;
    const JsonVal* songs = res->Get("songs");
    if (!songs || songs->type != JsonVal::Array || songs->aVal.empty()) return false;

    int bestScore = -1;
    std::wstring bestId;
    int64_t bestDur = 0;

    for (const auto& song : songs->aVal) {
        const JsonVal* vId = song.Get("id");
        const JsonVal* vName = song.Get("name");
        if (!vId || !vName) continue;

        std::wstring cTitle = Utf8ToWide(vName->AsString());
        std::wstring cArtists;
        if (const JsonVal* arts = song.Get("artists"); arts && arts->type == JsonVal::Array) {
            for (const auto& a : arts->aVal) {
                if (const JsonVal* an = a.Get("name")) {
                    if (!cArtists.empty()) cArtists += L" / ";
                    cArtists += Utf8ToWide(an->AsString());
                }
            }
        }
        int score = ScoreTrackMatch(title, artist, cTitle, cArtists);
        if (score > bestScore) {
            bestScore = score;
            bestId = Utf8ToWide(vId->AsString());
            if (const JsonVal* dur = song.Get("duration")) bestDur = dur->AsInt64(0);
        }
    }

    if (bestId.empty() && !songs->aVal.empty()) {
        if (const JsonVal* vId = songs->aVal[0].Get("id")) bestId = Utf8ToWide(vId->AsString());
        if (const JsonVal* dur = songs->aVal[0].Get("duration")) bestDur = dur->AsInt64(0);
    }

    if (!bestId.empty()) {
        outSongId = bestId;
        outDurationMs = bestDur;
        return true;
    }
    return false;
}

bool LyricEngine::FetchLyricJson(const std::wstring& songId, std::string& outJsonUtf8) {
    // Sanitize songId to digits only for safe cache filename
    std::wstring cleanId;
    for (wchar_t c : songId) {
        if (iswdigit(c)) cleanId.push_back(c);
    }
    if (cleanId.empty()) return false;

    std::wstring cachePath = AppConfig::GetCacheDir() + L"\\" + cleanId + L".json";
    if (ReadFileUtf8(cachePath, outJsonUtf8) && !outJsonUtf8.empty()) {
        return true;
    }

    std::wstring path = L"/api/song/lyric?id=" + cleanId + L"&lv=1&tv=1";
    if (!HttpGetUtf8(L"music.163.com", path, outJsonUtf8)) {
        return false;
    }

    if (!outJsonUtf8.empty()) {
        WriteFileUtf8(cachePath, outJsonUtf8);
    }
    return true;
}

void LyricEngine::ParseNetEaseLyricJson(const std::string& jsonUtf8,
                                        std::vector<LyricLine>& outLines,
                                        bool& outInstrumental) {
    outLines.clear();
    outInstrumental = false;

    JsonVal root;
    JsonParser parser(jsonUtf8);
    if (!parser.Parse(root)) return;

    if (const JsonVal* nl = root.Get("nolyric"); nl && nl->AsBool(false)) {
        outInstrumental = true;
        return;
    }

    std::wstring lrcW;
    if (const JsonVal* lrcObj = root.Get("lrc")) {
        if (const JsonVal* l = lrcObj->Get("lyric")) {
            lrcW = Utf8ToWide(l->AsString());
        }
    }

    std::wstring tlrcW;
    if (const JsonVal* tlrcObj = root.Get("tlyric")) {
        if (const JsonVal* tl = tlrcObj->Get("lyric")) {
            tlrcW = Utf8ToWide(tl->AsString());
        }
    }

    auto origItems = ParseLrcText(lrcW);
    auto transItems = ParseLrcText(tlrcW);

    if (origItems.empty()) {
        if (lrcW.find(L"纯音乐") != std::wstring::npos) {
            outInstrumental = true;
        }
        return;
    }

    outLines.reserve(origItems.size());
    for (const auto& item : origItems) {
        LyricLine line;
        line.timeMs = item.first;
        line.text = item.second;

        // Match closest translation line within +/- 350ms
        int64_t bestDiff = 351;
        for (const auto& ti : transItems) {
            if (ti.second.empty()) continue;
            int64_t diff = std::llabs(ti.first - item.first);
            if (diff < bestDiff) {
                bestDiff = diff;
                line.trans = ti.second;
            }
        }
        outLines.push_back(std::move(line));
    }
}

void LyricEngine::WorkerLoop() {
    while (m_running.load()) {
        PendingReq req;
        {
            std::unique_lock<std::mutex> lk(m_reqMutex);
            m_reqCv.wait(lk, [&]() { return !m_running.load() || m_hasPending; });
            if (!m_running.load()) break;
            req = m_pending;
            m_hasPending = false;
        }

        if (req.title.empty()) {
            std::lock_guard<std::mutex> lk(m_dataMutex);
            if (m_current.trackVersion == req.trackVersion) {
                m_current.loading = false;
                m_current.loaded = true;
            }
            continue;
        }

        std::wstring songId = req.songIdHint;
        int64_t durationMs = 0;

        if (songId.empty()) {
            FindInLocalPlayingList(req.title, req.artist, songId, durationMs);
        } else {
            // Even with hint, try grabbing duration from playingList if available
            std::wstring tmpId;
            FindInLocalPlayingList(req.title, req.artist, tmpId, durationMs);
        }

        if (songId.empty()) {
            SearchSongOnline(req.title, req.artist, songId, durationMs);
        }

        if (durationMs > 0 && m_onDurationFound) {
            m_onDurationFound(req.trackVersion, durationMs);
        }

        std::vector<LyricLine> parsedLines;
        bool instrumental = false;
        if (!songId.empty()) {
            std::string jsonUtf8;
            if (FetchLyricJson(songId, jsonUtf8)) {
                ParseNetEaseLyricJson(jsonUtf8, parsedLines, instrumental);
            }
        }

        std::lock_guard<std::mutex> lk(m_dataMutex);
        if (m_current.trackVersion == req.trackVersion) {
            m_current.songId = songId;
            m_current.durationMs = durationMs;
            m_current.lines = std::move(parsedLines);
            m_current.instrumental = instrumental;
            m_current.loading = false;
            m_current.loaded = true;
        }
    }
}
