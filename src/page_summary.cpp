#include "graphs.h"
#include "hwinfo.h"
#include "theme.h"
#include "visuals.h"

#include <cwchar>

namespace tw {
namespace {

void Text(HDC dc, const RECT& r, const std::wstring& s, COLORREF color, UINT flags, HFONT font = nullptr) {
    SelectObject(dc, font ? font : g_font);
    SetTextColor(dc, color);
    RECT t = r;
    DrawTextW(dc, s.c_str(), -1, &t, flags | DT_SINGLELINE | DT_NOPREFIX);
}

std::wstring Num(double v, int decimals = 0) {
    wchar_t b[32];
    swprintf(b, 32, L"%.*f", decimals, v);
    return b;
}

// Splits "3.2 KB/s" into {"3.2", "KB/s"} so the unit can be drawn smaller, CAM style.
std::pair<std::wstring, std::wstring> Split(const std::wstring& s) {
    size_t sp = s.find(L' ');
    if (sp == std::wstring::npos) return {s, L""};
    return {s.substr(0, sp), s.substr(sp + 1)};
}

std::wstring StripExe(std::wstring name) {
    if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0) name.resize(name.size() - 4);
    return name;
}

RECT Inset(RECT r, int dx, int dy) {
    InflateRect(&r, -dx, -dy);
    return r;
}

struct Volume {
    std::wstring root;
    double used = 0, total = 0;
};

class SummaryPage : public Page {
public:
    const wchar_t* Title() const override { return L"Summary"; }
    bool Framed() const override { return false; }
    void OnTick() override { InvalidateRect(hwnd_, nullptr, FALSE); }
    void OnShown() override { InvalidateRect(hwnd_, nullptr, FALSE); }
    void OnSettingsChanged() override { InvalidateRect(hwnd_, nullptr, FALSE); }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        if (msg == WM_ERASEBKGND) return 1;
        if (msg == WM_PAINT) {
            PaintBuffered(hwnd_, [this](HDC dc, const RECT& rc) {
                FillRect(dc, &rc, SurfaceBrush());
                Draw(dc, rc);
            });
            return 0;
        }
        if (msg == WM_SIZE) InvalidateRect(hwnd_, nullptr, FALSE);
        return Page::HandleMessage(msg, wp, lp);
    }

protected:
    void OnCreate() override {}
    void OnLayout(int, int) override {}

private:
    void Draw(HDC dc, const RECT& rc);
    RECT Card(HDC dc, const RECT& r, const wchar_t* title);
    void Footer(HDC dc, const RECT& in, const std::wstring& name, const std::wstring& value, const std::wstring& unit);
    void DrawCpu(HDC dc, RECT r);
    void DrawGpu(HDC dc, RECT r);
    void DrawRam(HDC dc, RECT r);
    void DrawNetwork(HDC dc, RECT r);
    void DrawStorage(HDC dc, RECT r);
    void DrawTop(HDC dc, RECT r);
    void RefreshVolumes();

    std::vector<Volume> volumes_;
    ULONGLONG volumesAt_ = 0;
};

template <typename T>
const ProcInfo* TopBy(T ProcInfo::*field) {
    const ProcInfo* best = nullptr;
    for (const auto& pr : g_sampler.Processes())
        if (pr.pid > 4 && (!best || pr.*field > best->*field)) best = &pr;
    return best;
}

// The adapter with the most dedicated memory is taken as the main GPU.
const Device* MainGpu() {
    const Device* best = nullptr;
    for (const auto& g : g_sampler.gpus)
        if (!best || g.v4 > best->v4) best = &g;
    return best;
}

// Space split the CAM way: a wide upper row (CPU, GPU), a middle row (RAM, Network, Storage), the process table.
void SummaryPage::Draw(HDC dc, const RECT& rc) {
    SetBkMode(dc, TRANSPARENT);
    int gap = S(16);
    int h = static_cast<int>(rc.bottom - rc.top), w = static_cast<int>(rc.right - rc.left);
    int topH = std::max(S(200), (h - 2 * gap) * 40 / 100);
    int midH = std::max(S(170), (h - 2 * gap) * 30 / 100);
    RECT row1{rc.left, rc.top, rc.right, rc.top + topH};
    RECT row2{rc.left, row1.bottom + gap, rc.right, row1.bottom + gap + midH};
    RECT row3{rc.left, row2.bottom + gap, rc.right, rc.bottom};
    int half = (w - gap) / 2, third = (w - 2 * gap) / 3;
    DrawCpu(dc, {row1.left, row1.top, row1.left + half, row1.bottom});
    DrawGpu(dc, {row1.right - half, row1.top, row1.right, row1.bottom});
    DrawRam(dc, {row2.left, row2.top, row2.left + third, row2.bottom});
    DrawNetwork(dc, {row2.left + third + gap, row2.top, row2.right - third - gap, row2.bottom});
    DrawStorage(dc, {row2.right - third, row2.top, row2.right, row2.bottom});
    if (row3.bottom - row3.top > S(60)) DrawTop(dc, row3);
}

RECT SummaryPage::Card(HDC dc, const RECT& r, const wchar_t* title) {
    DrawRoundedPanel(dc, r);
    RECT in = Inset(r, S(16), S(12));
    if (title) {
        Text(dc, {in.left, in.top, in.right, in.top + S(28)}, title, Pal().text, DT_LEFT | DT_VCENTER, g_fontTitle);
        in.top += S(32);
    }
    return in;
}

// The bottom line of a card: a small square, the busiest program's name, and its share on the right.
void SummaryPage::Footer(HDC dc, const RECT& in, const std::wstring& name, const std::wstring& value,
                         const std::wstring& unit) {
    const Palette& p = Pal();
    RECT line{in.left, in.bottom - S(22), in.right, in.bottom};
    int sq = S(9), cy = (line.top + line.bottom) / 2;
    RECT box{line.left, cy - sq / 2, line.left + sq, cy - sq / 2 + sq};
    HBRUSH b = CreateSolidBrush(Mix(p.fill, p.bg, 0.3));
    FillRect(dc, &box, b);
    DeleteObject(b);
    Text(dc, {box.right + S(8), line.top, line.right - S(90), line.bottom}, name, p.muted,
         DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS, g_fontUnit);
    DrawValueUnit(dc, line, value, unit, g_fontUnit, g_fontSmall, DT_RIGHT, p.muted);
}

void SummaryPage::DrawCpu(HDC dc, RECT r) {
    const SystemStats& st = g_sampler.Stats();
    RECT in = Card(dc, r, L"CPU");
    RECT body{in.left, in.top, in.right, in.bottom - S(28)};
    int gaugeSide = std::min<int>(body.bottom - body.top, (body.right - body.left) * 45 / 100);
    RECT gauge{body.left + S(8), body.top, body.left + S(8) + gaugeSide, body.top + gaugeSide};
    DrawArcGauge(dc, gauge, st.cpu, Num(st.cpu), L"%", L"Load");

    double cpuTemp = 0;
    for (const auto& s : g_sampler.sensors)
        if (s.kind == L"Motherboard / CPU") cpuTemp = std::max(cpuTemp, s.celsius);
    double maxMHz = std::max({5000.0, g_sampler.cpuMHz.peak(), GetCpuInfo().baseMHz * 1.5});
    RECT bars{gauge.right + S(24), body.top + S(6), body.right - S(4), body.bottom};
    int step = std::max(MeterBarHeight(), static_cast<int>(bars.bottom - bars.top) / 3);
    RECT b{bars.left, bars.top, bars.right, bars.top + MeterBarHeight()};
    DrawMeterBar(dc, b, cpuTemp, L"Temperature", cpuTemp > 0 ? Num(cpuTemp) : L"—", cpuTemp > 0 ? L"°" : L"");
    OffsetRect(&b, 0, step);
    DrawMeterBar(dc, b, st.cpuMHz / maxMHz * 100.0, L"Clock", st.cpuMHz > 0 ? Num(st.cpuMHz) : L"—", L"MHz", false);
    OffsetRect(&b, 0, step);
    if (b.bottom <= bars.bottom + S(4)) DrawMeterBar(dc, b, st.kernel, L"Kernel", Num(st.kernel), L"%");

    const ProcInfo* top = TopBy(&ProcInfo::cpu);
    if (top) Footer(dc, in, StripExe(top->name), Num(top->cpu), L"%");
}

void SummaryPage::DrawGpu(HDC dc, RECT r) {
    RECT in = Card(dc, r, L"GPU");
    const Device* gpu = MainGpu();
    RECT body{in.left, in.top, in.right, in.bottom - S(28)};
    int gaugeSide = std::min<int>(body.bottom - body.top, (body.right - body.left) * 45 / 100);
    RECT gauge{body.left + S(8), body.top, body.left + S(8) + gaugeSide, body.top + gaugeSide};
    double load = gpu ? gpu->v1 : 0;
    DrawArcGauge(dc, gauge, load, gpu ? Num(load) : L"—", gpu ? L"%" : L"", L"Load");

    RECT bars{gauge.right + S(24), body.top + S(6), body.right - S(4), body.bottom};
    int step = std::max(MeterBarHeight(), static_cast<int>(bars.bottom - bars.top) / 3);
    RECT b{bars.left, bars.top, bars.right, bars.top + MeterBarHeight()};
    double c = gpu ? gpu->celsius : 0;
    DrawMeterBar(dc, b, c, L"Temperature", c > 0 ? Num(c) : L"—", c > 0 ? L"°" : L"");
    OffsetRect(&b, 0, step);
    double memPct = gpu && gpu->v4 > 0 ? gpu->v2 / gpu->v4 * 100.0 : 0;
    auto [memValue, memUnit] = Split(FormatBytes(gpu ? gpu->v2 : 0, false));
    DrawMeterBar(dc, b, memPct, L"Memory", gpu ? memValue : L"—", gpu ? memUnit : L"");
    OffsetRect(&b, 0, step);
    if (b.bottom <= bars.bottom + S(4)) {
        if (gpu && gpu->fanRpm > 0)
            DrawMeterBar(dc, b, gpu->fanRpm / 3000.0 * 100.0, L"Fan", Num(gpu->fanRpm), L"RPM");
        else
            DrawMeterBar(dc, b, gpu ? gpu->powerPercent : 0, L"Power",
                         gpu && gpu->powerPercent > 0 ? Num(gpu->powerPercent) : L"—",
                         gpu && gpu->powerPercent > 0 ? L"%" : L"");
    }

    const ProcInfo* top = TopBy(&ProcInfo::gpu);
    if (top && top->gpu >= 0.5)
        Footer(dc, in, StripExe(top->name), Num(top->gpu), L"%");
    else
        Footer(dc, in, gpu ? gpu->detail : L"No GPU found", L"", L"");
}

void SummaryPage::DrawRam(HDC dc, RECT r) {
    const SystemStats& st = g_sampler.Stats();
    RECT in = Card(dc, r, L"RAM");
    double total = static_cast<double>(st.mem.ullTotalPhys);
    double used = total - static_cast<double>(st.mem.ullAvailPhys);
    double pct = total > 0 ? used / total * 100.0 : 0;
    RECT body{in.left, in.top - S(8), in.right, in.bottom - S(26)};
    int side = std::min<int>(body.bottom - body.top, body.right - body.left);
    RECT gauge{(body.left + body.right - side) / 2, body.top, (body.left + body.right + side) / 2, body.top + side};
    DrawArcGauge(dc, gauge, pct, Num(pct), L"%", L"Load");
    const ProcInfo* top = TopBy(&ProcInfo::memory);
    auto [v, u] = Split(FormatBytes(used, false));
    Footer(dc, in, top ? StripExe(top->name) : L"", v, u);
}

void SummaryPage::DrawNetwork(HDC dc, RECT r) {
    const SystemStats& st = g_sampler.Stats();
    const Palette& p = Pal();
    RECT in = Card(dc, r, L"Network");
    RECT body{in.left, in.top, in.right - S(36), in.bottom - S(28)};
    int lineH = S(46), mid = (body.top + body.bottom) / 2;
    auto [rv, ru] = Split(FormatBytes(st.netRecv, true));
    auto [sv, su] = Split(FormatBytes(st.netSent, true));
    DrawValueUnit(dc, {body.left, mid - lineH, body.right, mid}, rv, ru, g_fontHuge, g_fontPanelTitle, DT_RIGHT, p.text);
    DrawValueUnit(dc, {body.left, mid, body.right, mid + lineH}, sv, su, g_fontHuge, g_fontPanelTitle, DT_RIGHT, p.text);
    DrawIconGlyph(dc, {body.right + S(6), mid - lineH, in.right, mid}, 0xE74B, p.fill);  // down: received
    DrawIconGlyph(dc, {body.right + S(6), mid, in.right, mid + lineH}, 0xE74A, p.fill);  // up: sent
    // Footer: the app moving the most data, as in CAM (falls back to disk activity without the network trace).
    const ProcInfo* top = nullptr;
    for (const auto& pr : g_sampler.Processes())
        if (!top || pr.netRecv + pr.netSent > top->netRecv + top->netSent) top = &pr;
    if (g_sampler.HasProcessNetwork() && top && top->netRecv + top->netSent > 0) {
        auto [tv, tu] = Split(FormatBytes(top->netRecv + top->netSent, true));
        Footer(dc, in, StripExe(top->name), tv, tu);
    } else {
        auto [dv, du] = Split(FormatBytes(st.diskRead + st.diskWrite, true));
        Footer(dc, in, L"Disk activity", dv, du);
    }
}

void SummaryPage::RefreshVolumes() {
    ULONGLONG now = GetTickCount64();
    if (!volumes_.empty() && now - volumesAt_ < 10000) return;
    volumesAt_ = now;
    volumes_.clear();
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask & (1u << i))) continue;
        wchar_t root[] = {static_cast<wchar_t>(L'A' + i), L':', L'\\', 0};
        if (GetDriveTypeW(root) != DRIVE_FIXED) continue;
        ULARGE_INTEGER freeBytes{}, total{};
        if (!GetDiskFreeSpaceExW(root, nullptr, &total, &freeBytes) || !total.QuadPart) continue;
        volumes_.push_back({root, static_cast<double>(total.QuadPart - freeBytes.QuadPart),
                            static_cast<double>(total.QuadPart)});
    }
}

void SummaryPage::DrawStorage(HDC dc, RECT r) {
    const Palette& p = Pal();
    RefreshVolumes();
    RECT in = Card(dc, r, L"Storage");
    int rowH = S(34);
    int y = in.top + S(4);
    for (const auto& v : volumes_) {
        if (y + rowH > in.bottom + S(4)) break;
        RECT letter{in.left, y, in.left + S(48), y + rowH};
        Text(dc, letter, v.root, p.muted, DT_LEFT | DT_VCENTER, g_fontLarge);
        RECT bar{letter.right, y + S(6), in.right, y + rowH - S(6)};
        DrawTrack(dc, bar, v.used / v.total * 100.0, LoadColor(v.used / v.total * 100.0));
        std::wstring label = FormatBytes(v.used, false) + L" / " + FormatBytes(v.total, false);
        Text(dc, Inset(bar, S(10), 0), label, IsDarkTheme() ? RGB(255, 255, 255) : p.text, DT_RIGHT | DT_VCENTER,
             g_fontSmall);
        y += rowH + S(4);
    }
}

void SummaryPage::DrawTop(HDC dc, RECT r) {
    const Palette& p = Pal();
    DrawRoundedPanel(dc, r);
    RECT in = Inset(r, 1, 1);
    int headH = S(34), rowH = S(30);
    int rows = std::max(0, static_cast<int>(in.bottom - in.top - headH) / rowH);
    std::vector<const ProcInfo*> procs;
    for (const auto& pr : g_sampler.Processes())
        if (pr.pid > 4) procs.push_back(&pr);
    size_t n = std::min<size_t>(static_cast<size_t>(rows), procs.size());
    std::partial_sort(procs.begin(), procs.begin() + n, procs.end(), [](const ProcInfo* a, const ProcInfo* b) {
        return a->cpu != b->cpu ? a->cpu > b->cpu : a->memory > b->memory;
    });

    // Like CAM: CPU, GPU, RAM, Download, Upload. Without the network trace (no admin rights) Disk takes their place.
    bool net = g_sampler.HasProcessNetwork();
    std::vector<const wchar_t*> heads{L"CPU ↓", L"GPU", L"RAM"};
    if (net) {
        heads.push_back(L"Download");
        heads.push_back(L"Upload");
    } else {
        heads.push_back(L"Disk");
    }
    int count = static_cast<int>(heads.size());
    // Name takes what's left after the fixed-width number columns.
    int colW = std::min(S(130), static_cast<int>(in.right - in.left) / (count + 3));
    std::vector<int> cols;
    for (int c = 0; c <= count; ++c) cols.push_back(static_cast<int>(in.right) - (count - c) * colW);
    HBRUSH line = CreateSolidBrush(p.border);
    RECT sep{in.left, in.top + headH - 1, in.right, in.top + headH};
    FillRect(dc, &sep, line);
    for (int c = 0; c < count; ++c) {
        RECT v{cols[c], in.top, cols[c] + 1, in.top + headH};
        FillRect(dc, &v, line);
    }
    DeleteObject(line);
    int pad = S(12);
    Text(dc, {in.left + pad, in.top, cols[0] - pad, in.top + headH}, L"Top Processes", p.text, DT_LEFT | DT_VCENTER,
         g_fontUnit);
    for (int c = 0; c < count; ++c)
        Text(dc, {cols[c] + pad, in.top, cols[c + 1] - pad, in.top + headH}, heads[c], p.text, DT_LEFT | DT_VCENTER,
             g_fontUnit);

    HIMAGELIST icons = ProcessImageList();
    int iconSize = GetSystemMetrics(SM_CXSMICON);
    int y = in.top + headH;
    for (size_t i = 0; i < n; ++i, y += rowH) {
        const ProcInfo& pr = *procs[i];
        ImageList_DrawEx(icons, ProcessIconIndex(pr.path), dc, in.left + pad, y + (rowH - iconSize) / 2, iconSize,
                         iconSize, CLR_NONE, CLR_NONE, ILD_TRANSPARENT);
        Text(dc, {in.left + pad + iconSize + S(10), y, cols[0] - pad, y + rowH}, StripExe(pr.name), p.text,
             DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS, g_fontUnit);
        auto cell = [&](int c, const std::wstring& value, const std::wstring& unit) {
            DrawValueUnit(dc, {cols[c] + pad, y, cols[c + 1] - pad, y + rowH}, value, unit, g_fontUnit, g_fontSmall,
                          DT_RIGHT, p.text);
        };
        cell(0, Num(pr.cpu, pr.cpu < 10 ? 1 : 0), L"%");
        cell(1, Num(pr.gpu), L"%");
        auto [mv, mu] = Split(FormatBytes(static_cast<double>(pr.memory), false));
        cell(2, mv, mu);
        if (net) {
            auto [rv, ru] = Split(FormatBytes(pr.netRecv, true));
            cell(3, rv, ru);
            auto [sv, su] = Split(FormatBytes(pr.netSent, true));
            cell(4, sv, su);
        } else {
            auto [dv, du] = Split(FormatBytes(pr.io, true));
            cell(3, dv, du);
        }
    }
}

}  // namespace

Page* MakeSummaryPage() { return new SummaryPage(); }

}  // namespace tw
