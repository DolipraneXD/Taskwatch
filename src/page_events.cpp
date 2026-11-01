// Crashes & events: app crashes, blue screens, unexpected shutdowns and hardware errors from Windows' event logs,
// with a summary, the full text of each event, and a report that can be saved as a text file.
#include "events.h"

#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>

#include <fstream>
#include <filesystem>
#include <memory>
#include <thread>

#include "graphs.h"
#include "theme.h"
#include "visuals.h"

namespace tw {
namespace {

enum : int { IdRange = 10, IdType, IdFilter, IdRefresh, IdReport, IdList, IdDetail };
constexpr UINT WM_EVENTS_READ = WM_APP + 70;

struct Range {
    int days;
    const wchar_t* label;
};
const Range kRanges[] = {{1, L"Last 24 hours"}, {7, L"Last 7 days"}, {30, L"Last 30 days"}, {90, L"Last 90 days"},
                         {0, L"Everything in the logs"}};

enum Col { CTime, CType, CSource, CDetails, CMeaning, CCount };
const ColumnDef kCols[CCount] = {
    {L"Time", 160, LVCFMT_LEFT}, {L"Type", 160, LVCFMT_LEFT}, {L"Source", 200, LVCFMT_LEFT}, {L"Details", 400, LVCFMT_LEFT},
    {L"What it means", 500, LVCFMT_LEFT}};

struct ReadResult {
    unsigned generation;
    std::vector<SystemEvent> events;
    std::wstring error;
};

std::wstring WithCrLf(const std::wstring& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\n' && (i == 0 || s[i - 1] != L'\r')) out += L'\r';
        out += s[i];
    }
    return out;
}

class EventsPage : public Page {
public:
    const wchar_t* Title() const override { return L"Crashes && events"; }
    void OnShown() override {
        // Fresh on first visit, and again after a few minutes away.
        if (!loading_ && (!loadedAt_ || GetTickCount64() - loadedAt_ > 5 * 60 * 1000)) Load();
    }
    void FocusFilter() override {
        SetFocus(filter_);
        Edit_SetSel(filter_, 0, -1);
    }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override;

protected:
    void OnCreate() override;
    void OnLayout(int width, int height) override;

private:
    void Load();
    void ApplyFilter();
    void ShowSelected();
    void SaveReport();
    void Paint(HDC dc, const RECT& rc);
    LRESULT OnNotify(NMHDR* nm);
    int TypeFilter() const { return ComboBox_GetCurSel(type_) - 1; }  // -1: all types

    HWND range_ = nullptr, type_ = nullptr, filter_ = nullptr, refresh_ = nullptr, report_ = nullptr, list_ = nullptr,
         detail_ = nullptr;
    std::vector<SystemEvent> events_;
    std::vector<size_t> view_;
    std::wstring error_;
    unsigned generation_ = 0;
    bool loading_ = false;
    ULONGLONG loadedAt_ = 0;
    RECT chipsArea_{};
    std::vector<std::pair<RECT, int>> chips_;  // rect, kind (-1 for all)
};

HWND MakeCombo(HWND parent, int id) {
    HWND c = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
                             0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_inst, nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    return c;
}

void EventsPage::OnCreate() {
    range_ = MakeCombo(hwnd_, IdRange);
    for (const auto& r : kRanges) ComboBox_AddString(range_, r.label);
    ComboBox_SetCurSel(range_, 2);
    type_ = MakeCombo(hwnd_, IdType);
    ComboBox_AddString(type_, L"All types");
    for (int k = 0; k < static_cast<int>(EventKind::Count); ++k)
        ComboBox_AddString(type_, EventKindName(static_cast<EventKind>(k), true));
    ComboBox_SetCurSel(type_, 0);
    filter_ = CreateFilterBox(hwnd_, IdFilter, L"Filter by app, service or text  (Ctrl+F)");
    refresh_ = CreateButton(hwnd_, IdRefresh, L"Refresh");
    report_ = CreateButton(hwnd_, IdReport, L"Save report...");
    list_ = CreateListView(hwnd_, IdList, kCols, CCount);
    ListView_SetExtendedListViewStyleEx(list_, LVS_EX_INFOTIP, LVS_EX_INFOTIP);  // hover shows the whole explanation
    detail_ = CreateWindowExW(0, WC_EDITW, L"",
                              WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 0, 0, 0,
                              0, hwnd_, reinterpret_cast<HMENU>(IdDetail), g_inst, nullptr);
    SendMessageW(detail_, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    SendMessageW(detail_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(S(8), S(8)));
}

void EventsPage::OnLayout(int w, int h) {
    int bar = S(28), gap = S(8);
    int x = 0;
    MoveWindow(range_, x, 0, S(170), S(300), TRUE);
    x += S(170) + gap;
    MoveWindow(type_, x, 0, S(190), S(300), TRUE);
    x += S(190) + gap;
    MoveWindow(report_, w - S(120), 0, S(120), bar, TRUE);
    MoveWindow(refresh_, w - S(120) - gap - S(90), 0, S(90), bar, TRUE);
    MoveWindow(filter_, x, 0, std::max(S(120), w - S(120) - gap - S(90) - gap - x), bar, TRUE);
    chipsArea_ = {0, bar + gap, w, bar + gap + S(32)};
    int top = chipsArea_.bottom + gap;
    int detailH = std::max(S(110), (h - top) * 3 / 10);
    MoveWindow(list_, 0, top, w, std::max(0, h - top - detailH - gap), TRUE);
    // "What it means" takes whatever width the other columns leave.
    RECT lc;
    GetClientRect(list_, &lc);
    int used = 0;
    for (int c = 0; c < CMeaning; ++c) used += ListView_GetColumnWidth(list_, c);
    // Room for the vertical scroll bar even before rows arrive, so no horizontal one appears.
    if (!(GetWindowLongW(list_, GWL_STYLE) & WS_VSCROLL)) used += GetSystemMetrics(SM_CXVSCROLL);
    ListView_SetColumnWidth(list_, CMeaning, std::max(S(260), static_cast<int>(lc.right) - used - 1));
    MoveWindow(detail_, 0, h - detailH, w, detailH, TRUE);
    InvalidateRect(hwnd_, &chipsArea_, FALSE);
}

void EventsPage::Load() {
    loading_ = true;
    unsigned gen = ++generation_;
    int days = kRanges[std::max(0, ComboBox_GetCurSel(range_))].days;
    HWND target = hwnd_;
    EnableWindow(refresh_, FALSE);
    InvalidateRect(hwnd_, &chipsArea_, FALSE);
    std::thread([target, gen, days] {
        auto* r = new ReadResult{gen, {}, {}};
        r->events = ReadSystemEvents(days, r->error);
        if (!PostMessageW(target, WM_EVENTS_READ, 0, reinterpret_cast<LPARAM>(r))) delete r;
    }).detach();
}

void EventsPage::ApplyFilter() {
    std::wstring text = Lower(WindowText(filter_));
    int kind = TypeFilter();
    view_.clear();
    for (size_t i = 0; i < events_.size(); ++i) {
        const SystemEvent& e = events_[i];
        if (kind >= 0 && static_cast<int>(e.kind) != kind) continue;
        if (!text.empty() && !Contains(Lower(e.source), text) && !Contains(Lower(e.summary), text) &&
            !Contains(Lower(e.message), text) && !Contains(Lower(EventKindName(e.kind)), text))
            continue;
        view_.push_back(i);
    }
    SetListCount(list_, static_cast<int>(view_.size()));
    SelectIndex(list_, view_.empty() ? -1 : 0);
    ShowSelected();
    InvalidateRect(hwnd_, &chipsArea_, FALSE);
}

void EventsPage::ShowSelected() {
    int sel = SelectedIndex(list_);
    std::wstring text;
    if (sel >= 0 && sel < static_cast<int>(view_.size())) {
        const SystemEvent& e = events_[view_[sel]];
        text = EventLocalTime(e.time) + L"  ·  " + EventKindName(e.kind) + L"  ·  " + e.source + L"\r\n" + e.summary +
               (e.meaning.empty() ? L"" : L"\r\n\r\nWhat it means: " + e.meaning) + L"\r\n\r\n" + WithCrLf(e.message) + L"\r\n\r\n(" + e.provider + L", event " + std::to_wstring(e.id) + L")";
    } else if (!loading_ && events_.empty()) {
        text = error_.empty() ? L"No crashes or problems logged in this range." : error_;
    }
    SetWindowTextW(detail_, text.c_str());
}

void EventsPage::SaveReport() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t file[MAX_PATH];
    swprintf(file, MAX_PATH, L"Taskwatch-crash-report-%04u%02u%02u.txt", st.wYear, st.wMonth, st.wDay);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_main;
    ofn.lpstrFilter = L"Text files (*.txt)\0*.txt\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"txt";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return;

    // The report covers what the list shows, so a type or text filter narrows it too.
    std::vector<SystemEvent> shown;
    for (size_t i : view_) shown.push_back(events_[i]);
    std::wstring range = kRanges[std::max(0, ComboBox_GetCurSel(range_))].label;
    if (TypeFilter() >= 0) range += std::wstring(L", ") + EventKindName(static_cast<EventKind>(TypeFilter()), true);
    if (std::wstring f = WindowText(filter_); !f.empty()) range += L", matching \"" + f + L"\"";
    std::wstring report = FormatEventReport(shown, range);

    int n = WideCharToMultiByte(CP_UTF8, 0, report.c_str(), static_cast<int>(report.size()), nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, report.c_str(), static_cast<int>(report.size()), utf8.data(), n, nullptr, nullptr);
    std::ofstream o(std::filesystem::path(file), std::ios::binary | std::ios::trunc);
    o << "\xEF\xBB\xBF" << utf8;  // BOM so Notepad and other editors pick UTF-8
    o.close();
    if (!o) {
        InfoBox(g_main, L"Couldn't save the report to:\n" + std::wstring(file), MB_ICONERROR);
        return;
    }
    if (ConfirmBox(g_main, L"Saved the report to:\n" + std::wstring(file) + L"\n\nOpen it now?", L"Crash report"))
        ShellExecuteW(g_main, L"open", file, nullptr, nullptr, SW_SHOWNORMAL);
}

void EventsPage::Paint(HDC dc, const RECT& rc) {
    FillRect(dc, &rc, BgBrush());
    const Palette& p = Pal();
    chips_.clear();
    SetBkMode(dc, TRANSPARENT);
    RECT area = chipsArea_;
    if (loading_ || !error_.empty()) {
        SelectObject(dc, g_font);
        SetTextColor(dc, error_.empty() ? p.muted : RGB(240, 80, 80));
        const wchar_t* msg = loading_ ? L"Reading Windows' event logs…" : error_.c_str();
        DrawTextW(dc, msg, -1, &area, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (loading_) return;
    }
    size_t counts[static_cast<size_t>(EventKind::Count)] = {};
    for (const auto& e : events_) ++counts[static_cast<size_t>(e.kind)];
    int x = area.left, h = area.bottom - area.top;
    auto chip = [&](int kind, const std::wstring& text, COLORREF dot) {
        SelectObject(dc, g_font);
        SIZE sz{};
        GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &sz);
        int w = sz.cx + S(36);
        if (x + w > area.right) return;
        RECT r{x, area.top + S(2), x + w, area.bottom - S(2)};
        bool active = TypeFilter() == kind;
        HBRUSH fill = CreateSolidBrush(active ? p.selection : p.control);
        HPEN pen = CreatePen(PS_SOLID, 1, active ? p.accent : p.border);
        HGDIOBJ ob = SelectObject(dc, fill), op = SelectObject(dc, pen);
        RoundRect(dc, r.left, r.top, r.right, r.bottom, h - S(4), h - S(4));
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(fill);
        DeleteObject(pen);
        HBRUSH db = CreateSolidBrush(dot);
        HPEN dp = CreatePen(PS_SOLID, 1, dot);
        ob = SelectObject(dc, db);
        op = SelectObject(dc, dp);
        int cy = (r.top + r.bottom) / 2;
        Ellipse(dc, r.left + S(12), cy - S(4), r.left + S(20), cy + S(4));
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(db);
        DeleteObject(dp);
        RECT t{r.left + S(26), r.top, r.right - S(8), r.bottom};
        SetTextColor(dc, p.text);
        DrawTextW(dc, text.c_str(), -1, &t, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        chips_.push_back({r, kind});
        x = r.right + S(8);
    };
    chip(-1, std::to_wstring(events_.size()) + L"  All", p.muted);
    for (size_t k = 0; k < std::size(counts); ++k)
        if (counts[k]) {
            EventKind kind = static_cast<EventKind>(k);
            chip(static_cast<int>(k), std::to_wstring(counts[k]) + L"  " + EventKindName(kind, counts[k] != 1),
                 EventKindColor(kind));
        }
    if (events_.empty() && error_.empty()) {
        RECT t{x + S(8), area.top, area.right, area.bottom};
        SetTextColor(dc, RGB(72, 199, 116));
        DrawTextW(dc, L"No crashes or problems logged in this range.", -1, &t, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
}

LRESULT EventsPage::OnNotify(NMHDR* nm) {
    if (nm->hwndFrom != list_) return 0;
    switch (nm->code) {
        case LVN_GETDISPINFOW: {
            LVITEMW& it = reinterpret_cast<NMLVDISPINFOW*>(nm)->item;
            if (!(it.mask & LVIF_TEXT) || it.iItem < 0 || it.iItem >= static_cast<int>(view_.size())) break;
            const SystemEvent& e = events_[view_[it.iItem]];
            std::wstring s;
            switch (it.iSubItem) {
                case CTime: s = EventLocalTime(e.time); break;
                case CType: s = EventKindName(e.kind); break;
                case CSource: s = e.source; break;
                case CDetails: s = e.summary; break;
                case CMeaning: s = e.meaning; break;
            }
            lstrcpynW(it.pszText, s.c_str(), it.cchTextMax);
            break;
        }
        case LVN_ITEMCHANGED: ShowSelected(); break;
        case LVN_GETINFOTIPW: {
            auto* tip = reinterpret_cast<NMLVGETINFOTIPW*>(nm);
            if (tip->iItem >= 0 && tip->iItem < static_cast<int>(view_.size()))
                lstrcpynW(tip->pszText, events_[view_[tip->iItem]].meaning.c_str(), tip->cchTextMax);
            break;
        }
        case NM_CUSTOMDRAW: {
            auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(nm);
            switch (cd->nmcd.dwDrawStage) {
                case CDDS_PREPAINT: return CDRF_NOTIFYITEMDRAW;
                case CDDS_ITEMPREPAINT: return CDRF_NOTIFYSUBITEMDRAW;
                case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
                    size_t i = cd->nmcd.dwItemSpec;
                    bool typeCell = cd->iSubItem == CType && i < view_.size();
                    cd->clrText = typeCell ? EventKindColor(events_[view_[i]].kind) : Pal().text;
                    return CDRF_DODEFAULT;
                }
            }
            break;
        }
    }
    return 0;
}

LRESULT EventsPage::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT:
            PaintBuffered(hwnd_, [this](HDC dc, const RECT& rc) { Paint(dc, rc); });
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_LBUTTONDOWN: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            for (const auto& [r, kind] : chips_)
                if (PtInRect(&r, pt)) {
                    ComboBox_SetCurSel(type_, kind + 1);
                    ApplyFilter();
                }
            return 0;
        }
        case WM_EVENTS_READ: {
            std::unique_ptr<ReadResult> r(reinterpret_cast<ReadResult*>(lp));
            if (r->generation != generation_) return 0;  // a newer read is under way
            loading_ = false;
            loadedAt_ = GetTickCount64();
            events_ = std::move(r->events);
            error_ = r->error;
            EnableWindow(refresh_, TRUE);
            ApplyFilter();
            return 0;
        }
        case WM_NOTIFY: return OnNotify(reinterpret_cast<NMHDR*>(lp));
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IdRange:
                    if (HIWORD(wp) == CBN_SELCHANGE) Load();
                    break;
                case IdType:
                    if (HIWORD(wp) == CBN_SELCHANGE) ApplyFilter();
                    break;
                case IdFilter:
                    if (HIWORD(wp) == EN_CHANGE) ApplyFilter();
                    break;
                case IdRefresh:
                    if (HIWORD(wp) == BN_CLICKED) Load();
                    break;
                case IdReport:
                    if (HIWORD(wp) == BN_CLICKED) SaveReport();
                    break;
            }
            return 0;
    }
    return Page::HandleMessage(msg, wp, lp);
}

}  // namespace

Page* MakeEventsPage() { return new EventsPage(); }

}  // namespace tw
