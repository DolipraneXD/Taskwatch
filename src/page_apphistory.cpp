#include "hwinfo.h"
#include "srum.h"

#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <memory>
#include <thread>

namespace tw {
namespace {

enum Col { CName, CCpu, CNetwork, CRead, CWritten, CLast, CPath, CCount };
const ColumnDef kCols[CCount] = {
    {L"Name", 220, LVCFMT_LEFT},       {L"CPU time", 90, LVCFMT_RIGHT},     {L"Network", 100, LVCFMT_RIGHT},
    {L"Disk read", 100, LVCFMT_RIGHT}, {L"Disk written", 100, LVCFMT_RIGHT}, {L"Last used", 140, LVCFMT_LEFT},
    {L"Identity", 420, LVCFMT_LEFT},
};
enum : int { IdList = 10, IdFilter, IdRefresh, IdStatus };
constexpr UINT WM_SRUM_DONE = WM_APP + 2;
constexpr int kDays = 30;

double CpuSeconds(const AppUsage& a) {
    DWORD mhz = GetCpuInfo().baseMHz;
    return mhz ? static_cast<double>(a.cycles) / (mhz * 1e6) : 0;
}

std::wstring FormatSeconds(double s) {
    ULONGLONG t = static_cast<ULONGLONG>(s);
    wchar_t buf[32];
    swprintf(buf, 32, L"%llu:%02llu:%02llu", t / 3600, (t / 60) % 60, t % 60);
    return buf;
}

class AppHistoryPage : public Page {
public:
    const wchar_t* Title() const override { return L"App history"; }
    void OnShown() override {
        if (!started_) Load();
        SetFocus(list_);
    }
    void FocusFilter() override {
        SetFocus(filter_);
        Edit_SetSel(filter_, 0, -1);
    }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override;

protected:
    void OnCreate() override {
        filter_ = CreateFilterBox(hwnd_, IdFilter, L"Filter apps  (Ctrl+F)");
        status_ = CreateLabel(hwnd_, L"");
        refreshBtn_ = CreateButton(hwnd_, IdRefresh, L"Refresh");
        list_ = CreateListView(hwnd_, IdList, kCols, CCount);
        SetSortArrow(list_, sortCol_, sortAsc_, CCount);
    }
    void OnLayout(int w, int h) override {
        int bar = S(28), gap = S(6);
        int fw = std::min(S(260), w / 3);
        MoveWindow(filter_, 0, 0, fw, bar, TRUE);
        MoveWindow(status_, fw + S(12), 0, std::max(0, w - fw - S(12) - S(90) - gap), bar, TRUE);
        MoveWindow(refreshBtn_, w - S(90), 0, S(90), bar, TRUE);
        MoveWindow(list_, 0, bar + gap, w, std::max(0, h - bar - gap), TRUE);
    }

private:
    void Load() {
        if (busy_) return;
        started_ = busy_ = true;
        EnableWindow(refreshBtn_, FALSE);
        SetWindowTextW(status_, L"Reading Windows' app usage database (takes a few seconds)…");
        HWND notify = hwnd_;
        std::thread([notify] {
            auto* r = new SrumResult(ReadSrum(kDays));
            if (!PostMessageW(notify, WM_SRUM_DONE, 0, reinterpret_cast<LPARAM>(r))) delete r;
        }).detach();
    }
    void Rebuild() {
        std::wstring f = Lower(WindowText(filter_));
        rows_.clear();
        for (const auto& a : data_.apps)
            if (f.empty() || Contains(Lower(a.name), f) || Contains(Lower(a.id), f)) rows_.push_back(a);
        std::stable_sort(rows_.begin(), rows_.end(), [this](const AppUsage& a, const AppUsage& b) {
            int c = 0;
            switch (sortCol_) {
                case CName: c = lstrcmpiW(a.name.c_str(), b.name.c_str()); break;
                case CCpu: c = Cmp(a.cycles, b.cycles); break;
                case CNetwork: c = Cmp(a.netSent + a.netReceived, b.netSent + b.netReceived); break;
                case CRead: c = Cmp(a.bytesRead, b.bytesRead); break;
                case CWritten: c = Cmp(a.bytesWritten, b.bytesWritten); break;
                case CLast: c = Cmp(a.lastUsed, b.lastUsed); break;
                case CPath: c = lstrcmpiW(a.id.c_str(), b.id.c_str()); break;
            }
            if (c == 0) return lstrcmpiW(a.name.c_str(), b.name.c_str()) < 0;
            return sortAsc_ ? c < 0 : c > 0;
        });
        SetListCount(list_, static_cast<int>(rows_.size()));
    }

    HWND list_ = nullptr, filter_ = nullptr, status_ = nullptr, refreshBtn_ = nullptr;
    SrumResult data_;
    std::vector<AppUsage> rows_;
    bool started_ = false, busy_ = false;
    int sortCol_ = CCpu;
    bool sortAsc_ = false;
};

LRESULT AppHistoryPage::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SRUM_DONE: {
            std::unique_ptr<SrumResult> r(reinterpret_cast<SrumResult*>(lp));
            data_ = std::move(*r);
            busy_ = false;
            EnableWindow(refreshBtn_, TRUE);
            if (!data_.error.empty())
                SetWindowTextW(status_, data_.error.c_str());
            else
                SetWindowTextW(status_, (std::to_wstring(data_.apps.size()) + L" apps, " + FormatOleDate(data_.oldest) +
                                         L" to " + FormatOleDate(data_.newest) + L" (last " + std::to_wstring(kDays) +
                                         L" days, from Windows' own usage records)")
                                            .c_str());
            Rebuild();
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == IdRefresh) Load();
            if (LOWORD(wp) == IdFilter && HIWORD(wp) == EN_CHANGE) Rebuild();
            return 0;
        case WM_NOTIFY: {
            auto* nm = reinterpret_cast<NMHDR*>(lp);
            if (nm->hwndFrom != list_) return 0;
            if (nm->code == LVN_GETDISPINFOW) {
                LVITEMW& it = reinterpret_cast<NMLVDISPINFOW*>(nm)->item;
                if (!(it.mask & LVIF_TEXT) || it.iItem < 0 || it.iItem >= static_cast<int>(rows_.size())) return 0;
                const AppUsage& a = rows_[it.iItem];
                std::wstring s;
                switch (it.iSubItem) {
                    case CName: s = a.name; break;
                    case CCpu: s = FormatSeconds(CpuSeconds(a)); break;
                    case CNetwork: s = FormatBytes(static_cast<double>(a.netSent + a.netReceived), false); break;
                    case CRead: s = FormatBytes(static_cast<double>(a.bytesRead), false); break;
                    case CWritten: s = FormatBytes(static_cast<double>(a.bytesWritten), false); break;
                    case CLast: s = FormatOleDate(a.lastUsed); break;
                    case CPath: s = a.id; break;
                }
                lstrcpynW(it.pszText, s.c_str(), it.cchTextMax);
            } else if (nm->code == LVN_COLUMNCLICK) {
                int col = reinterpret_cast<NMLISTVIEW*>(nm)->iSubItem;
                sortAsc_ = col == sortCol_ ? !sortAsc_ : (col == CName || col == CPath);
                sortCol_ = col;
                SetSortArrow(list_, sortCol_, sortAsc_, CCount);
                Rebuild();
            }
            return 0;
        }
    }
    return Page::HandleMessage(msg, wp, lp);
}

}  // namespace

Page* MakeAppHistoryPage() { return new AppHistoryPage(); }

}  // namespace tw
