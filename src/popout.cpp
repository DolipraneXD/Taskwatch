#include "shell.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <cwchar>

#include "graphs.h"
#include "hwinfo.h"
#include "theme.h"

namespace tw {

namespace {

constexpr wchar_t kPopoutClass[] = L"Taskwatch.Popout";
HWND g_popout = nullptr;

struct Row {
    std::wstring label, value;
    const Series* series = nullptr;
    const Series* series2 = nullptr;
    COLORREF color = 0, color2 = 0;
    double max = 100;
};

std::vector<Row> Rows() {
    std::vector<Row> rows;
    const SystemStats& st = g_sampler.Stats();
    wchar_t buf[96];
    swprintf(buf, 96, L"%.0f%%%ls%ls", st.cpu, st.cpuMHz > 0 ? L"  " : L"",
             st.cpuMHz > 0 ? FormatMHz(st.cpuMHz).c_str() : L"");
    rows.push_back({L"CPU", buf, &g_sampler.cpu, nullptr, colors::Cpu, 0, 100});
    double used = static_cast<double>(st.mem.ullTotalPhys - st.mem.ullAvailPhys);
    swprintf(buf, 96, L"%.0f%%  %ls", g_sampler.mem.last(), FormatBytes(used, false).c_str());
    rows.push_back({L"Memory", buf, &g_sampler.mem, nullptr, colors::Mem, 0, 100});
    rows.push_back({L"Disk", L"R " + FormatBytes(st.diskRead, true) + L"  W " + FormatBytes(st.diskWrite, true),
                    &g_sampler.diskRead, &g_sampler.diskWrite, colors::DiskRead, colors::DiskWrite,
                    NiceMax(std::max(g_sampler.diskRead.peak(), g_sampler.diskWrite.peak()))});
    rows.push_back({L"Network", L"R " + FormatBits(st.netRecv * 8) + L"  S " + FormatBits(st.netSent * 8),
                    &g_sampler.netRecv, &g_sampler.netSent, colors::NetRecv, colors::NetSent,
                    NiceMax(std::max(g_sampler.netRecv.peak(), g_sampler.netSent.peak()))});
    if (!g_sampler.gpus.empty()) {
        const Device& g = g_sampler.gpus.front();
        swprintf(buf, 96, L"%.0f%%", g.v1);
        rows.push_back({L"GPU", buf, &g.s1, nullptr, colors::Gpu, 0, 100});
    }
    if (!g_sampler.sensors.empty()) {
        const TempSensor* hottest = &g_sampler.sensors.front();
        for (const auto& s : g_sampler.sensors)
            if (s.celsius > hottest->celsius) hottest = &s;
        swprintf(buf, 96, L"%.0f °C  %ls", hottest->celsius, hottest->name.substr(0, hottest->name.find(L" (")).c_str());
        rows.push_back({L"Temp", buf, &g_sampler.temperature, nullptr, colors::Freq, 0, 110});
    }
    return rows;
}

int RowHeight() { return S(42); }
int HeaderHeight() { return S(22); }
int PopoutWidth() { return S(270); }

void Resize() {
    int h = HeaderHeight() + static_cast<int>(Rows().size()) * RowHeight() + S(6);
    SetWindowPos(g_popout, nullptr, 0, 0, PopoutWidth(), h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Paint(HDC dc, const RECT& rc) {
    const Palette& p = Pal();
    FillRect(dc, &rc, BgBrush());
    FrameBox(dc, rc, p.border);
    SetBkMode(dc, TRANSPARENT);
    RECT head{S(10), 0, rc.right - S(10), HeaderHeight()};
    SelectObject(dc, g_fontSmall);
    SetTextColor(dc, p.muted);
    DrawTextW(dc, L"Taskwatch", -1, &head, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    DrawTextW(dc, L"drag to move · right-click for options", -1, &head, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    int y = HeaderHeight();
    for (const Row& r : Rows()) {
        RECT label{S(10), y, S(90), y + RowHeight()};
        RECT value{S(10), y + RowHeight() / 2 - S(2), S(150), y + RowHeight()};
        RECT graph{S(150), y + S(5), rc.right - S(10), y + RowHeight() - S(5)};
        SelectObject(dc, g_font);
        SetTextColor(dc, p.text);
        RECT labelTop = label;
        labelTop.bottom = y + RowHeight() / 2 + S(2);
        DrawTextW(dc, r.label.c_str(), -1, &labelTop, DT_LEFT | DT_BOTTOM | DT_SINGLELINE);
        SelectObject(dc, g_fontSmall);
        SetTextColor(dc, p.muted);
        DrawTextW(dc, r.value.c_str(), -1, &value, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawGrid(dc, graph, 2, 4);
        int saved = SaveDC(dc);
        IntersectClipRect(dc, graph.left, graph.top, graph.right, graph.bottom);
        DrawSeries(dc, graph, *r.series, r.max, r.color, r.series2 == nullptr, 1);
        if (r.series2) DrawSeries(dc, graph, *r.series2, r.max, r.color2, false, 1);
        RestoreDC(dc, saved);
        FrameBox(dc, graph, p.grid);
        y += RowHeight();
    }
}

void ShowMenu(int x, int y) {
    enum : UINT { CmdShow = 1, CmdClose, CmdOpacityBase = 10 };
    const int opacities[] = {100, 85, 70, 50};
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, CmdShow, L"&Show Taskwatch");
    HMENU op = CreatePopupMenu();
    for (int i = 0; i < 4; ++i) {
        std::wstring label = std::to_wstring(opacities[i]) + L"%";
        AppendMenuW(op, MF_STRING | (g_settings.popoutOpacity == opacities[i] ? MF_CHECKED : 0), CmdOpacityBase + i,
                    label.c_str());
    }
    AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(op), L"&Opacity");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, CmdClose, L"&Close popout");
    UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, x, y, 0, g_popout, nullptr);
    DestroyMenu(m);
    if (cmd == CmdShow) ShowMainWindow();
    if (cmd == CmdClose) TogglePopout();
    if (cmd >= CmdOpacityBase && cmd < CmdOpacityBase + 4) {
        g_settings.popoutOpacity = opacities[cmd - CmdOpacityBase];
        SetLayeredWindowAttributes(g_popout, 0, static_cast<BYTE>(g_settings.popoutOpacity * 255 / 100), LWA_ALPHA);
        g_settings.Save();
    }
}

LRESULT CALLBACK PopoutProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: PaintBuffered(h, Paint); return 0;
        case WM_NCHITTEST: return HTCAPTION;  // the whole window drags
        case WM_NCRBUTTONUP: ShowMenu(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0;
        case WM_NCLBUTTONDBLCLK: ShowMainWindow(); return 0;
        case WM_EXITSIZEMOVE: {
            RECT rc;
            GetWindowRect(h, &rc);
            g_settings.popoutX = rc.left;
            g_settings.popoutY = rc.top;
            g_settings.Save();
            return 0;
        }
        case WM_DESTROY: g_popout = nullptr; return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void Create() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    if (!GetClassInfoExW(g_inst, kPopoutClass, &wc)) {
        wc.lpfnWndProc = PopoutProc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
        wc.lpszClassName = kPopoutClass;
        wc.style = CS_DBLCLKS;
        RegisterClassExW(&wc);
    }
    int x = g_settings.popoutX, y = g_settings.popoutY;
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    POINT pt{x, y};
    if (x == -1 || !MonitorFromPoint(pt, MONITOR_DEFAULTTONULL)) {
        x = work.right - PopoutWidth() - S(16);
        y = work.top + S(16);
    }
    g_popout = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED, kPopoutClass, L"Taskwatch popout",
                               WS_POPUP, x, y, PopoutWidth(), S(200), nullptr, nullptr, g_inst, nullptr);
    SetLayeredWindowAttributes(g_popout, 0, static_cast<BYTE>(g_settings.popoutOpacity * 255 / 100), LWA_ALPHA);
    DWORD corner = 2;  // DWMWCP_ROUND
    DwmSetWindowAttribute(g_popout, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));
    Resize();
    ShowWindow(g_popout, SW_SHOWNOACTIVATE);
}

}  // namespace

void PopoutSync() {
    if (g_settings.popout && !g_popout) Create();
    if (!g_settings.popout && g_popout) DestroyWindow(g_popout);
}

void PopoutTick() {
    if (!g_popout) return;
    Resize();
    InvalidateRect(g_popout, nullptr, FALSE);
}

void PopoutRetheme() {
    if (g_popout) InvalidateRect(g_popout, nullptr, FALSE);
}

}  // namespace tw
