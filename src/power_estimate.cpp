#include "power_estimate.h"

#include <windowsx.h>

#include <cwchar>

#include "battery.h"
#include "sampler.h"
#include "theme.h"
#include "visuals.h"

namespace tw {
namespace {

constexpr double kDiscreteGpuMemory = 1024.0 * 1024 * 1024;  // less dedicated memory: graphics inside the CPU
constexpr double kDefaultGpuBoardW = 200;

struct KnownGpu {
    const wchar_t* name;
    double watts;
};
// Rated total board power of common cards. Longer names first, so "RX 7600 XT" wins over "RX 7600".
const KnownGpu kKnownGpus[] = {
    {L"RTX 5090", 575},     {L"RTX 5080", 360},       {L"RTX 5070 Ti", 300},   {L"RTX 5070", 250},
    {L"RTX 5060 Ti", 180},  {L"RTX 5060", 145},       {L"RTX 4090", 450},      {L"RTX 4080 SUPER", 320},
    {L"RTX 4080", 320},     {L"RTX 4070 Ti SUPER", 285}, {L"RTX 4070 Ti", 285}, {L"RTX 4070 SUPER", 220},
    {L"RTX 4070", 200},     {L"RTX 4060 Ti", 160},    {L"RTX 4060", 115},      {L"RTX 3090 Ti", 450},
    {L"RTX 3090", 350},     {L"RTX 3080 Ti", 350},    {L"RTX 3080", 320},      {L"RTX 3070 Ti", 290},
    {L"RTX 3070", 220},     {L"RTX 3060 Ti", 200},    {L"RTX 3060", 170},      {L"RTX 3050", 130},
    {L"RX 9070 XT", 304},   {L"RX 9070", 220},        {L"RX 9060 XT", 160},    {L"RX 7900 XTX", 355},
    {L"RX 7900 XT", 315},   {L"RX 7900 GRE", 260},    {L"RX 7800 XT", 263},    {L"RX 7700 XT", 245},
    {L"RX 7600 XT", 190},   {L"RX 7600", 165},        {L"RX 6950 XT", 335},    {L"RX 6900 XT", 300},
    {L"RX 6800 XT", 300},   {L"RX 6800", 250},        {L"RX 6750 XT", 250},    {L"RX 6700 XT", 230},
    {L"RX 6650 XT", 180},   {L"RX 6600 XT", 160},     {L"RX 6600", 132},       {L"Arc B580", 190},
    {L"Arc B570", 150},     {L"Arc A770", 225},       {L"Arc A750", 225},
};

PowerEstimate g_estimate;
Series g_history;
double g_peak = 0, g_energyWh = 0;
ULONGLONG g_lastTick = 0;

}  // namespace

double KnownGpuBoardPower(const std::wstring& name) {
    std::wstring n = Lower(name);
    const KnownGpu* best = nullptr;
    for (const auto& g : kKnownGpus)
        if (Contains(n, Lower(g.name)) && (!best || wcslen(g.name) > wcslen(best->name))) best = &g;
    return best ? best->watts : 0;
}

void UpdatePowerEstimate() {
    const SystemStats& st = g_sampler.Stats();
    PowerEstimate e;
    e.cpuMeasured = st.hasCpuPower;
    // Without the energy counters, a mid-range desktop CPU's typical range stands in.
    e.cpuW = st.hasCpuPower ? st.cpuPowerW : 10.0 + st.cpu / 100.0 * 55.0;
    for (const auto& gpu : g_sampler.gpus) {
        if (gpu.v4 < kDiscreteGpuMemory) continue;  // integrated graphics are part of the CPU's power
        double rated = g_settings.gpuBoardW > 0 ? g_settings.gpuBoardW : KnownGpuBoardPower(gpu.detail);
        if (rated <= 0) rated = kDefaultGpuBoardW;
        // Idle draw plus the rest of the board power in proportion to load.
        double idle = std::max(8.0, rated * 0.08);
        e.gpuW += idle + (rated - idle) * std::clamp(gpu.v1, 0.0, 100.0) / 100.0;
        if (rated > e.gpuRatedW) {
            e.gpuRatedW = rated;
            e.gpuName = gpu.detail;
        }
    }
    e.restW = g_settings.restOfPcW;
    double dc = e.cpuW + e.gpuW + e.restW;
    e.totalW = dc / (g_settings.psuEfficiency / 100.0);
    e.lossW = e.totalW - dc;
    // On battery, the battery's own discharge rate is the real whole-PC figure.
    if (HasBattery() && !CurrentBattery().onAc && CurrentBattery().rateW < 0) {
        e.totalW = -CurrentBattery().rateW;
        e.measured = true;
    }
    g_estimate = e;
    g_history.push(e.totalW);
    g_peak = std::max(g_peak, e.totalW);
    ULONGLONG now = GetTickCount64();
    if (g_lastTick) g_energyWh += e.totalW * static_cast<double>(now - g_lastTick) / 3600000.0;
    g_lastTick = now;
}

const PowerEstimate& CurrentPowerEstimate() { return g_estimate; }
const Series& WholePcPowerHistory() { return g_history; }
double WholePcPeakW() { return g_peak; }
double WholePcEnergyWh() { return g_energyWh; }

// ---------- Adjust window ----------

namespace {

enum : int { IdGpu = 10, IdRest, IdEff, IdSave, IdCancel };
constexpr wchar_t kClass[] = L"Taskwatch.PowerEstimate";

class EstimateWindow {
public:
    void Run(HWND owner) {
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = Proc;
            wc.hInstance = g_inst;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kClass;
            RegisterClassExW(&wc);
            registered = true;
        }
        RECT orc;
        GetWindowRect(owner, &orc);
        RECT rc{0, 0, S(480), S(300)};
        AdjustWindowRectEx(&rc, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME);
        int w = rc.right - rc.left, h = rc.bottom - rc.top;
        HWND wnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kClass, L"Whole-PC power estimate",
                                   WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, orc.left + (orc.right - orc.left - w) / 2,
                                   orc.top + (orc.bottom - orc.top - h) / 2, w, h, owner, nullptr, g_inst, this);
        if (wnd) RunModal(wnd, owner);
    }

private:
    static LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<EstimateWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<EstimateWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->hwnd_ = h;
        }
        return self ? self->Handle(msg, wp, lp) : DefWindowProcW(h, msg, wp, lp);
    }

    HWND Row(const wchar_t* label, int id, int value, const wchar_t* unit, int y) {
        HWND l = CreateLabel(hwnd_, label);
        MoveWindow(l, S(20), y, S(230), S(26), FALSE);
        HWND e = CreateFilterBox(hwnd_, id, L"");
        SetWindowLongW(e, GWL_STYLE, GetWindowLongW(e, GWL_STYLE) | ES_NUMBER);
        MoveWindow(e, S(260), y, S(80), S(26), FALSE);
        SetWindowTextW(e, value ? std::to_wstring(value).c_str() : L"");
        HWND u = CreateLabel(hwnd_, unit);
        MoveWindow(u, S(350), y, S(110), S(26), FALSE);
        return e;
    }

    LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_CREATE: {
                const PowerEstimate& e = CurrentPowerEstimate();
                std::wstring gpuHint = e.gpuName.empty() ? L"W" : L"W, blank = auto";
                gpu_ = Row(L"Graphics card board power", IdGpu, g_settings.gpuBoardW, gpuHint.c_str(), S(64));
                SendMessageW(gpu_, EM_SETCUEBANNER, TRUE,
                             reinterpret_cast<LPARAM>(std::to_wstring(static_cast<int>(e.gpuRatedW)).c_str()));
                rest_ = Row(L"Rest of the PC (board, RAM, drives, fans)", IdRest, g_settings.restOfPcW, L"W", S(102));
                eff_ = Row(L"Power supply efficiency", IdEff, g_settings.psuEfficiency, L"%", S(140));
                RECT rc;
                GetClientRect(hwnd_, &rc);
                HWND save = CreateButton(hwnd_, IdSave, L"Save");
                HWND cancel = CreateButton(hwnd_, IdCancel, L"Cancel");
                int bw = S(100), bh = S(30), by = rc.bottom - S(16) - bh;
                MoveWindow(cancel, rc.right - S(20) - bw, by, bw, bh, FALSE);
                MoveWindow(save, rc.right - S(20) - bw * 2 - S(8), by, bw, bh, FALSE);
                ThemeTopLevel(hwnd_);
                SetFocus(rest_);
                return 0;
            }
            case WM_ERASEBKGND: return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps;
                HDC dc = BeginPaint(hwnd_, &ps);
                RECT rc;
                GetClientRect(hwnd_, &rc);
                FillRect(dc, &rc, BgBrush());
                SetBkMode(dc, TRANSPARENT);
                RECT t{S(20), S(14), rc.right - S(20), S(56)};
                SelectObject(dc, g_font);
                SetTextColor(dc, Pal().muted);
                DrawTextW(dc,
                          L"A desktop can't measure its total power, so Taskwatch adds these to the CPU's measured "
                          L"power. If you have a wall meter, adjust them until the numbers agree.",
                          -1, &t, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
                RECT n{S(20), S(176), rc.right - S(20), S(230)};
                SelectObject(dc, g_fontSmall);
                DrawTextW(dc,
                          L"Typical: 30 to 60 W for the rest of a desktop, 85 to 92 % for a power supply "
                          L"(\"80 Plus Gold\" is about 90 %).",
                          -1, &n, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
                EndPaint(hwnd_, &ps);
                return 0;
            }
            case WM_CTLCOLORSTATIC:
            case WM_CTLCOLORBTN:
            case WM_CTLCOLOREDIT: {
                LRESULT brush = 0;
                if (HandleCtlColor(msg, wp, brush)) return brush;
                break;
            }
            case WM_DRAWITEM:
                if (auto* di = reinterpret_cast<DRAWITEMSTRUCT*>(lp); di->CtlType == ODT_BUTTON) {
                    DrawFlatButton(di);
                    return TRUE;
                }
                break;
            case WM_COMMAND:
                if (LOWORD(wp) == IdSave || LOWORD(wp) == IDOK) Save();
                if (LOWORD(wp) == IdCancel || LOWORD(wp) == IDCANCEL) DestroyWindow(hwnd_);
                return 0;
            case WM_CLOSE: DestroyWindow(hwnd_); return 0;
        }
        return DefWindowProcW(hwnd_, msg, wp, lp);
    }

    void Save() {
        std::wstring gpuText = WindowText(gpu_);
        int gpu = gpuText.empty() ? 0 : _wtoi(gpuText.c_str());
        int rest = _wtoi(WindowText(rest_).c_str()), eff = _wtoi(WindowText(eff_).c_str());
        if (gpu < 0 || gpu > 1000) return Refuse(gpu_, L"Enter the graphics card's power from 1 to 1000 W, or leave it empty.");
        if (rest < 0 || rest > 500) return Refuse(rest_, L"Enter the rest of the PC from 0 to 500 W.");
        if (eff < 50 || eff > 99) return Refuse(eff_, L"Enter an efficiency from 50 to 99 %.");
        g_settings.gpuBoardW = gpu;
        g_settings.restOfPcW = rest;
        g_settings.psuEfficiency = eff;
        g_settings.Save();
        DestroyWindow(hwnd_);
    }

    void Refuse(HWND field, const wchar_t* text) {
        InfoBox(hwnd_, text, MB_ICONWARNING);
        SetFocus(field);
    }

    HWND hwnd_ = nullptr, gpu_ = nullptr, rest_ = nullptr, eff_ = nullptr;
};

}  // namespace

void ShowPowerEstimateSettings(HWND owner) {
    EstimateWindow w;
    w.Run(owner);
}

}  // namespace tw
