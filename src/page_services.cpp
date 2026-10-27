#include "common.h"

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <map>
#include <thread>

namespace tw {
namespace {

enum Col { CName, CDisplay, CPid, CStatus, CStart, CCount };
const ColumnDef kCols[CCount] = {
    {L"Name", 180, LVCFMT_LEFT},   {L"Description", 320, LVCFMT_LEFT},   {L"PID", 64, LVCFMT_RIGHT},
    {L"Status", 110, LVCFMT_LEFT}, {L"Startup type", 150, LVCFMT_LEFT},
};
enum : int { IdList = 10, IdFilter, IdStart, IdStop, IdRestart, IdOpenServices, IdStatus };
enum : UINT { CmdStart = 100, CmdStop, CmdRestart, CmdCopy };
enum Action { ActStart, ActStop, ActRestart };
constexpr UINT WM_ACTION_DONE = WM_APP + 1;

struct Svc {
    std::wstring name, display, startType;
    DWORD pid = 0, state = 0;
};

const wchar_t* StateText(DWORD s) {
    switch (s) {
        case SERVICE_STOPPED: return L"Stopped";
        case SERVICE_START_PENDING: return L"Starting";
        case SERVICE_STOP_PENDING: return L"Stopping";
        case SERVICE_RUNNING: return L"Running";
        case SERVICE_CONTINUE_PENDING: return L"Resuming";
        case SERVICE_PAUSE_PENDING: return L"Pausing";
        case SERVICE_PAUSED: return L"Paused";
    }
    return L"";
}

std::wstring QueryStartType(SC_HANDLE scm, const std::wstring& name) {
    SC_HANDLE s = OpenServiceW(scm, name.c_str(), SERVICE_QUERY_CONFIG);
    if (!s) return L"";
    std::wstring result;
    DWORD needed = 0;
    QueryServiceConfigW(s, nullptr, 0, &needed);
    std::vector<BYTE> buf(needed ? needed : 1);
    if (needed && QueryServiceConfigW(s, reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buf.data()), needed, &needed)) {
        switch (reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buf.data())->dwStartType) {
            case SERVICE_BOOT_START: result = L"Boot"; break;
            case SERVICE_SYSTEM_START: result = L"System"; break;
            case SERVICE_AUTO_START: {
                result = L"Automatic";
                SERVICE_DELAYED_AUTO_START_INFO delayed{};
                DWORD n = 0;
                if (QueryServiceConfig2W(s, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, reinterpret_cast<LPBYTE>(&delayed),
                                         sizeof(delayed), &n) &&
                    delayed.fDelayedAutostart)
                    result = L"Automatic (delayed)";
                break;
            }
            case SERVICE_DEMAND_START: result = L"Manual"; break;
            case SERVICE_DISABLED: result = L"Disabled"; break;
        }
    }
    CloseServiceHandle(s);
    return result;
}

bool WaitForState(SC_HANDLE s, DWORD target) {
    for (int i = 0; i < 120; ++i) {
        SERVICE_STATUS_PROCESS ss{};
        DWORD n = 0;
        if (!QueryServiceStatusEx(s, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ss), sizeof(ss), &n))
            return false;
        if (ss.dwCurrentState == target) return true;
        Sleep(250);
    }
    return false;
}

DWORD RunServiceAction(const std::wstring& name, Action action) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return GetLastError();
    SC_HANDLE s = OpenServiceW(scm, name.c_str(), SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS);
    DWORD err = ERROR_SUCCESS;
    if (!s) {
        err = GetLastError();
    } else {
        if (action == ActStop || action == ActRestart) {
            SERVICE_STATUS st{};
            if (ControlService(s, SERVICE_CONTROL_STOP, &st)) {
                if (!WaitForState(s, SERVICE_STOPPED)) err = ERROR_SERVICE_REQUEST_TIMEOUT;
            } else {
                err = GetLastError();
                if (action == ActRestart && err == ERROR_SERVICE_NOT_ACTIVE) err = ERROR_SUCCESS;
            }
        }
        if (err == ERROR_SUCCESS && (action == ActStart || action == ActRestart)) {
            if (StartServiceW(s, 0, nullptr)) {
                if (!WaitForState(s, SERVICE_RUNNING)) err = ERROR_SERVICE_REQUEST_TIMEOUT;
            } else {
                err = GetLastError();
            }
        }
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    return err;
}

class ServicesPage : public Page {
public:
    const wchar_t* Title() const override { return L"Services"; }
    void OnTick() override { Reload(); }
    void OnShown() override {
        Reload();
        SetFocus(list_);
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
    void Reload();
    void Rebuild();
    void UpdateButtons();
    const Svc* Selected() const;
    void Start(Action action);
    LRESULT OnNotify(NMHDR* nm);
    void ShowMenu(LPARAM lp);

    HWND list_ = nullptr, filter_ = nullptr, startBtn_ = nullptr, stopBtn_ = nullptr, restartBtn_ = nullptr,
         openBtn_ = nullptr, status_ = nullptr;
    std::vector<Svc> all_, rows_;
    std::map<std::wstring, std::wstring> startTypes_;
    std::wstring selName_, pendingName_;
    bool updating_ = false, busy_ = false;
    int sortCol_ = CName;
    bool sortAsc_ = true;
};

void ServicesPage::OnCreate() {
    filter_ = CreateFilterBox(hwnd_, IdFilter, L"Filter services  (Ctrl+F)");
    startBtn_ = CreateButton(hwnd_, IdStart, L"Start");
    stopBtn_ = CreateButton(hwnd_, IdStop, L"Stop");
    restartBtn_ = CreateButton(hwnd_, IdRestart, L"Restart");
    openBtn_ = CreateButton(hwnd_, IdOpenServices, L"Open Services");
    status_ = CreateLabel(hwnd_, L"");
    list_ = CreateListView(hwnd_, IdList, kCols, CCount);
    SetSortArrow(list_, sortCol_, sortAsc_, CCount);
    UpdateButtons();
}

void ServicesPage::OnLayout(int w, int h) {
    int bar = S(28), gap = S(6), bw = S(84);
    int fw = std::min(S(300), w / 3);
    MoveWindow(filter_, 0, 0, fw, bar, TRUE);
    MoveWindow(status_, fw + S(12), 0, std::max(0, w - fw - S(12) - (bw + gap) * 3 - S(120) - gap * 2), bar, TRUE);
    int x = w - S(120);
    MoveWindow(openBtn_, x, 0, S(120), bar, TRUE);
    x -= gap + bw;
    MoveWindow(restartBtn_, x, 0, bw, bar, TRUE);
    x -= gap + bw;
    MoveWindow(stopBtn_, x, 0, bw, bar, TRUE);
    x -= gap + bw;
    MoveWindow(startBtn_, x, 0, bw, bar, TRUE);
    MoveWindow(list_, 0, bar + gap, w, std::max(0, h - bar - gap), TRUE);
}

void ServicesPage::Reload() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE);
    if (!scm) return;
    std::vector<Svc> list;
    DWORD needed = 0, count = 0, resume = 0;
    std::vector<BYTE> buf(64 * 1024);
    for (;;) {
        BOOL ok = EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, buf.data(),
                                        static_cast<DWORD>(buf.size()), &needed, &count, &resume, nullptr);
        DWORD err = ok ? ERROR_SUCCESS : GetLastError();
        if (!ok && err != ERROR_MORE_DATA) break;
        auto* items = reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW*>(buf.data());
        for (DWORD i = 0; i < count; ++i) {
            Svc s;
            s.name = items[i].lpServiceName;
            s.display = items[i].lpDisplayName ? items[i].lpDisplayName : L"";
            s.state = items[i].ServiceStatusProcess.dwCurrentState;
            s.pid = items[i].ServiceStatusProcess.dwProcessId;
            auto it = startTypes_.find(s.name);
            if (it == startTypes_.end()) it = startTypes_.emplace(s.name, QueryStartType(scm, s.name)).first;
            s.startType = it->second;
            list.push_back(std::move(s));
        }
        if (ok) break;
        if (needed > buf.size()) buf.resize(needed);
    }
    CloseServiceHandle(scm);
    all_.swap(list);
    Rebuild();
}

void ServicesPage::Rebuild() {
    std::wstring filter = Lower(WindowText(filter_));
    rows_.clear();
    for (const auto& s : all_)
        if (filter.empty() || Contains(Lower(s.name), filter) || Contains(Lower(s.display), filter))
            rows_.push_back(s);
    std::stable_sort(rows_.begin(), rows_.end(), [this](const Svc& a, const Svc& b) {
        int c = 0;
        switch (sortCol_) {
            case CName: c = lstrcmpiW(a.name.c_str(), b.name.c_str()); break;
            case CDisplay: c = lstrcmpiW(a.display.c_str(), b.display.c_str()); break;
            case CPid: c = Cmp(a.pid, b.pid); break;
            case CStatus: c = Cmp(a.state, b.state); break;
            case CStart: c = lstrcmpiW(a.startType.c_str(), b.startType.c_str()); break;
        }
        if (c == 0) return lstrcmpiW(a.name.c_str(), b.name.c_str()) < 0;
        return sortAsc_ ? c < 0 : c > 0;
    });
    updating_ = true;
    SetListCount(list_, static_cast<int>(rows_.size()));
    int sel = -1;
    for (size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i].name == selName_) sel = static_cast<int>(i);
    SelectIndex(list_, sel);
    if (sel < 0) selName_.clear();
    updating_ = false;
    UpdateButtons();
}

const Svc* ServicesPage::Selected() const {
    for (const auto& s : rows_)
        if (s.name == selName_) return &s;
    return nullptr;
}

void ServicesPage::UpdateButtons() {
    const Svc* s = Selected();
    bool stopped = s && s->state == SERVICE_STOPPED;
    bool running = s && s->state == SERVICE_RUNNING;
    EnableWindow(startBtn_, !busy_ && stopped);
    EnableWindow(stopBtn_, !busy_ && running);
    EnableWindow(restartBtn_, !busy_ && running);
}

void ServicesPage::Start(Action action) {
    const Svc* s = Selected();
    if (!s || busy_) return;
    std::wstring name = s->name, display = s->display.empty() ? s->name : s->display;
    if (action != ActStart &&
        !ConfirmBox(g_main,
                    std::wstring(action == ActStop ? L"Stop" : L"Restart") + L" the \"" + display +
                        L"\" service?\n\nApps or Windows features that depend on it may stop working until it runs "
                        L"again.",
                    action == ActStop ? L"Stop service" : L"Restart service"))
        return;
    busy_ = true;
    UpdateButtons();
    const wchar_t* verb = action == ActStart ? L"Starting" : action == ActStop ? L"Stopping" : L"Restarting";
    SetWindowTextW(status_, (std::wstring(verb) + L" " + display + L"…").c_str());
    pendingName_ = display;
    HWND notify = hwnd_;
    std::thread([notify, name, action] {
        DWORD err = RunServiceAction(name, action);
        PostMessageW(notify, WM_ACTION_DONE, err, 0);
    }).detach();
}

LRESULT ServicesPage::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NOTIFY: return OnNotify(reinterpret_cast<NMHDR*>(lp));
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IdStart: Start(ActStart); break;
                case IdStop: Start(ActStop); break;
                case IdRestart: Start(ActRestart); break;
                case IdOpenServices:
                    ShellExecuteW(nullptr, L"open", L"services.msc", nullptr, nullptr, SW_SHOWNORMAL);
                    break;
                case IdFilter:
                    if (HIWORD(wp) == EN_CHANGE) Rebuild();
                    break;
            }
            return 0;
        case WM_CONTEXTMENU:
            if (reinterpret_cast<HWND>(wp) == list_) ShowMenu(lp);
            return 0;
        case WM_ACTION_DONE: {
            busy_ = false;
            DWORD err = static_cast<DWORD>(wp);
            SetWindowTextW(status_, err == ERROR_SUCCESS ? L"" : L"Last action failed");
            if (err == ERROR_DEPENDENT_SERVICES_RUNNING)
                InfoBox(g_main, L"Other running services depend on \"" + pendingName_ +
                                    L"\". Stop those first, or use Open Services.");
            else if (err == ERROR_SERVICE_REQUEST_TIMEOUT)
                InfoBox(g_main, L"\"" + pendingName_ + L"\" didn't respond in time. Its status will update shortly.");
            else
                ReportActionError(g_main, err, L"the \"" + pendingName_ + L"\" service");
            Reload();
            return 0;
        }
    }
    return Page::HandleMessage(msg, wp, lp);
}

LRESULT ServicesPage::OnNotify(NMHDR* nm) {
    if (nm->hwndFrom != list_) return 0;
    switch (nm->code) {
        case LVN_GETDISPINFOW: {
            LVITEMW& it = reinterpret_cast<NMLVDISPINFOW*>(nm)->item;
            if (!(it.mask & LVIF_TEXT) || it.iItem < 0 || it.iItem >= static_cast<int>(rows_.size())) break;
            const Svc& s = rows_[it.iItem];
            std::wstring text;
            switch (it.iSubItem) {
                case CName: text = s.name; break;
                case CDisplay: text = s.display; break;
                case CPid: text = s.pid ? std::to_wstring(s.pid) : L""; break;
                case CStatus: text = StateText(s.state); break;
                case CStart: text = s.startType; break;
            }
            lstrcpynW(it.pszText, text.c_str(), it.cchTextMax);
            break;
        }
        case LVN_COLUMNCLICK: {
            int col = reinterpret_cast<NMLISTVIEW*>(nm)->iSubItem;
            sortAsc_ = col == sortCol_ ? !sortAsc_ : true;
            sortCol_ = col;
            SetSortArrow(list_, sortCol_, sortAsc_, CCount);
            Rebuild();
            break;
        }
        case LVN_ITEMCHANGED:
            if (!updating_) {
                int sel = SelectedIndex(list_);
                selName_ = (sel >= 0 && sel < static_cast<int>(rows_.size())) ? rows_[sel].name : L"";
                UpdateButtons();
            }
            break;
        case LVN_ODFINDITEMW: {
            auto* fi = reinterpret_cast<NMLVFINDITEMW*>(nm);
            if (!(fi->lvfi.flags & (LVFI_STRING | LVFI_PARTIAL)) || !fi->lvfi.psz || rows_.empty()) return -1;
            int n = static_cast<int>(rows_.size());
            int len = static_cast<int>(wcslen(fi->lvfi.psz));
            for (int k = 0; k < n; ++k) {
                int i = (fi->iStart + k) % n;
                if (static_cast<int>(rows_[i].name.size()) >= len &&
                    CompareStringOrdinal(rows_[i].name.c_str(), len, fi->lvfi.psz, len, TRUE) == CSTR_EQUAL)
                    return i;
            }
            return -1;
        }
    }
    return 0;
}

void ServicesPage::ShowMenu(LPARAM lp) {
    const Svc* s = Selected();
    if (!s) return;
    bool stopped = s->state == SERVICE_STOPPED, running = s->state == SERVICE_RUNNING;
    const std::wstring name = s->name;  // the timer can reload rows_ while the menu is open
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (!busy_ && stopped ? 0 : MF_GRAYED), CmdStart, L"Start");
    AppendMenuW(menu, MF_STRING | (!busy_ && running ? 0 : MF_GRAYED), CmdStop, L"Stop");
    AppendMenuW(menu, MF_STRING | (!busy_ && running ? 0 : MF_GRAYED), CmdRestart, L"Restart");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CmdCopy, L"Copy name");
    POINT pt = ContextMenuPoint(list_, lp);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
    if (cmd == CmdStart) Start(ActStart);
    if (cmd == CmdStop) Start(ActStop);
    if (cmd == CmdRestart) Start(ActRestart);
    if (cmd == CmdCopy) CopyToClipboard(g_main, name);
}

}  // namespace

Page* MakeServicesPage() { return new ServicesPage(); }

}  // namespace tw
