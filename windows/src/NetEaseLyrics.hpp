// NetEase Cloud Music SMTC watcher & LRC lyric fetcher for KuroCat (Windows only).
//
// Polls Windows GlobalSystemMediaTransportControls (SMTC) via dynamically
// loaded combase.dll (preserving Windows 7 binary compatibility), detects
// NetEase Cloud Music playback & timeline position, fetches LRC lyrics from
// music.163.com via WinHTTP (cached per song), and posts lyric-line updates
// to the main window.
#pragma once
#ifndef KUROCAT_NETEASE_LYRICS_HPP
#define KUROCAT_NETEASE_LYRICS_HPP

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <winhttp.h>
#include <roapi.h>
#include <winstring.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <windows.media.control.h>
#include <windows.foundation.collections.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace kuro_lyrics {

struct LyricLine {
    int64_t timeMs = 0;
    std::wstring text;
};

struct LyricUpdate {
    bool active = false;       // true when NetEase Cloud Music is playing and has a lyric line
    std::wstring line;         // current lyric line (trimmed)
    std::wstring songTitle;    // for debugging/tooltip if needed
};

// ---------------------------------------------------------------- string/JSON helpers

inline std::string toUtf8(const std::wstring& ws) {
    if (ws.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, ws.data(), (int)ws.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), (int)ws.size(), &out[0], n, nullptr, nullptr);
    return out;
}

inline std::wstring fromUtf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n);
    return out;
}

inline std::wstring trimWs(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n')) --b;
    return s.substr(a, b - a);
}

inline std::string urlEncode(const std::string& s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

inline bool containsInsensitive(const std::wstring& hay, const wchar_t* needle) {
    if (!needle || !*needle) return true;
    std::wstring h = hay;
    std::wstring n = needle;
    for (auto& c : h) c = (wchar_t)towlower(c);
    for (auto& c : n) c = (wchar_t)towlower(c);
    return h.find(n) != std::wstring::npos;
}

inline std::string unescapeJsonString(const std::string& raw, size_t quotePos) {
    std::string out;
    for (size_t i = quotePos + 1; i < raw.size(); ++i) {
        char c = raw[i];
        if (c == '"') return out;
        if (c != '\\' || i + 1 >= raw.size()) { out.push_back(c); continue; }
        char esc = raw[++i];
        switch (esc) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'u': {
                if (i + 4 >= raw.size()) break;
                unsigned cp = 0;
                bool ok = true;
                for (int k = 1; k <= 4; ++k) {
                    char h = raw[i + (size_t)k];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                    else { ok = false; break; }
                }
                if (!ok) break;
                i += 4;
                if (cp < 0x80) out.push_back((char)cp);
                else if (cp < 0x800) {
                    out.push_back((char)(0xC0 | (cp >> 6)));
                    out.push_back((char)(0x80 | (cp & 0x3F)));
                } else {
                    out.push_back((char)(0xE0 | (cp >> 12)));
                    out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back((char)(0x80 | (cp & 0x3F)));
                }
                break;
            }
            default: out.push_back(esc); break;
        }
    }
    return out;
}

inline std::string extractJsonStringAfter(const std::string& json, const char* key, size_t startPos = 0) {
    std::string needle = std::string("\"") + key + "\"";
    size_t pos = json.find(needle, startPos);
    if (pos == std::string::npos) return {};
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return {};
    pos = json.find('"', pos + 1);
    if (pos == std::string::npos) return {};
    return unescapeJsonString(json, pos);
}

inline int64_t extractFirstSongId(const std::string& json) {
    size_t songsPos = json.find("\"songs\"");
    if (songsPos == std::string::npos) return 0;
    size_t arrPos = json.find('[', songsPos);
    if (arrPos == std::string::npos) return 0;
    size_t objStart = json.find('{', arrPos);
    if (objStart == std::string::npos) return 0;

    // Walk songs[0] tracking brace depth & string literals so we only read top-level "id"
    int depth = 0;
    bool inStr = false;
    for (size_t i = objStart; i < json.size(); ++i) {
        char c = json[i];
        if (inStr) {
            if (c == '\\' && i + 1 < json.size()) { ++i; continue; }
            if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') {
            if (depth == 1 && i + 4 <= json.size() && json.compare(i, 4, "\"id\"") == 0) {
                size_t colon = i + 4;
                while (colon < json.size() && (json[colon] == ' ' || json[colon] == '\t')) ++colon;
                if (colon < json.size() && json[colon] == ':') {
                    size_t j = colon + 1;
                    while (j < json.size() && (json[j] == ' ' || json[j] == '\t')) ++j;
                    int64_t id = 0;
                    bool hasDigit = false;
                    while (j < json.size() && std::isdigit((unsigned char)json[j])) {
                        id = id * 10 + (json[j] - '0');
                        hasDigit = true;
                        ++j;
                    }
                    if (hasDigit && id > 0) return id;
                }
            }
            inStr = true;
            continue;
        }
        if (c == '{') ++depth;
        else if (c == '}') {
            --depth;
            if (depth <= 0) break;
        }
    }
    return 0;
}

// ---------------------------------------------------------------- LRC parser

inline std::vector<LyricLine> parseLrc(const std::wstring& lrc) {
    std::vector<LyricLine> lines;
    size_t pos = 0;
    while (pos < lrc.size()) {
        size_t eol = lrc.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = lrc.size();
        std::wstring rawLine = trimWs(lrc.substr(pos, eol - pos));
        pos = eol + 1;
        if (rawLine.empty()) continue;

        std::vector<int64_t> stamps;
        size_t cur = 0;
        while (cur < rawLine.size() && rawLine[cur] == L'[') {
            size_t close = rawLine.find(L']', cur + 1);
            if (close == std::wstring::npos) break;
            std::wstring tag = rawLine.substr(cur + 1, close - cur - 1);
            // Match mm:ss(.xxx)
            size_t colon = tag.find(L':');
            if (colon != std::wstring::npos && colon > 0) {
                bool ok = true;
                for (size_t k = 0; k < colon; ++k) {
                    if (!iswdigit(tag[k])) { ok = false; break; }
                }
                if (ok) {
                    int mins = _wtoi(tag.substr(0, colon).c_str());
                    std::wstring secPart = tag.substr(colon + 1);
                    size_t dot = secPart.find(L'.');
                    int secs = 0, ms = 0;
                    if (dot == std::wstring::npos) {
                        for (wchar_t c : secPart) if (!iswdigit(c)) { ok = false; break; }
                        if (ok) secs = _wtoi(secPart.c_str());
                    } else {
                        std::wstring sStr = secPart.substr(0, dot);
                        std::wstring mStr = secPart.substr(dot + 1);
                        for (wchar_t c : sStr) if (!iswdigit(c)) { ok = false; break; }
                        for (wchar_t c : mStr) if (!iswdigit(c)) { ok = false; break; }
                        if (ok) {
                            secs = _wtoi(sStr.c_str());
                            if (mStr.size() == 1) ms = _wtoi(mStr.c_str()) * 100;
                            else if (mStr.size() == 2) ms = _wtoi(mStr.c_str()) * 10;
                            else if (mStr.size() >= 3) ms = _wtoi(mStr.substr(0, 3).c_str());
                        }
                    }
                    if (ok) {
                        stamps.push_back((int64_t)mins * 60000 + (int64_t)secs * 1000 + ms);
                        cur = close + 1;
                        continue;
                    }
                }
            }
            break;
        }

        if (stamps.empty()) continue;
        std::wstring text = trimWs(rawLine.substr(cur));
        if (text.empty()) continue;
        for (int64_t t : stamps) {
            lines.push_back({ t, text });
        }
    }
    std::sort(lines.begin(), lines.end(), [](const LyricLine& a, const LyricLine& b) {
        return a.timeMs < b.timeMs;
    });
    return lines;
}

// ---------------------------------------------------------------- WinHTTP GET

inline std::string httpGetHttps(const wchar_t* host, const std::wstring& path) {
    HINTERNET hSession = WinHttpOpen(
        L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) return {};

    DWORD timeout = 4000;
    WinHttpSetOption(hSession, WINHTTP_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    WinHttpSetOption(hSession, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));

    HINTERNET hConnect = WinHttpConnect(hSession, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); return {}; }

    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect, L"GET", path.c_str(), nullptr,
        L"https://music.163.com/", WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return {};
    }

    std::string body;
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
            if (body.size() > 512 * 1024) break;
            std::string chunk(avail, '\0');
            DWORD read = 0;
            if (WinHttpReadData(hRequest, &chunk[0], avail, &read) && read > 0) {
                body.append(chunk.data(), read);
            } else {
                break;
            }
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return body;
}

inline std::vector<LyricLine> fetchNetEaseLyrics(const std::wstring& title, const std::wstring& artist) {
    if (title.empty()) return {};
    std::string query = toUtf8(artist.empty() ? title : (title + L" " + artist));
    std::wstring searchPath = L"/api/search/get/web?s=" + fromUtf8(urlEncode(query)) + L"&type=1&limit=5";
    std::string searchJson = httpGetHttps(L"music.163.com", searchPath);
    int64_t songId = extractFirstSongId(searchJson);
    if (songId <= 0) return {};

    std::wstring lyricPath = L"/api/song/lyric?id=" + std::to_wstring(songId) + L"&lv=1&kv=1&tv=-1";
    std::string lyricJson = httpGetHttps(L"music.163.com", lyricPath);
    if (lyricJson.empty()) return {};

    size_t lrcPos = lyricJson.find("\"lrc\"");
    if (lrcPos == std::string::npos) return {};
    std::string lrcUtf8 = extractJsonStringAfter(lyricJson, "lyric", lrcPos);
    if (lrcUtf8.empty()) return {};
    return parseLrc(fromUtf8(lrcUtf8));
}

// ---------------------------------------------------------------- WinRT dynamic loader + async wait

struct CombaseApi {
    HMODULE dll = nullptr;
    using FnRoInit = HRESULT(WINAPI*)(RO_INIT_TYPE);
    using FnRoUninit = void(WINAPI*)();
    using FnRoGetAct = HRESULT(WINAPI*)(HSTRING, REFIID, void**);
    using FnWinCreateRef = HRESULT(WINAPI*)(PCWSTR, UINT32, HSTRING_HEADER*, HSTRING*);
    using FnWinGetRaw = PCWSTR(WINAPI*)(HSTRING, UINT32*);
    using FnWinDelete = HRESULT(WINAPI*)(HSTRING);

    FnRoInit roInit = nullptr;
    FnRoUninit roUninit = nullptr;
    FnRoGetAct roGetAct = nullptr;
    FnWinCreateRef winCreateRef = nullptr;
    FnWinGetRaw winGetRaw = nullptr;
    FnWinDelete winDelete = nullptr;

    bool load() {
        dll = LoadLibraryW(L"combase.dll");
        if (!dll) return false;
        roInit = reinterpret_cast<FnRoInit>(GetProcAddress(dll, "RoInitialize"));
        roUninit = reinterpret_cast<FnRoUninit>(GetProcAddress(dll, "RoUninitialize"));
        roGetAct = reinterpret_cast<FnRoGetAct>(GetProcAddress(dll, "RoGetActivationFactory"));
        winCreateRef = reinterpret_cast<FnWinCreateRef>(GetProcAddress(dll, "WindowsCreateStringReference"));
        winGetRaw = reinterpret_cast<FnWinGetRaw>(GetProcAddress(dll, "WindowsGetStringRawBuffer"));
        winDelete = reinterpret_cast<FnWinDelete>(GetProcAddress(dll, "WindowsDeleteString"));
        return roInit && roUninit && roGetAct && winCreateRef && winGetRaw && winDelete;
    }

    std::wstring fromHString(HSTRING hs) const {
        if (!hs || !winGetRaw) return {};
        UINT32 len = 0;
        PCWSTR raw = winGetRaw(hs, &len);
        return (raw && len > 0) ? std::wstring(raw, len) : std::wstring{};
    }
};

template <typename TLogical, typename TAbi>
inline HRESULT awaitAsyncOp(ABI::Windows::Foundation::IAsyncOperation<TLogical>* op, TAbi** out) {
    if (!op || !out) return E_POINTER;
    using Handler = ABI::Windows::Foundation::IAsyncOperationCompletedHandler<TLogical>;

    HANDLE evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!evt) return E_OUTOFMEMORY;

    struct Waiter : Microsoft::WRL::RuntimeClass<
        Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
        Handler> {
        HANDLE ev;
        explicit Waiter(HANDLE e) : ev(e) {}
        HRESULT STDMETHODCALLTYPE Invoke(
            ABI::Windows::Foundation::IAsyncOperation<TLogical>*,
            ABI::Windows::Foundation::AsyncStatus) override {
            SetEvent(ev);
            return S_OK;
        }
    };

    Microsoft::WRL::ComPtr<Waiter> waiter = Microsoft::WRL::Make<Waiter>(evt);
    HRESULT hr = op->put_Completed(waiter.Get());
    if (SUCCEEDED(hr)) {
        DWORD w = WaitForSingleObject(evt, 2000);
        if (w == WAIT_OBJECT_0) {
            hr = op->GetResults(out);
        } else {
            hr = E_ABORT;
        }
    }
    CloseHandle(evt);
    return hr;
}

// ---------------------------------------------------------------- Watcher thread

class Watcher {
public:
    ~Watcher() { stop(); }

    void start(HWND targetHwnd, UINT msgId) {
        if (running_.exchange(true)) return;
        hwnd_ = targetHwnd;
        msgId_ = msgId;
        thread_ = std::thread([this] { run(); });
    }

    void stop() {
        if (!running_.exchange(false)) return;
        if (thread_.joinable()) thread_.join();
    }

    void setEnabled(bool enabled) {
        enabled_.store(enabled, std::memory_order_relaxed);
    }

private:
    std::atomic<bool> running_{ false };
    std::atomic<bool> enabled_{ true };
    HWND hwnd_ = nullptr;
    UINT msgId_ = 0;
    std::thread thread_;

    std::unordered_map<std::wstring, std::vector<LyricLine>> cache_;
    std::wstring lastSongKey_;
    std::vector<LyricLine> currentLyrics_;
    int64_t fallbackElapsedMs_ = 0;
    std::chrono::steady_clock::time_point lastTickTime_{};
    bool hasLastTick_ = false;
    bool lastActive_ = false;
    std::wstring lastSentLine_;

    void postState(bool active, const std::wstring& line, const std::wstring& title) {
        if (active == lastActive_ && line == lastSentLine_) return;
        lastActive_ = active;
        lastSentLine_ = line;
        if (!hwnd_ || !IsWindow(hwnd_)) return;
        auto* payload = new LyricUpdate{ active, line, title };
        if (!PostMessageW(hwnd_, msgId_, 0, reinterpret_cast<LPARAM>(payload))) {
            delete payload;
        }
    }

    void run() {
        CombaseApi api;
        if (!api.load()) return;
        HRESULT roHr = api.roInit(RO_INIT_MULTITHREADED);
        if (FAILED(roHr) && roHr != RPC_E_CHANGED_MODE) {
            FreeLibrary(api.dll);
            return;
        }

        using namespace ABI::Windows::Media::Control;
        using namespace ABI::Windows::Foundation::Collections;
        using Microsoft::WRL::ComPtr;

        const wchar_t* className = RuntimeClass_Windows_Media_Control_GlobalSystemMediaTransportControlsSessionManager;
        HSTRING_HEADER hdr{};
        HSTRING hClass = nullptr;
        api.winCreateRef(className, (UINT32)wcslen(className), &hdr, &hClass);

        ComPtr<IGlobalSystemMediaTransportControlsSessionManagerStatics> statics;
        if (FAILED(api.roGetAct(hClass, IID_PPV_ARGS(&statics))) || !statics) {
            if (SUCCEEDED(roHr)) api.roUninit();
            FreeLibrary(api.dll);
            return;
        }

        ComPtr<ABI::Windows::Foundation::IAsyncOperation<GlobalSystemMediaTransportControlsSessionManager*>> mgrOp;
        ComPtr<IGlobalSystemMediaTransportControlsSessionManager> mgr;
        if (SUCCEEDED(statics->RequestAsync(&mgrOp)) && mgrOp) {
            awaitAsyncOp(mgrOp.Get(), mgr.GetAddressOf());
        }

        while (running_.load(std::memory_order_relaxed)) {
            if (!enabled_.load(std::memory_order_relaxed) || !mgr) {
                postState(false, {}, {});
                Sleep(250);
                continue;
            }

            ComPtr<IGlobalSystemMediaTransportControlsSession> targetSession;
            ComPtr<IVectorView<GlobalSystemMediaTransportControlsSession*>> sessions;
            if (SUCCEEDED(mgr->GetSessions(&sessions)) && sessions) {
                unsigned int count = 0;
                sessions->get_Size(&count);
                for (unsigned int i = 0; i < count; ++i) {
                    ComPtr<IGlobalSystemMediaTransportControlsSession> s;
                    if (FAILED(sessions->GetAt(i, &s)) || !s) continue;
                    HSTRING hAppId = nullptr;
                    if (SUCCEEDED(s->get_SourceAppUserModelId(&hAppId)) && hAppId) {
                        std::wstring appId = api.fromHString(hAppId);
                        api.winDelete(hAppId);
                        if (containsInsensitive(appId, L"cloudmusic") ||
                            containsInsensitive(appId, L"netease") ||
                            containsInsensitive(appId, L"orpheus")) {
                            targetSession = s;
                            break;
                        }
                    }
                }
            }

            if (!targetSession) {
                hasLastTick_ = false;
                postState(false, {}, {});
                Sleep(300);
                continue;
            }

            ComPtr<IGlobalSystemMediaTransportControlsSessionPlaybackInfo> pbInfo;
            GlobalSystemMediaTransportControlsSessionPlaybackStatus pbStatus =
                GlobalSystemMediaTransportControlsSessionPlaybackStatus_Closed;
            if (SUCCEEDED(targetSession->GetPlaybackInfo(&pbInfo)) && pbInfo) {
                pbInfo->get_PlaybackStatus(&pbStatus);
            }
            if (pbStatus != GlobalSystemMediaTransportControlsSessionPlaybackStatus_Playing) {
                hasLastTick_ = false;
                postState(false, {}, {});
                Sleep(200);
                continue;
            }

            // Read title & artist
            std::wstring title, artist;
            ComPtr<ABI::Windows::Foundation::IAsyncOperation<GlobalSystemMediaTransportControlsSessionMediaProperties*>> propOp;
            if (SUCCEEDED(targetSession->TryGetMediaPropertiesAsync(&propOp)) && propOp) {
                ComPtr<IGlobalSystemMediaTransportControlsSessionMediaProperties> props;
                if (SUCCEEDED(awaitAsyncOp(propOp.Get(), props.GetAddressOf())) && props) {
                    HSTRING ht = nullptr, ha = nullptr;
                    if (SUCCEEDED(props->get_Title(&ht)) && ht) {
                        title = trimWs(api.fromHString(ht));
                        api.winDelete(ht);
                    }
                    if (SUCCEEDED(props->get_Artist(&ha)) && ha) {
                        artist = trimWs(api.fromHString(ha));
                        api.winDelete(ha);
                    }
                }
            }

            if (title.empty()) {
                postState(false, {}, {});
                Sleep(250);
                continue;
            }

            std::wstring songKey = title + L"|" + artist;
            if (songKey != lastSongKey_) {
                lastSongKey_ = songKey;
                fallbackElapsedMs_ = 0;
                lastTickTime_ = std::chrono::steady_clock::now();
                hasLastTick_ = true;
                auto it = cache_.find(songKey);
                if (it != cache_.end()) {
                    currentLyrics_ = it->second;
                } else {
                    currentLyrics_ = fetchNetEaseLyrics(title, artist);
                    if (cache_.size() >= 32) cache_.clear();
                    cache_[songKey] = currentLyrics_;
                }
            } else {
                auto nowTp = std::chrono::steady_clock::now();
                if (hasLastTick_) {
                    auto dtMs = std::chrono::duration_cast<std::chrono::milliseconds>(nowTp - lastTickTime_).count();
                    if (dtMs > 0 && dtMs < 5000) fallbackElapsedMs_ += dtMs;
                }
                lastTickTime_ = nowTp;
                hasLastTick_ = true;
            }

            if (currentLyrics_.empty()) {
                postState(false, {}, title);
                Sleep(300);
                continue;
            }

            // Timeline position (in 100ns units); fall back to local steady_clock when SMTC reports 0
            int64_t posMs = 0;
            bool smtcHasTimeline = false;
            ComPtr<IGlobalSystemMediaTransportControlsSessionTimelineProperties> tl;
            if (SUCCEEDED(targetSession->GetTimelineProperties(&tl)) && tl) {
                ABI::Windows::Foundation::TimeSpan posTs{};
                ABI::Windows::Foundation::TimeSpan endTs{};
                ABI::Windows::Foundation::DateTime updated{};
                tl->get_Position(&posTs);
                tl->get_EndTime(&endTs);
                tl->get_LastUpdatedTime(&updated);

                int64_t pos100ns = posTs.Duration;
                if (pos100ns > 0 || updated.UniversalTime > 0) {
                    smtcHasTimeline = true;
                    if (updated.UniversalTime > 0) {
                        FILETIME ft{};
                        GetSystemTimeAsFileTime(&ft);
                        int64_t now100ns = ((int64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
                        int64_t delta = now100ns - updated.UniversalTime;
                        if (delta > 0 && delta < 3600LL * 10000000LL) {
                            pos100ns += delta;
                        }
                    }
                    if (endTs.Duration > 0 && pos100ns > endTs.Duration) pos100ns = endTs.Duration;
                    if (pos100ns < 0) pos100ns = 0;
                    posMs = pos100ns / 10000;
                }
            }
            if (!smtcHasTimeline) {
                posMs = fallbackElapsedMs_;
            }

            // Slight lead (+140ms) so bubble fade-in lands right on the beat
            int64_t matchMs = posMs + 140;
            std::wstring matchedLine;
            for (size_t i = 0; i < currentLyrics_.size(); ++i) {
                if (currentLyrics_[i].timeMs <= matchMs) {
                    matchedLine = currentLyrics_[i].text;
                } else {
                    break;
                }
            }

            if (matchedLine.empty() && !title.empty()) {
                matchedLine = title;
            }

            if (!matchedLine.empty()) {
                postState(true, matchedLine, title);
            } else {
                postState(false, {}, title);
            }

            Sleep(120);
        }

        mgr.Reset();
        statics.Reset();
        if (SUCCEEDED(roHr)) api.roUninit();
        FreeLibrary(api.dll);
    }
};

} // namespace kuro_lyrics

#endif // KUROCAT_NETEASE_LYRICS_HPP
