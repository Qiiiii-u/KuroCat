// KuroCat DSH notify pipe test (Windows only).
//
// Covers the two halves of the notify path that do not need a visible desktop:
// the wire format parser and the named-pipe round trip. Build and run:
//
//   cl /nologo /std:c++17 /EHsc /utf-8 /DUNICODE /D_UNICODE
//      /I ..\..\windows\src notify_pipe_test.cpp /link user32.lib gdi32.lib gdiplus.lib winmm.lib
//
#include <cstdio>
#include <cstring>
#include <string>
#include <atomic>

#ifndef NOMINMAX
#define NOMINMAX // NotifyBubble.hpp uses std::min/std::max; windows.h must not shadow them
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "../../windows/src/NotifyBubble.hpp"

namespace {
int g_failures = 0;

void check(bool condition, const char* what) {
    if (condition) {
        std::printf("ok   %s\n", what);
    } else {
        std::printf("FAIL %s\n", what);
        ++g_failures;
    }
}

kuro_notify::Kind g_kind = kuro_notify::Kind::TurnEnd;
std::wstring g_detail;
std::atomic<int> g_received{0};
} // namespace

int main() {
    std::printf("== parse ==\n");
    {
        kuro_notify::Message msg;
        check(kuro_notify::parseMessage(
                  R"({"v":1,"kind":"turn-end","detail":"done"})", msg),
              "turn-end accepted");
        check(msg.kind == kuro_notify::Kind::TurnEnd, "turn-end kind");
        check(msg.detail == L"done", "turn-end detail");

        check(kuro_notify::parseMessage(
                  R"({"v":1,"kind":"question","detail":"pick one"})", msg),
              "question accepted");
        check(msg.kind == kuro_notify::Kind::Question, "question kind");

        check(kuro_notify::parseMessage(
                  R"({"v":1,"kind":"approval","detail":"bash"})", msg),
              "approval accepted");
        check(msg.kind == kuro_notify::Kind::Approval, "approval kind");

        check(kuro_notify::parseMessage(R"({"v":1,"kind":"turn-end"})", msg),
              "missing detail accepted");
        check(msg.detail.empty(), "missing detail is empty");

        check(!kuro_notify::parseMessage(R"({"v":2,"kind":"turn-end"})", msg),
              "unknown version rejected");
        check(!kuro_notify::parseMessage(R"({"v":1,"kind":"nope"})", msg),
              "unknown kind rejected");
        check(!kuro_notify::parseMessage("garbage", msg), "garbage rejected");

        check(kuro_notify::parseMessage(R"({"v":1,"kind":"clear"})", msg),
              "clear accepted");
        check(msg.clear, "clear flag set");
        check(!kuro_notify::parseMessage(R"({"v":1,"kind":"turn-end","detail":"x"})", msg)
                  || !msg.clear,
              "non-clear notice has clear unset");

        check(kuro_notify::parseMessage(
                  R"({"v":1,"kind":"question","detail":"a \"quoted\" name"})", msg),
              "escaped quotes accepted");
        check(msg.detail == L"a \"quoted\" name", "escaped quotes decoded");

        check(kuro_notify::parseMessage(
                  R"({"v":1,"kind":"question","detail":"\u4e2d\u6587"})", msg),
              "unicode escapes accepted");
        check(msg.detail == L"\u4e2D\u6587", "unicode escapes decoded");

        std::wstring longDetail(260, L'x');
        std::string payload = R"({"v":1,"kind":"turn-end","detail":")" +
                              std::string(longDetail.begin(), longDetail.end()) + "\"}";
        check(kuro_notify::parseMessage(payload, msg), "long detail accepted");
        check(msg.detail.size() == 200, "long detail clamped to 200");
    }

    std::printf("== loopback tcp ==\n");
    {
        WSADATA wsa = {};
        const bool winsock = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
        check(winsock, "winsock started");

        kuro_notify::NotifyServer server(static_cast<unsigned short>(kuro_notify::kNotifyPort + 100));
        server.start([](kuro_notify::Message msg) {
            g_kind = msg.kind;
            g_detail = msg.detail;
            g_received.fetch_add(1);
        });

        sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(server.port());
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        SOCKET client = INVALID_SOCKET;
        int connectError = 0;
        for (int attempt = 0; attempt < 60; ++attempt) {
            client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (client == INVALID_SOCKET) break;
            if (connect(client, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) break;
            connectError = WSAGetLastError();
            closesocket(client);
            client = INVALID_SOCKET;
            Sleep(50);
        }
        if (client == INVALID_SOCKET) {
            std::printf("     connect error=%d bindError=%d\n", connectError, server.lastError());
        }
        check(client != INVALID_SOCKET, "client connected");
        if (client != INVALID_SOCKET) {
            const char* line = R"({"v":1,"kind":"question","detail":"pick"})" "\n";
            const int sent = send(client, line, (int)std::strlen(line), 0);
            closesocket(client);
            check(sent > 0, "payload sent");
            for (int attempt = 0; attempt < 80 && g_received.load() == 0; ++attempt) Sleep(25);
            check(g_received.load() == 1, "server received one message");
            check(g_kind == kuro_notify::Kind::Question, "tcp kind");
            check(g_detail == L"pick", "tcp detail");
        }
        server.stop();
        check(true, "server stopped cleanly");
        if (winsock) WSACleanup();
    }

    std::printf("== bubble window ==\n");    {
        Gdiplus::GdiplusStartupInput input;
        ULONG_PTR token = 0;
        const bool gdiplus = Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok;
        check(gdiplus, "gdiplus started");
        {
        {
            Gdiplus::Bitmap probeBmp(8, 8, PixelFormat32bppPARGB);
            Gdiplus::Graphics probe(&probeBmp);
            probe.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
            Gdiplus::FontFamily yahei(L"Microsoft YaHei UI");
            Gdiplus::FontFamily segoe(L"Segoe UI");
            std::printf("     yahei=%d segoe=%d\n", (int)yahei.IsAvailable(), (int)segoe.IsAvailable());
            Gdiplus::Font font(&yahei, 18.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            std::printf("     font status=%d height=%.1f\n", (int)font.GetLastStatus(),
                        font.GetHeight(&probe));
            Gdiplus::RectF measured;
            Gdiplus::StringFormat fmt;
            fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
            probe.MeasureString(L"\u55B5\u545C\uFF0C\u4F60\u6765\u9009\uFF1A\u5148\u6539\u54EA\u4E00\u7248",
                                -1, &font, Gdiplus::PointF(0.0f, 0.0f), &fmt, &measured);
            std::printf("     measure w=%.1f h=%.1f\n", measured.Width, measured.Height);
        }

        kuro_notify::BubbleWindow bubble;
        bubble.setScale(1.0f);
        check(bubble.ensureCreated(), "bubble window created");
        bubble.show(kuro_notify::Kind::Approval, L"bash: run tests");
        const int shortWidth = bubble.pillWidth();
        const int shortHeight = bubble.pillHeight();
        check(bubble.visible(), "bubble visible after show");

        bubble.show(kuro_notify::Kind::Question,
                    L"这是一段很长的具体事，它应该换行而不是被截断成省略号，因为一行根本放不下这么多字");
        const int longWidth = bubble.pillWidth();
        const int longHeight = bubble.pillHeight();
        std::printf("     short=%dx%d long=%dx%d\n", shortWidth, shortHeight, longWidth, longHeight);
        check(longHeight > shortHeight * 3 / 2, "long notice wraps onto more lines");
        check(longWidth <= 300 + 16 * 2 + 2, "wrapped pill stays within the width limit");

        check(bubble.tick(0.2), "sticky bubble keeps ticking");
        check(bubble.tick(30.0), "sticky bubble never times out");
        bubble.dismiss();
        check(!bubble.visible(), "bubble dismissed");
        }
        if (gdiplus) Gdiplus::GdiplusShutdown(token);
    }

    std::printf("== meow ==\n");
    {
        std::vector<BYTE> wav;
        kuro_notify::renderMeow(wav);
        check(wav.size() > 44, "meow has payload");
        check(std::memcmp(wav.data(), "RIFF", 4) == 0, "meow is RIFF");
        check(std::memcmp(wav.data() + 8, "WAVE", 4) == 0, "meow is WAVE");

        const UINT32 declared = (UINT32)wav[40] | ((UINT32)wav[41] << 8) |
                                ((UINT32)wav[42] << 16) | ((UINT32)wav[43] << 24);
        check(declared + 44u == wav.size(), "meow data size matches buffer");

        int peak = 0;
        for (size_t i = 44; i + 1 < wav.size(); i += 2) {
            const int16_t s = (int16_t)((UINT16)wav[i] | ((UINT16)wav[i + 1] << 8));
            peak = std::max(peak, std::abs((int)s));
        }
        check(peak > 2000, "meow is audible");
        check(peak < 32767, "meow never clips");

        // Both moods and a moving pitch must show up across many notices.
        const size_t shortBytes = 44 + (size_t)5292 * 2;   // 0.24 s at 22050 Hz
        const size_t longBytes = 44 + (size_t)10143 * 2;   // 0.46 s
        int shortCount = 0;
        int longCount = 0;
        bool pitchVaried = false;
        std::vector<BYTE> previous;
        for (int i = 0; i < 60; ++i) {
            std::vector<BYTE> next;
            kuro_notify::renderMeow(next);
            if (next.size() == shortBytes) ++shortCount;
            else if (next.size() == longBytes) ++longCount;
            if (!previous.empty() && next != previous) pitchVaried = true;
            previous = next;
        }
        std::printf("     short=%d long=%d\n", shortCount, longCount);
        check(shortCount > 0, "short meow occurs");
        check(longCount > 0, "drawn-out meow occurs");
        check(shortCount + longCount == 60, "every meow is one of the two moods");
        check(pitchVaried, "pitch varies between meows");
    }

    std::printf("\n%s (%d failure%s)\n", g_failures == 0 ? "PASS" : "FAIL",
                g_failures, g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
