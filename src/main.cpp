#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include "timer_api.hpp"

#include <windows.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kWindowClass[] = L"TimerResolutionWindowClass";
constexpr wchar_t kAppTitle[] = L"Timer Resolution";
constexpr wchar_t kMutexName[] = L"Local\\TimerResolutionAppMutex_CDev";

constexpr UINT kWmTrayIcon = WM_APP + 1;
constexpr UINT kWmShowExisting = WM_APP + 2;
constexpr UINT_PTR kTimerRefreshId = 1;
constexpr UINT kTrayIconId = 1001;

constexpr int kClientW = 420;
constexpr int kClientH = 446;

enum ControlId : int {
    ID_NONE = 0,
    ID_BTN_MAX = 201,
    ID_BTN_1MS = 202,
    ID_BTN_DEFAULT = 203,
    ID_EDIT_CUSTOM = 204,
    ID_BTN_APPLY_CUSTOM = 205,
    ID_BTN_MEASURE = 206,
    ID_TOGGLE_AUTOSTART = 207,
    ID_TOGGLE_GLOBAL = 208,
    ID_BTN_TRAY = 209,

    ID_TRAY_SHOW = 301,
    ID_TRAY_MAX = 302,
    ID_TRAY_1MS = 303,
    ID_TRAY_DEFAULT = 304,
    ID_TRAY_EXIT = 305,
};

struct HitButton {
    int id;
    RECT rc;
};

struct AppState {
    TimerController timer;
    HWND hwnd = nullptr;
    HWND editCustom = nullptr;

    HFONT fontEdit = nullptr;
    HBRUSH brEditBg = nullptr;

    HICON iconActive = nullptr;
    HICON iconIdle = nullptr;
    NOTIFYICONDATAW nid{};
    bool trayAdded = false;

    TimerInfo info{};
    double lastSleepMs = -1.0;
    bool globalEnabled = false;
    bool autoStartEnabled = false;
    std::wstring statusNote;

    int hoverId = ID_NONE;
    int pressedId = ID_NONE;
    bool trackingMouse = false;
    std::vector<HitButton> hitBoxes;
};

AppState* g_app = nullptr;

// GDI+ helper colors
inline Gdiplus::Color C(BYTE r, BYTE g, BYTE b, BYTE a = 255) {
    return Gdiplus::Color(a, r, g, b);
}

void AddRoundRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = r * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void FillRoundRect(Gdiplus::Graphics& g, float x, float y, float w, float h, float r,
                   Gdiplus::Color fill, Gdiplus::Color border, float borderW = 1.0f) {
    Gdiplus::GraphicsPath path;
    AddRoundRectPath(path, x, y, w, h, r);
    Gdiplus::SolidBrush br(fill);
    g.FillPath(&br, &path);
    if (border.GetAlpha() > 0 && borderW > 0.0f) {
        Gdiplus::Pen pen(border, borderW);
        g.DrawPath(&pen, &path);
    }
}

HICON CreateStatusIcon(COLORREF fillColor) {
    constexpr int size = 32;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = size;
    bi.bV5Height = -size;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    HDC hdc = GetDC(nullptr);
    void* bits = nullptr;
    HBITMAP hbmColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi),
                                        DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!hbmColor || !bits) {
        return LoadIconW(nullptr, IDI_APPLICATION);
    }

    auto* pixels = static_cast<DWORD*>(bits);
    const float cx = (size - 1) / 2.0f;
    const float cy = (size - 1) / 2.0f;
    const float outerR = 13.5f;
    const float innerR = 9.5f;

    BYTE r = GetRValue(fillColor);
    BYTE g = GetGValue(fillColor);
    BYTE b = GetBValue(fillColor);

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            float dx = x - cx;
            float dy = y - cy;
            float dist = std::sqrt(dx * dx + dy * dy);
            DWORD px = 0x00000000;
            if (dist <= outerR) {
                if (dist >= innerR || dist <= 4.5f) {
                    px = (0xFFu << 24) | (r << 16) | (g << 8) | b;
                } else {
                    px = (0xFFu << 24) | (19u << 16) | (22u << 8) | 31u;
                }
            }
            pixels[y * size + x] = px;
        }
    }

    HBITMAP hbmMask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = hbmColor;
    ii.hbmMask = hbmMask;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(hbmMask);
    DeleteObject(hbmColor);
    return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}

void UpdateTrayIcon(AppState& app) {
    if (!app.trayAdded) return;
    app.nid.hIcon = app.timer.IsActive() ? app.iconActive : app.iconIdle;
    std::wstring curStr = app.info.queryOk
                              ? TimerController::FormatMs(app.info.currentResolution100ns)
                              : L"Unknown";
    std::wstring tip = L"Timer Resolution: " + curStr +
                       (app.timer.IsActive() ? L" (Active)" : L" (Standby)");
    wcsncpy_s(app.nid.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &app.nid);
}

void RefreshState(AppState& app) {
    app.info = app.timer.Query();
    app.globalEnabled = TimerController::IsGlobalTimerRequestsEnabled();
    app.autoStartEnabled = TimerController::IsAutoStartEnabled();
    UpdateTrayIcon(app);
    InvalidateRect(app.hwnd, nullptr, FALSE);
}

void ShowMainWindow(AppState& app) {
    ShowWindow(app.hwnd, SW_RESTORE);
    ShowWindow(app.hwnd, SW_SHOW);
    SetForegroundWindow(app.hwnd);
}

void HideToTray(AppState& app) {
    ShowWindow(app.hwnd, SW_HIDE);
}

void ApplyMaximum(AppState& app) {
    ULONG cur = 0;
    if (app.timer.SetMaximum(&cur)) {
        app.lastSleepMs = TimerController::MeasureSleep1Ms();
        app.statusNote = L"Maximum timer resolution active.";
    } else {
        app.statusNote = L"Failed to set timer resolution.";
    }
    RefreshState(app);
}

void ApplyCustomMs(AppState& app, double ms) {
    if (ms < 0.1 || ms > 20.0) {
        app.statusNote = L"Enter a value between 0.1 and 20.0 ms.";
        InvalidateRect(app.hwnd, nullptr, FALSE);
        return;
    }
    ULONG desired100ns = static_cast<ULONG>(std::llround(ms * 10000.0));
    ULONG cur = 0;
    if (app.timer.SetResolution100ns(desired100ns, &cur)) {
        app.lastSleepMs = TimerController::MeasureSleep1Ms();
        wchar_t buf[64];
        swprintf(buf, 64, L"%.4f", desired100ns / 10000.0);
        app.statusNote = L"Target " + std::wstring(buf) + L" ms active (" +
                         TimerController::FormatMs(cur) + L").";
    } else {
        app.statusNote = L"Failed to set custom resolution.";
    }
    RefreshState(app);
}

void RestoreDefaultRes(AppState& app) {
    ULONG cur = 0;
    if (app.timer.RestoreDefault(&cur)) {
        app.lastSleepMs = TimerController::MeasureSleep1Ms();
        app.statusNote = L"Restored default Windows timer.";
    } else {
        app.statusNote = L"Failed to restore default resolution.";
    }
    RefreshState(app);
}

void DrawButton(Gdiplus::Graphics& g, AppState& app, int id,
                float x, float y, float w, float h, const wchar_t* label,
                bool primary = false, bool subtle = false) {
    app.hitBoxes.push_back({id, {static_cast<LONG>(x), static_cast<LONG>(y),
                                 static_cast<LONG>(x + w), static_cast<LONG>(y + h)}});

    bool hover = (app.hoverId == id);
    bool press = (app.pressedId == id);
    float yOff = press ? 1.0f : 0.0f;

    Gdiplus::Color fill, border, textCol;
    if (primary) {
        fill = press ? C(180, 22, 36) : (hover ? C(238, 38, 55) : C(218, 28, 44));
        border = fill;
        textCol = C(250, 250, 252);
    } else if (subtle) {
        fill = press ? C(28, 28, 34) : (hover ? C(24, 24, 30) : C(15, 15, 19));
        border = hover ? C(64, 64, 76) : C(34, 34, 42);
        textCol = hover ? C(240, 240, 244) : C(145, 145, 156);
    } else {
        fill = press ? C(34, 34, 41) : (hover ? C(30, 30, 37) : C(22, 22, 27));
        border = hover ? C(218, 28, 44, 160) : C(38, 38, 46);
        textCol = C(235, 235, 240);
    }

    FillRoundRect(g, x, y + yOff, w, h, 3.0f, fill, border, 1.0f);

    Gdiplus::Font font(L"Segoe UI", subtle ? 8.5f : 9.2f,
                       primary ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular,
                       Gdiplus::UnitPoint);
    Gdiplus::SolidBrush txtBr(textCol);
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);

    Gdiplus::RectF rect(x, y + yOff, w, h);
    g.DrawString(label, -1, &font, rect, &fmt, &txtBr);
}

void DrawToggleSwitch(Gdiplus::Graphics& g, AppState& app, int id,
                      float x, float y, bool on, bool /*amberOff*/ = false) {
    constexpr float w = 38.0f;
    constexpr float h = 20.0f;
    app.hitBoxes.push_back({id, {static_cast<LONG>(x - 4), static_cast<LONG>(y - 4),
                                 static_cast<LONG>(x + w + 4), static_cast<LONG>(y + h + 4)}});

    bool hover = (app.hoverId == id);
    Gdiplus::Color trackFill = on ? C(218, 28, 44) : C(24, 24, 30);
    Gdiplus::Color trackBorder = on ? C(218, 28, 44)
                                    : (hover ? C(90, 90, 105) : C(46, 46, 56));

    FillRoundRect(g, x, y, w, h, 3.0f, trackFill, trackBorder, 1.0f);

    float knobX = on ? (x + w - 16.0f) : (x + 3.0f);
    float knobY = y + 3.0f;
    Gdiplus::Color knobCol = on ? C(250, 250, 252) : C(140, 140, 152);
    Gdiplus::SolidBrush knobBr(knobCol);
    g.FillRectangle(&knobBr, knobX, knobY, 13.0f, 14.0f);
}

void PaintMainWindow(HWND hwnd, AppState& app) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT client{};
    GetClientRect(hwnd, &client);

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, client.right, client.bottom);
    HGDIOBJ oldBmp = SelectObject(memDc, memBmp);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        app.hitBoxes.clear();

        // Matte Carbon Black Background
        Gdiplus::SolidBrush bgBr(C(10, 10, 12));
        g.FillRectangle(&bgBr, 0, 0, client.right, client.bottom);

        // Top Redline pinstripe
        Gdiplus::SolidBrush redBrush(C(218, 28, 44));
        g.FillRectangle(&redBrush, 0.0f, 0.0f, static_cast<float>(client.right), 2.0f);

        Gdiplus::SolidBrush textPrimary(C(242, 242, 246));
        Gdiplus::SolidBrush textMuted(C(132, 132, 144));
        Gdiplus::StringFormat fmtLeft;
        fmtLeft.SetAlignment(Gdiplus::StringAlignmentNear);
        fmtLeft.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        Gdiplus::StringFormat fmtRight;
        fmtRight.SetAlignment(Gdiplus::StringAlignmentFar);
        fmtRight.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        // --- Header (y = 18..48) ---
        Gdiplus::Font fontHeader(L"Segoe UI", 11.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        g.DrawString(L"TIMER RESOLUTION", -1, &fontHeader,
                     Gdiplus::RectF(22.0f, 18.0f, 220.0f, 24.0f), &fmtLeft, &textPrimary);

        bool active = app.timer.IsActive();
        Gdiplus::Font fontTag(L"Segoe UI", 8.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        Gdiplus::SolidBrush tagCol(active ? C(225, 38, 54) : C(110, 110, 122));
        g.DrawString(active ? L"● ACTIVE" : L"○ DEFAULT", -1, &fontTag,
                     Gdiplus::RectF(290.0f, 18.0f, 108.0f, 24.0f), &fmtRight, &tagCol);

        // --- Panel 1: Readout (y = 54..166) ---
        FillRoundRect(g, 22.0f, 54.0f, 376.0f, 112.0f, 4.0f, C(16, 16, 20), C(32, 32, 38));
        // Redline left accent bar when active
        if (active) {
            g.FillRectangle(&redBrush, 22.0f, 54.0f, 3.0f, 112.0f);
        }

        std::wstring curText = app.info.queryOk
                                   ? TimerController::FormatMs(app.info.currentResolution100ns)
                                   : L"N/A";
        Gdiplus::Font fontHero(L"Segoe UI", 25.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        g.DrawString(curText.c_str(), -1, &fontHero,
                     Gdiplus::RectF(36.0f, 64.0f, 240.0f, 42.0f), &fmtLeft, &textPrimary);

        if (app.info.queryOk && app.info.currentResolution100ns > 0) {
            double hz = 10000000.0 / static_cast<double>(app.info.currentResolution100ns);
            wchar_t hzBuf[32];
            swprintf(hzBuf, 32, L"%.0f Hz", hz);
            Gdiplus::Font fontHz(L"Segoe UI", 10.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
            g.DrawString(hzBuf, -1, &fontHz,
                         Gdiplus::RectF(286.0f, 70.0f, 96.0f, 30.0f), &fmtRight, &textMuted);
        }

        Gdiplus::Pen divPen(C(30, 30, 36), 1.0f);
        g.DrawLine(&divPen, 36.0f, 116.0f, 384.0f, 116.0f);

        Gdiplus::Font fontStatLbl(L"Segoe UI", 7.3f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        Gdiplus::Font fontStatVal(L"Segoe UI Semibold", 9.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);

        std::wstring maxStr = app.info.queryOk ? TimerController::FormatMs(app.info.maxResolution100ns) : L"-";
        std::wstring minStr = app.info.queryOk ? TimerController::FormatMs(app.info.minResolution100ns) : L"-";

        g.DrawString(L"BEST", -1, &fontStatLbl,
                     Gdiplus::RectF(36.0f, 124.0f, 90.0f, 13.0f), &fmtLeft, &textMuted);
        g.DrawString(maxStr.c_str(), -1, &fontStatVal,
                     Gdiplus::RectF(36.0f, 138.0f, 90.0f, 18.0f), &fmtLeft, &textPrimary);

        g.DrawString(L"DEFAULT", -1, &fontStatLbl,
                     Gdiplus::RectF(140.0f, 124.0f, 96.0f, 13.0f), &fmtLeft, &textMuted);
        g.DrawString(minStr.c_str(), -1, &fontStatVal,
                     Gdiplus::RectF(140.0f, 138.0f, 96.0f, 18.0f), &fmtLeft, &textPrimary);

        g.DrawString(L"SLEEP(1)", -1, &fontStatLbl,
                     Gdiplus::RectF(248.0f, 124.0f, 75.0f, 13.0f), &fmtLeft, &textMuted);
        wchar_t sleepVal[32];
        if (app.lastSleepMs > 0.0) {
            swprintf(sleepVal, 32, L"%.2f ms", app.lastSleepMs);
        } else {
            wcscpy_s(sleepVal, L"-");
        }
        g.DrawString(sleepVal, -1, &fontStatVal,
                     Gdiplus::RectF(248.0f, 138.0f, 75.0f, 18.0f), &fmtLeft, &textPrimary);

        DrawButton(g, app, ID_BTN_MEASURE, 330.0f, 128.0f, 54.0f, 26.0f, L"Test", false, true);

        // --- Panel 2: Actions (y = 178..276) ---
        FillRoundRect(g, 22.0f, 178.0f, 376.0f, 98.0f, 4.0f, C(16, 16, 20), C(32, 32, 38));

        DrawButton(g, app, ID_BTN_MAX, 36.0f, 192.0f, 148.0f, 32.0f, L"Maximum", true, false);
        DrawButton(g, app, ID_BTN_1MS, 194.0f, 192.0f, 90.0f, 32.0f, L"1.0 ms", false, false);
        DrawButton(g, app, ID_BTN_DEFAULT, 294.0f, 192.0f, 90.0f, 32.0f, L"Default", false, false);

        Gdiplus::Font fontBody(L"Segoe UI", 8.8f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        g.DrawString(L"Custom (ms)", -1, &fontBody,
                     Gdiplus::RectF(36.0f, 234.0f, 88.0f, 28.0f), &fmtLeft, &textMuted);

        FillRoundRect(g, 132.0f, 234.0f, 152.0f, 28.0f, 3.0f, C(22, 22, 27), C(38, 38, 46));
        g.DrawString(L"ms", -1, &fontBody,
                     Gdiplus::RectF(252.0f, 234.0f, 26.0f, 28.0f), &fmtRight, &textMuted);

        DrawButton(g, app, ID_BTN_APPLY_CUSTOM, 294.0f, 234.0f, 90.0f, 28.0f, L"Apply", false, false);

        // --- Panel 3: System (y = 288..384) ---
        FillRoundRect(g, 22.0f, 288.0f, 376.0f, 96.0f, 4.0f, C(16, 16, 20), C(32, 32, 38));

        Gdiplus::Font fontRowTitle(L"Segoe UI Semibold", 9.2f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
        Gdiplus::Font fontRowSub(L"Segoe UI", 7.8f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);

        g.DrawString(L"Start with Windows", -1, &fontRowTitle,
                     Gdiplus::RectF(36.0f, 298.0f, 240.0f, 17.0f), &fmtLeft, &textPrimary);
        g.DrawString(L"Minimized to tray & active", -1, &fontRowSub,
                     Gdiplus::RectF(36.0f, 315.0f, 260.0f, 14.0f), &fmtLeft, &textMuted);
        DrawToggleSwitch(g, app, ID_TOGGLE_AUTOSTART, 346.0f, 304.0f, app.autoStartEnabled);

        g.DrawLine(&divPen, 36.0f, 336.0f, 384.0f, 336.0f);

        g.DrawString(L"Win11 Global Mode", -1, &fontRowTitle,
                     Gdiplus::RectF(36.0f, 344.0f, 240.0f, 17.0f), &fmtLeft, &textPrimary);
        g.DrawString(app.globalEnabled
                         ? L"Global (all processes)"
                         : L"Per-process only (enable + reboot)",
                     -1, &fontRowSub,
                     Gdiplus::RectF(36.0f, 361.0f, 280.0f, 14.0f), &fmtLeft, &textMuted);
        DrawToggleSwitch(g, app, ID_TOGGLE_GLOBAL, 346.0f, 350.0f, app.globalEnabled);

        // --- Footer (y = 398..430) ---
        const wchar_t* note = app.statusNote.empty()
                                  ? L"Minimize -> tray  •  Close -> default"
                                  : app.statusNote.c_str();
        g.DrawString(note, -1, &fontRowSub,
                     Gdiplus::RectF(22.0f, 402.0f, 256.0f, 24.0f), &fmtLeft, &textMuted);

        DrawButton(g, app, ID_BTN_TRAY, 290.0f, 400.0f, 108.0f, 26.0f, L"Hide to Tray", false, true);
    }

    BitBlt(hdc, 0, 0, client.right, client.bottom, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDc);

    EndPaint(hwnd, &ps);
}

int HitTestButton(const AppState& app, POINT pt) {
    for (const auto& hb : app.hitBoxes) {
        if (PtInRect(&hb.rc, pt)) {
            return hb.id;
        }
    }
    return ID_NONE;
}

void HandleButtonAction(HWND hwnd, AppState& app, int id) {
    switch (id) {
    case ID_BTN_MAX:
    case ID_TRAY_MAX:
        ApplyMaximum(app);
        break;

    case ID_BTN_1MS:
    case ID_TRAY_1MS:
        ApplyCustomMs(app, 1.0);
        break;

    case ID_BTN_DEFAULT:
    case ID_TRAY_DEFAULT:
        RestoreDefaultRes(app);
        break;

    case ID_BTN_APPLY_CUSTOM: {
        wchar_t buf[64]{};
        GetWindowTextW(app.editCustom, buf, 64);
        for (wchar_t* p = buf; *p; ++p) {
            if (*p == L',') *p = L'.';
        }
        double val = wcstod(buf, nullptr);
        ApplyCustomMs(app, val);
        break;
    }

    case ID_BTN_MEASURE:
        app.lastSleepMs = TimerController::MeasureSleep1Ms();
        app.statusNote = L"Measured Sleep(1) latency.";
        InvalidateRect(hwnd, nullptr, FALSE);
        break;

    case ID_TOGGLE_AUTOSTART: {
        bool target = !app.autoStartEnabled;
        if (TimerController::SetAutoStartEnabled(target)) {
            app.autoStartEnabled = target;
            app.statusNote = target
                                 ? L"Auto-start enabled in Windows Registry."
                                 : L"Auto-start removed.";
        } else {
            app.statusNote = L"Could not update startup registry.";
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    }

    case ID_TOGGLE_GLOBAL: {
        bool target = !app.globalEnabled;
        if (TimerController::SetGlobalTimerRequestsElevated(target, hwnd)) {
            app.statusNote = target
                                 ? L"Global mode enabled (reboot PC to take effect)."
                                 : L"Global mode disabled (reboot PC to take effect).";
        } else {
            app.statusNote = L"Elevation cancelled or failed.";
        }
        RefreshState(app);
        break;
    }

    case ID_BTN_TRAY:
        HideToTray(app);
        break;

    case ID_TRAY_SHOW:
        ShowMainWindow(app);
        break;

    case ID_TRAY_EXIT:
        DestroyWindow(hwnd);
        break;
    }
}

void ShowTrayContextMenu(HWND hwnd, const AppState& app) {
    POINT pt{};
    GetCursorPos(&pt);

    HMENU menu = CreatePopupMenu();
    std::wstring maxLabel = L"Set Maximum";
    if (app.info.queryOk) {
        maxLabel += L" (" + TimerController::FormatMs(app.info.maxResolution100ns) + L")";
    }
    AppendMenuW(menu, MF_STRING, ID_TRAY_MAX, maxLabel.c_str());
    AppendMenuW(menu, MF_STRING, ID_TRAY_1MS, L"Set 1.0000 ms");
    AppendMenuW(menu, MF_STRING, ID_TRAY_DEFAULT, L"Restore Default");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_SHOW, L"Show Window");
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Exit");

    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LEFTALIGN,
                   pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState* app = g_app;

    switch (msg) {
    case WM_CREATE: {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */,
                              &dark, sizeof(dark));

        app->hwnd = hwnd;
        app->fontEdit = CreateFontW(16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        app->brEditBg = CreateSolidBrush(RGB(22, 22, 27));

        app->iconActive = CreateStatusIcon(RGB(218, 28, 44));
        app->iconIdle = CreateStatusIcon(RGB(110, 110, 122));
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(app->iconActive));
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(app->iconActive));

        // Borderless edit nestled inside our input box (132, 234, 152x28)
        app->editCustom = CreateWindowW(
            L"EDIT", L"0.500",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_CENTER,
            140, 239, 108, 18, hwnd, reinterpret_cast<HMENU>(ID_EDIT_CUSTOM), nullptr, nullptr);
        SendMessageW(app->editCustom, WM_SETFONT, reinterpret_cast<WPARAM>(app->fontEdit), TRUE);

        app->nid.cbSize = sizeof(NOTIFYICONDATAW);
        app->nid.hWnd = hwnd;
        app->nid.uID = kTrayIconId;
        app->nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        app->nid.uCallbackMessage = kWmTrayIcon;
        app->nid.hIcon = app->iconIdle;
        wcscpy_s(app->nid.szTip, L"Timer Resolution");
        app->trayAdded = (Shell_NotifyIconW(NIM_ADD, &app->nid) == TRUE);

        app->lastSleepMs = TimerController::MeasureSleep1Ms();
        SetTimer(hwnd, kTimerRefreshId, 1000, nullptr);
        RefreshState(*app);
        return 0;
    }

    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, RGB(242, 242, 246));
        SetBkColor(hdc, RGB(22, 22, 27));
        return reinterpret_cast<LRESULT>(app->brEditBg);
    }

    case WM_SETCURSOR: {
        if (LOWORD(lParam) == HTCLIENT && app->hoverId != ID_NONE) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    }

    case WM_MOUSEMOVE: {
        if (!app->trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            app->trackingMouse = true;
        }
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        int hit = HitTestButton(*app, pt);
        if (hit != app->hoverId) {
            app->hoverId = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        app->trackingMouse = false;
        if (app->hoverId != ID_NONE || app->pressedId != ID_NONE) {
            app->hoverId = ID_NONE;
            app->pressedId = ID_NONE;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        int hit = HitTestButton(*app, pt);
        if (hit != ID_NONE) {
            app->pressedId = hit;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        if (app->pressedId != ID_NONE) {
            ReleaseCapture();
            POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            int hit = HitTestButton(*app, pt);
            int target = app->pressedId;
            app->pressedId = ID_NONE;
            InvalidateRect(hwnd, nullptr, FALSE);
            if (hit == target) {
                HandleButtonAction(hwnd, *app, target);
            }
        }
        return 0;
    }

    case WM_COMMAND:
        HandleButtonAction(hwnd, *app, LOWORD(wParam));
        return 0;

    case WM_TIMER:
        if (wParam == kTimerRefreshId) {
            RefreshState(*app);
        }
        return 0;

    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {
            HideToTray(*app);
            return 0;
        }
        break;

    case kWmTrayIcon:
        if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
            if (IsWindowVisible(hwnd)) {
                HideToTray(*app);
            } else {
                ShowMainWindow(*app);
            }
        } else if (lParam == WM_RBUTTONUP) {
            ShowTrayContextMenu(hwnd, *app);
        }
        return 0;

    case kWmShowExisting:
        ShowMainWindow(*app);
        return 0;

    case WM_PAINT:
        PaintMainWindow(hwnd, *app);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, kTimerRefreshId);
        if (app->trayAdded) {
            Shell_NotifyIconW(NIM_DELETE, &app->nid);
            app->trayAdded = false;
        }
        app->timer.RestoreDefault();

        DeleteObject(app->fontEdit);
        DeleteObject(app->brEditBg);
        DestroyIcon(app->iconActive);
        DestroyIcon(app->iconIdle);

        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(kWindowClass, nullptr);
        if (existing) {
            PostMessageW(existing, kWmShowExisting, 0, 0);
        }
        CloseHandle(hMutex);
        return 0;
    }

    SetProcessDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    Gdiplus::GdiplusStartupInput gdiplusInput;
    ULONG_PTR gdiplusToken = 0;
    Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusInput, nullptr);

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    AppState app;
    g_app = &app;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kWindowClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(10, 10, 12));
    RegisterClassExW(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT winRc{0, 0, kClientW, kClientH};
    AdjustWindowRectEx(&winRc, style, FALSE, 0);
    int kWidth = winRc.right - winRc.left;
    int kHeight = winRc.bottom - winRc.top;
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int posX = std::max(0, (screenW - kWidth) / 2);
    int posY = std::max(0, (screenH - kHeight) / 2);

    HWND hwnd = CreateWindowExW(
        0, kWindowClass, kAppTitle, style,
        posX, posY, kWidth, kHeight,
        nullptr, nullptr, hInstance, nullptr);

    if (!hwnd) {
        Gdiplus::GdiplusShutdown(gdiplusToken);
        CoUninitialize();
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool startMinimized = false;
    bool autoApplyMax = false;
    double customResMs = -1.0;

    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (wcscmp(argv[i], L"--minimized") == 0) {
                startMinimized = true;
            } else if (wcscmp(argv[i], L"--apply") == 0) {
                autoApplyMax = true;
            } else if (wcscmp(argv[i], L"--res") == 0 && i + 1 < argc) {
                customResMs = wcstod(argv[++i], nullptr);
            }
        }
        LocalFree(argv);
    }

    if (customResMs > 0.0) {
        ApplyCustomMs(app, customResMs);
    } else if (autoApplyMax) {
        ApplyMaximum(app);
    }

    if (startMinimized) {
        ShowWindow(hwnd, SW_HIDE);
    } else {
        ShowWindow(hwnd, nCmdShow);
        UpdateWindow(hwnd);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Gdiplus::GdiplusShutdown(gdiplusToken);
    if (hMutex) {
        CloseHandle(hMutex);
    }
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}
