// Alerts: the rule list, the rule editor and the history of alerts that fired.
#include "alerts.h"

#include <windowsx.h>

#include <cwchar>

#include "graphs.h"
#include "theme.h"
#include "visuals.h"

namespace tw {
namespace {

std::wstring When(ULONGLONG ft) {
    if (!ft) return L"Never";
    FILETIME utc{static_cast<DWORD>(ft), static_cast<DWORD>(ft >> 32)};
    SYSTEMTIME st, local;
    FileTimeToSystemTime(&utc, &st);
    SystemTimeToTzSpecificLocalTime(nullptr, &st, &local);
    wchar_t date[64], time[64];
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &local, nullptr, time, 64);
    return std::wstring(date) + L" " + time;
}

// ---------- Rule editor ----------

enum : int { IdMetric = 10, IdThreshold, IdSeconds, IdApp, IdEnabled, IdOk, IdCancel };
constexpr wchar_t kEditorClass[] = L"Taskwatch.RuleEditor";

class RuleEditor {
public:
    explicit RuleEditor(const AlertRule& r) : rule_(r) {}

    // True when the user saved; the edited rule is then in Rule().
    bool Run(HWND owner, const wchar_t* title) {
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = Proc;
            wc.hInstance = g_inst;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kEditorClass;
            RegisterClassExW(&wc);
            registered = true;
        }
        RECT orc;
        GetWindowRect(owner, &orc);
        RECT rc{0, 0, S(440), S(268)};
        AdjustWindowRectEx(&rc, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME);
        int w = rc.right - rc.left, h = rc.bottom - rc.top;
        HWND wnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kEditorClass, title,
                                   WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, orc.left + (orc.right - orc.left - w) / 2,
                                   orc.top + (orc.bottom - orc.top - h) / 2, w, h, owner, nullptr, g_inst, this);
        if (!wnd) return false;
        RunModal(wnd, owner);
        return saved_;
    }
    const AlertRule& Rule() const { return rule_; }

private:
    static LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<RuleEditor*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<RuleEditor*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->hwnd_ = h;
        }
        return self ? self->Handle(msg, wp, lp) : DefWindowProcW(h, msg, wp, lp);
    }

    HWND Label(const wchar_t* text, int x, int y, int w) {
        HWND l = CreateLabel(hwnd_, text);
        MoveWindow(l, x, y, w, S(26), FALSE);
        return l;
    }

    void UpdateUnit() {
        int m = ComboBox_GetCurSel(metric_);
        if (m < 0) return;
        AlertMetric metric = static_cast<AlertMetric>(m);
        SetWindowTextW(unit_, MetricUnit(metric));
        EnableWindow(app_, MetricPerApp(metric));
        EnableWindow(appLabel_, MetricPerApp(metric));
    }

    LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_CREATE: {
                int x = S(20), lw = S(110), fx = x + lw, fw = S(290), y = S(20), step = S(38);
                Label(L"When", x, y, lw);
                metric_ = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                          fx, y, fw, S(300), hwnd_, reinterpret_cast<HMENU>(IdMetric), g_inst, nullptr);
                SendMessageW(metric_, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
                for (int i = 0; i < static_cast<int>(AlertMetric::Count); ++i)
                    ComboBox_AddString(metric_, MetricName(static_cast<AlertMetric>(i)));
                ComboBox_SetCurSel(metric_, static_cast<int>(rule_.metric));
                y += step;
                Label(L"is above", x, y, lw);
                threshold_ = CreateFilterBox(hwnd_, IdThreshold, L"");
                MoveWindow(threshold_, fx, y, S(120), S(26), FALSE);
                unit_ = Label(L"", fx + S(130), y, S(80));
                y += step;
                Label(L"for at least", x, y, lw);
                seconds_ = CreateFilterBox(hwnd_, IdSeconds, L"");
                MoveWindow(seconds_, fx, y, S(120), S(26), FALSE);
                Label(L"seconds", fx + S(130), y, S(80));
                y += step;
                appLabel_ = Label(L"App", x, y, lw);
                app_ = CreateFilterBox(hwnd_, IdApp, L"Any app, or a name like chrome.exe");
                MoveWindow(app_, fx, y, fw, S(26), FALSE);
                y += step;
                enabled_ = CreateCheckbox(hwnd_, IdEnabled, L"Enabled");
                MoveWindow(enabled_, fx, y, S(200), S(24), FALSE);
                Button_SetCheck(enabled_, rule_.enabled ? BST_CHECKED : BST_UNCHECKED);

                wchar_t t[32];
                swprintf(t, 32, L"%g", rule_.threshold);
                SetWindowTextW(threshold_, t);
                SetWindowTextW(seconds_, std::to_wstring(rule_.seconds).c_str());
                SetWindowTextW(app_, rule_.app.c_str());
                UpdateUnit();

                RECT rc;
                GetClientRect(hwnd_, &rc);
                HWND ok = CreateButton(hwnd_, IdOk, L"Save");
                HWND cancel = CreateButton(hwnd_, IdCancel, L"Cancel");
                int bw = S(100), bh = S(30), by = rc.bottom - S(16) - bh;
                MoveWindow(cancel, rc.right - S(20) - bw, by, bw, bh, FALSE);
                MoveWindow(ok, rc.right - S(20) - bw * 2 - S(8), by, bw, bh, FALSE);
                ThemeTopLevel(hwnd_);
                SetFocus(threshold_);
                return 0;
            }
            case WM_ERASEBKGND: {
                RECT rc;
                GetClientRect(hwnd_, &rc);
                FillRect(reinterpret_cast<HDC>(wp), &rc, BgBrush());
                return 1;
            }
            case WM_CTLCOLORSTATIC:
            case WM_CTLCOLORBTN:
            case WM_CTLCOLOREDIT:
            case WM_CTLCOLORLISTBOX: {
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
                if (LOWORD(wp) == IdMetric && HIWORD(wp) == CBN_SELCHANGE) UpdateUnit();
                if (LOWORD(wp) == IdOk || LOWORD(wp) == IDOK) Save();
                if (LOWORD(wp) == IdCancel || LOWORD(wp) == IDCANCEL) DestroyWindow(hwnd_);
                return 0;
            case WM_CLOSE: DestroyWindow(hwnd_); return 0;
        }
        return DefWindowProcW(hwnd_, msg, wp, lp);
    }

    void Save() {
        std::wstring t = WindowText(threshold_), s = WindowText(seconds_);
        wchar_t* end = nullptr;
        double threshold = wcstod(t.c_str(), &end);
        bool thresholdOk = !t.empty() && end && *end == 0 && threshold >= 0;
        int seconds = _wtoi(s.c_str());
        if (!thresholdOk) {
            InfoBox(hwnd_, L"Enter the limit as a number, for example 90.", MB_ICONWARNING);
            SetFocus(threshold_);
            return;
        }
        if (seconds < 1 || seconds > 3600) {
            InfoBox(hwnd_, L"Enter a duration between 1 and 3600 seconds.", MB_ICONWARNING);
            SetFocus(seconds_);
            return;
        }
        AlertRule r;
        r.metric = static_cast<AlertMetric>(std::max(0, ComboBox_GetCurSel(metric_)));
        r.threshold = threshold;
        r.seconds = seconds;
        r.app = MetricPerApp(r.metric) ? WindowText(app_) : L"";
        r.enabled = Button_GetCheck(enabled_) == BST_CHECKED;
        rule_ = r;
        saved_ = true;
        DestroyWindow(hwnd_);
    }

    AlertRule rule_;
    bool saved_ = false;
    HWND hwnd_ = nullptr, metric_ = nullptr, threshold_ = nullptr, seconds_ = nullptr, app_ = nullptr,
         appLabel_ = nullptr, enabled_ = nullptr, unit_ = nullptr;
};

// ---------- Page ----------

enum : int { IdRules = 30, IdHistory, IdAdd, IdEdit, IdToggle, IdDelete, IdClear };
enum RuleCol { RState, RRule, RLast, RCount };
const ColumnDef kRuleCols[RCount] = {
    {L"State", 80, LVCFMT_LEFT}, {L"Rule", 420, LVCFMT_LEFT}, {L"Last alert", 170, LVCFMT_LEFT}};
enum HistoryCol { HTime, HAlert, HCount };
const ColumnDef kHistoryCols[HCount] = {{L"Time", 170, LVCFMT_LEFT}, {L"Alert", 640, LVCFMT_LEFT}};

class AlertsPage : public Page {
public:
    const wchar_t* Title() const override { return L"Alerts"; }
    void OnTick() override { Refresh(); }
    void OnShown() override { Refresh(); }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override;

protected:
    void OnCreate() override;
    void OnLayout(int width, int height) override;

private:
    void Refresh();
    void Edit(int index);
    void UpdateButtons();
    int Selected() const { return SelectedIndex(rules_); }

    HWND rules_ = nullptr, history_ = nullptr, add_ = nullptr, edit_ = nullptr, toggle_ = nullptr, delete_ = nullptr,
         clear_ = nullptr, historyLabel_ = nullptr, note_ = nullptr;
};

void AlertsPage::OnCreate() {
    add_ = CreateButton(hwnd_, IdAdd, L"Add rule");
    edit_ = CreateButton(hwnd_, IdEdit, L"Edit");
    toggle_ = CreateButton(hwnd_, IdToggle, L"Turn off");
    delete_ = CreateButton(hwnd_, IdDelete, L"Delete");
    note_ = CreateLabel(hwnd_, L"Alerts show as Windows notifications from the Taskwatch tray icon.");
    rules_ = CreateListView(hwnd_, IdRules, kRuleCols, RCount);
    historyLabel_ = CreateLabel(hwnd_, L"Alert history");
    SendMessageW(historyLabel_, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontStrong), TRUE);
    clear_ = CreateButton(hwnd_, IdClear, L"Clear history");
    history_ = CreateListView(hwnd_, IdHistory, kHistoryCols, HCount);
    UpdateButtons();
}

void AlertsPage::OnLayout(int w, int h) {
    int bar = S(28), gap = S(8), bw = S(96);
    MoveWindow(add_, 0, 0, bw, bar, TRUE);
    MoveWindow(edit_, bw + gap, 0, bw, bar, TRUE);
    MoveWindow(toggle_, (bw + gap) * 2, 0, bw, bar, TRUE);
    MoveWindow(delete_, (bw + gap) * 3, 0, bw, bar, TRUE);
    int noteX = (bw + gap) * 4 + S(8);
    MoveWindow(note_, noteX, 0, std::max(0, w - noteX), bar, TRUE);
    int top = bar + gap;
    int rulesH = std::max(S(120), (h - top) * 2 / 5);
    MoveWindow(rules_, 0, top, w, rulesH, TRUE);
    int hy = top + rulesH + S(14);
    MoveWindow(historyLabel_, 0, hy, S(200), bar, TRUE);
    MoveWindow(clear_, w - S(120), hy, S(120), bar, TRUE);
    int ly = hy + bar + gap;
    MoveWindow(history_, 0, ly, w, std::max(0, h - ly), TRUE);
}

void AlertsPage::Refresh() {
    SetListCount(rules_, static_cast<int>(AlertRules().size()));
    SetListCount(history_, static_cast<int>(AlertHistory().size()));
    UpdateButtons();
}

void AlertsPage::UpdateButtons() {
    int sel = Selected();
    bool any = sel >= 0 && sel < static_cast<int>(AlertRules().size());
    EnableWindow(edit_, any);
    EnableWindow(toggle_, any);
    EnableWindow(delete_, any);
    SetWindowTextW(toggle_, any && !AlertRules()[sel].enabled ? L"Turn on" : L"Turn off");
    EnableWindow(clear_, !AlertHistory().empty());
}

void AlertsPage::Edit(int index) {
    auto& rules = AlertRules();
    bool adding = index < 0;
    AlertRule start = adding ? AlertRule{} : rules[index];
    RuleEditor ed(start);
    if (!ed.Run(g_main, adding ? L"Add alert rule" : L"Edit alert rule")) return;
    AlertRule r = ed.Rule();
    if (adding) {
        rules.push_back(r);
        index = static_cast<int>(rules.size()) - 1;
    } else {
        r.lastFiredTime = rules[index].lastFiredTime;
        rules[index] = r;  // runtime state starts over: the condition is new
    }
    SaveAlertRules();
    Refresh();
    SelectIndex(rules_, index);
    UpdateButtons();
}

LRESULT AlertsPage::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_COMMAND: {
            if (HIWORD(wp) != BN_CLICKED) break;
            auto& rules = AlertRules();
            int sel = Selected();
            bool valid = sel >= 0 && sel < static_cast<int>(rules.size());
            switch (LOWORD(wp)) {
                case IdAdd: Edit(-1); break;
                case IdEdit:
                    if (valid) Edit(sel);
                    break;
                case IdToggle:
                    if (valid) {
                        rules[sel].enabled = !rules[sel].enabled;
                        SaveAlertRules();
                        Refresh();
                    }
                    break;
                case IdDelete:
                    if (valid && ConfirmBox(g_main, L"Delete the rule \"" + DescribeRule(rules[sel]) + L"\"?", L"Alerts")) {
                        rules.erase(rules.begin() + sel);
                        SaveAlertRules();
                        SelectIndex(rules_, -1);
                        Refresh();
                    }
                    break;
                case IdClear:
                    if (ConfirmBox(g_main, L"Clear the alert history?", L"Alerts")) {
                        ClearAlertHistory();
                        Refresh();
                    }
                    break;
            }
            return 0;
        }
        case WM_NOTIFY: {
            auto* nm = reinterpret_cast<NMHDR*>(lp);
            if (nm->code == LVN_GETDISPINFOW) {
                LVITEMW& it = reinterpret_cast<NMLVDISPINFOW*>(nm)->item;
                if (!(it.mask & LVIF_TEXT)) return 0;
                std::wstring s;
                if (nm->hwndFrom == rules_) {
                    const auto& rules = AlertRules();
                    if (it.iItem < 0 || it.iItem >= static_cast<int>(rules.size())) return 0;
                    const AlertRule& r = rules[it.iItem];
                    switch (it.iSubItem) {
                        case RState: s = r.enabled ? L"● On" : L"○ Off"; break;
                        case RRule: s = DescribeRule(r); break;
                        case RLast: s = When(r.lastFiredTime); break;
                    }
                } else if (nm->hwndFrom == history_) {
                    const auto& h = AlertHistory();
                    // Newest first.
                    if (it.iItem < 0 || it.iItem >= static_cast<int>(h.size())) return 0;
                    const AlertEvent& e = h[h.size() - 1 - static_cast<size_t>(it.iItem)];
                    s = it.iSubItem == HTime ? When(e.time) : e.detail;
                }
                lstrcpynW(it.pszText, s.c_str(), it.cchTextMax);
                return 0;
            }
            if (nm->hwndFrom == rules_) {
                if (nm->code == LVN_ITEMCHANGED) UpdateButtons();
                if (nm->code == NM_DBLCLK || nm->code == NM_RETURN) {
                    int sel = Selected();
                    if (sel >= 0) Edit(sel);
                }
                if (nm->code == NM_CUSTOMDRAW) {
                    auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(nm);
                    if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                    if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
                    if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                        size_t i = cd->nmcd.dwItemSpec;
                        const auto& rules = AlertRules();
                        bool on = i < rules.size() && rules[i].enabled;
                        cd->clrText = cd->iSubItem == RState ? (on ? RGB(72, 199, 116) : Pal().muted)
                                                             : (on ? Pal().text : Pal().muted);
                        return CDRF_DODEFAULT;
                    }
                }
            }
            return 0;
        }
    }
    return Page::HandleMessage(msg, wp, lp);
}

}  // namespace

Page* MakeAlertsPage() { return new AlertsPage(); }

}  // namespace tw
