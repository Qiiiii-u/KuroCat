// Floating vertical lyric pill for NetEase Cloud Music on KuroCat (Windows only).
//
// Own layered popup window (WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
// WS_EX_TOPMOST | WS_EX_TRANSPARENT) anchored beside the cat's right earcup
// (auto-flipping to the left side near the right monitor edge).
//
// Transition style:
// - Zero rotation and zero horizontal sway on the lyric text (prevents motion sickness).
// - Old line gently floats up and fades out before the new line rises in from below.
// - Subtle vertical breathing + tiny rising musical note micro-bubbles beside the earcup.
#pragma once
#ifndef KUROCAT_LYRICS_BUBBLE_HPP
#define KUROCAT_LYRICS_BUBBLE_HPP

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <algorithm>
using std::max;
using std::min;
#include <cmath>
#include <string>
#include <vector>
#include <objidl.h>
#include <gdiplus.h>

namespace kuro_lyrics {

inline const wchar_t* kLyricsBubbleClass() { return L"KuroCatLyricsBubbleClass"; }

class LyricsBubbleWindow {
public:
    ~LyricsBubbleWindow() { destroy(); }

    void setScale(float s) {
        scale_ = std::clamp(s, 0.45f, 2.5f);
    }

    void setAnchor(HWND anchorHwnd) {
        anchorHwnd_ = anchorHwnd;
    }

    // Called when a new lyric line arrives or playback stops (active == false).
    void updateLyric(bool active, const std::wstring& rawLine) {
        std::wstring clean = formatVerticalLine(rawLine);
        if (!active || clean.empty()) {
            dismiss();
            return;
        }
        wantVisible_ = true;

        if (phase_ == Phase::Hidden) {
            currentText_ = clean;
            pendingText_.clear();
            phase_ = Phase::FadeIn;
            phaseTime_ = 0.0f;
            ensureWindow();
            paint();
            return;
        }

        if (clean == currentText_ && phase_ != Phase::FadeOutHide && phase_ != Phase::FadeOutSwap) {
            return;
        }
        if (clean == pendingText_ && phase_ == Phase::FadeOutSwap) {
            return;
        }

        pendingText_ = clean;
        if (phase_ == Phase::FadeOutHide) {
            phase_ = Phase::FadeOutSwap;
        } else if (phase_ != Phase::FadeOutSwap) {
            phase_ = Phase::FadeOutSwap;
            phaseTime_ = 0.0f;
        }
    }

    void dismiss() {
        wantVisible_ = false;
        pendingText_.clear();
        if (phase_ == Phase::Hidden || phase_ == Phase::FadeOutHide) return;
        phase_ = Phase::FadeOutHide;
        phaseTime_ = 0.0f;
    }

    void hideImmediate() {
        wantVisible_ = false;
        pendingText_.clear();
        currentText_.clear();
        phase_ = Phase::Hidden;
        phaseTime_ = 0.0f;
        if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
    }

    void follow(HWND anchorHwnd) {
        anchorHwnd_ = anchorHwnd;
        if (hwnd_ && phase_ != Phase::Hidden) {
            paint();
        }
    }

    void destroy() {
        if (hwnd_) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
        phase_ = Phase::Hidden;
    }

    // Returns true while animation/display timer should stay active.
    bool tick(float dt) {
        if (phase_ == Phase::Hidden) return false;
        dt = std::clamp(dt, 0.0f, 0.05f);
        phaseTime_ += dt;
        ambientTime_ += dt;

        constexpr float kFadeOutDur = 0.22f;
        constexpr float kFadeInDur  = 0.34f;

        if (phase_ == Phase::FadeOutSwap) {
            if (phaseTime_ >= kFadeOutDur) {
                currentText_ = pendingText_;
                pendingText_.clear();
                phase_ = Phase::FadeIn;
                phaseTime_ = 0.0f;
            }
        } else if (phase_ == Phase::FadeIn) {
            if (phaseTime_ >= kFadeInDur) {
                phase_ = Phase::Visible;
                phaseTime_ = 0.0f;
            }
        } else if (phase_ == Phase::FadeOutHide) {
            if (phaseTime_ >= kFadeOutDur) {
                phase_ = Phase::Hidden;
                currentText_.clear();
                if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
                return false;
            }
        }

        paint();
        return phase_ != Phase::Hidden;
    }

    bool isActive() const { return phase_ != Phase::Hidden; }

private:
    enum class Phase { Hidden, FadeIn, Visible, FadeOutSwap, FadeOutHide };

    HWND hwnd_ = nullptr;
    HWND anchorHwnd_ = nullptr;
    float scale_ = 1.0f;
    bool wantVisible_ = false;
    Phase phase_ = Phase::Hidden;
    float phaseTime_ = 0.0f;
    float ambientTime_ = 0.0f;
    std::wstring currentText_;
    std::wstring pendingText_;

    static std::wstring formatVerticalLine(const std::wstring& s) {
        // Strip leading/trailing whitespace and collapse internal newlines
        std::wstring out;
        out.reserve(s.size());
        for (wchar_t c : s) {
            if (c == L'\r' || c == L'\n' || c == L'\t') {
                if (!out.empty() && out.back() != L' ') out.push_back(L' ');
            } else {
                out.push_back(c);
            }
        }
        while (!out.empty() && out.front() == L' ') out.erase(out.begin());
        while (!out.empty() && out.back() == L' ') out.pop_back();
        return out;
    }

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_NCHITTEST) return HTTRANSPARENT;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void ensureWindow() {
        if (hwnd_) return;
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = wndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = kLyricsBubbleClass();
        RegisterClassExW(&wc);

        hwnd_ = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TRANSPARENT,
            kLyricsBubbleClass(),
            L"",
            WS_POPUP,
            0, 0, 1, 1,
            nullptr, nullptr, hInst, nullptr);
    }

    static float easeOutCubic(float t) {
        float u = 1.0f - std::clamp(t, 0.0f, 1.0f);
        return 1.0f - u * u * u;
    }

    void paint() {
        if (!hwnd_ || !anchorHwnd_ || !IsWindow(anchorHwnd_) || currentText_.empty()) return;
        if (!IsWindowVisible(anchorHwnd_)) {
            ShowWindow(hwnd_, SW_HIDE);
            return;
        }

        RECT anchorRect{};
        GetWindowRect(anchorHwnd_, &anchorRect);

        // Compute animation alpha & vertical offset (zero rotation, zero horizontal sway)
        float alpha = 1.0f;
        float slideY = 0.0f;
        if (phase_ == Phase::FadeIn) {
            float k = easeOutCubic(phaseTime_ / 0.34f);
            alpha = std::clamp(phaseTime_ / 0.28f, 0.0f, 1.0f);
            slideY = (1.0f - k) * 14.0f;
        } else if (phase_ == Phase::FadeOutSwap || phase_ == Phase::FadeOutHide) {
            float k = std::clamp(phaseTime_ / 0.22f, 0.0f, 1.0f);
            alpha = 1.0f - k;
            slideY = -k * 12.0f;
        }
        // Subtle vertical breathing when visible
        float breathY = std::sin(ambientTime_ * 2.4f) * 2.0f;

        // Canvas dimensions (scaled by cat scale), wrapping to additional columns on the right
        const float s = scale_;
        const size_t maxRowsPerCol = 11;
        const size_t totalChars = currentText_.size();
        const size_t cols = std::max<size_t>(1, (totalChars + maxRowsPerCol - 1) / maxRowsPerCol);
        const size_t rows = (cols == 1) ? totalChars : std::min<size_t>(maxRowsPerCol, totalChars);

        const float padX = 8.0f * s;
        const float colStep = 18.0f * s;
        const float pillW = std::max(34.0f * s, padX * 2.0f + static_cast<float>(cols) * colStep);
        const float padTop = 10.0f * s;
        const float padBot = 10.0f * s;
        const float vinylSize = 16.0f * s;
        const float gapAfterVinyl = 6.0f * s;
        const float charStep = 15.0f * s;
        const float textH = static_cast<float>(rows) * charStep;
        const float pillH = padTop + vinylSize + gapAfterVinyl + textH + padBot;

        // Extra margin on left/right/top/bottom for micro-bubbles & slide room
        const float sparkMargin = 22.0f * s;
        const float slidePad = 18.0f * s;
        const int winW = std::max(1, static_cast<int>(std::ceil(pillW + sparkMargin + 8.0f * s)));
        const int winH = std::max(1, static_cast<int>(std::ceil(pillH + slidePad * 2.0f)));

        // Position beside the cat's right earcup (canvas x ~ 244 on a 360-wide window)
        // Flip to left side if right edge would clip monitor work area.
        HMONITOR mon = MonitorFromRect(&anchorRect, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(mon, &mi);

        int anchorW = anchorRect.right - anchorRect.left;
        int anchorH = anchorRect.bottom - anchorRect.top;
        int rightSideX = anchorRect.left + static_cast<int>(std::lround(anchorW * 0.67f));
        bool placeLeft = (rightSideX + winW > mi.rcWork.right - 4);

        int winX = placeLeft
            ? (anchorRect.left + static_cast<int>(std::lround(anchorW * 0.33f)) - winW)
            : rightSideX;
        // Center vertically around head/earcup level (~38% of cat window height)
        int centerY = anchorRect.top + static_cast<int>(std::lround(anchorH * 0.38f));
        int winY = centerY - winH / 2;

        // Create 32-bit premultiplied ARGB DIB
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = winW;
        bmi.bmiHeader.biHeight = -winH; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        HDC screenDC = GetDC(nullptr);
        HDC memDC = CreateCompatibleDC(screenDC);
        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(screenDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib || !bits) {
            if (dib) DeleteObject(dib);
            DeleteDC(memDC);
            ReleaseDC(nullptr, screenDC);
            return;
        }
        HGDIOBJ oldBmp = SelectObject(memDC, dib);

        {
            using namespace Gdiplus;
            Graphics g(memDC);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            g.Clear(Color(0, 0, 0, 0));

            float pillX = placeLeft ? 4.0f * s : sparkMargin;
            float pillY = slidePad + (slideY + breathY) * s;

            // 1. Tiny rising musical note micro-bubbles between earcup and pill
            {
                float cyc = std::fmod(ambientTime_ * 0.45f, 1.0f);
                float na = std::min(1.0f, cyc / 0.25f) * std::min(1.0f, (1.0f - cyc) / 0.30f) * alpha * 0.9f;
                if (na > 0.04f) {
                    float nx = placeLeft ? (pillX + pillW + 8.0f * s) : (pillX - 10.0f * s);
                    float ny = (winH * 0.48f) - cyc * 18.0f * s;
                    FontFamily ff(L"Segoe UI");
                    Font noteFont(&ff, 11.0f * s, FontStyleBold, UnitPixel);
                    SolidBrush noteBr(Color((BYTE)std::lround(na * 255.0f), 236, 65, 65));
                    g.DrawString(L"\u266A", -1, &noteFont, PointF(nx - 4.0f * s, ny - 6.0f * s), &noteBr);

                    float cyc2 = std::fmod(cyc + 0.48f, 1.0f);
                    float na2 = std::min(1.0f, cyc2 / 0.25f) * std::min(1.0f, (1.0f - cyc2) / 0.30f) * alpha * 0.72f;
                    if (na2 > 0.04f) {
                        float dx = placeLeft ? (nx + 5.0f * s) : (nx - 5.0f * s);
                        float dy = (winH * 0.44f) - cyc2 * 16.0f * s;
                        SolidBrush dotBr(Color((BYTE)std::lround(na2 * 255.0f), 236, 65, 65));
                        g.FillEllipse(&dotBr, dx, dy, 3.6f * s, 3.6f * s);
                    }
                }
            }

            // 2. Capsule / rounded-pill background + NetEase red border
            float radius = std::min(17.0f * s, std::min(pillW, pillH) * 0.5f);
            float d = radius * 2.0f;
            GraphicsPath pillPath;
            pillPath.AddArc(pillX, pillY, d, d, 180.0f, 90.0f);
            pillPath.AddArc(pillX + pillW - d, pillY, d, d, 270.0f, 90.0f);
            pillPath.AddArc(pillX + pillW - d, pillY + pillH - d, d, d, 0.0f, 90.0f);
            pillPath.AddArc(pillX, pillY + pillH - d, d, d, 90.0f, 90.0f);
            pillPath.CloseFigure();

            SolidBrush bgBr(Color((BYTE)std::lround(alpha * 228.0f), 26, 26, 31));
            g.FillPath(&bgBr, &pillPath);

            Pen borderPen(Color((BYTE)std::lround(alpha * 215.0f), 236, 65, 65), std::max(1.2f, 1.5f * s));
            g.DrawPath(&borderPen, &pillPath);

            // 3. Mini spinning vinyl icon at top of pill
            {
                float vx = pillX + pillW * 0.5f;
                float vy = pillY + padTop + vinylSize * 0.5f;
                float r = vinylSize * 0.5f;
                SolidBrush discBr(Color((BYTE)std::lround(alpha * 255.0f), 17, 17, 20));
                g.FillEllipse(&discBr, vx - r, vy - r, vinylSize, vinylSize);
                Pen discPen(Color((BYTE)std::lround(alpha * 240.0f), 236, 65, 65), std::max(1.0f, 1.3f * s));
                g.DrawEllipse(&discPen, vx - r, vy - r, vinylSize, vinylSize);

                // Tiny highlight arc rotating on the vinyl
                float ang = ambientTime_ * 90.0f;
                Pen hiPen(Color((BYTE)std::lround(alpha * 140.0f), 255, 255, 255), std::max(0.8f, 1.0f * s));
                g.DrawArc(&hiPen, vx - r * 0.62f, vy - r * 0.62f, r * 1.24f, r * 1.24f, ang, 70.0f);

                float cr = r * 0.34f;
                SolidBrush coreBr(Color((BYTE)std::lround(alpha * 255.0f), 236, 65, 65));
                g.FillEllipse(&coreBr, vx - cr, vy - cr, cr * 2.0f, cr * 2.0f);
            }

            // 4. Upright vertical glyphs wrapping to the right (zero rotation, no ellipsis)
            FontFamily fontFam(L"Microsoft YaHei UI");
            Font textFont(&fontFam, 12.5f * s, FontStyleBold, UnitPixel);
            SolidBrush textBr(Color((BYTE)std::lround(alpha * 250.0f), 250, 250, 252));
            StringFormat sf;
            sf.SetAlignment(StringAlignmentCenter);
            sf.SetLineAlignment(StringAlignmentCenter);

            float textStartY = pillY + padTop + vinylSize + gapAfterVinyl;
            float colsTotalW = static_cast<float>(cols) * colStep;
            float colStartX = pillX + (pillW - colsTotalW) * 0.5f;
            for (size_t i = 0; i < totalChars; ++i) {
                size_t col = i / maxRowsPerCol;
                size_t row = i % maxRowsPerCol;
                float cx = colStartX + (static_cast<float>(col) + 0.5f) * colStep;
                wchar_t ch[2] = { currentText_[i], L'\0' };
                RectF cell(cx - colStep * 0.5f, textStartY + static_cast<float>(row) * charStep,
                           colStep, charStep);
                g.DrawString(ch, 1, &textFont, cell, &sf, &textBr);
            }
        }

        POINT ptSrc{ 0, 0 };
        POINT ptDst{ winX, winY };
        SIZE sz{ winW, winH };
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(hwnd_, screenDC, &ptDst, &sz, memDC, &ptSrc, 0, &bf, ULW_ALPHA);
        SetWindowPos(hwnd_, HWND_TOPMOST, winX, winY, winW, winH,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE);

        SelectObject(memDC, oldBmp);
        DeleteObject(dib);
        DeleteDC(memDC);
        ReleaseDC(nullptr, screenDC);
    }
};

} // namespace kuro_lyrics

#endif // KUROCAT_LYRICS_BUBBLE_HPP
