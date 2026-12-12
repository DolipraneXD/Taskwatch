#include "shell.h"

#include <shellapi.h>
#include <windowsx.h>

#include <cmath>
#include <cwchar>
#include <functional>

#include "sampler.h"

namespace tw {

namespace {

constexpr UINT WM_TRAY = WM_APP + 20;
constexpr UINT kTrayId = 1;
bool g_trayAdded = false;
void (*g_balloonClick)() = nullptr;  // what clicking the latest notification does; null opens Taskwatch
HICON g_trayIcon = nullptr;
int g_lastCpu = -1, g_lastMem = -1;

// Draws with GDI onto a magenta key colour, then turns every non-key pixel opaque.
HICON IconFromPainter(int size, const std::function<void(HDC, int)>& paint) {
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = size;
    bi.bV5Height = -size;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    HDC dc = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    HGDIOBJ old = SelectObject(dc, color);
    RECT all{0, 0, size, size};
    HBRUSH key = CreateSolidBrush(RGB(255, 0, 255));
    FillRect(dc, &all, key);
    DeleteObject(key);
    paint(dc, size);
    GdiFlush();
    auto* px = static_cast<DWORD*>(bits);
    for (int i = 0; i < size * size; ++i) px[i] = (px[i] & 0x00FFFFFF) == 0x00FF00FF ? 0 : (px[i] | 0xFF000000);
    SelectObject(dc, old);
    DeleteDC(dc);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{TRUE, 0, 0, mask, color};
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    return icon;
}

void FillBox(HDC dc, int l, int t, int r, int b, COLORREF c) {
    RECT rc{l, t, r, b};
    HBRUSH br = CreateSolidBrush(c);
    FillRect(dc, &rc, br);
    DeleteObject(br);
}

void RoundedBackground(HDC dc, int size) {
    HBRUSH bg = CreateSolidBrush(RGB(28, 32, 40));
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(28, 32, 40));
    HGDIOBJ ob = SelectObject(dc, bg), op = SelectObject(dc, pen);
    int r = std::max(3, size / 4);
    RoundRect(dc, 0, 0, size, size, r, r);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(bg);
    DeleteObject(pen);
}

std::wstring Tooltip() {
    const SystemStats& st = g_sampler.Stats();
    wchar_t buf[128];
    swprintf(buf, 128, L"Taskwatch\nCPU %.0f%%  ·  Memory %.0f%%", st.cpu, g_sampler.mem.last());
    return buf;
}

NOTIFYICONDATAW BaseData() {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_main;
    nid.uID = kTrayId;
    return nid;
}

void ShowTrayMenu(int x, int y) {
    enum : UINT { CmdShow = 1, CmdPopout, CmdExit };
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, CmdShow, L"&Show Taskwatch");
    AppendMenuW(m, MF_STRING | (g_settings.popout ? MF_CHECKED : 0), CmdPopout, L"&Popout window");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, CmdExit, L"E&xit");
    SetMenuDefaultItem(m, CmdShow, FALSE);
    SetForegroundWindow(g_main);  // required so the menu closes when the user clicks elsewhere
    UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, x, y, 0, g_main, nullptr);
    DestroyMenu(m);
    if (cmd == CmdShow) ShowMainWindow();
    if (cmd == CmdPopout) TogglePopout();
    if (cmd == CmdExit) ExitApp();
}

}  // namespace

HICON MakeAppIcon(int size) {
    return IconFromPainter(size, [](HDC dc, int s) {
        RoundedBackground(dc, s);
        int pad = std::max(2, s / 6), w = (s - pad * 2) / 3;
        int heights[3] = {s * 35 / 100, s * 70 / 100, s * 52 / 100};
        COLORREF cols[3] = {RGB(96, 165, 250), RGB(52, 211, 153), RGB(192, 132, 252)};
        for (int i = 0; i < 3; ++i)
            FillBox(dc, pad + i * w + 1, s - pad - heights[i], pad + (i + 1) * w - 1, s - pad, cols[i]);
    });
}

HICON MakeMeterIcon(int size, double cpu, double mem) {
    return IconFromPainter(size, [cpu, mem](HDC dc, int s) {
        RoundedBackground(dc, s);
        int pad = std::max(2, s / 8), inner = s - pad * 2, half = inner / 2;
        auto bar = [&](int left, double pct, COLORREF c) {
            int h = std::max(1, static_cast<int>(std::lround(inner * std::clamp(pct, 0.0, 100.0) / 100.0)));
            FillBox(dc, left, pad, left + half - 1, s - pad, RGB(55, 60, 70));
            FillBox(dc, left, s - pad - h, left + half - 1, s - pad, c);
        };
        bar(pad, cpu, RGB(96, 165, 250));
        bar(pad + half + 1, mem, RGB(192, 132, 252));
    });
}

void TraySync() {
    if (g_settings.trayIcon && !g_trayAdded) {
        NOTIFYICONDATAW nid = BaseData();
        nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
        nid.uCallbackMessage = WM_TRAY;
        if (!g_trayIcon) g_trayIcon = MakeAppIcon(GetSystemMetrics(SM_CXSMICON));
        nid.hIcon = g_trayIcon;
        lstrcpynW(nid.szTip, Tooltip().c_str(), ARRAYSIZE(nid.szTip));
        if (Shell_NotifyIconW(NIM_ADD, &nid)) {
            nid.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &nid);
            g_trayAdded = true;
            g_lastCpu = g_lastMem = -1;
        }
    } else if (!g_settings.trayIcon && g_trayAdded) {
        TrayRemove();
    }
}

void TrayUpdate() {
    if (!g_trayAdded) return;
    int cpu = static_cast<int>(std::lround(g_sampler.Stats().cpu)), mem = static_cast<int>(std::lround(g_sampler.mem.last()));
    NOTIFYICONDATAW nid = BaseData();
    nid.uFlags = NIF_TIP | NIF_SHOWTIP;
    lstrcpynW(nid.szTip, Tooltip().c_str(), ARRAYSIZE(nid.szTip));
    HICON icon = nullptr;
    if (cpu != g_lastCpu || mem != g_lastMem) {
        icon = MakeMeterIcon(GetSystemMetrics(SM_CXSMICON), cpu, mem);
        nid.uFlags |= NIF_ICON;
        nid.hIcon = icon;
        g_lastCpu = cpu;
        g_lastMem = mem;
    }
    Shell_NotifyIconW(NIM_MODIFY, &nid);
    if (icon) {
        if (g_trayIcon) DestroyIcon(g_trayIcon);
        g_trayIcon = icon;
    }
}

void TrayNotify(const std::wstring& title, const std::wstring& text, void (*onClick)()) {
    g_balloonClick = onClick;
    if (!g_trayAdded) {
        FLASHWINFO fw{sizeof(fw), g_main, FLASHW_TRAY | FLASHW_TIMERNOFG, 5, 0};
        FlashWindowEx(&fw);
        return;
    }
    NOTIFYICONDATAW nid = BaseData();
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_WARNING;
    lstrcpynW(nid.szInfoTitle, title.c_str(), ARRAYSIZE(nid.szInfoTitle));
    lstrcpynW(nid.szInfo, text.c_str(), ARRAYSIZE(nid.szInfo));
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayRemove() {
    if (!g_trayAdded) return;
    NOTIFYICONDATAW nid = BaseData();
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g_trayAdded = false;
}

bool TrayHandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (msg == taskbarCreated) {
        g_trayAdded = false;  // Explorer restarted; the icon is gone
        TraySync();
        return true;
    }
    if (msg != WM_TRAY) return false;
    switch (LOWORD(lp)) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
            if (IsWindowVisible(g_main) && !IsIconic(g_main) && GetForegroundWindow() == g_main)
                ShowWindow(g_main, SW_MINIMIZE);
            else
                ShowMainWindow();
            break;
        case WM_CONTEXTMENU: ShowTrayMenu(GET_X_LPARAM(wp), GET_Y_LPARAM(wp)); break;
        case NIN_BALLOONUSERCLICK:
            ShowMainWindow();
            if (auto click = g_balloonClick) {
                g_balloonClick = nullptr;
                click();
            }
            break;
    }
    return true;
}

}  // namespace tw
