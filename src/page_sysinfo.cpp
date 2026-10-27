#include "graphs.h"
#include "hwinfo.h"
#include "sampler.h"
#include "theme.h"
#include "visuals.h"

#include <uxtheme.h>
#include <windowsx.h>

#include <cwchar>

namespace tw {
namespace {

enum : int { IdList = 10, IdCopy, IdRefresh };

struct Section {
    std::wstring title;
    std::vector<std::pair<std::wstring, std::wstring>> rows;
};

std::wstring JoinNonEmpty(std::initializer_list<std::wstring> parts, const wchar_t* sep = L" ") {
    std::wstring out;
    for (const auto& p : parts)
        if (!p.empty()) out += (out.empty() ? L"" : sep) + p;
    return out;
}

std::vector<Section> Collect() {
    std::vector<Section> s;
    OsInfo os = GetOsInfo();
    const SystemStats& st = g_sampler.Stats();
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULONGLONG bootFt = ToU64(now) - st.uptimeMs * 10000ULL;
    FILETIME bootUtc{static_cast<DWORD>(bootFt), static_cast<DWORD>(bootFt >> 32)};
    SYSTEMTIME bootSt, bootLocal;
    FileTimeToSystemTime(&bootUtc, &bootSt);
    SystemTimeToTzSpecificLocalTime(nullptr, &bootSt, &bootLocal);
    wchar_t date[64], time[64];
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &bootLocal, nullptr, date, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &bootLocal, nullptr, time, 64);

    s.push_back({L"Operating system",
                 {{L"Name", os.name},
                  {L"Version", JoinNonEmpty({os.version, L"(build " + os.build + L")"})},
                  {L"Edition", os.edition},
                  {L"Computer name", os.computer},
                  {L"Signed-in user", os.user},
                  {L"Last boot", std::wstring(date) + L" " + time},
                  {L"Up time", FormatDuration(st.uptimeMs)},
                  {L"Taskwatch running as", IsElevated() ? L"Administrator" : L"Standard user"}}});

    const Smbios& sm = GetSmbios();
    s.push_back({L"Computer",
                 {{L"Manufacturer", sm.systemMaker},
                  {L"Model", sm.systemModel},
                  {L"Motherboard", JoinNonEmpty({sm.boardMaker, sm.boardModel})},
                  {L"BIOS", JoinNonEmpty({sm.biosVendor, sm.biosVersion})},
                  {L"BIOS date", sm.biosDate},
                  {L"Firmware type", os.firmware},
                  {L"Secure Boot", os.secureBoot}}});

    const CpuInfo& cpu = GetCpuInfo();
    s.push_back({L"Processor",
                 {{L"Name", cpu.name},
                  {L"Base speed", cpu.baseMHz ? FormatMHz(cpu.baseMHz) : L""},
                  {L"Sockets / cores / logical",
                   std::to_wstring(cpu.sockets) + L" / " + std::to_wstring(cpu.cores) + L" / " +
                       std::to_wstring(cpu.logical)},
                  {L"Cache (L1 / L2 / L3)", FormatBytes(static_cast<double>(cpu.l1), false) + L" / " +
                                                FormatBytes(static_cast<double>(cpu.l2), false) + L" / " +
                                                FormatBytes(static_cast<double>(cpu.l3), false)},
                  {L"Virtualization", cpu.virtualization ? L"Enabled in firmware" : L"Disabled"}}});

    Section mem{L"Memory", {}};
    ULONGLONG installedKb = 0;
    GetPhysicallyInstalledSystemMemory(&installedKb);
    mem.rows.push_back({L"Installed", FormatBytes(static_cast<double>(installedKb) * 1024.0, false)});
    mem.rows.push_back({L"Usable", FormatBytes(static_cast<double>(st.mem.ullTotalPhys), false)});
    mem.rows.push_back({L"Slots used", std::to_wstring(sm.modules.size()) + L" of " + std::to_wstring(sm.slots)});
    for (const auto& m : sm.modules) {
        DWORD speed = m.configuredSpeed ? m.configuredSpeed : m.speed;
        mem.rows.push_back({m.locator.empty() ? L"Module" : m.locator,
                            JoinNonEmpty({FormatBytes(static_cast<double>(m.bytes), false),
                                          speed ? std::to_wstring(speed) + L" MT/s" : L"", m.manufacturer, m.part},
                                         L"  ·  ")});
    }
    s.push_back(std::move(mem));

    Section gpu{L"Graphics", {}};
    for (const auto& g : GetGpuAdapters())
        gpu.rows.push_back({g.name, FormatBytes(static_cast<double>(g.dedicated), false) + L" dedicated memory"});
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i, dd.cb = sizeof(dd)) {
        if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm)) continue;
        DISPLAY_DEVICEW mon{};
        mon.cb = sizeof(mon);
        std::wstring monitor = EnumDisplayDevicesW(dd.DeviceName, 0, &mon, 0) ? mon.DeviceString : L"Display";
        wchar_t buf[96];
        swprintf(buf, 96, L"%lu x %lu @ %lu Hz", dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency);
        gpu.rows.push_back({monitor, buf});
    }
    s.push_back(std::move(gpu));

    Section storage{L"Storage", {}};
    for (int n = 0; n < 32; ++n) {
        DiskInfo d = GetDiskInfo(n);
        if (!d.exists) continue;
        storage.rows.push_back({L"Disk " + std::to_wstring(n),
                                JoinNonEmpty({d.model, d.size ? FormatBytes(static_cast<double>(d.size), false) : L"",
                                              d.known ? (d.ssd ? L"SSD" : L"HDD") : L""},
                                             L"  ·  ")});
    }
    wchar_t drives[256];
    DWORD len = GetLogicalDriveStringsW(256, drives);
    for (wchar_t* d = drives; len && *d; d += wcslen(d) + 1) {
        UINT type = GetDriveTypeW(d);
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;
        wchar_t label[MAX_PATH] = L"", fs[32] = L"";
        GetVolumeInformationW(d, label, MAX_PATH, nullptr, nullptr, nullptr, fs, 32);
        ULARGE_INTEGER freeBytes{}, total{};
        GetDiskFreeSpaceExW(d, nullptr, &total, &freeBytes);
        storage.rows.push_back(
            {std::wstring(L"Volume ") + d,
             JoinNonEmpty({label, fs, FormatBytes(static_cast<double>(freeBytes.QuadPart), false) + L" free of " +
                                          FormatBytes(static_cast<double>(total.QuadPart), false)},
                          L"  ·  ")});
    }
    s.push_back(std::move(storage));

    Section net{L"Network", {}};
    for (const auto& a : GetNetAdapters()) {
        if (!a.up) continue;
        std::wstring ips;
        for (const auto& ip : a.ipv4) ips += (ips.empty() ? L"" : L", ") + ip;
        net.rows.push_back({a.friendlyName,
                            JoinNonEmpty({a.description, a.linkBps ? FormatBits(static_cast<double>(a.linkBps)) : L"",
                                          ips, a.mac},
                                         L"  ·  ")});
    }
    s.push_back(std::move(net));
    return s;
}

// CAM "System Specs" style: one card per section, laid out in balanced columns, scrolling as a whole.
class SystemInfoPage : public Page {
public:
    const wchar_t* Title() const override { return L"System Info"; }
    bool Framed() const override { return false; }
    void OnShown() override {
        if (!loaded_) Reload();
        SetFocus(hwnd_);
    }
    void OnSettingsChanged() override {
        SetWindowTheme(hwnd_, IsDarkTheme() ? L"DarkMode_Explorer" : nullptr, nullptr);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
            case WM_COMMAND:
                if (LOWORD(wp) == IdRefresh) Reload();
                if (LOWORD(wp) == IdCopy) CopyAll();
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
        copyBtn_ = CreateButton(hwnd_, IdCopy, L"Copy all");
        refreshBtn_ = CreateButton(hwnd_, IdRefresh, L"Refresh");
    }
    void OnLayout(int w, int) override {
        int gap = S(8);
        MoveWindow(refreshBtn_, w - S(96), 0, S(96), ToolbarHeight() - S(8), TRUE);
        MoveWindow(copyBtn_, w - S(96) * 2 - gap, 0, S(96), ToolbarHeight() - S(8), TRUE);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

private:
    static int ToolbarHeight() { return S(42); }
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
        si.nMin = 0;
        si.nMax = std::max(0, contentH_ - 1);
        si.nPage = static_cast<UINT>(ViewHeight());
        scroll_ = std::clamp(scroll_, 0, std::max(0, contentH_ - ViewHeight()));
        si.nPos = scroll_;
        SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
    }

    // Lays out (and, when `paint`, draws) one card; returns its height.
    int Card(HDC dc, const Section& s, int left, int top, int width, bool paint) {
        const Palette& p = Pal();
        int pad = S(18), labelW = (width - 2 * pad) * 38 / 100;
        int y = top + S(14);
        RECT title{left + pad, y, left + width - pad, y + S(28)};
        y = title.bottom + S(8);
        std::vector<std::pair<RECT, RECT>> rows;
        SelectObject(dc, g_font);
        for (const auto& [k, v] : s.rows) {
            if (v.empty()) continue;
            RECT val{left + pad + labelW, y, left + width - pad, y};
            DrawTextW(dc, v.c_str(), -1, &val, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
            val.right = left + width - pad;
            int h = std::max<int>(val.bottom - val.top, S(18));
            rows.push_back({{left + pad, y, left + pad + labelW - S(10), y + h}, {val.left, y, val.right, y + h}});
            y += h + S(8);
        }
        int height = y - top + S(8);
        if (!paint) return height;
        DrawRoundedPanel(dc, {left, top, left + width, top + height});
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, g_fontTitle);
        SetTextColor(dc, p.text);
        DrawTextW(dc, s.title.c_str(), -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, g_font);
        size_t i = 0;
        for (const auto& [k, v] : s.rows) {
            if (v.empty()) continue;
            RECT label = rows[i].first, value = rows[i].second;
            SetTextColor(dc, p.muted);
            DrawTextW(dc, k.c_str(), -1, &label, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SetTextColor(dc, p.text);
            DrawTextW(dc, v.c_str(), -1, &value, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
            ++i;
        }
        return height;
    }

    void Draw(HDC dc, const RECT& rc) {
        const Palette& p = Pal();
        FillRect(dc, &rc, SurfaceBrush());
        SetBkMode(dc, TRANSPARENT);
        RECT note{rc.left, rc.top, rc.right - S(220), rc.top + ToolbarHeight() - S(8)};
        SelectObject(dc, g_font);
        SetTextColor(dc, p.muted);
        DrawTextW(dc, L"Hardware and Windows details, read locally from this PC.", -1, &note,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        int gap = S(16);
        int columns = rc.right - rc.left >= S(760) ? 2 : 1;
        int colW = (static_cast<int>(rc.right - rc.left) - gap * (columns - 1)) / columns;
        int saved = SaveDC(dc);
        IntersectClipRect(dc, rc.left, rc.top + ToolbarHeight(), rc.right, rc.bottom);
        // Each card goes into whichever column is currently shorter, so the columns stay balanced.
        std::vector<int> colY(static_cast<size_t>(columns), static_cast<int>(rc.top) + ToolbarHeight() - scroll_);
        for (const auto& s : sections_) {
            size_t c = static_cast<size_t>(std::min_element(colY.begin(), colY.end()) - colY.begin());
            int left = static_cast<int>(rc.left) + static_cast<int>(c) * (colW + gap);
            int h = Card(dc, s, left, colY[c], colW, false);
            if (colY[c] + h > rc.top && colY[c] < rc.bottom) Card(dc, s, left, colY[c], colW, true);
            colY[c] += h + gap;
        }
        RestoreDC(dc, saved);
        int content = *std::max_element(colY.begin(), colY.end()) + scroll_ - gap - static_cast<int>(rc.top) - ToolbarHeight();
        if (content != contentH_) {
            contentH_ = content;
            UpdateScrollBar();
        }
    }

    void Reload() {
        loaded_ = true;
        sections_ = Collect();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    void CopyAll() {
        std::wstring text;
        for (const auto& s : sections_) {
            text += s.title + L"\r\n";
            for (const auto& [k, v] : s.rows)
                if (!v.empty()) text += L"  " + k + L": " + v + L"\r\n";
            text += L"\r\n";
        }
        CopyToClipboard(g_main, text);
    }

    HWND copyBtn_ = nullptr, refreshBtn_ = nullptr;
    std::vector<Section> sections_;
    bool loaded_ = false;
    int scroll_ = 0, contentH_ = 0;
};

}  // namespace

Page* MakeSystemInfoPage() { return new SystemInfoPage(); }

}  // namespace tw
