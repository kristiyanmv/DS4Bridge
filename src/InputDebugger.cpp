#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "InputDebugger.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {

constexpr wchar_t kDbgClassName[] = L"DS4BridgeInputDebuggerWnd";
constexpr UINT_PTR kTimerIdRefresh = 1;
constexpr int kCtrlCombo = 101;
constexpr int kCtrlBtnPing = 102;
constexpr int kCtrlBtnCopy = 103;

struct DebuggerState {
    HWND hwnd = nullptr;
    HWND combo = nullptr;
    HWND btnPing = nullptr;
    HWND btnCopy = nullptr;
    HFONT uiFont = nullptr;
    HFONT boldFont = nullptr;
    HFONT monoFont = nullptr;
    std::wstring selectedKey;
    std::vector<std::wstring> comboKeys;
    Ds4DebugSnapshotProvider provider;
    Ds4DebugPingFn pingFn;
};

DebuggerState g_Dbg;
bool g_ClassRegistered = false;

int16_t ReadS16LE(const uint8_t* p) {
    return static_cast<int16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}

void DrawPanel(HDC dc, const RECT& rc, const wchar_t* title, HFONT boldFont) {
    HBRUSH bg = CreateSolidBrush(RGB(28, 32, 40));
    HPEN border = CreatePen(PS_SOLID, 1, RGB(58, 66, 82));
    HGDIOBJ oldB = SelectObject(dc, bg);
    HGDIOBJ oldP = SelectObject(dc, border);
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, 8, 8);
    SelectObject(dc, oldB);
    SelectObject(dc, oldP);
    DeleteObject(bg);
    DeleteObject(border);

    if (title && *title) {
        HGDIOBJ oldF = SelectObject(dc, boldFont);
        SetTextColor(dc, RGB(165, 195, 235));
        RECT tr{ rc.left + 10, rc.top + 6, rc.right - 10, rc.top + 24 };
        DrawTextW(dc, title, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, oldF);
    }
}

void DrawStick(HDC dc, int cx, int cy, int radius, uint8_t rawX, uint8_t rawY, bool clicked, const wchar_t* label, HFONT uiFont) {
    HBRUSH bg = CreateSolidBrush(RGB(20, 23, 30));
    HPEN ring = CreatePen(PS_SOLID, clicked ? 2 : 1, clicked ? RGB(80, 210, 255) : RGB(80, 92, 114));
    HPEN axis = CreatePen(PS_DOT, 1, RGB(54, 62, 78));
    HGDIOBJ oldB = SelectObject(dc, bg);
    HGDIOBJ oldP = SelectObject(dc, ring);
    Ellipse(dc, cx - radius, cy - radius, cx + radius, cy + radius);

    SelectObject(dc, axis);
    MoveToEx(dc, cx - radius + 4, cy, nullptr);
    LineTo(dc, cx + radius - 4, cy);
    MoveToEx(dc, cx, cy - radius + 4, nullptr);
    LineTo(dc, cx, cy + radius - 4);

    // Deadzone guide (~8%)
    int dz = (radius * 8) / 100;
    SelectObject(dc, GetStockObject(NULL_BRUSH));
    Ellipse(dc, cx - dz, cy - dz, cx + dz, cy + dz);

    double nx = (static_cast<double>(rawX) - 128.0) / 128.0;
    double ny = (static_cast<double>(rawY) - 128.0) / 128.0;
    int px = cx + static_cast<int>(nx * static_cast<double>(radius - 6));
    int py = cy + static_cast<int>(ny * static_cast<double>(radius - 6));

    HPEN vecPen = CreatePen(PS_SOLID, 2, RGB(100, 185, 255));
    SelectObject(dc, vecPen);
    MoveToEx(dc, cx, cy, nullptr);
    LineTo(dc, px, py);

    HBRUSH dotBrush = CreateSolidBrush(clicked ? RGB(255, 215, 90) : RGB(90, 200, 255));
    SelectObject(dc, dotBrush);
    Ellipse(dc, px - 6, py - 6, px + 6, py + 6);

    SelectObject(dc, oldB);
    SelectObject(dc, oldP);
    DeleteObject(bg);
    DeleteObject(ring);
    DeleteObject(axis);
    DeleteObject(vecPen);
    DeleteObject(dotBrush);

    wchar_t buf[64];
    swprintf_s(buf, L"%s: (%u, %u)%s", label, rawX, rawY, clicked ? L" [CLICK]" : L"");
    HGDIOBJ oldF = SelectObject(dc, uiFont);
    SetTextColor(dc, RGB(215, 224, 236));
    RECT tr{ cx - radius - 10, cy + radius + 5, cx + radius + 10, cy + radius + 23 };
    DrawTextW(dc, buf, -1, &tr, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldF);
}

void DrawButtonChip(HDC dc, const RECT& rc, const wchar_t* label, bool active, COLORREF activeColor, HFONT uiFont) {
    COLORREF fill = active ? activeColor : RGB(38, 43, 54);
    COLORREF edge = active ? RGB(230, 240, 255) : RGB(70, 78, 96);
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, edge);
    HGDIOBJ oldB = SelectObject(dc, br);
    HGDIOBJ oldP = SelectObject(dc, pen);
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, 6, 6);
    SelectObject(dc, oldB);
    SelectObject(dc, oldP);
    DeleteObject(br);
    DeleteObject(pen);

    HGDIOBJ oldF = SelectObject(dc, uiFont);
    SetTextColor(dc, active ? RGB(15, 18, 24) : RGB(180, 190, 205));
    RECT tr = rc;
    DrawTextW(dc, label, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldF);
}

void DrawTriggerBar(HDC dc, const RECT& rc, const wchar_t* name, uint8_t val, bool digitalPressed, HFONT uiFont) {
    HBRUSH bg = CreateSolidBrush(RGB(20, 23, 30));
    HPEN pen = CreatePen(PS_SOLID, 1, digitalPressed ? RGB(110, 220, 255) : RGB(70, 78, 96));
    HGDIOBJ oldB = SelectObject(dc, bg);
    HGDIOBJ oldP = SelectObject(dc, pen);
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, 4, 4);

    int innerW = (rc.right - rc.left) - 4;
    int fillW = (innerW * static_cast<int>(val)) / 255;
    if (fillW > 0) {
        HBRUSH fillBr = CreateSolidBrush(RGB(75, 185, 255));
        RECT fillRc{ rc.left + 2, rc.top + 2, rc.left + 2 + fillW, rc.bottom - 2 };
        FillRect(dc, &fillRc, fillBr);
        DeleteObject(fillBr);
    }

    SelectObject(dc, oldB);
    SelectObject(dc, oldP);
    DeleteObject(bg);
    DeleteObject(pen);

    wchar_t buf[48];
    swprintf_s(buf, L"%s: %3u", name, val);
    HGDIOBJ oldF = SelectObject(dc, uiFont);
    SetTextColor(dc, RGB(230, 236, 244));
    RECT tr{ rc.left + 6, rc.top, rc.right - 6, rc.bottom };
    DrawTextW(dc, buf, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldF);
}

void DrawImuBar(HDC dc, int x, int y, int w, int h, const wchar_t* label, int16_t val, HFONT monoFont) {
    wchar_t text[48];
    swprintf_s(text, L"%-7s %+6d", label, static_cast<int>(val));
    HGDIOBJ oldF = SelectObject(dc, monoFont);
    SetTextColor(dc, RGB(210, 220, 232));
    RECT tr{ x, y, x + 125, y + h };
    DrawTextW(dc, text, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldF);

    int bx = x + 130;
    int bw = w - 130;
    RECT bar{ bx, y + 3, bx + bw, y + h - 3 };
    HBRUSH bg = CreateSolidBrush(RGB(20, 23, 30));
    FillRect(dc, &bar, bg);
    DeleteObject(bg);

    int mid = bx + bw / 2;
    double norm = static_cast<double>(val) / 16384.0;
    if (norm > 1.0) norm = 1.0;
    if (norm < -1.0) norm = -1.0;
    int px = mid + static_cast<int>(norm * static_cast<double>(bw / 2 - 2));

    RECT fillRc{ (px < mid) ? px : mid, bar.top + 1, (px > mid) ? px : mid, bar.bottom - 1 };
    HBRUSH fillBr = CreateSolidBrush((val >= 0) ? RGB(95, 200, 155) : RGB(240, 145, 95));
    FillRect(dc, &fillRc, fillBr);
    DeleteObject(fillBr);

    HPEN midPen = CreatePen(PS_SOLID, 1, RGB(90, 100, 118));
    HGDIOBJ oldP = SelectObject(dc, midPen);
    MoveToEx(dc, mid, bar.top, nullptr);
    LineTo(dc, mid, bar.bottom);
    SelectObject(dc, oldP);
    DeleteObject(midPen);
}

std::wstring BuildCopyText(const Ds4DebugSessionEntry* active) {
    if (!active || !active->snapshot.valid) {
        return L"No DualShock 4 controller connected.";
    }
    const uint8_t* u = active->snapshot.usbReport;
    int dpad = u[5] & 0x0F;
    bool sq = (u[5] & 0x10) != 0;
    bool cr = (u[5] & 0x20) != 0;
    bool ci = (u[5] & 0x40) != 0;
    bool tr = (u[5] & 0x80) != 0;
    bool l1 = (u[6] & 0x01) != 0;
    bool r1 = (u[6] & 0x02) != 0;
    bool sh = (u[6] & 0x10) != 0;
    bool op = (u[6] & 0x20) != 0;
    bool l3 = (u[6] & 0x40) != 0;
    bool r3 = (u[6] & 0x80) != 0;
    bool ps = (u[7] & 0x01) != 0;
    bool tp = (u[7] & 0x02) != 0;

    bool t0Active = (u[35] & 0x80) == 0;
    uint16_t t0x = static_cast<uint16_t>(u[36]) | (static_cast<uint16_t>(u[37] & 0x0Fu) << 8);
    uint16_t t0y = (static_cast<uint16_t>(u[38]) << 4) | static_cast<uint16_t>(u[37] >> 4);
    bool t1Active = (u[39] & 0x80) == 0;
    uint16_t t1x = static_cast<uint16_t>(u[40]) | (static_cast<uint16_t>(u[41] & 0x0Fu) << 8);
    uint16_t t1y = (static_cast<uint16_t>(u[42]) << 4) | static_cast<uint16_t>(u[41] >> 4);

    wchar_t buf[2048];
    int pos = swprintf_s(
        buf,
        L"Controller: %s\r\nPackets: %llu | Battery: %d%%%s | Jack: %s | Jitter: %.2f ms\r\n"
        L"Sticks: L(%u, %u) R(%u, %u) | Triggers: L2=%u R2=%u\r\n"
        L"DPad=%d | Cross=%d Circle=%d Square=%d Triangle=%d | L1=%d R1=%d L3=%d R3=%d Share=%d Opt=%d PS=%d TPad=%d\r\n"
        L"Touch0=%s (%u,%u) | Touch1=%s (%u,%u)\r\n"
        L"Gyro=(%d, %d, %d) | Accel=(%d, %d, %d)\r\nUSB 0x01 Hex:",
        active->displayName.c_str(),
        static_cast<unsigned long long>(active->snapshot.packetCount),
        active->snapshot.batteryPct,
        active->snapshot.charging ? L" (Charging)" : L"",
        active->snapshot.jackPlugged ? L"Plugged" : L"Unplugged",
        (active->snapshot.jitterHundredthsMs >= 0) ? (active->snapshot.jitterHundredthsMs / 100.0) : 0.0,
        u[1], u[2], u[3], u[4], u[8], u[9],
        dpad, cr ? 1 : 0, ci ? 1 : 0, sq ? 1 : 0, tr ? 1 : 0,
        l1 ? 1 : 0, r1 ? 1 : 0, l3 ? 1 : 0, r3 ? 1 : 0,
        sh ? 1 : 0, op ? 1 : 0, ps ? 1 : 0, tp ? 1 : 0,
        t0Active ? L"Down" : L"Up", t0x, t0y,
        t1Active ? L"Down" : L"Up", t1x, t1y,
        ReadS16LE(u + 13), ReadS16LE(u + 15), ReadS16LE(u + 17),
        ReadS16LE(u + 19), ReadS16LE(u + 21), ReadS16LE(u + 23));

    std::wstring out = (pos > 0) ? buf : L"";
    for (int i = 0; i < 64; ++i) {
        wchar_t hx[8];
        swprintf_s(hx, L"%s%02X", ((i % 16) == 0) ? L"\r\n" : L" ", u[i]);
        out += hx;
    }
    return out;
}

void SyncControllerCombo(const std::vector<Ds4DebugSessionEntry>& entries) {
    if (!g_Dbg.combo) {
        return;
    }

    bool changed = (entries.size() != g_Dbg.comboKeys.size());
    if (!changed) {
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].key != g_Dbg.comboKeys[i]) {
                changed = true;
                break;
            }
        }
    }

    if (!changed) {
        return;
    }

    g_Dbg.comboKeys.clear();
    SendMessageW(g_Dbg.combo, CB_RESETCONTENT, 0, 0);
    int selectIdx = 0;
    for (size_t i = 0; i < entries.size(); ++i) {
        g_Dbg.comboKeys.push_back(entries[i].key);
        SendMessageW(g_Dbg.combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entries[i].displayName.c_str()));
        if (!g_Dbg.selectedKey.empty() && entries[i].key == g_Dbg.selectedKey) {
            selectIdx = static_cast<int>(i);
        }
    }
    if (!entries.empty()) {
        SendMessageW(g_Dbg.combo, CB_SETCURSEL, static_cast<WPARAM>(selectIdx), 0);
        g_Dbg.selectedKey = entries[selectIdx].key;
    } else {
        SendMessageW(g_Dbg.combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"(No DS4 controller connected)"));
        SendMessageW(g_Dbg.combo, CB_SETCURSEL, 0, 0);
        g_Dbg.selectedKey.clear();
    }
}

const Ds4DebugSessionEntry* FindSelectedEntry(const std::vector<Ds4DebugSessionEntry>& entries) {
    if (entries.empty()) {
        return nullptr;
    }
    for (const auto& e : entries) {
        if (e.key == g_Dbg.selectedKey) {
            return &e;
        }
    }
    return &entries[0];
}

void PaintDebugger(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC paintDc = BeginPaint(hwnd, &ps);
    RECT client{};
    GetClientRect(hwnd, &client);
    int w = std::max(1, static_cast<int>(client.right - client.left));
    int h = std::max(1, static_cast<int>(client.bottom - client.top));

    HDC dc = CreateCompatibleDC(paintDc);
    HBITMAP bmp = CreateCompatibleBitmap(paintDc, w, h);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);

    SetBkMode(dc, TRANSPARENT);
    HBRUSH bg = CreateSolidBrush(RGB(18, 21, 27));
    FillRect(dc, &client, bg);
    DeleteObject(bg);

    std::vector<Ds4DebugSessionEntry> entries = g_Dbg.provider ? g_Dbg.provider() : std::vector<Ds4DebugSessionEntry>{};
    SyncControllerCombo(entries);
    const Ds4DebugSessionEntry* active = FindSelectedEntry(entries);

    if (!active || !active->snapshot.valid) {
        HGDIOBJ oldF = SelectObject(dc, g_Dbg.boldFont);
        SetTextColor(dc, RGB(170, 180, 196));
        RECT msgRc{ 20, 90, w - 20, 220 };
        DrawTextW(
            dc,
            L"Waiting for a connected Bluetooth DualShock 4 controller...\n\n"
            L"Connect a paired controller and DS4Bridge will stream all inputs, touchpad, gyro/accel, battery, and jack telemetry live here.",
            -1, &msgRc, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, oldF);

        BitBlt(paintDc, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(dc);
        EndPaint(hwnd, &ps);
        return;
    }

    const Ds4DebugSnapshot& snap = active->snapshot;
    const uint8_t* u = snap.usbReport;

    // Top telemetry strip
    wchar_t statusLine[256];
    wchar_t jitText[32];
    if (snap.jitterHundredthsMs >= 0) {
        swprintf_s(jitText, L"%.2f ms", static_cast<double>(snap.jitterHundredthsMs) / 100.0);
    } else {
        wcscpy_s(jitText, L"--");
    }
    swprintf_s(
        statusLine,
        L"Packets: %llu   |   Battery: %d%%%s   |   3.5mm Jack: %s   |   BT Jitter: %s   |   Audio: %s",
        static_cast<unsigned long long>(snap.packetCount),
        snap.batteryPct,
        snap.charging ? L" (Charging)" : L"",
        snap.jackPlugged ? L"Plugged" : L"Unplugged",
        jitText,
        snap.audioArmed ? L"Streaming" : L"Idle");
    HGDIOBJ oldF = SelectObject(dc, g_Dbg.uiFont);
    SetTextColor(dc, RGB(170, 225, 190));
    RECT topInfo{ 14, 46, w - 14, 66 };
    DrawTextW(dc, statusLine, -1, &topInfo, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldF);

    // Panel 1: Sticks & Triggers
    RECT pSticks{ 12, 72, 272, 345 };
    DrawPanel(dc, pSticks, L"Analog Sticks & Triggers", g_Dbg.boldFont);
    DrawStick(dc, 82, 148, 46, u[1], u[2], (u[6] & 0x40) != 0, L"L", g_Dbg.uiFont);
    DrawStick(dc, 202, 148, 46, u[3], u[4], (u[6] & 0x80) != 0, L"R", g_Dbg.uiFont);
    DrawTriggerBar(dc, RECT{ 24, 232, 138, 256 }, L"L2", u[8], (u[6] & 0x04) != 0, g_Dbg.uiFont);
    DrawTriggerBar(dc, RECT{ 146, 232, 260, 256 }, L"R2", u[9], (u[6] & 0x08) != 0, g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 24, 266, 138, 292 }, L"L1", (u[6] & 0x01) != 0, RGB(105, 195, 255), g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 146, 266, 260, 292 }, L"R1", (u[6] & 0x02) != 0, RGB(105, 195, 255), g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 24, 300, 138, 326 }, L"L3", (u[6] & 0x40) != 0, RGB(255, 210, 95), g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 146, 300, 260, 326 }, L"R3", (u[6] & 0x80) != 0, RGB(255, 210, 95), g_Dbg.uiFont);

    // Panel 2: D-Pad, Face & System Buttons
    RECT pBtns{ 282, 72, 522, 268 };
    DrawPanel(dc, pBtns, L"D-Pad & Buttons", g_Dbg.boldFont);
    int dpad = u[5] & 0x0F;
    bool dUp = (dpad == 0 || dpad == 1 || dpad == 7);
    bool dRight = (dpad == 1 || dpad == 2 || dpad == 3);
    bool dDown = (dpad == 3 || dpad == 4 || dpad == 5);
    bool dLeft = (dpad == 5 || dpad == 6 || dpad == 7);
    DrawButtonChip(dc, RECT{ 326, 102, 358, 128 }, L"UP", dUp, RGB(125, 220, 255), g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 294, 132, 326, 158 }, L"LT", dLeft, RGB(125, 220, 255), g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 358, 132, 390, 158 }, L"RT", dRight, RGB(125, 220, 255), g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 326, 162, 358, 188 }, L"DN", dDown, RGB(125, 220, 255), g_Dbg.uiFont);

    DrawButtonChip(dc, RECT{ 442, 102, 474, 128 }, L"^", (u[5] & 0x80) != 0, RGB(95, 225, 165), g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 410, 132, 442, 158 }, L"[]", (u[5] & 0x10) != 0, RGB(240, 130, 195), g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 474, 132, 506, 158 }, L"O", (u[5] & 0x40) != 0, RGB(255, 115, 115), g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 442, 162, 474, 188 }, L"X", (u[5] & 0x20) != 0, RGB(115, 175, 255), g_Dbg.uiFont);

    DrawButtonChip(dc, RECT{ 294, 200, 356, 226 }, L"SHARE", (u[6] & 0x10) != 0, RGB(220, 225, 235), g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 364, 200, 434, 226 }, L"PS", (u[7] & 0x01) != 0, RGB(110, 190, 255), g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 442, 200, 510, 226 }, L"OPTIONS", (u[6] & 0x20) != 0, RGB(220, 225, 235), g_Dbg.uiFont);
    DrawButtonChip(dc, RECT{ 344, 232, 454, 258 }, L"TOUCHPAD CLICK", (u[7] & 0x02) != 0, RGB(255, 210, 95), g_Dbg.uiFont);

    // Panel 3: 2-Finger Touchpad
    RECT pPad{ 282, 276, 522, 418 };
    DrawPanel(dc, pPad, L"Touchpad (1920 x 943)", g_Dbg.boldFont);
    RECT padBox{ 296, 302, 508, 404 };
    HBRUSH padBg = CreateSolidBrush(RGB(14, 17, 22));
    HPEN padPen = CreatePen(PS_SOLID, (u[7] & 0x02) ? 2 : 1, (u[7] & 0x02) ? RGB(255, 210, 95) : RGB(75, 84, 102));
    HGDIOBJ oldB = SelectObject(dc, padBg);
    HGDIOBJ oldP = SelectObject(dc, padPen);
    Rectangle(dc, padBox.left, padBox.top, padBox.right, padBox.bottom);
    SelectObject(dc, oldB);
    SelectObject(dc, oldP);
    DeleteObject(padBg);
    DeleteObject(padPen);

    struct TouchPt { int idx; COLORREF color; };
    TouchPt pts[2] = { { 35, RGB(90, 200, 255) }, { 39, RGB(255, 130, 215) } };
    for (int f = 0; f < 2; ++f) {
        int off = pts[f].idx;
        if ((u[off] & 0x80) == 0) {
            uint16_t tx = static_cast<uint16_t>(u[off + 1]) | (static_cast<uint16_t>(u[off + 2] & 0x0Fu) << 8);
            uint16_t ty = (static_cast<uint16_t>(u[off + 3]) << 4) | static_cast<uint16_t>(u[off + 2] >> 4);
            int px = padBox.left + (static_cast<int>(tx) * (padBox.right - padBox.left)) / 1920;
            int py = padBox.top + (static_cast<int>(ty) * (padBox.bottom - padBox.top)) / 943;
            HBRUSH fb = CreateSolidBrush(pts[f].color);
            SelectObject(dc, fb);
            Ellipse(dc, px - 6, py - 6, px + 6, py + 6);
            SelectObject(dc, oldB);
            DeleteObject(fb);

            wchar_t tbuf[32];
            swprintf_s(tbuf, L"F%d (%u,%u)", f + 1, tx, ty);
            SelectObject(dc, g_Dbg.uiFont);
            SetTextColor(dc, pts[f].color);
            RECT tr{ padBox.left + 6 + f * 102, padBox.top + 4, padBox.left + 106 + f * 102, padBox.top + 20 };
            DrawTextW(dc, tbuf, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
        }
    }

    // Panel 4: 6-Axis Motion (Gyro & Accel)
    RECT pImu{ 532, 72, w - 12, 268 };
    DrawPanel(dc, pImu, L"6-Axis Motion (Gyro & Accel)", g_Dbg.boldFont);
    int imuW = (pImu.right - pImu.left) - 22;
    DrawImuBar(dc, pImu.left + 10, 102, imuW, 22, L"Gyro X", ReadS16LE(u + 13), g_Dbg.monoFont);
    DrawImuBar(dc, pImu.left + 10, 126, imuW, 22, L"Gyro Y", ReadS16LE(u + 15), g_Dbg.monoFont);
    DrawImuBar(dc, pImu.left + 10, 150, imuW, 22, L"Gyro Z", ReadS16LE(u + 17), g_Dbg.monoFont);
    DrawImuBar(dc, pImu.left + 10, 182, imuW, 22, L"Accel X", ReadS16LE(u + 19), g_Dbg.monoFont);
    DrawImuBar(dc, pImu.left + 10, 206, imuW, 22, L"Accel Y", ReadS16LE(u + 21), g_Dbg.monoFont);
    DrawImuBar(dc, pImu.left + 10, 230, imuW, 22, L"Accel Z", ReadS16LE(u + 23), g_Dbg.monoFont);

    // Panel 5: Output State (Rumble & Lightbar)
    RECT pOut{ 532, 276, w - 12, 418 };
    DrawPanel(dc, pOut, L"Game Output (Rumble & RGB)", g_Dbg.boldFont);
    const uint8_t* lo = snap.lastOutput;
    wchar_t outTxt[192];
    swprintf_s(
        outTxt,
        L"Right Rumble (Weak): %u\nLeft Rumble (Heavy): %u\nLightbar RGB: (%u, %u, %u)\nFlash On/Off: %u / %u",
        lo[4], lo[5], lo[6], lo[7], lo[8], lo[9], lo[10]);
    SelectObject(dc, g_Dbg.monoFont);
    SetTextColor(dc, RGB(215, 225, 238));
    RECT outRc{ pOut.left + 12, 306, pOut.right - 68, 408 };
    DrawTextW(dc, outTxt, -1, &outRc, DT_LEFT | DT_NOPREFIX);

    RECT rgbBox{ pOut.right - 56, 312, pOut.right - 14, 354 };
    HBRUSH rgbBr = CreateSolidBrush(RGB(lo[6], lo[7], lo[8]));
    HPEN rgbPen = CreatePen(PS_SOLID, 1, RGB(140, 155, 180));
    SelectObject(dc, rgbBr);
    SelectObject(dc, rgbPen);
    RoundRect(dc, rgbBox.left, rgbBox.top, rgbBox.right, rgbBox.bottom, 6, 6);
    SelectObject(dc, oldB);
    SelectObject(dc, oldP);
    DeleteObject(rgbBr);
    DeleteObject(rgbPen);

    // Panel 6: Raw Translated USB 0x01 Hex (Bottom)
    RECT pHex{ 12, 426, w - 12, h - 12 };
    DrawPanel(dc, pHex, L"Translated USB Report 0x01 (64 bytes)", g_Dbg.boldFont);
    std::wstring hexRows;
    for (int row = 0; row < 4; ++row) {
        wchar_t rowHdr[16];
        swprintf_s(rowHdr, L"%02X: ", row * 16);
        hexRows += rowHdr;
        for (int col = 0; col < 16; ++col) {
            wchar_t bhex[6];
            swprintf_s(bhex, L"%02X ", u[row * 16 + col]);
            hexRows += bhex;
        }
        if (row < 3) {
            hexRows += L"\n";
        }
    }
    SelectObject(dc, g_Dbg.monoFont);
    SetTextColor(dc, RGB(175, 200, 230));
    RECT hexRc{ 24, 452, w - 24, h - 18 };
    DrawTextW(dc, hexRows.c_str(), -1, &hexRc, DT_LEFT | DT_NOPREFIX);
    SelectObject(dc, oldF);

    BitBlt(paintDc, 0, 0, w, h, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK DebugWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_Dbg.uiFont = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        g_Dbg.boldFont = CreateFontW(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        g_Dbg.monoFont = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            FIXED_PITCH | FF_MODERN, L"Consolas");

        g_Dbg.combo = CreateWindowExW(
            0, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_TABSTOP,
            14, 10, 420, 200, hwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kCtrlCombo)), nullptr, nullptr);
        g_Dbg.btnPing = CreateWindowExW(
            0, L"BUTTON", L"Ping Controller",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
            446, 10, 140, 26, hwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kCtrlBtnPing)), nullptr, nullptr);
        g_Dbg.btnCopy = CreateWindowExW(
            0, L"BUTTON", L"Copy Snapshot",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
            596, 10, 140, 26, hwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kCtrlBtnCopy)), nullptr, nullptr);

        SendMessageW(g_Dbg.combo, WM_SETFONT, reinterpret_cast<WPARAM>(g_Dbg.uiFont), TRUE);
        SendMessageW(g_Dbg.btnPing, WM_SETFONT, reinterpret_cast<WPARAM>(g_Dbg.uiFont), TRUE);
        SendMessageW(g_Dbg.btnCopy, WM_SETFONT, reinterpret_cast<WPARAM>(g_Dbg.uiFont), TRUE);
        SetTimer(hwnd, kTimerIdRefresh, 16, nullptr);
        return 0;
    }

    case WM_TIMER:
        if (wParam == kTimerIdRefresh) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        PaintDebugger(hwnd);
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);
        if (id == kCtrlCombo && code == CBN_SELCHANGE) {
            LRESULT idx = SendMessageW(g_Dbg.combo, CB_GETCURSEL, 0, 0);
            if (idx >= 0 && static_cast<size_t>(idx) < g_Dbg.comboKeys.size()) {
                g_Dbg.selectedKey = g_Dbg.comboKeys[static_cast<size_t>(idx)];
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (id == kCtrlBtnPing && g_Dbg.pingFn && !g_Dbg.selectedKey.empty()) {
            g_Dbg.pingFn(g_Dbg.selectedKey);
        } else if (id == kCtrlBtnCopy && g_Dbg.provider) {
            auto entries = g_Dbg.provider();
            std::wstring text = BuildCopyText(FindSelectedEntry(entries));
            if (OpenClipboard(hwnd)) {
                EmptyClipboard();
                size_t bytes = (text.size() + 1) * sizeof(wchar_t);
                HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
                if (hMem) {
                    void* ptr = GlobalLock(hMem);
                    if (ptr) {
                        memcpy(ptr, text.c_str(), bytes);
                        GlobalUnlock(hMem);
                        SetClipboardData(CF_UNICODETEXT, hMem);
                    } else {
                        GlobalFree(hMem);
                    }
                }
                CloseClipboard();
            }
        }
        return 0;
    }

    case WM_DESTROY:
        KillTimer(hwnd, kTimerIdRefresh);
        if (g_Dbg.uiFont) DeleteObject(g_Dbg.uiFont);
        if (g_Dbg.boldFont) DeleteObject(g_Dbg.boldFont);
        if (g_Dbg.monoFont) DeleteObject(g_Dbg.monoFont);
        g_Dbg.uiFont = nullptr;
        g_Dbg.boldFont = nullptr;
        g_Dbg.monoFont = nullptr;
        g_Dbg.combo = nullptr;
        g_Dbg.btnPing = nullptr;
        g_Dbg.btnCopy = nullptr;
        g_Dbg.hwnd = nullptr;
        g_Dbg.comboKeys.clear();
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

void OpenInputDebuggerWindow(
    HINSTANCE hInst,
    HWND ownerHwnd,
    const std::wstring& preferredKey,
    Ds4DebugSnapshotProvider snapshotProvider,
    Ds4DebugPingFn pingFn)
{
    g_Dbg.provider = std::move(snapshotProvider);
    g_Dbg.pingFn = std::move(pingFn);
    if (!preferredKey.empty()) {
        g_Dbg.selectedKey = preferredKey;
        g_Dbg.comboKeys.clear();
    }

    if (g_Dbg.hwnd && IsWindow(g_Dbg.hwnd)) {
        ShowWindow(g_Dbg.hwnd, SW_RESTORE);
        SetForegroundWindow(g_Dbg.hwnd);
        InvalidateRect(g_Dbg.hwnd, nullptr, FALSE);
        return;
    }

    if (!g_ClassRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DebugWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kDbgClassName;
        if (RegisterClassExW(&wc)) {
            g_ClassRegistered = true;
        }
    }

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE;
    RECT wr{ 0, 0, 820, 540 };
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_APPWINDOW);
    g_Dbg.hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        kDbgClassName,
        L"DS4Bridge - Input Debugger",
        style,
        CW_USEDEFAULT, CW_USEDEFAULT,
        wr.right - wr.left, wr.bottom - wr.top,
        ownerHwnd, nullptr, hInst, nullptr);
    if (g_Dbg.hwnd) {
        ShowWindow(g_Dbg.hwnd, SW_SHOW);
        UpdateWindow(g_Dbg.hwnd);
    }
}

void CloseInputDebuggerWindow() {
    if (g_Dbg.hwnd && IsWindow(g_Dbg.hwnd)) {
        DestroyWindow(g_Dbg.hwnd);
    }
}
