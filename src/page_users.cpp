#include "sampler.h"

#include <wtsapi32.h>

#include <cwchar>

namespace tw {
namespace {

enum Col { CUser, CSession, CState, CCpu, CMemory, CProcesses, CCount };
const ColumnDef kCols[CCount] = {
    {L"User", 220, LVCFMT_LEFT},  {L"Session", 70, LVCFMT_RIGHT},  {L"Status", 110, LVCFMT_LEFT},
    {L"CPU", 70, LVCFMT_RIGHT},   {L"Memory", 100, LVCFMT_RIGHT},  {L"Processes", 80, LVCFMT_RIGHT},
};
enum : int { IdList = 10, IdDisconnect, IdSignOff };

struct UserRow {
    DWORD session = 0;
    std::wstring user;
    WTS_CONNECTSTATE_CLASS state = WTSActive;
    double cpu = 0;
    SIZE_T memory = 0;
    DWORD processes = 0;
};

const wchar_t* StateText(WTS_CONNECTSTATE_CLASS s) {
    switch (s) {
        case WTSActive: return L"Active";
        case WTSConnected: return L"Connected";
        case WTSDisconnected: return L"Disconnected";
        case WTSIdle: return L"Idle";
        default: return L"Other";
    }
}

std::wstring SessionString(DWORD session, WTS_INFO_CLASS cls) {
    LPWSTR buf = nullptr;
    DWORD bytes = 0;
    std::wstring s;
    if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session, cls, &buf, &bytes) && buf) s = buf;
    if (buf) WTSFreeMemory(buf);
    return s;
}

class UsersPage : public Page {
public:
    const wchar_t* Title() const override { return L"Users"; }
    void OnTick() override { Reload(); }
    void OnShown() override {
        Reload();
        SetFocus(list_);
    }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override;

protected:
    void OnCreate() override;
    void OnLayout(int width, int height) override;

private:
    void Reload();
    void Act(bool signOff);

    HWND list_ = nullptr, disconnectBtn_ = nullptr, signOffBtn_ = nullptr, info_ = nullptr;
    std::vector<UserRow> rows_;
    DWORD selSession_ = static_cast<DWORD>(-1);
    bool updating_ = false;
};

void UsersPage::OnCreate() {
    info_ = CreateLabel(hwnd_, L"Signed-in users and what their processes are using.");
    disconnectBtn_ = CreateButton(hwnd_, IdDisconnect, L"Disconnect");
    signOffBtn_ = CreateButton(hwnd_, IdSignOff, L"Sign off");
    list_ = CreateListView(hwnd_, IdList, kCols, CCount);
}

void UsersPage::OnLayout(int w, int h) {
    int bar = S(28), gap = S(6), bw = S(100);
    MoveWindow(signOffBtn_, w - bw, 0, bw, bar, TRUE);
    MoveWindow(disconnectBtn_, w - bw * 2 - gap, 0, bw, bar, TRUE);
    MoveWindow(info_, 0, 0, std::max(0, w - bw * 2 - gap * 2), bar, TRUE);
    MoveWindow(list_, 0, bar + gap, w, std::max(0, h - bar - gap), TRUE);
}

void UsersPage::Reload() {
    std::vector<UserRow> rows;
    WTS_SESSION_INFOW* sessions = nullptr;
    DWORD count = 0;
    if (WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &sessions, &count)) {
        for (DWORD i = 0; i < count; ++i) {
            std::wstring user = SessionString(sessions[i].SessionId, WTSUserName);
            if (user.empty()) continue;
            std::wstring domain = SessionString(sessions[i].SessionId, WTSDomainName);
            UserRow r;
            r.session = sessions[i].SessionId;
            r.user = domain.empty() ? user : domain + L"\\" + user;
            r.state = sessions[i].State;
            for (const auto& p : g_sampler.Processes())
                if (p.session == r.session) {
                    r.cpu += p.cpu;
                    r.memory += p.memory;
                    ++r.processes;
                }
            rows.push_back(std::move(r));
        }
        WTSFreeMemory(sessions);
    }
    rows_.swap(rows);
    updating_ = true;
    SetListCount(list_, static_cast<int>(rows_.size()));
    int sel = -1;
    for (size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i].session == selSession_) sel = static_cast<int>(i);
    SelectIndex(list_, sel);
    if (sel < 0) selSession_ = static_cast<DWORD>(-1);
    updating_ = false;
    EnableWindow(disconnectBtn_, sel >= 0 && rows_[sel].state == WTSActive);
    EnableWindow(signOffBtn_, sel >= 0);
}

void UsersPage::Act(bool signOff) {
    const UserRow* found = nullptr;
    for (const auto& row : rows_)
        if (row.session == selSession_) found = &row;
    if (!found) return;
    const UserRow copy = *found;  // the timer replaces rows_ while the confirmation is open
    const UserRow* r = &copy;
    DWORD mySession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mySession);
    std::wstring who = r->user + L" (session " + std::to_wstring(r->session) + L")";
    std::wstring msg;
    if (signOff)
        msg = L"Sign off " + who + L"?\n\nAll of this user's programs will close and unsaved work will be lost.";
    else
        msg = L"Disconnect " + who + L"?\n\nTheir programs keep running; they can sign back in to continue.";
    if (r->session == mySession) msg += L"\n\nThis is your own session.";
    if (!ConfirmBox(g_main, msg, signOff ? L"Sign off user" : L"Disconnect user")) return;
    BOOL ok = signOff ? WTSLogoffSession(WTS_CURRENT_SERVER_HANDLE, r->session, FALSE)
                      : WTSDisconnectSession(WTS_CURRENT_SERVER_HANDLE, r->session, FALSE);
    if (!ok) ReportActionError(g_main, GetLastError(), who);
    Reload();
}

LRESULT UsersPage::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_COMMAND:
            if (LOWORD(wp) == IdDisconnect) Act(false);
            if (LOWORD(wp) == IdSignOff) Act(true);
            return 0;
        case WM_NOTIFY: {
            auto* nm = reinterpret_cast<NMHDR*>(lp);
            if (nm->hwndFrom != list_) return 0;
            if (nm->code == LVN_GETDISPINFOW) {
                LVITEMW& it = reinterpret_cast<NMLVDISPINFOW*>(nm)->item;
                if (!(it.mask & LVIF_TEXT) || it.iItem < 0 || it.iItem >= static_cast<int>(rows_.size())) return 0;
                const UserRow& r = rows_[it.iItem];
                wchar_t buf[64];
                std::wstring s;
                switch (it.iSubItem) {
                    case CUser: s = r.user; break;
                    case CSession: s = std::to_wstring(r.session); break;
                    case CState: s = StateText(r.state); break;
                    case CCpu:
                        swprintf(buf, 64, L"%.1f %%", r.cpu);
                        s = buf;
                        break;
                    case CMemory: s = FormatBytes(static_cast<double>(r.memory), false); break;
                    case CProcesses: s = std::to_wstring(r.processes); break;
                }
                lstrcpynW(it.pszText, s.c_str(), it.cchTextMax);
            } else if (nm->code == LVN_ITEMCHANGED && !updating_) {
                int sel = SelectedIndex(list_);
                selSession_ = sel >= 0 && sel < static_cast<int>(rows_.size()) ? rows_[sel].session
                                                                                : static_cast<DWORD>(-1);
                EnableWindow(disconnectBtn_, sel >= 0 && rows_[sel].state == WTSActive);
                EnableWindow(signOffBtn_, sel >= 0);
            }
            return 0;
        }
    }
    return Page::HandleMessage(msg, wp, lp);
}

}  // namespace

Page* MakeUsersPage() { return new UsersPage(); }

}  // namespace tw
