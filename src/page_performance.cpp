#include "graphs.h"
#include "hwinfo.h"
#include "theme.h"
#include "visuals.h"

#include <cmath>
#include <cwchar>

namespace tw {
namespace {

enum class Kind { Cpu, Memory, Disk, Net, Gpu };
struct Entry {
    Kind kind;
    std::wstring key;
};
enum : int { IdSidebar = 10 };

std::wstring Percent(double v) {
    wchar_t buf[32];
    swprintf(buf, 32, L"%.0f%%", v);
    return buf;
}

std::wstring CacheText(ULONGLONG bytes) { return bytes ? FormatBytes(static_cast<double>(bytes), false) : L"-"; }

class PerformancePage : public Page {
public:
    const wchar_t* Title() const override { return L"Performance"; }
    bool Framed() const override { return false; }
    void OnTick() override {
        SyncEntries();
        InvalidateRect(sidebar_, nullptr, FALSE);
        InvalidateDetail();
    }
    void OnShown() override { OnTick(); }
    void OnSettingsChanged() override { InvalidateDetail(); }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override;

protected:
    void OnCreate() override;
    void OnLayout(int width, int height) override;

private:
    struct View {
        std::wstring title, value;
        const Series* series = nullptr;
        COLORREF color = colors::Cpu;
        double max = 100;
        double pct = 0;  // for the meter under each device in the list
    };
    void SyncEntries();
    View ViewOf(const Entry& e) const;
    void DrawSidebarItem(const DRAWITEMSTRUCT* di);
    void DrawDetail(HDC dc, const RECT& rc);
    void InvalidateDetail();
    int SidebarWidth() const { return S(250); }
    RECT ListCard() const;
    RECT DetailCard() const;

    HWND sidebar_ = nullptr;
    std::vector<Entry> entries_;
    int sel_ = 0;
};

void PerformancePage::OnCreate() {
    sidebar_ = CreateWindowExW(0, WC_LISTBOXW, L"",
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | LBS_OWNERDRAWFIXED | LBS_NOTIFY |
                                   LBS_NOINTEGRALHEIGHT,
                               0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdSidebar)), g_inst,
                               nullptr);
    SyncEntries();
}

RECT PerformancePage::ListCard() const {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    return {rc.left, rc.top, rc.left + SidebarWidth(), rc.bottom};
}

RECT PerformancePage::DetailCard() const {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    return {rc.left + SidebarWidth() + S(16), rc.top, rc.right, rc.bottom};
}

void PerformancePage::OnLayout(int, int) {
    RECT r = ListCard();
    InflateRect(&r, -S(8), -S(8));
    MoveWindow(sidebar_, r.left, r.top, r.right - r.left, std::max<LONG>(0, r.bottom - r.top), TRUE);
}

void PerformancePage::InvalidateDetail() {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    rc.left = SidebarWidth() + S(16);
    InvalidateRect(hwnd_, &rc, FALSE);
}

void PerformancePage::SyncEntries() {
    std::vector<Entry> next{{Kind::Cpu, L""}, {Kind::Memory, L""}};
    for (const auto& d : g_sampler.disks) next.push_back({Kind::Disk, d.key});
    for (const auto& d : g_sampler.nets) next.push_back({Kind::Net, d.key});
    for (const auto& d : g_sampler.gpus) next.push_back({Kind::Gpu, d.key});
    bool same = next.size() == entries_.size();
    for (size_t i = 0; same && i < next.size(); ++i) same = next[i].kind == entries_[i].kind && next[i].key == entries_[i].key;
    if (same) return;
    Entry current = sel_ >= 0 && sel_ < static_cast<int>(entries_.size()) ? entries_[sel_] : Entry{Kind::Cpu, L""};
    entries_.swap(next);
    SendMessageW(sidebar_, LB_RESETCONTENT, 0, 0);
    sel_ = 0;
    for (size_t i = 0; i < entries_.size(); ++i) {
        SendMessageW(sidebar_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
        if (entries_[i].kind == current.kind && entries_[i].key == current.key) sel_ = static_cast<int>(i);
    }
    SendMessageW(sidebar_, LB_SETCURSEL, sel_, 0);
}

PerformancePage::View PerformancePage::ViewOf(const Entry& e) const {
    View v;
    const SystemStats& st = g_sampler.Stats();
    wchar_t buf[96];
    switch (e.kind) {
        case Kind::Cpu:
            v.title = L"CPU";
            swprintf(buf, 96, L"%.0f%%  %ls", st.cpu, st.cpuMHz > 0 ? FormatMHz(st.cpuMHz).c_str() : L"");
            v.value = buf;
            v.series = &g_sampler.cpu;
            v.color = colors::Cpu;
            v.pct = st.cpu;
            break;
        case Kind::Memory: {
            v.title = L"Memory";
            double used = static_cast<double>(st.mem.ullTotalPhys - st.mem.ullAvailPhys);
            swprintf(buf, 96, L"%ls / %ls (%.0f%%)", FormatBytes(used, false).c_str(),
                     FormatBytes(static_cast<double>(st.mem.ullTotalPhys), false).c_str(), g_sampler.mem.last());
            v.value = buf;
            v.series = &g_sampler.mem;
            v.color = colors::Mem;
            v.pct = g_sampler.mem.last();
            break;
        }
        case Kind::Disk:
            if (const Device* d = g_sampler.FindDevice(g_sampler.disks, e.key)) {
                DiskInfo info = GetDiskInfo(d->number);
                v.title = d->label;
                v.value = (info.known ? (info.ssd ? L"SSD  " : L"HDD  ") : L"") + Percent(d->v3);
                v.series = &d->s3;
                v.color = colors::DiskActive;
                v.pct = d->v3;
            }
            break;
        case Kind::Net:
            if (const Device* d = g_sampler.FindDevice(g_sampler.nets, e.key)) {
                v.title = d->label;
                v.value = L"R " + FormatBits(d->v1 * 8) + L"  S " + FormatBits(d->v2 * 8);
                v.series = &d->s1;
                v.color = colors::NetRecv;
                v.max = NiceMax(std::max(d->s1.peak(), d->s2.peak()));
                v.pct = d->v4 > 0 ? (d->v1 + d->v2) * 8 / d->v4 * 100.0 : 0;
            }
            break;
        case Kind::Gpu:
            if (const Device* d = g_sampler.FindDevice(g_sampler.gpus, e.key)) {
                v.title = d->label;
                v.value = d->detail + L"  " + Percent(d->v1) +
                          (d->celsius > 0 ? L"  " + std::to_wstring(static_cast<int>(std::lround(d->celsius))) + L" °C"
                                          : L"");
                v.series = &d->s1;
                v.color = colors::Gpu;
                v.pct = d->v1;
            }
            break;
    }
    return v;
}

void PerformancePage::DrawSidebarItem(const DRAWITEMSTRUCT* di) {
    if (di->itemID == static_cast<UINT>(-1) || di->itemID >= entries_.size()) return;
    HDC dc = di->hDC;
    RECT rc = di->rcItem;
    const Palette& p = Pal();
    bool selected = di->itemState & ODS_SELECTED;
    // CAM-style entry: name, a muted reading, a slim meter, and a small trend line on the right.
    HBRUSH bg = CreateSolidBrush(selected ? p.control : p.bg);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    if (selected) {
        RECT mark{rc.left, rc.top + S(10), rc.left + S(3), rc.bottom - S(10)};
        HBRUSH a = CreateSolidBrush(p.accent);
        FillRect(dc, &mark, a);
        DeleteObject(a);
    }
    View v = ViewOf(entries_[di->itemID]);
    int pad = S(12);
    RECT spark{rc.right - pad - S(52), rc.top + S(12), rc.right - pad, rc.bottom - S(14)};
    if (v.series) {
        int saved = SaveDC(dc);
        IntersectClipRect(dc, spark.left, spark.top, spark.right, spark.bottom + 1);
        DrawSeries(dc, spark, *v.series, v.max, v.color, true, std::max(1, S(1)));
        RestoreDC(dc, saved);
    }
    SetBkMode(dc, TRANSPARENT);
    RECT title{rc.left + pad, rc.top + S(6), spark.left - S(8), rc.top + S(28)};
    RECT value{rc.left + pad, title.bottom, spark.left - S(8), title.bottom + S(18)};
    HGDIOBJ old = SelectObject(dc, g_fontStrong);
    SetTextColor(dc, colors::Text());
    DrawTextW(dc, v.title.c_str(), -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, g_fontSmall);
    SetTextColor(dc, colors::Muted());
    DrawTextW(dc, v.value.c_str(), -1, &value, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, old);
    RECT meter{rc.left + pad, rc.bottom - S(12), rc.right - pad, rc.bottom - S(8)};
    DrawTrack(dc, meter, v.pct, selected ? p.accent : p.fill);
}

void PerformancePage::DrawDetail(HDC dc, const RECT& client) {
    if (sel_ < 0 || sel_ >= static_cast<int>(entries_.size())) return;
    const Entry& e = entries_[sel_];
    const SystemStats& st = g_sampler.Stats();
    RECT card = DetailCard();
    DrawRoundedPanel(dc, card);
    RECT rc{card.left + S(18), card.top + S(12), card.right - S(18), card.bottom - S(12)};
    (void)client;
    std::wstring heading, model;
    KeyValues kv;
    wchar_t buf[128];
    int columns = 3;

    auto layout = [&](int panels) {
        int kvH = KeyValueRows(kv.size(), columns) * KeyValueRowHeight();
        RECT headRc{rc.left, rc.top, rc.right, rc.top + S(34)};
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, g_fontTitle);
        SetTextColor(dc, colors::Text());
        DrawTextW(dc, heading.c_str(), -1, &headRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, g_font);
        SetTextColor(dc, colors::Muted());
        DrawTextW(dc, model.c_str(), -1, &headRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT graphs{rc.left, headRc.bottom + S(4), rc.right, rc.bottom - kvH - S(12)};
        RECT kvRc{rc.left, rc.bottom - kvH, rc.right, rc.bottom};
        DrawKeyValues(dc, kvRc, kv, columns);
        std::vector<RECT> out;
        int h = (graphs.bottom - graphs.top - S(10) * (panels - 1)) / std::max(1, panels);
        for (int i = 0; i < panels; ++i)
            out.push_back({graphs.left, graphs.top + i * (h + S(10)), graphs.right, graphs.top + i * (h + S(10)) + h});
        return out;
    };

    switch (e.kind) {
        case Kind::Cpu: {
            const CpuInfo& cpu = GetCpuInfo();
            heading = L"CPU";
            model = cpu.name;
            kv = {{L"Utilization", Percent(st.cpu)},
                  {L"Speed", st.cpuMHz > 0 ? FormatMHz(st.cpuMHz) : L"-"},
                  {L"Base speed", cpu.baseMHz ? FormatMHz(cpu.baseMHz) : L"-"},
                  {L"Processes", std::to_wstring(g_sampler.Processes().size())},
                  {L"Threads", std::to_wstring(st.threads)},
                  {L"Handles", std::to_wstring(st.perf.HandleCount)},
                  {L"Sockets", std::to_wstring(cpu.sockets)},
                  {L"Cores", std::to_wstring(cpu.cores)},
                  {L"Logical processors", std::to_wstring(cpu.logical)},
                  {L"Virtualization", cpu.virtualization ? L"Enabled" : L"Disabled"},
                  {L"L1 cache", CacheText(cpu.l1)},
                  {L"L2 cache", CacheText(cpu.l2)},
                  {L"L3 cache", CacheText(cpu.l3)},
                  {L"Up time", FormatDuration(st.uptimeMs)}};
            columns = 4;
            auto r = layout(1);
            std::vector<Line> lines{{&g_sampler.cpu, colors::Cpu, L"% Utilization"}};
            if (g_settings.perCore && !g_sampler.cores.empty())
                DrawCoreGrid(dc, r[0], L"", L"Options > Show per-core CPU graphs", lines);
            else
                DrawPanel(dc, r[0], L"", L"", lines, 100.0, L"100%");
            break;
        }
        case Kind::Memory: {
            const Smbios& sm = GetSmbios();
            double page = static_cast<double>(st.perf.PageSize);
            double used = static_cast<double>(st.mem.ullTotalPhys - st.mem.ullAvailPhys);
            heading = L"Memory";
            DWORD speed = 0;
            for (const auto& m : sm.modules) speed = std::max(speed, m.configuredSpeed ? m.configuredSpeed : m.speed);
            model = FormatBytes(static_cast<double>(st.mem.ullTotalPhys), false) + L" usable";
            kv = {{L"In use", FormatBytes(used, false)},
                  {L"Available", FormatBytes(static_cast<double>(st.mem.ullAvailPhys), false)},
                  {L"Committed", FormatBytes(st.perf.CommitTotal * page, false) + L" / " +
                                     FormatBytes(st.perf.CommitLimit * page, false)},
                  {L"Cached", FormatBytes(st.perf.SystemCache * page, false)},
                  {L"Paged pool", FormatBytes(st.perf.KernelPaged * page, false)},
                  {L"Non-paged pool", FormatBytes(st.perf.KernelNonpaged * page, false)},
                  {L"Speed", speed ? std::to_wstring(speed) + L" MT/s" : L"-"},
                  {L"Slots used", sm.slots ? std::to_wstring(sm.modules.size()) + L" of " + std::to_wstring(sm.slots)
                                           : L"-"}};
            auto r = layout(1);
            DrawPanel(dc, r[0], L"", L"", {{&g_sampler.mem, colors::Mem, L"% In use"}}, 100.0, L"100%");
            break;
        }
        case Kind::Disk: {
            const Device* d = g_sampler.FindDevice(g_sampler.disks, e.key);
            if (!d) return;
            DiskInfo info = GetDiskInfo(d->number);
            heading = d->label;
            model = info.model;
            swprintf(buf, 128, L"%.1f ms", d->v4);
            kv = {{L"Active time", Percent(d->v3)},
                  {L"Average response time", buf},
                  {L"Read speed", FormatBytes(d->v1, true)},
                  {L"Write speed", FormatBytes(d->v2, true)},
                  {L"Capacity", info.size ? FormatBytes(static_cast<double>(info.size), false) : L"-"},
                  {L"Type", info.known ? (info.ssd ? L"SSD" : L"HDD") : L"-"},
                  {L"Temperature", d->celsius > 0 ? std::to_wstring(static_cast<int>(std::lround(d->celsius))) + L" °C"
                                                  : L"Not reported"}};
            auto r = layout(2);
            DrawPanel(dc, r[0], L"Active time", L"", {{&d->s3, colors::DiskActive, Percent(d->v3)}}, 100.0, L"100%");
            double mx = NiceMax(std::max(d->s1.peak(), d->s2.peak()));
            DrawPanel(dc, r[1], L"Transfer rate", L"",
                      {{&d->s1, colors::DiskRead, L"Read " + FormatBytes(d->v1, true)},
                       {&d->s2, colors::DiskWrite, L"Write " + FormatBytes(d->v2, true)}},
                      mx, FormatBytes(mx, true));
            break;
        }
        case Kind::Net: {
            const Device* d = g_sampler.FindDevice(g_sampler.nets, e.key);
            if (!d) return;
            heading = d->label;
            model = d->detail;
            std::wstring ipv4, ipv6, mac, type;
            for (const auto& a : GetNetAdapters())
                if (a.pdhName == d->key) {
                    for (const auto& ip : a.ipv4) ipv4 += (ipv4.empty() ? L"" : L", ") + ip;
                    for (const auto& ip : a.ipv6) ipv6 += (ipv6.empty() ? L"" : L", ") + ip;
                    mac = a.mac;
                    type = a.type;
                }
            kv = {{L"Receive", FormatBits(d->v1 * 8)},
                  {L"Send", FormatBits(d->v2 * 8)},
                  {L"Link speed", d->v4 > 0 ? FormatBits(d->v4) : L"-"},
                  {L"Connection type", type.empty() ? L"-" : type},
                  {L"IPv4 address", ipv4.empty() ? L"-" : ipv4},
                  {L"IPv6 address", ipv6.empty() ? L"-" : ipv6},
                  {L"Physical address", mac.empty() ? L"-" : mac}};
            columns = 2;
            auto r = layout(1);
            double mx = NiceMax(std::max(d->s1.peak(), d->s2.peak()));
            DrawPanel(dc, r[0], L"Throughput", L"",
                      {{&d->s1, colors::NetRecv, L"Receive " + FormatBits(d->v1 * 8)},
                       {&d->s2, colors::NetSent, L"Send " + FormatBits(d->v2 * 8)}},
                      mx, FormatBits(mx * 8));
            break;
        }
        case Kind::Gpu: {
            const Device* d = g_sampler.FindDevice(g_sampler.gpus, e.key);
            if (!d) return;
            heading = d->label;
            model = d->detail;
            swprintf(buf, 128, L"%.0f °C", d->celsius);
            kv = {{L"Utilization", Percent(d->v1)},
                  {L"Dedicated GPU memory",
                   FormatBytes(d->v2, false) + (d->v4 > 0 ? L" / " + FormatBytes(d->v4, false) : L"")},
                  {L"Shared GPU memory", FormatBytes(d->v3, false)},
                  {L"GPU temperature", d->celsius > 0 ? buf : L"Not reported"},
                  {L"Fan speed", d->celsius > 0 ? (d->fanRpm > 0 ? std::to_wstring(static_cast<int>(d->fanRpm)) + L" RPM"
                                                                 : std::wstring(L"Stopped (0 RPM)"))
                                                : L"-"},
                  {L"Power", d->powerPercent > 0 ? Percent(d->powerPercent) + L" of limit" : L"-"}};
            auto r = layout(2);
            DrawPanel(dc, r[0], L"Utilization", L"Busiest engine", {{&d->s1, colors::Gpu, Percent(d->v1)}}, 100.0,
                      L"100%");
            double mx = d->v4 > 0 ? d->v4 : NiceMax(d->s2.peak());
            DrawPanel(dc, r[1], L"Dedicated GPU memory", L"",
                      {{&d->s2, colors::GpuMem, FormatBytes(d->v2, false)}}, mx, FormatBytes(mx, false));
            break;
        }
    }
}

LRESULT PerformancePage::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
            PaintBuffered(hwnd_, [this](HDC dc, const RECT& rc) {
                FillRect(dc, &rc, SurfaceBrush());
                DrawRoundedPanel(dc, ListCard());
                DrawDetail(dc, rc);
            });
            return 0;
        case WM_CTLCOLORLISTBOX: return reinterpret_cast<LRESULT>(BgBrush());
        case WM_MEASUREITEM: reinterpret_cast<MEASUREITEMSTRUCT*>(lp)->itemHeight = S(62); return TRUE;
        case WM_DRAWITEM:
            if (wp == IdSidebar) DrawSidebarItem(reinterpret_cast<DRAWITEMSTRUCT*>(lp));
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(wp) == IdSidebar && HIWORD(wp) == LBN_SELCHANGE) {
                sel_ = static_cast<int>(SendMessageW(sidebar_, LB_GETCURSEL, 0, 0));
                InvalidateDetail();
            }
            return 0;
        case WM_SIZE: InvalidateRect(hwnd_, nullptr, FALSE); break;
    }
    return Page::HandleMessage(msg, wp, lp);
}

}  // namespace

Page* MakePerformancePage() { return new PerformancePage(); }

}  // namespace tw
