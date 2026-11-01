// Battery: charge and power draw, battery health and wear, a charge history, and charge notifications.
#include "battery.h"

#include <powrprof.h>
#include <shellapi.h>
#include <windowsx.h>

#include <cmath>
#include <cwchar>

#include "graphs.h"
#include "theme.h"
#include "visuals.h"

namespace tw {
namespace {

enum : int { IdLowCheck = 10, IdLowEdit, IdFullCheck, IdFullEdit, IdReport, IdPowerOptions };

struct HistoryRange {
    const wchar_t* label;
    ULONGLONG span;  // FILETIME units
};
const HistoryRange kRanges[] = {{L"1 hour", 3600ULL * 10000000},
                                {L"24 hours", 24ULL * 3600 * 10000000},
                                {L"7 days", 7ULL * 24 * 3600 * 10000000}};

void Text(HDC dc, const RECT& r, const std::wstring& s, COLORREF color, UINT flags, HFONT font = nullptr) {
    SelectObject(dc, font ? font : g_font);
    SetTextColor(dc, color);
    RECT t = r;
    DrawTextW(dc, s.c_str(), -1, &t, flags | DT_SINGLELINE | DT_NOPREFIX);
}

std::wstring Hours(long seconds) {
    if (seconds < 0) return L"—";
    long m = seconds / 60;
    if (m < 60) return std::to_wstring(m) + L" min";
    return std::to_wstring(m / 60) + L" h " + std::to_wstring(m % 60) + L" min";
}

std::wstring Wh(ULONG mWh) {
    wchar_t b[32];
    swprintf(b, 32, L"%.1f Wh", mWh / 1000.0);
    return b;
}

std::wstring ActivePlanName() {
    GUID* scheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &scheme) != ERROR_SUCCESS || !scheme) return L"";
    wchar_t name[256];
    DWORD size = sizeof(name);
    std::wstring result;
    if (PowerReadFriendlyName(nullptr, scheme, nullptr, nullptr, reinterpret_cast<UCHAR*>(name), &size) == ERROR_SUCCESS)
        result = name;
    LocalFree(scheme);
    return result;
}

class BatteryPage : public Page {
public:
    const wchar_t* Title() const override { return L"Battery"; }
    bool Framed() const override { return false; }
    void OnTick() override { InvalidateRect(hwnd_, nullptr, FALSE); }
    void OnShown() override {
        plan_ = ActivePlanName();
        OnTick();
    }
    void OnSettingsChanged() override { SyncControls(); }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override;

protected:
    void OnCreate() override;
    void OnLayout(int width, int height) override;

private:
    RECT StatusCard() const, HealthCard() const, HistoryCard() const, AlertCard() const;
    RECT Body(HDC dc, const RECT& card, const wchar_t* title) const;
    void DrawStatus(HDC dc, const RECT& card);
    void DrawHealth(HDC dc, const RECT& card);
    void DrawHistory(HDC dc, const RECT& card);
    void DrawAlerts(HDC dc, const RECT& card);
    void Rows(HDC dc, RECT in, const std::vector<std::pair<std::wstring, std::wstring>>& rows, int labelW);
    void SyncControls();
    void ReadEdit(HWND edit, int lo, int hi, int& target);
    void BatteryReport();

    HWND lowCheck_ = nullptr, lowEdit_ = nullptr, fullCheck_ = nullptr, fullEdit_ = nullptr, report_ = nullptr,
         options_ = nullptr;
    std::wstring plan_;
    int range_ = 0;
    std::vector<std::pair<RECT, int>> rangeChips_;
    bool syncing_ = false;
};

void BatteryPage::OnCreate() {
    lowCheck_ = CreateCheckbox(hwnd_, IdLowCheck, L"Notify when the battery drops to");
    lowEdit_ = CreateFilterBox(hwnd_, IdLowEdit, L"");
    fullCheck_ = CreateCheckbox(hwnd_, IdFullCheck, L"Remind me to unplug at");
    fullEdit_ = CreateFilterBox(hwnd_, IdFullEdit, L"");
    for (HWND e : {lowEdit_, fullEdit_}) SetWindowLongW(e, GWL_STYLE, GetWindowLongW(e, GWL_STYLE) | ES_NUMBER);
    report_ = CreateButton(hwnd_, IdReport, L"Windows battery report");
    options_ = CreateButton(hwnd_, IdPowerOptions, L"Power options");
    SyncControls();
}

RECT BatteryPage::StatusCard() const {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    return {rc.left, rc.top, rc.left + (rc.right - rc.left) * 45 / 100, rc.top + S(300)};
}
RECT BatteryPage::HealthCard() const {
    RECT rc, s = StatusCard();
    GetClientRect(hwnd_, &rc);
    return {s.right + S(16), rc.top, rc.right, s.bottom};
}
RECT BatteryPage::AlertCard() const {
    RECT rc, s = StatusCard();
    GetClientRect(hwnd_, &rc);
    return {rc.right - S(360), s.bottom + S(16), rc.right, rc.bottom};
}
RECT BatteryPage::HistoryCard() const {
    RECT rc, s = StatusCard(), a = AlertCard();
    GetClientRect(hwnd_, &rc);
    return {rc.left, s.bottom + S(16), a.left - S(16), rc.bottom};
}

void BatteryPage::OnLayout(int, int) {
    RECT a = AlertCard();
    int x = a.left + S(18), y = a.top + S(52), w = a.right - a.left - S(36);
    int editW = S(54), rowH = S(28);
    MoveWindow(lowCheck_, x, y, w - editW - S(30), rowH, TRUE);
    MoveWindow(lowEdit_, x + w - editW - S(22), y, editW, rowH, TRUE);
    y += rowH + S(12);
    MoveWindow(fullCheck_, x, y, w - editW - S(30), rowH, TRUE);
    MoveWindow(fullEdit_, x + w - editW - S(22), y, editW, rowH, TRUE);
    MoveWindow(report_, x, a.bottom - S(18) - S(30), S(180), S(30), TRUE);
    MoveWindow(options_, x + S(188), a.bottom - S(18) - S(30), std::max(S(100), w - S(188)), S(30), TRUE);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void BatteryPage::SyncControls() {
    syncing_ = true;
    Button_SetCheck(lowCheck_, g_settings.batteryLowAlert ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(fullCheck_, g_settings.batteryFullAlert ? BST_CHECKED : BST_UNCHECKED);
    SetWindowTextW(lowEdit_, std::to_wstring(g_settings.batteryLowPercent).c_str());
    SetWindowTextW(fullEdit_, std::to_wstring(g_settings.batteryFullPercent).c_str());
    syncing_ = false;
}

void BatteryPage::ReadEdit(HWND edit, int lo, int hi, int& target) {
    int v = _wtoi(WindowText(edit).c_str());
    if (v < lo || v > hi) return;  // half-typed; keep the old value until it's in range
    target = v;
    g_settings.Save();
}

// Runs Windows' own "powercfg /batteryreport" and opens the HTML it writes.
void BatteryPage::BatteryReport() {
    if (BatterySimulated()) {
        // powercfg reports on the real hardware; with a simulated battery that report would say nothing useful.
        InfoBox(g_main, L"The Windows battery report describes real batteries, so it isn't available for the simulated one.");
        return;
    }
    std::wstring out = AppDataFile(L"battery-report.html");
    std::wstring cmd = L"powercfg.exe /batteryreport /output \"" + out + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    DeleteFileW(out.c_str());
    DWORD code = 1;
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 30000);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    SetCursor(old);
    if (code == 0 && GetFileAttributesW(out.c_str()) != INVALID_FILE_ATTRIBUTES)
        ShellExecuteW(g_main, L"open", out.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    else
        InfoBox(g_main,
                L"Windows couldn't create a battery report on this PC (powercfg exit code " + std::to_wstring(code) +
                    L"). It needs a real battery.",
                MB_ICONWARNING);
}

RECT BatteryPage::Body(HDC dc, const RECT& card, const wchar_t* title) const {
    DrawRoundedPanel(dc, card);
    RECT in{card.left + S(18), card.top + S(12), card.right - S(18), card.bottom - S(14)};
    Text(dc, {in.left, in.top, in.right, in.top + S(28)}, title, Pal().text, DT_LEFT | DT_VCENTER, g_fontTitle);
    in.top += S(40);
    return in;
}

void BatteryPage::Rows(HDC dc, RECT in, const std::vector<std::pair<std::wstring, std::wstring>>& rows, int labelW) {
    const Palette& p = Pal();
    int rowH = S(26);
    for (const auto& [k, v] : rows) {
        if (in.top + rowH > in.bottom) break;
        Text(dc, {in.left, in.top, in.left + labelW, in.top + rowH}, k, p.muted, DT_LEFT | DT_VCENTER, g_fontUnit);
        Text(dc, {in.left + labelW, in.top, in.right, in.top + rowH}, v, p.text, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS,
             g_fontUnit);
        in.top += rowH;
    }
}

void BatteryPage::DrawStatus(HDC dc, const RECT& card) {
    const BatteryState& b = CurrentBattery();
    RECT in = Body(dc, card, BatterySimulated() ? L"Battery (simulated)" : L"Battery");
    int side = std::min<int>(in.bottom - in.top, S(180));
    // Wider than the arc so the caption in its gap has room; green when full, orange as it runs low.
    RECT gauge{in.left, in.top, in.left + side + S(40), in.top + side};
    std::wstring state = b.charging ? L"Charging" : b.onAc ? L"Plugged in" : L"On battery";
    DrawArcGauge(dc, gauge, b.percent, std::to_wstring(b.percent), L"%", state, false, LoadColor(100.0 - b.percent));

    wchar_t w[48];
    std::wstring power = L"—";
    if (b.rateW != 0) {
        swprintf(w, 48, b.rateW > 0 ? L"Charging at %.1f W" : L"Using %.1f W", std::fabs(b.rateW));
        power = w;
    } else if (b.onAc) {
        power = b.percent >= 99 ? L"Full, running on the charger" : L"Plugged in, not charging";
    }
    long own = b.SecondsToFullOrEmpty();
    std::vector<std::pair<std::wstring, std::wstring>> rows{{L"Status", state}, {L"Power", power}};
    if (b.charging)
        rows.push_back({L"Full in", Hours(own)});
    else if (!b.onAc)
        rows.push_back({L"Time left", Hours(b.secondsLeft >= 0 ? b.secondsLeft : own)});
    rows.push_back({L"Battery saver", b.saver ? L"On" : L"Off"});
    rows.push_back({L"Power plan", plan_.empty() ? L"—" : plan_});
    Rows(dc, {gauge.right + S(20), in.top + S(6), in.right, in.bottom}, rows, S(110));
}

void BatteryPage::DrawHealth(HDC dc, const RECT& card) {
    const Palette& p = Pal();
    const BatteryState& b = CurrentBattery();
    RECT in = Body(dc, card, L"Health");
    double health = b.HealthPercent();
    RECT meter{in.left, in.top, in.right, in.top + MeterBarHeight()};
    wchar_t hv[16];
    swprintf(hv, 16, L"%.0f", health);
    // Green while healthy, orange as wear passes 40 % (health below 60 %).
    DrawMeterBar(dc, meter, health, HealthVerdict(health), health > 0 ? hv : L"—", health > 0 ? L"% of new" : L"", false,
                 LoadColor(std::clamp((100.0 - health) * 2.5, 0.0, 100.0)));
    const BatteryInfo* first = b.batteries.empty() ? nullptr : &b.batteries.front();
    std::vector<std::pair<std::wstring, std::wstring>> rows;
    if (b.design) {
        wchar_t wear[32];
        swprintf(wear, 32, L"%.0f %%", std::max(0.0, 100.0 - health));
        rows.push_back({L"Holds now", Wh(b.full) + L" of " + Wh(b.design) + L" when new"});
        rows.push_back({L"Wear", wear});
    } else {
        rows.push_back({L"Capacity", L"This battery reports only percentages"});
    }
    if (first) {
        rows.push_back({L"Charge cycles", first->cycleCount ? std::to_wstring(first->cycleCount) : L"Not reported"});
        rows.push_back({L"Chemistry", ChemistryName(first->chemistry)});
        wchar_t v[48];
        swprintf(v, 48, L"%.2f V", first->voltage / 1000.0);
        std::wstring extra = first->voltage ? v : L"—";
        if (first->celsius > 0) {
            swprintf(v, 48, L"   ·   %.1f °C", first->celsius);
            extra += v;
        }
        rows.push_back({L"Voltage", extra});
        std::wstring model = first->name;
        if (!first->manufacturer.empty()) model += (model.empty() ? L"" : L"  ·  ") + first->manufacturer;
        rows.push_back({L"Model", model.empty() ? L"—" : model});
    }
    if (b.batteries.size() > 1) rows.push_back({L"Batteries", std::to_wstring(b.batteries.size()) + L" (totals shown)"});
    (void)p;
    Rows(dc, {in.left, meter.bottom + S(8), in.right, in.bottom}, rows, S(130));
}

void BatteryPage::DrawHistory(HDC dc, const RECT& card) {
    const Palette& p = Pal();
    RECT in = Body(dc, card, L"Charge history");
    // Range chips at the right of the title.
    rangeChips_.clear();
    int x = in.right;
    for (int i = static_cast<int>(std::size(kRanges)) - 1; i >= 0; --i) {
        SIZE sz{};
        SelectObject(dc, g_font);
        GetTextExtentPoint32W(dc, kRanges[i].label, static_cast<int>(wcslen(kRanges[i].label)), &sz);
        RECT r{x - sz.cx - S(20), card.top + S(14), x, card.top + S(40)};
        bool on = i == range_;
        HBRUSH fill = CreateSolidBrush(on ? p.selection : p.control);
        HPEN pen = CreatePen(PS_SOLID, 1, on ? p.accent : p.border);
        HGDIOBJ ob = SelectObject(dc, fill), op = SelectObject(dc, pen);
        RoundRect(dc, r.left, r.top, r.right, r.bottom, S(24), S(24));
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(fill);
        DeleteObject(pen);
        Text(dc, r, kRanges[i].label, p.text, DT_CENTER | DT_VCENTER);
        rangeChips_.push_back({r, i});
        x = r.left - S(8);
    }

    FILETIME nowFt;
    GetSystemTimeAsFileTime(&nowFt);
    ULONGLONG now = ToU64(nowFt), span = kRanges[range_].span, start = now - span;
    const auto& hist = BatteryHistory();
    // Average draw on battery over the range, as a summary line.
    double sum = 0;
    int n = 0;
    for (const auto& s : hist)
        if (s.time >= start && !s.onAc && s.rateW < 0) {
            sum += -s.rateW;
            ++n;
        }
    wchar_t sub[96];
    if (n)
        swprintf(sub, 96, L"Average draw on battery: %.1f W", sum / n);
    else
        swprintf(sub, 96, L"No time on battery in this range");
    Text(dc, {in.left, in.top - S(6), in.right, in.top + S(14)}, sub, p.muted, DT_LEFT | DT_VCENTER);

    RECT plot{in.left + S(36), in.top + S(22), in.right, in.bottom - S(20)};
    if (plot.bottom - plot.top < S(40)) return;
    HBRUSH track = CreateSolidBrush(p.track);
    FillRect(dc, &plot, track);
    DeleteObject(track);
    DrawGrid(dc, plot, 4, 1);
    for (int i = 0; i <= 4; ++i) {
        int y = plot.bottom - (plot.bottom - plot.top) * i / 4;
        Text(dc, {in.left, y - S(9), plot.left - S(6), y + S(9)}, std::to_wstring(i * 25) + L"%", p.muted, DT_RIGHT | DT_VCENTER);
    }
    Text(dc, {plot.left, plot.bottom + S(2), plot.right, plot.bottom + S(20)}, kRanges[range_].label + std::wstring(L" ago"),
         p.muted, DT_LEFT | DT_VCENTER);
    Text(dc, {plot.left, plot.bottom + S(2), plot.right, plot.bottom + S(20)}, L"now", p.muted, DT_RIGHT | DT_VCENTER);

    // Charger strip: a thin bar along the bottom wherever the PC was plugged in.
    // The line breaks where Taskwatch wasn't running (gaps longer than 5 minutes).
    auto X = [&](ULONGLONG t) {
        return static_cast<int>(plot.left + (plot.right - plot.left) * static_cast<double>(t - start) / span);
    };
    auto Y = [&](double pct) { return static_cast<int>(plot.bottom - (plot.bottom - plot.top) * pct / 100.0); };
    HBRUSH acBrush = CreateSolidBrush(RGB(72, 199, 116));
    std::vector<POINT> run;
    ULONGLONG last = 0;
    auto flush = [&] {
        if (run.size() >= 2) DrawSmoothLine(dc, run, plot.bottom, colors::Cpu, true, 2.0f);
        run.clear();
    };
    for (size_t i = 0; i < hist.size(); ++i) {
        const auto& s = hist[i];
        if (s.time < start) continue;
        if (last && s.time - last > 5ULL * 60 * 10000000) flush();
        run.push_back({X(s.time), Y(s.percent)});
        if (s.onAc) {
            ULONGLONG next = i + 1 < hist.size() ? hist[i + 1].time : now;
            RECT bar{X(s.time), plot.bottom - S(4), std::max(X(s.time) + 1, X(std::min(next, now))), plot.bottom};
            FillRect(dc, &bar, acBrush);
        }
        last = s.time;
    }
    flush();
    DeleteObject(acBrush);
    if (hist.empty() || hist.back().time < start)
        Text(dc, plot, L"History builds up while Taskwatch runs.", p.muted, DT_CENTER | DT_VCENTER);
}

void BatteryPage::DrawAlerts(HDC dc, const RECT& card) {
    const Palette& p = Pal();
    RECT in = Body(dc, card, L"Notifications");
    RECT pct1{in.right - S(18), in.top, in.right, in.top + S(28)};
    Text(dc, pct1, L"%", p.muted, DT_LEFT | DT_VCENTER);
    OffsetRect(&pct1, 0, S(40));
    Text(dc, pct1, L"%", p.muted, DT_LEFT | DT_VCENTER);
    RECT hint{in.left, in.top + S(84), in.right, in.top + S(130)};
    SelectObject(dc, g_fontSmall);
    SetTextColor(dc, p.muted);
    DrawTextW(dc,
              L"Keeping the charge between about 20 and 80 % slows battery wear. Notifications come from the "
              L"Taskwatch tray icon.",
              -1, &hint, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
}

LRESULT BatteryPage::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
            PaintBuffered(hwnd_, [this](HDC dc, const RECT& rc) {
                FillRect(dc, &rc, SurfaceBrush());
                SetBkMode(dc, TRANSPARENT);
                if (!HasBattery()) {
                    Text(dc, rc, L"This PC has no battery.", Pal().muted, DT_CENTER | DT_VCENTER, g_fontTitle);
                    return;
                }
                DrawStatus(dc, StatusCard());
                DrawHealth(dc, HealthCard());
                DrawHistory(dc, HistoryCard());
                DrawAlerts(dc, AlertCard());
            });
            return 0;
        case WM_LBUTTONDOWN: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            for (const auto& [r, i] : rangeChips_)
                if (PtInRect(&r, pt)) {
                    range_ = i;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
            return 0;
        }
        case WM_COMMAND:
            if (syncing_) return 0;
            switch (LOWORD(wp)) {
                case IdLowCheck:
                    g_settings.batteryLowAlert = Button_GetCheck(lowCheck_) == BST_CHECKED;
                    g_settings.Save();
                    break;
                case IdFullCheck:
                    g_settings.batteryFullAlert = Button_GetCheck(fullCheck_) == BST_CHECKED;
                    g_settings.Save();
                    break;
                case IdLowEdit:
                    if (HIWORD(wp) == EN_CHANGE) ReadEdit(lowEdit_, 5, 50, g_settings.batteryLowPercent);
                    if (HIWORD(wp) == EN_KILLFOCUS) SyncControls();
                    break;
                case IdFullEdit:
                    if (HIWORD(wp) == EN_CHANGE) ReadEdit(fullEdit_, 50, 100, g_settings.batteryFullPercent);
                    if (HIWORD(wp) == EN_KILLFOCUS) SyncControls();
                    break;
                case IdReport: BatteryReport(); break;
                case IdPowerOptions:
                    ShellExecuteW(nullptr, L"open", L"control.exe", L"powercfg.cpl", nullptr, SW_SHOWNORMAL);
                    break;
            }
            return 0;
    }
    return Page::HandleMessage(msg, wp, lp);
}

}  // namespace

Page* MakeBatteryPage() { return new BatteryPage(); }

}  // namespace tw
