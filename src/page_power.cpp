#include "battery.h"
#include "graphs.h"
#include "power_estimate.h"
#include "hwinfo.h"
#include "theme.h"
#include "visuals.h"

#include <powrprof.h>
#include <shellapi.h>

#include <cmath>
#include <cwchar>
#include <tuple>

namespace tw {
namespace {

enum : int { IdPowerOptions = 11, IdAdjust };

std::wstring ActivePlanName() {
    GUID* scheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &scheme) != ERROR_SUCCESS || !scheme) return L"";
    wchar_t name[256];
    DWORD size = sizeof(name);
    std::wstring result;
    if (PowerReadFriendlyName(nullptr, scheme, nullptr, nullptr, reinterpret_cast<UCHAR*>(name), &size) ==
        ERROR_SUCCESS)
        result = name;
    LocalFree(scheme);
    return result;
}

std::wstring Ghz(double mhz) {
    wchar_t b[32];
    swprintf(b, 32, L"%.2f", mhz / 1000.0);
    return b;
}

void Text(HDC dc, const RECT& r, const std::wstring& s, COLORREF color, UINT flags, HFONT font = nullptr) {
    SelectObject(dc, font ? font : g_font);
    SetTextColor(dc, color);
    RECT t = r;
    DrawTextW(dc, s.c_str(), -1, &t, flags | DT_SINGLELINE | DT_NOPREFIX);
}

// CAM-style cards: power state, the CPU clock as a gauge with its trend, and a meter per core.
class PowerPage : public Page {
public:
    // "&&" because tab and menu labels treat a single '&' as a keyboard-shortcut marker.
    const wchar_t* Title() const override { return L"Power && Freq"; }
    bool Framed() const override { return false; }
    void OnTick() override { InvalidateRect(hwnd_, nullptr, FALSE); }
    void OnShown() override {
        plan_ = ActivePlanName();
        OnTick();
    }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
            case WM_ERASEBKGND: return 1;
            case WM_PAINT:
                PaintBuffered(hwnd_, [this](HDC dc, const RECT& rc) {
                    FillRect(dc, &rc, SurfaceBrush());
                    Draw(dc, rc);
                });
                return 0;
            case WM_COMMAND:
                if (LOWORD(wp) == IdAdjust) {
                    ShowPowerEstimateSettings(g_main);
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                if (LOWORD(wp) == IdPowerOptions)
                    ShellExecuteW(nullptr, L"open", L"control.exe", L"powercfg.cpl", nullptr, SW_SHOWNORMAL);
                return 0;
        }
        return Page::HandleMessage(msg, wp, lp);
    }

protected:
    void OnCreate() override {
        optionsBtn_ = CreateButton(hwnd_, IdPowerOptions, L"Power options");
        adjustBtn_ = CreateButton(hwnd_, IdAdjust, L"Adjust");
    }
    void OnLayout(int, int) override {
        RECT r = PowerCard();
        MoveWindow(optionsBtn_, r.left + S(18), r.bottom - S(46), S(140), S(30), TRUE);
        RECT d = DrawCard();
        MoveWindow(adjustBtn_, d.right - S(18) - S(84), d.top + S(12), S(84), S(28), TRUE);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

private:
    static int TopHeight() { return S(250); }
    // Three cards side by side need about this much width; narrower pages drop the CPU Clock card and give
    // its summary to the Cores card instead.
    bool Compact() const {
        RECT rc;
        GetClientRect(hwnd_, &rc);
        return rc.right - rc.left < S(1100);
    }
    RECT PowerCard() const {
        RECT rc;
        GetClientRect(hwnd_, &rc);
        return {rc.left, rc.top, rc.left + std::max<LONG>(S(240), (rc.right - rc.left) * (Compact() ? 38 : 24) / 100),
                rc.top + TopHeight()};
    }
    RECT DrawCard() const {
        RECT rc, power = PowerCard();
        GetClientRect(hwnd_, &rc);
        LONG left = power.right + S(16);
        return {left, rc.top, Compact() ? rc.right : left + (rc.right - rc.left) * 36 / 100, power.bottom};
    }
    RECT RectBody(const RECT& card, const wchar_t* title, HDC dc) const {
        DrawRoundedPanel(dc, card);
        RECT in{card.left + S(18), card.top + S(12), card.right - S(18), card.bottom - S(14)};
        Text(dc, {in.left, in.top, in.right, in.top + S(28)}, title, Pal().text, DT_LEFT | DT_VCENTER, g_fontTitle);
        in.top += S(38);
        return in;
    }

    void Draw(HDC dc, const RECT& rc) {
        SetBkMode(dc, TRANSPARENT);
        int gap = S(16);
        RECT power = PowerCard(), draw = DrawCard();
        RECT clock{draw.right + gap, rc.top, rc.right, power.bottom};
        RECT cores{rc.left, power.bottom + gap, rc.right, rc.bottom};
        DrawPower(dc, power);
        DrawPowerDraw(dc, draw);
        if (!Compact()) DrawClock(dc, clock);
        if (cores.bottom - cores.top > S(80)) DrawCores(dc, cores);
    }

    void DrawPower(HDC dc, const RECT& card) {
        const Palette& p = Pal();
        RECT in = RectBody(card, L"Power", dc);
        SYSTEM_POWER_STATUS ps{};
        GetSystemPowerStatus(&ps);
        std::vector<std::pair<std::wstring, std::wstring>> rows;
        rows.push_back({L"Plan", plan_.empty() ? L"—" : plan_});
        rows.push_back({L"Source", ps.ACLineStatus == 1 ? L"Plugged in" : ps.ACLineStatus == 0 ? L"Battery" : L"Unknown"});
        if (ps.BatteryFlag == 128 || ps.BatteryFlag == 255) {
            rows.push_back({L"Battery", L"No battery"});
        } else {
            std::wstring b = ps.BatteryLifePercent <= 100 ? std::to_wstring(ps.BatteryLifePercent) + L"%" : L"?";
            if (ps.BatteryFlag & 8) b += L", charging";
            rows.push_back({L"Battery", b});
            if (ps.BatteryLifeTime != static_cast<DWORD>(-1))
                rows.push_back({L"Time left", FormatDuration(ps.BatteryLifeTime * 1000ULL)});
            rows.push_back({L"Battery saver", ps.SystemStatusFlag ? L"On" : L"Off"});
        }
        // GPUs report power to Windows as a share of their limit, not in watts.
        wchar_t w[48];
        for (const auto& gpu : g_sampler.gpus)
            if (gpu.powerPercent > 0) {
                swprintf(w, 48, L"%.0f %% of its limit", gpu.powerPercent);
                rows.push_back({L"GPU power", w});
            }
        int y = in.top, rowH = S(30);
        for (const auto& [k, v] : rows) {
            if (y + rowH > in.bottom - S(40)) break;
            Text(dc, {in.left, y, in.left + S(110), y + rowH}, k, p.muted, DT_LEFT | DT_VCENTER, g_fontUnit);
            Text(dc, {in.left + S(110), y, in.right, y + rowH}, v, p.text, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS, g_fontUnit);
            y += rowH;
        }
    }

    // Gauge and graph scale: at least 200 W, rounded up to 50 W above the highest reading so far.
    static double PowerScale() {
        return std::max(200.0, std::ceil(WholePcPeakW() * 1.15 / 50.0) * 50.0);
    }

    static std::wstring Watts(double v) {
        wchar_t b[32];
        swprintf(b, 32, v >= 100 ? L"%.0f" : L"%.1f", v);
        return b;
    }

    // Whole-PC power: the estimate (or, on battery, the real figure) with what it is made of.
    void DrawPowerDraw(HDC dc, const RECT& card) {
        const Palette& p = Pal();
        const PowerEstimate& e = CurrentPowerEstimate();
        RECT in = RectBody(card, L"Power draw", dc);
        double top = PowerScale();
        // The gauge shrinks in narrow cards so the numbers beside it keep their room.
        int width = in.right - in.left;
        int side = std::min({static_cast<int>(in.bottom - in.top), S(160), width * 40 / 100});
        RECT gauge{in.left, in.top, in.left + side + S(24), in.top + side};
        DrawArcGauge(dc, gauge, e.totalW / top * 100.0, (e.measured ? L"" : L"≈") + Watts(e.totalW), L"W",
                     e.measured ? L"Whole PC" : L"Whole PC, est.");

        wchar_t energy[48];
        swprintf(energy, 48, WholePcEnergyWh() < 10 ? L"%.2f Wh" : L"%.1f Wh", WholePcEnergyWh());
        std::wstring est = e.measured ? L"" : L"  est.";
        std::vector<std::tuple<std::wstring, std::wstring, std::wstring>> rows{
            {L"CPU", Watts(e.cpuW) + L" W", e.cpuMeasured ? L"  measured" : L"  est."},
            {L"Graphics", e.gpuRatedW > 0 ? Watts(e.gpuW) + L" W" : L"in CPU", e.gpuRatedW > 0 ? L"  est." : L""},
            {L"Rest of PC", Watts(e.restW) + L" W", L"  est."},
            {L"PSU losses", Watts(e.lossW) + L" W", L"  est."},
            {L"Peak", Watts(WholePcPeakW()) + L" W", L""},
            {L"Used so far", energy, L""},  // energy since Taskwatch started
        };
        RECT list{gauge.right + S(12), in.top - S(2), in.right, in.bottom};
        if (list.right - list.left > S(250)) list.right = list.left + S(250);
        int labelW = S(92), rowH = S(26);
        int y = list.top;
        for (const auto& [k, v, note] : rows) {
            if (y + rowH > list.bottom) break;
            Text(dc, {list.left, y, list.left + labelW, y + rowH}, k, p.muted, DT_LEFT | DT_VCENTER, g_fontUnit);
            RECT val{list.left + labelW, y, list.right, y + rowH};
            Text(dc, val, v, p.text, DT_LEFT | DT_VCENTER, g_fontUnit);
            SIZE sz{};
            SelectObject(dc, g_fontUnit);
            GetTextExtentPoint32W(dc, v.c_str(), static_cast<int>(v.size()), &sz);
            Text(dc, {val.left + sz.cx, y, list.right, y + rowH}, note, p.muted, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS,
                 g_fontSmall);
            y += rowH;
        }
        // Wide windows also get the last minute as a graph.
        RECT graph{list.right + S(16), in.top - S(4), in.right, in.bottom};
        if (graph.right - graph.left >= S(140))
            DrawPanel(dc, graph, L"", L"", {{&WholePcPowerHistory(), colors::Cpu, L"Whole PC"}}, top,
                      Watts(top) + L" W");
    }

    double ClockScale() const {
        const CpuInfo& cpu = GetCpuInfo();
        double top = std::max({g_sampler.cpuMHz.peak(), cpu.baseMHz * 1.5, 1000.0});
        for (double mhz : g_sampler.Stats().coreMHz) top = std::max(top, mhz);
        return std::ceil(top / 500.0) * 500.0;
    }

    void DrawClock(HDC dc, const RECT& card) {
        const SystemStats& st = g_sampler.Stats();
        const CpuInfo& cpu = GetCpuInfo();
        RECT in = RectBody(card, L"CPU Clock", dc);
        double top = ClockScale();
        // Smaller in a narrow card, so the bars beside it keep room for their labels and values.
        int side = std::min({static_cast<int>(in.bottom - in.top), S(170), static_cast<int>(in.right - in.left) * 42 / 100});
        RECT gauge{in.left, in.top, in.left + side, in.top + side};
        DrawArcGauge(dc, gauge, st.cpuMHz / top * 100.0, st.cpuMHz > 0 ? Ghz(st.cpuMHz) : L"—", L"GHz", L"Effective", false);

        RECT bars{gauge.right + S(24), in.top, std::min<LONG>(in.right, gauge.right + S(24) + S(220)), in.bottom};
        RECT b{bars.left, bars.top + S(4), bars.right, bars.top + S(4) + MeterBarHeight()};
        DrawMeterBar(dc, b, cpu.baseMHz / top * 100.0, L"Base speed", cpu.baseMHz ? Ghz(cpu.baseMHz) : L"—", L"GHz", false);
        OffsetRect(&b, 0, MeterBarHeight() + S(10));
        // Performance is a percentage of base speed, so the bar spans 0-200%.
        std::wstring perf = st.cpuPerformance > 0 ? std::to_wstring(static_cast<int>(std::lround(st.cpuPerformance))) : L"—";
        DrawMeterBar(dc, b, st.cpuPerformance / 2.0, L"Performance", perf, L"% of base", false);

        RECT graph{bars.right + S(24), in.top - S(4), in.right, in.bottom};
        if (graph.right - graph.left < S(120)) return;
        DrawPanel(dc, graph, L"", L"", {{&g_sampler.cpuMHz, colors::Freq, L"Effective speed"}}, top, FormatMHz(top));
    }

    void DrawCores(HDC dc, const RECT& card) {
        const SystemStats& st = g_sampler.Stats();
        // Without the CPU Clock card (narrow page), its summary rides in this title.
        std::wstring title = L"Cores";
        if (Compact() && st.cpuMHz > 0) {
            const CpuInfo& cpu = GetCpuInfo();
            title += L"   ·   " + Ghz(st.cpuMHz) + L" GHz effective";
            if (cpu.baseMHz) title += L", base " + Ghz(cpu.baseMHz) + L" GHz";
        }
        RECT in = RectBody(card, title.c_str(), dc);
        size_t n = st.coreMHz.size();
        if (!n) {
            Text(dc, in, L"Per-core clock speeds aren't reported on this PC.", Pal().muted, DT_LEFT | DT_TOP);
            return;
        }
        double top = ClockScale();
        int gapX = S(24), cols = std::max(1, std::min(4, static_cast<int>(in.right - in.left + gapX) / (S(170) + gapX)));
        int rows = static_cast<int>((n + cols - 1) / cols);
        int colW = (static_cast<int>(in.right - in.left) - gapX * (cols - 1)) / cols;
        int rowH = std::max(MeterBarHeight(), std::min(S(56), static_cast<int>(in.bottom - in.top) / std::max(1, rows)));
        for (size_t i = 0; i < n; ++i) {
            // Column by column, so core numbers read downward like a list.
            int c = static_cast<int>(i) / rows, r = static_cast<int>(i) % rows;
            RECT b{in.left + c * (colW + gapX), in.top + r * rowH, in.left + c * (colW + gapX) + colW,
                   in.top + r * rowH + MeterBarHeight()};
            if (b.bottom > in.bottom + S(4)) continue;
            DrawMeterBar(dc, b, st.coreMHz[i] / top * 100.0, L"Core " + std::to_wstring(i), Ghz(st.coreMHz[i]), L"GHz", false);
        }
    }

    HWND optionsBtn_ = nullptr, adjustBtn_ = nullptr;
    std::wstring plan_;
};

}  // namespace

Page* MakePowerPage() { return new PowerPage(); }

}  // namespace tw
