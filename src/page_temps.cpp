#include "graphs.h"
#include "shell.h"
#include "theme.h"
#include "visuals.h"

#include <windowsx.h>

#include <cmath>
#include <cwchar>
#include <map>

namespace tw {
namespace {

constexpr COLORREF kSensorColors[] = {RGB(255, 150, 40), RGB(45, 145, 255), RGB(60, 220, 90),
                                      RGB(185, 85, 255), RGB(255, 75, 60),  RGB(0, 200, 210)};
constexpr ULONGLONG kAlertRepeatMs = 10 * 60 * 1000;
enum : int { IdAlerts = 10 };

// The device's own warning limit when it has one; otherwise a conservative default for its kind.
double AlertThreshold(const TempSensor& s) {
    if (s.warning > 0) return s.warning;
    if (s.kind == L"GPU") return 90;
    if (s.kind == L"SSD" || s.kind == L"HDD" || s.kind == L"Disk") return 60;
    return 90;
}

COLORREF StatusColor(const TempSensor& s) {
    double limit = AlertThreshold(s);
    if (s.celsius >= limit) return RGB(255, 75, 60);
    if (s.celsius >= limit - 10) return RGB(255, 150, 40);
    return RGB(60, 220, 90);
}

std::wstring Deg(double c) {
    wchar_t b[32];
    swprintf(b, 32, L"%.0f °C", c);
    return b;
}

std::wstring ShortName(const TempSensor& s) {
    std::wstring n = s.name.substr(0, s.name.find(L" ("));
    for (auto& ch : n) ch = static_cast<wchar_t>(towupper(ch));
    return n;
}

void Text(HDC dc, const RECT& r, const std::wstring& s, COLORREF color, UINT flags, HFONT font = nullptr) {
    SelectObject(dc, font ? font : g_font);
    SetTextColor(dc, color);
    RECT t = r;
    DrawTextW(dc, s.c_str(), -1, &t, flags | DT_SINGLELINE | DT_NOPREFIX);
}

class TempsPage : public Page {
public:
    const wchar_t* Title() const override { return L"Temperatures"; }
    bool Framed() const override { return false; }
    void OnTick() override { InvalidateRect(hwnd_, nullptr, FALSE); }
    void OnShown() override { InvalidateRect(hwnd_, nullptr, FALSE); }
    void OnSettingsChanged() override {
        Button_SetCheck(alerts_, g_settings.tempAlerts ? BST_CHECKED : BST_UNCHECKED);
        InvalidateRect(hwnd_, nullptr, FALSE);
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
            case WM_SIZE: Place(); InvalidateRect(hwnd_, nullptr, FALSE); return 0;
            case WM_COMMAND:
                if (LOWORD(wp) == IdAlerts && HIWORD(wp) == BN_CLICKED) {
                    g_settings.tempAlerts = Button_GetCheck(alerts_) == BST_CHECKED;
                    ApplySettings();
                }
                return 0;
        }
        return Page::HandleMessage(msg, wp, lp);
    }

protected:
    void OnCreate() override {
        alerts_ = CreateCheckbox(hwnd_, IdAlerts, L"Warn me when a sensor overheats");
        Button_SetCheck(alerts_, g_settings.tempAlerts ? BST_CHECKED : BST_UNCHECKED);
    }
    void OnLayout(int, int) override { Place(); }

private:
    RECT HistoryRect() const {
        RECT rc;
        GetClientRect(hwnd_, &rc);
        int cardsH = S(206);
        return {rc.left, rc.top + cardsH + S(16), rc.right, rc.bottom};
    }
    void Place() {
        RECT h = HistoryRect();
        MoveWindow(alerts_, h.right - S(260), h.top + S(10), S(248), S(24), TRUE);
    }
    void Draw(HDC dc, const RECT& rc);
    void DrawCard(HDC dc, const RECT& r, const TempSensor& s, COLORREF color);

    HWND alerts_ = nullptr;
};

void TempsPage::DrawCard(HDC dc, const RECT& r, const TempSensor& s, COLORREF color) {
    const Palette& p = Pal();
    DrawRoundedPanel(dc, r);
    RECT in = r;
    InflateRect(&in, -S(14), -S(10));
    Text(dc, {in.left, in.top, in.right, in.top + S(26)}, ShortName(s), p.text, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS,
         g_fontPanelTitle);
    RECT body{in.left, in.top + S(30), in.right, in.bottom};
    int side = std::min<int>({static_cast<int>(body.bottom - body.top), S(120), static_cast<int>(in.right - in.left) * 45 / 100});
    RECT gauge{body.left, body.top, body.left + side, body.top + side};
    double scale = std::max(AlertThreshold(s) + 15, s.critical > 0 ? s.critical : 0.0);
    wchar_t value[16];
    swprintf(value, 16, L"%.0f", s.celsius);
    DrawArcGauge(dc, gauge, s.celsius / scale * 100.0, value, L"°C", L"");
    // A small status dot: green, orange near the limit, red over it.
    int d = S(8);
    RECT dot{gauge.right - d, gauge.top + S(2), gauge.right, gauge.top + S(2) + d};
    HBRUSH db = CreateSolidBrush(StatusColor(s));
    HPEN dp = CreatePen(PS_SOLID, 1, StatusColor(s));
    HGDIOBJ ob = SelectObject(dc, db), op = SelectObject(dc, dp);
    Ellipse(dc, dot.left, dot.top, dot.right, dot.bottom);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(db);
    DeleteObject(dp);
    int x = gauge.right + S(14), y = body.top + S(6);
    auto line = [&](const std::wstring& t, COLORREF c, HFONT f, int h) {
        Text(dc, {x, y, in.right, y + h}, t, c, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS, f);
        y += h;
    };
    // The model is the last bracketed part ("Disk 3 (C:) (Samsung SSD ...)").
    size_t open = s.name.rfind(L" (");
    std::wstring detail = open != std::wstring::npos ? s.name.substr(open + 2) : s.kind;
    if (!detail.empty() && detail.back() == L')') detail.pop_back();
    line(s.kind, color, g_fontSmall, S(18));
    line(detail, p.muted, g_fontSmall, S(18));
    y += S(8);
    line(L"Min " + Deg(s.minSeen), p.text, g_fontSmall, S(18));
    line(L"Max " + Deg(s.maxSeen), p.text, g_fontSmall, S(18));
    y += S(6);
    line(L"Warning " + (s.warning > 0 ? Deg(s.warning) : Deg(AlertThreshold(s)) + L" (default)"), p.muted, g_fontSmall,
         S(18));
    line(L"Critical " + (s.critical > 0 ? Deg(s.critical) : std::wstring(L"not reported")), p.muted, g_fontSmall, S(18));
}

void TempsPage::Draw(HDC dc, const RECT& rc) {
    SetBkMode(dc, TRANSPARENT);
    const Palette& p = Pal();
    const auto& sensors = g_sampler.sensors;
    RECT cardsArea{rc.left, rc.top, rc.right, HistoryRect().top - S(16)};
    int gap = S(16), cardW = S(210);
    int perRow = std::max(1, static_cast<int>(cardsArea.right - cardsArea.left + gap) / (cardW + gap));
    if (!sensors.empty())
        cardW = (static_cast<int>(cardsArea.right - cardsArea.left) - gap * (std::min<int>(perRow, sensors.size()) - 1)) /
                std::min<int>(perRow, sensors.size());
    cardW = std::min(cardW, S(380));
    for (size_t i = 0; i < sensors.size() && static_cast<int>(i) < perRow; ++i) {
        RECT card{cardsArea.left + static_cast<int>(i) * (cardW + gap), cardsArea.top,
                  cardsArea.left + static_cast<int>(i) * (cardW + gap) + cardW, cardsArea.bottom};
        DrawCard(dc, card, sensors[i], kSensorColors[i % std::size(kSensorColors)]);
    }
    if (sensors.empty()) {
        DrawRoundedPanel(dc, cardsArea);
        Text(dc, cardsArea, L"No temperature sensors are reported to Windows on this PC.", p.muted, DT_CENTER | DT_VCENTER);
    }

    RECT h = HistoryRect();
    DrawRoundedPanel(dc, h);
    RECT in = h;
    InflateRect(&in, -S(16), -S(12));
    Text(dc, {in.left, in.top, in.right, in.top + S(28)}, L"Temperature History", p.text, DT_LEFT | DT_VCENTER,
         g_fontTitle);
    int x = in.left, ly = in.top + S(32);
    for (size_t i = 0; i < sensors.size(); ++i) {
        COLORREF c = kSensorColors[i % std::size(kSensorColors)];
        RECT sw{x, ly + S(5), x + S(10), ly + S(15)};
        HBRUSH b = CreateSolidBrush(c);
        FillRect(dc, &sw, b);
        DeleteObject(b);
        std::wstring label = ShortName(sensors[i]) + L"  " + Deg(sensors[i].celsius);
        SIZE sz{};
        SelectObject(dc, g_fontSmall);
        GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &sz);
        Text(dc, {x + S(16), ly, x + S(16) + sz.cx + S(4), ly + S(20)}, label, p.text, DT_LEFT | DT_VCENTER, g_fontSmall);
        x += S(16) + sz.cx + S(20);
    }

    bool hasCpu = false;
    for (const auto& s : sensors) hasCpu |= s.kind == L"Motherboard / CPU";
    int noteH = hasCpu ? 0 : S(20);
    RECT g{in.left + S(40), ly + S(28), in.right - S(8), in.bottom - S(20) - noteH};
    if (g.bottom - g.top < S(40)) return;
    double top = 100;
    for (const auto& s : sensors) top = std::max({top, s.maxSeen + 10, AlertThreshold(s) + 10});
    top = std::ceil(top / 10.0) * 10.0;
    HBRUSH plot = CreateSolidBrush(IsDarkTheme() ? Mix(p.bg, RGB(0, 0, 0), 0.25) : p.bg);
    FillRect(dc, &g, plot);
    DeleteObject(plot);
    DrawGrid(dc, g, static_cast<int>(top / 10), 12);
    int saved = SaveDC(dc);
    IntersectClipRect(dc, g.left, g.top, g.right, g.bottom);
    for (size_t i = 0; i < sensors.size(); ++i)
        DrawSeries(dc, g, sensors[i].history, top, kSensorColors[i % std::size(kSensorColors)], false, S(2));
    RestoreDC(dc, saved);
    FrameBox(dc, g, p.border);
    for (int t = 0; t <= static_cast<int>(top); t += static_cast<int>(top) / 5) {
        int yy = g.bottom - static_cast<int>(t / top * (g.bottom - g.top));
        Text(dc, {in.left, yy - S(8), g.left - S(6), yy + S(8)}, std::to_wstring(t) + L"°", p.muted,
             DT_RIGHT | DT_VCENTER, g_fontSmall);
    }
    Text(dc, {g.left, g.bottom + S(2), g.right, g.bottom + S(20)}, L"60 seconds", p.muted, DT_LEFT | DT_VCENTER, g_fontSmall);
    if (!hasCpu)
        Text(dc, {in.left, in.bottom - S(20), in.right, in.bottom},
             L"CPU temperature: Windows doesn't expose it on this PC. Reading it needs a kernel driver, which Taskwatch "
             L"doesn't install.",
             p.muted, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS, g_fontSmall);
}

}  // namespace

void CheckTemperatureAlerts() {
    static std::map<std::wstring, ULONGLONG> lastAlert;
    if (!g_settings.tempAlerts) return;
    ULONGLONG now = GetTickCount64();
    for (const auto& s : g_sampler.sensors) {
        double limit = AlertThreshold(s);
        if (s.celsius < limit) continue;
        auto it = lastAlert.find(s.key);
        if (it != lastAlert.end() && now - it->second < kAlertRepeatMs) continue;
        lastAlert[s.key] = now;
        wchar_t text[256];
        swprintf(text, 256, L"%ls is at %.0f °C (warning limit %.0f °C).", s.name.c_str(), s.celsius, limit);
        TrayNotify(L"Hardware is running hot", text);
    }
}

Page* MakeTempsPage() { return new TempsPage(); }

}  // namespace tw
