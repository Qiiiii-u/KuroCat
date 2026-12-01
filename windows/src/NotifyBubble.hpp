// DSH desktop notifications for KuroCat (Windows only).
//
// DeepSeek Harness pushes one JSON line per event into the named pipe
// \\.\pipe\kurocat-notify; this module drains that pipe on a worker thread and
// shows a floating pill above the cat's head. The pill is its own layered
// popup window, so the main cat window keeps its exact geometry and every
// canvas-coordinate mapping stays untouched.
//
// Wire format (one line, UTF-8):
//   { "v": 1, "kind": "turn-end" | "question" | "approval", "detail": "..." }
//
// See docs/dsh-notify-design.md.
#pragma once
#ifndef KUROCAT_NOTIFY_BUBBLE_HPP
#define KUROCAT_NOTIFY_BUBBLE_HPP

// The GDI+/STL min and max calls below must not be rewritten by windows.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <algorithm>
// GDI+'s headers call unqualified min()/max() in their inline helpers, so the
// std overloads must be visible before <gdiplus.h> (same as main.cpp).
using std::max;
using std::min;
#include <atomic>
#include <cmath>
#include <functional>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>
#include <objidl.h>
#include <gdiplus.h>

namespace kuro_notify {

// What the agent is waiting for. Drives the pill accent colour and whether the
// pill fades out on its own.
enum class Kind { TurnEnd = 0, Question = 1, Approval = 2 };

inline const wchar_t* kBubbleClass(){ return L"KuroCatNotifyBubbleClass"; }

// Loopback-only TCP. Named pipes are rejected by some endpoint-security policies
// (verified on this machine: the client gets ERROR_ACCESS_DENIED even between two
// processes of the same user), while 127.0.0.1 always works and never raises a
// firewall prompt.
constexpr unsigned short kNotifyPort = 47311;

// A blocking notice stays until the user deals with it (or a newer event
// replaces it); a turn-end notice fades out on its own.
inline bool stickyKind(Kind k) { return k != Kind::TurnEnd; }

// ---------------------------------------------------------------- text utils

inline std::wstring fromUtf8(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], n);
    return out;
}

// Extracts a JSON string field without pulling in a JSON library. Handles the
// escapes JSON.stringify can emit for the short snippets we carry.
inline std::string jsonStringField(const std::string& json, const char* key) {
    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return {};
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return {};
    pos = json.find('"', pos + 1);
    if (pos == std::string::npos) return {};
    std::string out;
    for (size_t i = pos + 1; i < json.size(); ++i) {
        const char c = json[i];
        if (c == '"') return out;
        if (c != '\\' || i + 1 >= json.size()) { out.push_back(c); continue; }
        const char esc = json[++i];
        switch (esc) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'u': {
                if (i + 4 >= json.size()) break;
                unsigned cp = 0;
                bool ok = true;
                for (int k = 1; k <= 4; ++k) {
                    const char h = json[i + static_cast<size_t>(k)];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                    else { ok = false; break; }
                }
                if (!ok) break;
                i += 4;
                // Encode as UTF-8 so the surrounding byte string stays valid.
                if (cp < 0x80) out.push_back(static_cast<char>(cp));
                else if (cp < 0x800) {
                    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                } else {
                    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                break;
            }
            default: out.push_back(esc); break;
        }
    }
    return out;
}

inline int jsonIntField(const std::string& json, const char* key, int fallback) {
    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return fallback;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return fallback;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    int value = 0;
    bool any = false;
    while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9') {
        value = value * 10 + (json[pos] - '0');
        any = true;
        ++pos;
    }
    return any ? value : fallback;
}

struct Message {
    Kind kind = Kind::TurnEnd;
    std::wstring detail;
    // A "clear" notice asks the pet to drop whatever blocking pill is on screen.
    bool clear = false;
};

// Parses one payload. Returns false for anything we do not understand, so an
// older or newer client can never make the cat showing garbage.
inline bool parseMessage(const std::string& raw, Message& out) {
    if (jsonIntField(raw, "v", 1) != 1) return false;
    const std::string kind = jsonStringField(raw, "kind");
    if (kind == "clear") {
        out.clear = true;
        out.detail.clear();
        return true;
    }
    if (kind == "turn-end") out.kind = Kind::TurnEnd;
    else if (kind == "question") out.kind = Kind::Question;
    else if (kind == "approval") out.kind = Kind::Approval;
    else return false;
    out.clear = false;
    out.detail = fromUtf8(jsonStringField(raw, "detail"));
    if (out.detail.size() > 200) out.detail.resize(200);
    return true;
}

// --------------------------------------------------------------- network rx

// Accepts one short-lived connection at a time on 127.0.0.1 until a stop flag
// is set. The payload is a single JSON object; anything unparsable is dropped
// silently so a broken sender never disturbs the pet.
class NotifyServer {
public:
    // A different port keeps tests from colliding with a running pet.
    explicit NotifyServer(unsigned short port = kNotifyPort) : port_(port) {}
    ~NotifyServer() { stop(); }
    unsigned short port() const { return port_; }

    bool start(std::function<void(Message)> onMessage) {
        if (running_.exchange(true)) return true;
        onMessage_ = std::move(onMessage);
        thread_ = std::thread([this] { run(); });
        return true;
    }

    void stop() {
        if (!running_.exchange(false)) return;
        const SOCKET active = listener_.exchange(INVALID_SOCKET);
        if (active != INVALID_SOCKET) closesocket(active); // unblocks accept()
        if (thread_.joinable()) thread_.join();
    }

private:
    void run() {
        WSADATA wsa = {};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;
        while (running_.load()) {
            SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (listener == INVALID_SOCKET) { Sleep(600); continue; }
            sockaddr_in addr = {};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(port_);
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0
                || listen(listener, 4) != 0) {
                lastError_.store(WSAGetLastError());
                closesocket(listener);
                Sleep(800); // the port may still be in TIME_WAIT after a restart
                continue;
            }
            lastError_.store(0);
            listener_.store(listener);
            if (!running_.load()) { closesocket(listener); break; }

            const SOCKET client = accept(listener, nullptr, nullptr);
            if (client == INVALID_SOCKET) {
                closesocket(listener);
                listener_.store(INVALID_SOCKET);
                if (running_.load()) Sleep(120);
                continue;
            }

            std::string payload;
            char buf[4096];
            for (;;) {
                const int got = recv(client, buf, static_cast<int>(sizeof(buf)), 0);
                if (got <= 0) break;
                payload.append(buf, static_cast<size_t>(got));
                if (payload.size() > 64 * 1024) break; // a notice is a line, not a stream
            }
            closesocket(client);
            closesocket(listener);
            listener_.store(INVALID_SOCKET);
            if (payload.empty() || !running_.load()) continue;

            Message msg;
            if (!parseMessage(payload, msg)) continue;
            auto sink = onMessage_;
            if (sink) sink(std::move(msg));
        }
        WSACleanup();
    }

    std::atomic<bool> running_{false};
    std::thread thread_;
    std::function<void(Message)> onMessage_;
    std::atomic<SOCKET> listener_{INVALID_SOCKET};
    std::atomic<int> lastError_{0};
    unsigned short port_ = kNotifyPort;

public:
    // Last bind/listen failure, for diagnostics only.
    int lastError() const { return lastError_.load(); }
};

// ------------------------------------------------------------ bubble window

// Layered, non-activating popup that floats above the cat's head. It owns its
// own DIB, its own fade animation, and reports clicks so the host can dismiss
// the notice and bring the agent window forward.
class BubbleWindow {
public:
    using ClickHandler = std::function<void()>;

    ~BubbleWindow() { destroy(); }

    bool ensureCreated() {
        if (hwnd_) return true;
        static bool classRegistered = false;
        if (!classRegistered) {
            WNDCLASSEXW wc = {};
            wc.cbSize = sizeof(wc);
            wc.style = CS_HREDRAW | CS_VREDRAW;
            wc.lpfnWndProc = &BubbleWindow::windowProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
            wc.hbrBackground = nullptr;
            wc.lpszClassName = kBubbleClass();
            if (!RegisterClassExW(&wc)) return false;
            classRegistered = true;
        }
        hwnd_ = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            kBubbleClass(), L"", WS_POPUP, 0, 0, 10, 10,
            nullptr, nullptr, GetModuleHandleW(nullptr), this);
        if (!hwnd_) return false;
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        return true;
    }

    void destroy() {
        if (hwnd_) {
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
        releaseDib();
        delete font_;
        font_ = nullptr;
        visible_ = false;
    }

    void setClickHandler(ClickHandler handler) { onClick_ = std::move(handler); }
    // Exposed for the geometry tests: the pill grows with wrapped lines.
    int pillWidth() const { return widthPx_; }
    int pillHeight() const { return heightPx_; }
    void setScale(float scale) {
        const float clamped = std::clamp(scale, 0.45f, 2.5f);
        if (std::fabs(clamped - scale_) < 0.001f) return;
        scale_ = clamped;
        delete font_;
        font_ = nullptr;
        if (visible_) { measure(); layout(); paint(); }
    }
    bool visible() const { return visible_; }
    Kind kind() const { return kind_; }

    void show(Kind kind, const std::wstring& detail) {
        if (!ensureCreated()) return;
        kind_ = kind;
        sticky_ = stickyKind(kind);
        text_ = composeText(kind, detail);
        phase_ = 0.0;
        progress_ = 0.0f;
        visible_ = true;
        measure();
        layout();
        paint();
    }

    void dismiss() {
        if (!visible_) return;
        visible_ = false;
        progress_ = 0.0f;
        if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
    }

    // Advances the animation; returns true when the caller should keep ticking.
    bool tick(double dt) {
        if (!visible_) return false;
        phase_ += dt;
        const double fadeIn = 0.18;
        const double fadeOut = 0.26;
        const double hold = 4.2; // turn-end only
        if (phase_ < fadeIn) {
            progress_ = static_cast<float>(phase_ / fadeIn);
        } else if (!sticky_) {
            if (phase_ < fadeIn + hold) {
                progress_ = 1.0f;
            } else if (phase_ < fadeIn + hold + fadeOut) {
                progress_ = static_cast<float>(1.0 - (phase_ - fadeIn - hold) / fadeOut);
            } else {
                dismiss();
                return false;
            }
        } else {
            progress_ = 1.0f;
        }
        // A soft "pop" as it appears keeps the pill from feeling stamped on.
        const float pop = 1.0f - 0.06f * static_cast<float>(std::exp(-phase_ * 14.0)) *
                                     static_cast<float>(std::cos(phase_ * 18.0));
        layout();
        paint(pop);
        return true;
    }

    // Keeps the pill glued above the cat while it is dragged or resized.
    void setAnchor(HWND cat) { catFollow_ = cat; }
    void follow(HWND cat) {
        if (!visible_ || !hwnd_) return;
        if (cat != catFollow_) catFollow_ = cat;
        layout();
        paint();
    }

private:
    void releaseDib() {
        if (memDc_ && oldBmp_) SelectObject(memDc_, oldBmp_);
        if (dib_) DeleteObject(dib_);
        if (memDc_) DeleteDC(memDc_);
        dib_ = nullptr;
        memDc_ = nullptr;
        oldBmp_ = nullptr;
        bits_ = nullptr;
        dibW_ = dibH_ = 0;
    }

    bool ensureDib(int w, int h) {
        if (memDc_ && dibW_ == w && dibH_ == h && bits_) return true;
        releaseDib();
        memDc_ = CreateCompatibleDC(nullptr);
        if (!memDc_) return false;
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h; // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        dib_ = CreateDIBSection(memDc_, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib_ || !bits) { releaseDib(); return false; }
        oldBmp_ = static_cast<HBITMAP>(SelectObject(memDc_, dib_));
        bits_ = bits;
        dibW_ = w;
        dibH_ = h;
        return true;
    }

    static void addRoundRect(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) {
        const float d = radius * 2.0f;
        path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
        path.AddArc(r.GetRight() - d, r.Y, d, d, 270.0f, 90.0f);
        path.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0.0f, 90.0f);
        path.AddArc(r.X, r.GetBottom() - d, d, d, 90.0f, 90.0f);
        path.CloseFigure();
    }

    Gdiplus::Color accent() const {
        switch (kind_) {
            case Kind::Question: return Gdiplus::Color(245, 158, 11);   // amber
            case Kind::Approval: return Gdiplus::Color(239, 68, 68);    // red
            default:             return Gdiplus::Color(59, 130, 246);   // blue
        }
    }

    Gdiplus::Font* font() {
        if (!font_) {
            Gdiplus::FontFamily yahei(L"Microsoft YaHei UI");
            Gdiplus::FontFamily segoe(L"Segoe UI");
            Gdiplus::FontFamily* family = yahei.IsAvailable() ? &yahei : &segoe;
            font_ = new Gdiplus::Font(family, 16.0f * scale_, Gdiplus::FontStyleBold,
                                      Gdiplus::UnitPixel);
        }
        return font_;
    }

    float padX() const { return 16.0f * scale_; }
    float padY() const { return 8.0f * scale_; }
    float maxTextWidth() const { return 300.0f * scale_; }

    void measure() {
        if (!font()) return;
        HDC screen = GetDC(nullptr);
        Gdiplus::Graphics probe(screen);
        probe.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);

        Gdiplus::StringFormat nowrap;
        nowrap.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        Gdiplus::RectF natural;
        probe.MeasureString(text_.c_str(), -1, font(),
                            Gdiplus::PointF(0.0f, 0.0f), &nowrap, &natural);

        // Long notices wrap onto several lines; nothing is trimmed away.
        const float textW = std::min(natural.Width, maxTextWidth()) + 1.0f;
        Gdiplus::StringFormat wrapped;
        wrapped.SetAlignment(Gdiplus::StringAlignmentNear);
        wrapped.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        Gdiplus::RectF bounds;
        probe.MeasureString(text_.c_str(), -1, font(),
                            Gdiplus::RectF(0.0f, 0.0f, textW, 4000.0f), &wrapped, &bounds);

        // MeasureString pads its own result, which used to leave a tall empty
        // band above and below the words. Derive the height from the line count
        // and the font's line height instead.
        const float lineHeight = std::max(1.0f, font()->GetHeight(&probe));
        const int lines = std::clamp(
            static_cast<int>(std::lround(bounds.Height / lineHeight)), 1, 12);
        ReleaseDC(nullptr, screen);

        textW_ = textW;
        textH_ = lines * lineHeight;
        widthPx_ = std::max(48, static_cast<int>(std::lround(textW_ + padX() * 2.0f)));
        heightPx_ = std::max(28, static_cast<int>(std::lround(textH_ + padY() * 2.0f)));
    }

    static std::wstring composeText(Kind kind, const std::wstring& detail) {
        const int lang = getLanguage_();
        std::wstring lead;
        switch (kind) {
            case Kind::Question:
                lead = lang == 1 ? L"Meow, your pick"
                     : lang == 2 ? L"\u041C\u044F\u0443, \u0432\u044B\u0431\u0438\u0440\u0430\u0439"
                                 : L"\u55B5\u545C\uFF0C\u4F60\u6765\u9009";
                break;
            case Kind::Approval:
                lead = lang == 1 ? L"Meow! Approve"
                     : lang == 2 ? L"\u041C\u044F\u0443! \u0420\u0430\u0437\u0440\u0435\u0448\u0438"
                                 : L"\u55B5\uFF01\u70B9\u4E2A\u5934\u8BA9\u6211\u8DD1";
                break;
            default:
                lead = lang == 1 ? L"Meow~ all done"
                     : lang == 2 ? L"\u041C\u044F\u0443~ \u0432\u0441\u0451 \u0433\u043E\u0442\u043E\u0432\u043E"
                                 : L"\u55B5\uFF5E\u804A\u5B8C\u5566";
                break;
        }
        if (detail.empty()) return lead;
        const std::wstring joiner = (lang == 2) ? L": " : (lang == 1 ? L": " : L"\uFF1A");
        return lead + joiner + detail;
    }

    // Set by the host once at startup so the pill follows the app language.
    static int& getLanguage_() {
        static int language = 0;
        return language;
    }

    void paint(float pop = 1.0f) {
        if (!hwnd_ || !ensureDib(widthPx_, heightPx_)) return;
        const int w = widthPx_;
        const int h = heightPx_;
        Gdiplus::Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(bits_));
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        const float a = std::clamp(progress_, 0.0f, 1.0f);
        // A multi-line pill keeps a soft rounded box instead of a full capsule.
        const float radius = std::min(static_cast<float>(h) * 0.5f, 14.0f * scale_);
        const Gdiplus::RectF rect(0.75f, 0.75f,
                                  static_cast<float>(w) - 1.5f,
                                  static_cast<float>(h) - 1.5f);
        Gdiplus::GraphicsPath path;
        addRoundRect(path, rect, radius);

        Gdiplus::SolidBrush fill(Gdiplus::Color(
            static_cast<BYTE>(std::lround(224.0f * a)), 26, 26, 31));
        g.FillPath(&fill, &path);
        const Gdiplus::Color accentColor = accent();
        Gdiplus::Pen pen(Gdiplus::Color(static_cast<BYTE>(std::lround(230.0f * a)),
                                        accentColor.GetR(), accentColor.GetG(), accentColor.GetB()),
                         1.6f);
        g.DrawPath(&pen, &path);

        Gdiplus::SolidBrush textBrush(Gdiplus::Color(
            static_cast<BYTE>(std::lround(255.0f * a)), 255, 255, 255));
        Gdiplus::StringFormat format;
        format.SetAlignment(Gdiplus::StringAlignmentNear);
        format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(text_.c_str(), -1, font(),
                     Gdiplus::RectF(padX(), padY(),
                                    static_cast<float>(w) - padX() * 2.0f,
                                    static_cast<float>(h) - padY() * 2.0f),
                     &format, &textBrush);

        if (pop < 1.0f) {
            // Fade the whole pill down while it is still growing in.
            const float mul = std::clamp(pop, 0.0f, 1.0f);
            auto* px = static_cast<DWORD*>(bits_);
            for (int i = 0; i < w * h; ++i) {
                const DWORD p = px[i];
                const DWORD a8 = (p >> 24) & 0xFF;
                const DWORD r = (p >> 16) & 0xFF;
                const DWORD gg = (p >> 8) & 0xFF;
                const DWORD b = p & 0xFF;
                const DWORD na = static_cast<DWORD>(a8 * mul);
                px[i] = (na << 24) |
                        (static_cast<DWORD>(r * mul) << 16) |
                        (static_cast<DWORD>(gg * mul) << 8) |
                        static_cast<DWORD>(b * mul);
            }
        }

        HDC screenDc = GetDC(nullptr);
        SetWindowPos(hwnd_, HWND_TOPMOST, windowX_, windowY_, w, h,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        POINT dst = {windowX_, windowY_};
        SIZE size = {w, h};
        POINT src = {0, 0};
        BLENDFUNCTION blend = {};
        blend.BlendOp = AC_SRC_OVER;
        blend.SourceConstantAlpha = 255;
        blend.AlphaFormat = AC_SRC_ALPHA;
        UpdateLayeredWindow(hwnd_, screenDc, &dst, &size, memDc_, &src, 0, &blend, ULW_ALPHA);
        ReleaseDC(nullptr, screenDc);
    }

    void layout() {
        if (!hwnd_) return;
        HWND anchor = catFollow_;
        const bool haveAnchor = anchor && IsWindow(anchor);
        RECT catRect = {};
        if (haveAnchor) GetWindowRect(anchor, &catRect);
        else if (!GetWindowRect(hwnd_, &catRect)) return;

        const int catTop = catRect.top;
        int x = haveAnchor ? (catRect.left + catRect.right) / 2 - widthPx_ / 2
                           : catRect.left;
        int y = catTop - static_cast<int>(std::lround(6.0f * scale_)) - heightPx_;

        HMONITOR monitor = MonitorFromWindow(haveAnchor ? anchor : hwnd_,
                                             MONITOR_DEFAULTTONEAREST);
        MONITORINFO info = {};
        info.cbSize = sizeof(info);
        if (monitor && GetMonitorInfoW(monitor, &info)) {
            const RECT& work = info.rcWork;
            if (x + widthPx_ > work.right) x = work.right - widthPx_;
            if (x < work.left) x = work.left;
            if (y < work.top) {
                // The cat is parked against the top edge, so there is no sky above
                // it: let the pill sit on the crown, nudged down a little so it
                // reads as rising out of the head instead of hanging off the edge.
                y = catTop + static_cast<int>(std::lround(8.0f * scale_));
                if (y + heightPx_ > work.bottom) y = std::max(work.top, work.bottom - heightPx_);
            }
        }

        windowX_ = x;
        windowY_ = y;
    }

    static LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<BubbleWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (msg) {
            case WM_NCHITTEST:
                return HTCLIENT;
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;
            case WM_ERASEBKGND:
                return 1;
            case WM_SETCURSOR:
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            case WM_LBUTTONDOWN:
                if (self) {
                    auto handler = self->onClick_;
                    self->dismiss();
                    if (handler) handler();
                }
                return 0;
            case WM_DESTROY:
                return 0;
            default:
                break;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

public:
    // The app language index (0 zh / 1 en / 2 ru) used to word the pill.
    static void setLanguage(int language) { getLanguage_() = std::clamp(language, 0, 2); }

private:
    HWND hwnd_ = nullptr;
    HWND catFollow_ = nullptr;
    HDC memDc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HBITMAP oldBmp_ = nullptr;
    void* bits_ = nullptr;
    int dibW_ = 0;
    int dibH_ = 0;
    int widthPx_ = 10;
    int heightPx_ = 10;
    int windowX_ = 0;
    int windowY_ = 0;
    float textW_ = 0.0f;
    float textH_ = 0.0f;
    float scale_ = 1.0f;
    Gdiplus::Font* font_ = nullptr;
    Kind kind_ = Kind::TurnEnd;
    bool sticky_ = false;
    bool visible_ = false;
    double phase_ = 0.0;
    float progress_ = 0.0f;
    std::wstring text_;
    ClickHandler onClick_;
};

// ------------------------------------------------------------------ the meow

// Synthesises one "meow" into `wav`: sometimes a short upward "mrrp", sometimes
// a drawn-out "meoww" that sags away with a slow vibrato, always at a slightly
// different pitch so repeats never sound identical. Split out from playMeow so
// tests can inspect the waveform without making noise.
inline void renderMeow(std::vector<BYTE>& wav) {
    static std::mt19937 rng{std::random_device{}()};
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::uniform_real_distribution<float> jitter(0.94f, 1.06f);

    const bool drawnOut = unit(rng) < 0.38f;
    const double duration = drawnOut ? 0.46 : 0.24;
    const double base = (drawnOut ? 405.0 : 495.0) * jitter(rng);

    constexpr int sampleRate = 22050;
    const int frames = static_cast<int>(sampleRate * duration);
    const int dataBytes = frames * 2; // 16-bit mono
    wav.resize(44 + static_cast<size_t>(dataBytes));
    BYTE* p = wav.data();
    auto put32 = [&](size_t off, UINT32 v) {
        p[off + 0] = (BYTE)(v & 0xFF);
        p[off + 1] = (BYTE)((v >> 8) & 0xFF);
        p[off + 2] = (BYTE)((v >> 16) & 0xFF);
        p[off + 3] = (BYTE)((v >> 24) & 0xFF);
    };
    auto put16 = [&](size_t off, UINT16 v) {
        p[off + 0] = (BYTE)(v & 0xFF);
        p[off + 1] = (BYTE)((v >> 8) & 0xFF);
    };
    const UINT32 dataSize = static_cast<UINT32>(dataBytes);
    memcpy(p, "RIFF", 4);
    put32(4, 36 + dataSize);
    memcpy(p + 8, "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1);        // PCM
    put16(22, 1);        // mono
    put32(24, sampleRate);
    put32(28, sampleRate * 2);
    put16(32, 2);
    put16(34, 16);
    memcpy(p + 36, "data", 4);
    put32(40, dataSize);

    const double level = drawnOut ? 0.30 : 0.34;
    double phase = 0.0;
    for (int i = 0; i < frames; ++i) {
        const double u = (static_cast<double>(i) / sampleRate) / duration;
        double f0 = 0.0;
        double env = 0.0;
        if (drawnOut) {
            // Rise into the vowel, then slide down the tail with a slow vibrato.
            f0 = base * (1.0 + 0.52 * std::sin(std::min(1.0, u * 0.85) * 1.5707963))
                      * (1.0 - 0.30 * u);
            f0 *= 1.0 + 0.014 * std::sin(u * 30.0);
            env = std::sin(std::min(1.0, u * 4.0) * 1.5707963) * std::exp(-u * 2.4);
        } else {
            // A quick upward chirp that is over almost as soon as it starts.
            f0 = base * (1.0 + 0.46 * std::sin(u * 3.14159265));
            env = std::sin(std::min(1.0, u * 7.0) * 1.5707963) * std::exp(-u * 4.2);
        }
        env *= 1.0 - std::exp(-u * 40.0); // de-click the attack
        phase += 2.0 * 3.14159265358979 * f0 / sampleRate;
        double s = 0.62 * std::sin(phase) +
                   0.24 * std::sin(phase * 2.0) +
                   0.10 * std::sin(phase * 3.0) +
                   0.04 * std::sin(phase * 5.0);
        s *= env * level;
        const int16_t v = (int16_t)std::clamp(s * 32767.0, -32768.0, 32767.0);
        p[44 + i * 2 + 0] = (BYTE)(v & 0xFF);
        p[44 + i * 2 + 1] = (BYTE)((v >> 8) & 0xFF);
    }
}

// Plays a freshly synthesised meow, so the build ships no audio asset at all.
// Returns false when the mixer is busy — a missed meow must never break the pill.
inline bool playMeow() {
    // SND_ASYNC keeps playing after this returns, so the buffer must stay alive.
    // It is refilled for every meow, hence stopping the previous one first:
    // rewriting the bytes underneath a running playback would click.
    static std::vector<BYTE> wav;
    PlaySoundW(nullptr, nullptr, 0);
    renderMeow(wav);
    return PlaySoundW(reinterpret_cast<LPCWSTR>(wav.data()), nullptr,
                      SND_MEMORY | SND_ASYNC | SND_NODEFAULT) != FALSE;
}

// ---------------------------------------------------------- bring DSH forward

// Finds the DeepSeek Harness main window and raises it. Returns false when the
// agent is not running, in which case the pill just closes.
inline bool activateAgentWindow() {
    struct Ctx {
        HWND best = nullptr;
        LONG bestArea = 0;
    } ctx;

    EnumWindows([](HWND hwnd, LPARAM param) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(param);
        if (!IsWindowVisible(hwnd)) return TRUE;
        if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (!pid) return TRUE;
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!proc) return TRUE;
        wchar_t path[MAX_PATH] = {};
        DWORD size = MAX_PATH;
        const bool ok = QueryFullProcessImageNameW(proc, 0, path, &size) != FALSE;
        CloseHandle(proc);
        if (!ok) return TRUE;
        const wchar_t* base = wcsrchr(path, L'\\');
        base = base ? base + 1 : path;
        if (_wcsicmp(base, L"DeepSeek Harness.exe") != 0) return TRUE;
        RECT r = {};
        GetWindowRect(hwnd, &r);
        const LONG area = (r.right - r.left) * (r.bottom - r.top);
        if (area > c->bestArea) {
            c->bestArea = area;
            c->best = hwnd;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    if (!ctx.best) return false;
    if (IsIconic(ctx.best)) ShowWindow(ctx.best, SW_RESTORE);
    SetForegroundWindow(ctx.best);
    return true;
}

} // namespace kuro_notify

#endif // KUROCAT_NOTIFY_BUBBLE_HPP
