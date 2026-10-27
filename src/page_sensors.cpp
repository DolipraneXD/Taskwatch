#include "graphs.h"
#include "hwinfo.h"
#include "theme.h"
#include "visuals.h"

#include <uxtheme.h>
#include <windowsx.h>

#include <cmath>
#include <cwchar>
#include <map>

namespace tw {
namespace {

enum : int { IdReset = 10 };

// One reading as shown on the page: grouped by device, with its unit and display precision.
struct Reading {
    std::wstring group, name, unit;
    double value = 0;
    int decimals = 0;
};

struct Stats {
    double min = 0, max = 0, sum = 0;
    ULONGLONG count = 0;
};

std::map<std::wstring, Stats> g_stats;  // keyed by group + name, kept since launch (or the last reset)

std::wstring DiskModel(int number) {
    static std::map<int, std::wstring> cache;
    auto it = cache.find(number);
    if (it != cache.end()) return it->second;
    return cache[number] = GetDiskInfo(number).model;
}

// Every reading Windows offers without a driver: CPU load and clocks, memory, GPU sensors, drives, network,
// ACPI thermal zones and the battery.
std::vector<Reading> Collect() {
    std::vector<Reading> out;
    const SystemStats& st = g_sampler.Stats();
    const double gb = 1024.0 * 1024 * 1024;

    std::wstring cpu = L"CPU · " + GetCpuInfo().name;
    out.push_back({cpu, L"Total load", L"%", st.cpu, 1});
    out.push_back({cpu, L"Kernel time", L"%", st.kernel, 1});
    if (st.cpuMHz > 0) out.push_back({cpu, L"Effective clock", L"MHz", st.cpuMHz, 0});
    if (st.cpuPerformance > 0) out.push_back({cpu, L"Performance (vs base)", L"%", st.cpuPerformance, 0});
    for (size_t i = 0; i < st.coreMHz.size(); ++i)
        out.push_back({cpu, L"Core " + std::to_wstring(i) + L" clock", L"MHz", st.coreMHz[i], 0});
    for (size_t i = 0; i < st.cores.size(); ++i)
        out.push_back({cpu, L"Core " + std::to_wstring(i) + L" load", L"%", st.cores[i], 1});

    for (const auto& s : g_sampler.sensors)
        if (s.kind == L"Motherboard / CPU") out.push_back({L"ACPI thermal zones", s.name, L"°C", s.celsius, 1});

    std::wstring mem = L"Memory";
    double total = static_cast<double>(st.mem.ullTotalPhys), avail = static_cast<double>(st.mem.ullAvailPhys);
    double page = static_cast<double>(st.perf.PageSize);
    out.push_back({mem, L"Load", L"%", total > 0 ? (total - avail) / total * 100 : 0, 1});
    out.push_back({mem, L"In use", L"GB", (total - avail) / gb, 2});
    out.push_back({mem, L"Available", L"GB", avail / gb, 2});
    out.push_back({mem, L"Committed", L"GB", st.perf.CommitTotal * page / gb, 2});
    out.push_back({mem, L"Cached", L"GB", st.perf.SystemCache * page / gb, 2});

    for (const auto& g : g_sampler.gpus) {
        std::wstring grp = g.label + L" · " + g.detail;
        if (g.celsius > 0) {
            out.push_back({grp, L"Temperature", L"°C", g.celsius, 0});
            out.push_back({grp, L"Fan", L"RPM", g.fanRpm, 0});
        }
        if (g.powerPercent > 0) out.push_back({grp, L"Power", L"% of limit", g.powerPercent, 0});
        out.push_back({grp, L"Load (busiest engine)", L"%", g.v1, 1});
        out.push_back({grp, L"Dedicated memory", L"GB", g.v2 / gb, 2});
        out.push_back({grp, L"Shared memory", L"GB", g.v3 / gb, 2});
    }

    for (const auto& d : g_sampler.disks) {
        std::wstring model = DiskModel(d.number);
        std::wstring grp = d.label + (model.empty() ? L"" : L" · " + model);
        if (d.celsius > 0) out.push_back({grp, L"Temperature", L"°C", d.celsius, 0});
        out.push_back({grp, L"Active time", L"%", d.v3, 1});
        out.push_back({grp, L"Read rate", L"MB/s", d.v1 / 1e6, 1});
        out.push_back({grp, L"Write rate", L"MB/s", d.v2 / 1e6, 1});
        out.push_back({grp, L"Response time", L"ms", d.v4, 1});
    }

    for (const auto& n : g_sampler.nets) {
        out.push_back({n.label, L"Download", L"Mbit/s", n.v1 * 8 / 1e6, 2});
        out.push_back({n.label, L"Upload", L"Mbit/s", n.v2 * 8 / 1e6, 2});
    }

    SYSTEM_POWER_STATUS ps{};
    if (GetSystemPowerStatus(&ps) && ps.BatteryFlag != 128 && ps.BatteryFlag != 255 && ps.BatteryLifePercent <= 100)
        out.push_back({L"Battery", L"Charge", L"%", static_cast<double>(ps.BatteryLifePercent), 0});
    return out;
}

std::wstring Fmt(double v, int decimals) {
    wchar_t b[32];
    swprintf(b, 32, L"%.*f", decimals, v);
    return b;
}

class SensorsPage : public Page {
public:
    const wchar_t* Title() const override { return L"Sensors"; }
    bool Framed() const override { return false; }
    void OnTick() override { InvalidateRect(hwnd_, nullptr, FALSE); }
    void OnShown() override {
        SetFocus(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    void OnSettingsChanged() override {
        SetWindowTheme(hwnd_, IsDarkTheme() ? L"DarkMode_Explorer" : nullptr, nullptr);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
            case WM_COMMAND:
                if (LOWORD(wp) == IdReset) {
                    g_stats.clear();
                    UpdateSensorStats();
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return 0;
            case WM_ERASEBKGND: return 1;
            case WM_PAINT: PaintBuffered(hwnd_, [this](HDC dc, const RECT& rc) { Draw(dc, rc); }); return 0;
            case WM_MOUSEWHEEL: ScrollTo(scroll_ - GET_WHEEL_DELTA_WPARAM(wp) * S(60) / WHEEL_DELTA); return 0;
            case WM_VSCROLL: {
                SCROLLINFO si{};
                si.cbSize = sizeof(si);
                si.fMask = SIF_ALL;
                GetScrollInfo(hwnd_, SB_VERT, &si);
                int pos = si.nPos;
                switch (LOWORD(wp)) {
                    case SB_LINEUP: pos -= S(40); break;
                    case SB_LINEDOWN: pos += S(40); break;
                    case SB_PAGEUP: pos -= static_cast<int>(si.nPage); break;
                    case SB_PAGEDOWN: pos += static_cast<int>(si.nPage); break;
                    case SB_THUMBTRACK:
                    case SB_THUMBPOSITION: pos = si.nTrackPos; break;
                    case SB_TOP: pos = 0; break;
                    case SB_BOTTOM: pos = si.nMax; break;
                }
                ScrollTo(pos);
                return 0;
            }
            case WM_KEYDOWN:
                if (wp == VK_DOWN) ScrollTo(scroll_ + S(40));
                if (wp == VK_UP) ScrollTo(scroll_ - S(40));
                if (wp == VK_NEXT) ScrollTo(scroll_ + ViewHeight());
                if (wp == VK_PRIOR) ScrollTo(scroll_ - ViewHeight());
                return 0;
            case WM_LBUTTONDOWN: SetFocus(hwnd_); return 0;
        }
        return Page::HandleMessage(msg, wp, lp);
    }

protected:
    void OnCreate() override {
        SetWindowLongPtrW(hwnd_, GWL_STYLE, GetWindowLongPtrW(hwnd_, GWL_STYLE) | WS_VSCROLL);
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        OnSettingsChanged();
        reset_ = CreateButton(hwnd_, IdReset, L"Reset min / max");
    }
    void OnLayout(int w, int) override {
        MoveWindow(reset_, w - S(140), 0, S(140), ToolbarHeight() - S(8), TRUE);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

private:
    static int ToolbarHeight() { return S(42); }
    static int RowHeight() { return S(24); }
    int ViewHeight() const {
        RECT rc;
        GetClientRect(hwnd_, &rc);
        return std::max(0, static_cast<int>(rc.bottom) - ToolbarHeight());
    }
    void ScrollTo(int pos) {
        pos = std::clamp(pos, 0, std::max(0, contentH_ - ViewHeight()));
        if (pos == scroll_) return;
        scroll_ = pos;
        SetScrollPos(hwnd_, SB_VERT, scroll_, TRUE);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    void UpdateScrollBar() {
        SCROLLINFO si{};
        si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMax = std::max(0, contentH_ - 1);
        si.nPage = static_cast<UINT>(ViewHeight());
        scroll_ = std::clamp(scroll_, 0, std::max(0, contentH_ - ViewHeight()));
        si.nPos = scroll_;
        SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
    }

    static int CardHeight(size_t rows) { return S(14) + S(30) + S(26) + static_cast<int>(rows) * RowHeight() + S(12); }

    void DrawCard(HDC dc, const std::wstring& title, const std::vector<const Reading*>& rows, const RECT& card) {
        const Palette& p = Pal();
        DrawRoundedPanel(dc, card);
        int pad = S(18), numW = S(74);
        RECT in{card.left + pad, card.top + S(14), card.right - pad, card.bottom - S(12)};
        SetBkMode(dc, TRANSPARENT);
        RECT head{in.left, in.top, in.right, in.top + S(28)};
        SelectObject(dc, g_fontPanelTitle);
        SetTextColor(dc, p.text);
        DrawTextW(dc, title.c_str(), -1, &head, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        int y = head.bottom + S(4);
        int colX[4];
        for (int c = 0; c < 4; ++c) colX[c] = in.right - (4 - c) * numW;
        const wchar_t* heads[] = {L"Current", L"Min", L"Max", L"Average"};
        SelectObject(dc, g_fontSmall);
        SetTextColor(dc, p.muted);
        for (int c = 0; c < 4; ++c) {
            RECT r{colX[c], y, colX[c] + numW, y + S(20)};
            DrawTextW(dc, heads[c], -1, &r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }
        y += S(22);
        HBRUSH line = CreateSolidBrush(p.border);
        RECT sep{in.left, y, in.right, y + 1};
        FillRect(dc, &sep, line);
        DeleteObject(line);
        y += S(4);
        for (const Reading* r : rows) {
            RECT name{in.left, y, colX[0] - S(8), y + RowHeight()};
            SelectObject(dc, g_font);
            SetTextColor(dc, p.muted);
            DrawTextW(dc, r->name.c_str(), -1, &name, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            const Stats& s = g_stats[r->group + L"|" + r->name];
            double values[4] = {r->value, s.min, s.max, s.count ? s.sum / s.count : r->value};
            for (int c = 0; c < 4; ++c) {
                RECT cell{colX[c], y, colX[c] + numW, y + RowHeight()};
                DrawValueUnit(dc, cell, Fmt(values[c], r->decimals), L" " + r->unit, g_font, g_fontSmall, DT_RIGHT,
                              c == 0 ? p.text : Mix(p.text, p.muted, 0.4));
            }
            y += RowHeight();
        }
    }

    void Draw(HDC dc, const RECT& rc) {
        const Palette& p = Pal();
        FillRect(dc, &rc, SurfaceBrush());
        SetBkMode(dc, TRANSPARENT);
        RECT note{rc.left, rc.top, rc.right - S(160), rc.top + ToolbarHeight() - S(8)};
        SelectObject(dc, g_font);
        SetTextColor(dc, p.muted);
        DrawTextW(dc,
                  L"Everything Windows reports without a driver. CPU temperature, voltages and motherboard fans need "
                  L"a kernel driver, which Taskwatch doesn't install.",
                  -1, &note, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        std::vector<Reading> readings = Collect();
        std::vector<std::pair<std::wstring, std::vector<const Reading*>>> groups;
        for (const auto& r : readings) {
            if (groups.empty() || groups.back().first != r.group) groups.push_back({r.group, {}});
            groups.back().second.push_back(&r);
        }

        int gap = S(16);
        int columns = rc.right - rc.left >= S(900) ? 2 : 1;
        int colW = (static_cast<int>(rc.right - rc.left) - gap * (columns - 1)) / columns;
        int saved = SaveDC(dc);
        IntersectClipRect(dc, rc.left, rc.top + ToolbarHeight(), rc.right, rc.bottom);
        std::vector<int> colY(static_cast<size_t>(columns), static_cast<int>(rc.top) + ToolbarHeight() - scroll_);
        for (const auto& [title, rows] : groups) {
            size_t c = static_cast<size_t>(std::min_element(colY.begin(), colY.end()) - colY.begin());
            int left = static_cast<int>(rc.left) + static_cast<int>(c) * (colW + gap);
            int h = CardHeight(rows.size());
            if (colY[c] + h > rc.top && colY[c] < rc.bottom) DrawCard(dc, title, rows, {left, colY[c], left + colW, colY[c] + h});
            colY[c] += h + gap;
        }
        RestoreDC(dc, saved);
        int content = *std::max_element(colY.begin(), colY.end()) + scroll_ - gap - static_cast<int>(rc.top) - ToolbarHeight();
        if (content != contentH_) {
            contentH_ = content;
            UpdateScrollBar();
        }
    }

    HWND reset_ = nullptr;
    int scroll_ = 0, contentH_ = 0;
};

}  // namespace

void UpdateSensorStats() {
    for (const auto& r : Collect()) {
        Stats& s = g_stats[r.group + L"|" + r.name];
        if (!s.count) s.min = s.max = r.value;
        s.min = std::min(s.min, r.value);
        s.max = std::max(s.max, r.value);
        s.sum += r.value;
        ++s.count;
    }
}

Page* MakeSensorsPage() { return new SensorsPage(); }

}  // namespace tw
