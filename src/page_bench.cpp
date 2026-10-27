#include <shobjidl.h>

#include <cmath>
#include <cwchar>
#include <deque>

#include "bench.h"
#include "graphs.h"
#include "hwinfo.h"
#include "theme.h"
#include "visuals.h"

namespace tw {
namespace {

enum : int { IdRunAll = 10, IdStop, IdRunCpu, IdRunGpu, IdRunDisk, IdFolder, IdClear, IdHistory };
constexpr UINT WM_BENCH_DONE = WM_APP + 60;
constexpr UINT_PTR kProgressTimer = 7;

std::wstring Number(double v) {
    wchar_t b[32];
    if (v >= 100 || v == std::floor(v)) {
        // Thousands separators make big scores readable at a glance.
        swprintf(b, 32, L"%.0f", v);
        std::wstring s = b;
        for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<size_t>(i), L",");
        return s;
    }
    swprintf(b, 32, L"%.1f", v);
    return b;
}

std::wstring When(ULONGLONG ft) {
    FILETIME utc{static_cast<DWORD>(ft), static_cast<DWORD>(ft >> 32)};
    SYSTEMTIME st, local;
    FileTimeToSystemTime(&utc, &st);
    SystemTimeToTzSpecificLocalTime(nullptr, &st, &local);
    wchar_t date[64], time[64];
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr, time, 64);
    return std::wstring(date) + L" " + time;
}

// The number each card shows big, and the one history compares.
size_t HeadlineIndex(BenchKind k) { return k == BenchKind::Cpu ? 1 : k == BenchKind::Gpu ? 1 : 0; }

void Text(HDC dc, const RECT& r, const std::wstring& s, COLORREF color, UINT flags, HFONT font = nullptr) {
    SelectObject(dc, font ? font : g_font);
    SetTextColor(dc, color);
    RECT t = r;
    DrawTextW(dc, s.c_str(), -1, &t, flags | DT_SINGLELINE | DT_NOPREFIX);
}

class BenchPage : public Page {
public:
    const wchar_t* Title() const override { return L"Benchmarks"; }
    bool Framed() const override { return false; }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
            case WM_ERASEBKGND: return 1;
            case WM_PAINT:
                PaintBuffered(hwnd_, [this](HDC dc, const RECT& rc) {
                    FillRect(dc, &rc, SurfaceBrush());
                    Draw(dc, rc);
                });
                return 0;
            case WM_TIMER:
                if (wp == kProgressTimer) InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            case WM_BENCH_DONE: Finished(); return 0;
            case WM_COMMAND:
                switch (LOWORD(wp)) {
                    case IdRunAll: Queue({BenchKind::Cpu, BenchKind::Gpu, BenchKind::Disk}); break;
                    case IdRunCpu: Queue({BenchKind::Cpu}); break;
                    case IdRunGpu: Queue({BenchKind::Gpu}); break;
                    case IdRunDisk: Queue({BenchKind::Disk}); break;
                    case IdStop:
                        queue_.clear();
                        runner_.Stop();
                        break;
                    case IdFolder: ChooseFolder(); break;
                    case IdClear:
                        if (ConfirmBox(g_main, L"Clear all saved benchmark results?", L"Benchmarks")) {
                            ClearBenchHistory();
                            history_.clear();
                            FillHistory();
                        }
                        break;
                }
                return 0;
        }
        return Page::HandleMessage(msg, wp, lp);
    }

protected:
    void OnCreate() override {
        wchar_t temp[MAX_PATH];
        DWORD n = GetTempPathW(MAX_PATH, temp);
        wchar_t full[MAX_PATH];
        if (n && GetLongPathNameW(temp, full, MAX_PATH)) lstrcpynW(temp, full, MAX_PATH), n = lstrlenW(temp);
        folder_ = n ? std::wstring(temp, n) : L"C:\\";
        if (folder_.size() > 3 && folder_.back() == L'\\') folder_.pop_back();
        runAll_ = CreateButton(hwnd_, IdRunAll, L"Run all");
        stop_ = CreateButton(hwnd_, IdStop, L"Stop");
        run_[0] = CreateButton(hwnd_, IdRunCpu, L"Run");
        run_[1] = CreateButton(hwnd_, IdRunGpu, L"Run");
        run_[2] = CreateButton(hwnd_, IdRunDisk, L"Run");
        folderBtn_ = CreateButton(hwnd_, IdFolder, L"Folder\u2026");
        clear_ = CreateButton(hwnd_, IdClear, L"Clear history");
        list_ = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER,
                                0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdHistory)), g_inst,
                                nullptr);
        ListView_SetExtendedListViewStyle(list_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        SendMessageW(list_, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        const ColumnDef cols[] = {{L"When", 140, LVCFMT_LEFT},
                                  {L"Test", 60, LVCFMT_LEFT},
                                  {L"Result", 150, LVCFMT_RIGHT},
                                  {L"Details", 330, LVCFMT_LEFT},
                                  {L"Device", 260, LVCFMT_LEFT}};
        for (int i = 0; i < 5; ++i) {
            LVCOLUMNW c{};
            c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
            c.pszText = const_cast<wchar_t*>(cols[i].title);
            c.cx = S(cols[i].width);
            c.fmt = cols[i].fmt;
            ListView_InsertColumn(list_, i, &c);
        }
        ThemeListView(list_);
        history_ = LoadBenchHistory();
        FillHistory();
        SyncButtons();
    }
    void OnLayout(int w, int h) override {
        int bh = S(30);
        MoveWindow(stop_, w - S(90), 0, S(90), bh, TRUE);
        MoveWindow(runAll_, w - S(90) * 2 - S(8), 0, S(90), bh, TRUE);
        for (int i = 0; i < 3; ++i) {
            RECT c = CardRect(i);
            MoveWindow(run_[i], c.right - S(18) - S(80), c.bottom - S(14) - bh, S(80), bh, TRUE);
        }
        RECT disk = CardRect(2);
        MoveWindow(folderBtn_, disk.right - S(18) - S(80) * 2 - S(8), disk.bottom - S(14) - bh, S(80), bh, TRUE);
        RECT hist = HistoryRect();
        MoveWindow(clear_, hist.right - S(18) - S(120), hist.top + S(12), S(120), bh, TRUE);
        MoveWindow(list_, hist.left + 1, hist.top + S(52), std::max<LONG>(0, hist.right - hist.left - 2),
                   std::max<LONG>(0, hist.bottom - hist.top - S(52) - 1), TRUE);
        (void)h;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

private:
    static int ToolbarHeight() { return S(42); }
    static int CardHeight() { return S(270); }
    RECT CardRect(int i) const {
        RECT rc;
        GetClientRect(hwnd_, &rc);
        int gap = S(16), w = (static_cast<int>(rc.right - rc.left) - 2 * gap) / 3;
        int top = ToolbarHeight();
        return {rc.left + i * (w + gap), top, rc.left + i * (w + gap) + w, top + CardHeight()};
    }
    RECT HistoryRect() const {
        RECT rc;
        GetClientRect(hwnd_, &rc);
        return {rc.left, ToolbarHeight() + CardHeight() + S(16), rc.right, rc.bottom};
    }

    void Queue(std::initializer_list<BenchKind> kinds) {
        if (runner_.Running()) return;
        queue_.assign(kinds.begin(), kinds.end());
        StartNext();
    }
    void StartNext() {
        if (queue_.empty()) {
            KillTimer(hwnd_, kProgressTimer);
            SyncButtons();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        BenchKind k = queue_.front();
        queue_.pop_front();
        last_[static_cast<int>(k)].error.clear();
        if (runner_.Start(k, hwnd_, WM_BENCH_DONE, folder_)) SetTimer(hwnd_, kProgressTimer, 100, nullptr);
        SyncButtons();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    void Finished() {
        BenchResult r = runner_.TakeResult();
        last_[static_cast<int>(r.kind)] = r;
        if (r.error.empty()) {
            AppendBenchHistory(r);
            history_.push_back(r);
            FillHistory();
        } else if (r.error == L"Stopped") {
            queue_.clear();
        }
        StartNext();
    }
    void SyncButtons() {
        bool busy = runner_.Running();
        for (HWND b : run_) EnableWindow(b, !busy);
        EnableWindow(runAll_, !busy);
        EnableWindow(folderBtn_, !busy);
        EnableWindow(stop_, busy);
        EnableWindow(clear_, !busy && !history_.empty());
    }
    void ChooseFolder() {
        IFileOpenDialog* dlg = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return;
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dlg->SetTitle(L"Choose a folder on the drive to benchmark");
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->Show(g_main)) && SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                folder_ = path;
                CoTaskMemFree(path);
            }
            item->Release();
        }
        dlg->Release();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void FillHistory() {
        SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(list_);
        int row = 0;
        for (auto it = history_.rbegin(); it != history_.rend(); ++it, ++row) {
            const BenchResult& r = *it;
            std::wstring when = When(r.time), result, details;
            size_t h = HeadlineIndex(r.kind);
            if (h < r.metrics.size()) result = Number(r.metrics[h].value) + L" " + r.metrics[h].unit;
            for (size_t i = 0; i < r.metrics.size(); ++i)
                if (i != h)
                    details += (details.empty() ? L"" : L"  \u00b7  ") + r.metrics[i].name + L" " +
                               Number(r.metrics[i].value) + L" " + r.metrics[i].unit;
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = row;
            item.pszText = when.data();
            ListView_InsertItem(list_, &item);
            std::wstring kind = BenchName(r.kind), target = r.target;
            ListView_SetItemText(list_, row, 1, kind.data());
            ListView_SetItemText(list_, row, 2, result.data());
            ListView_SetItemText(list_, row, 3, details.data());
            ListView_SetItemText(list_, row, 4, target.data());
        }
        SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list_, nullptr, TRUE);
        SyncButtons();
    }

    // The most recent saved run of a kind, and the best headline score ever recorded.
    const BenchResult* Latest(BenchKind k) const {
        for (auto it = history_.rbegin(); it != history_.rend(); ++it)
            if (it->kind == k) return &*it;
        return nullptr;
    }
    double Best(BenchKind k) const {
        double best = 0;
        size_t h = HeadlineIndex(k);
        for (const auto& r : history_)
            if (r.kind == k && h < r.metrics.size()) best = std::max(best, r.metrics[h].value);
        return best;
    }

    void Draw(HDC dc, const RECT& rc) {
        const Palette& p = Pal();
        SetBkMode(dc, TRANSPARENT);
        Text(dc, {rc.left, rc.top, rc.right - S(220), rc.top + S(30)},
             L"Benchmarks run on this PC only; nothing is uploaded. Close busy apps for steadier results.", p.muted,
             DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        for (int i = 0; i < 3; ++i) DrawCard(dc, static_cast<BenchKind>(i), CardRect(i));
        RECT hist = HistoryRect();
        DrawRoundedPanel(dc, hist);
        Text(dc, {hist.left + S(18), hist.top + S(12), hist.right, hist.top + S(42)}, L"History", p.text,
             DT_LEFT | DT_VCENTER, g_fontTitle);
    }

    void DrawCard(HDC dc, BenchKind kind, const RECT& card) {
        const Palette& p = Pal();
        DrawRoundedPanel(dc, card);
        RECT in{card.left + S(18), card.top + S(12), card.right - S(18), card.bottom - S(14)};
        const wchar_t* titles[] = {L"CPU", L"GPU", L"Disk"};
        const wchar_t* about[] = {L"Integer and floating-point work, one thread then all threads",
                                  L"Direct3D 11 pixel shader at 1920 \u00d7 1080",
                                  L"1 GB sequential read and write, then random 4K reads"};
        int i = static_cast<int>(kind);
        Text(dc, {in.left, in.top, in.right, in.top + S(28)}, titles[i], p.text, DT_LEFT | DT_VCENTER, g_fontTitle);
        Text(dc, {in.left, in.top + S(30), in.right, in.top + S(48)}, about[i], p.muted,
             DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS, g_fontSmall);

        bool running = runner_.Running() && runner_.Kind() == kind;
        const BenchResult& mine = last_[i];
        const BenchResult* shown = !mine.metrics.empty() && mine.error.empty() ? &mine : Latest(kind);
        RECT big{in.left, in.top + S(56), in.right, in.top + S(104)};
        if (running) {
            Text(dc, big, runner_.Phase() + L"\u2026", p.text, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS, g_fontPanelTitle);
            RECT bar{in.left, big.bottom + S(10), in.right, big.bottom + S(16)};
            DrawTrack(dc, bar, runner_.Progress() * 100.0, p.accent);
        } else if (shown && HeadlineIndex(kind) < shown->metrics.size()) {
            const BenchMetric& m = shown->metrics[HeadlineIndex(kind)];
            DrawValueUnit(dc, big, Number(m.value), L" " + m.unit, g_fontHuge, g_fontPanelTitle, DT_LEFT, p.text);
            double best = Best(kind);
            std::wstring sub = m.name + (best > m.value ? L"  \u00b7  best " + Number(best) : L"  \u00b7  your best");
            Text(dc, {in.left, big.bottom, in.right, big.bottom + S(20)}, sub, p.muted, DT_LEFT | DT_VCENTER, g_fontSmall);
        } else {
            Text(dc, big, L"Not run yet", p.muted, DT_LEFT | DT_VCENTER, g_fontLarge);
        }

        int y = big.bottom + S(28);
        if (!running && !mine.error.empty() && mine.error != L"Stopped") {
            RECT err{in.left, y, in.right, in.bottom - S(40)};
            SelectObject(dc, g_fontSmall);
            SetTextColor(dc, RGB(255, 120, 100));
            DrawTextW(dc, mine.error.c_str(), -1, &err, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
        } else if (!running && shown) {
            for (size_t m = 0; m < shown->metrics.size(); ++m) {
                if (m == HeadlineIndex(kind) || y + S(22) > in.bottom - S(40)) continue;
                const BenchMetric& x = shown->metrics[m];
                Text(dc, {in.left, y, in.right, y + S(22)}, x.name, p.muted, DT_LEFT | DT_VCENTER, g_fontUnit);
                DrawValueUnit(dc, {in.left, y, in.right, y + S(22)}, Number(x.value), L" " + x.unit, g_fontUnit,
                              g_fontSmall, DT_RIGHT, p.text);
                y += S(24);
            }
        }
        // Bottom line: what will be (or was) tested.
        std::wstring target = kind == BenchKind::Disk ? folder_
                              : kind == BenchKind::Cpu ? GetCpuInfo().name
                              : shown ? shown->target
                                      : L"Main graphics adapter";
        int buttons = kind == BenchKind::Disk ? S(176) : S(88);
        Text(dc, {in.left, in.bottom - S(30), in.right - buttons, in.bottom}, target, p.muted,
             DT_LEFT | DT_VCENTER | DT_PATH_ELLIPSIS, g_fontSmall);
    }

    BenchRunner runner_;
    std::deque<BenchKind> queue_;
    BenchResult last_[3];
    std::vector<BenchResult> history_;
    std::wstring folder_;
    HWND runAll_ = nullptr, stop_ = nullptr, run_[3] = {}, folderBtn_ = nullptr, clear_ = nullptr, list_ = nullptr;
};

}  // namespace

Page* MakeBenchPage() { return new BenchPage(); }

}  // namespace tw
