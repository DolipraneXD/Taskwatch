#include "hwinfo.h"
#include "sampler.h"

#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <windowsx.h>

#include <cwchar>

namespace tw {
namespace {

enum Col { CProcess, CPid, CProto, CLocal, CLocalPort, CRemote, CRemotePort, CState, CExposure, CCount };
const ColumnDef kCols[CCount] = {
    {L"Process", 180, LVCFMT_LEFT},     {L"PID", 64, LVCFMT_RIGHT},          {L"Protocol", 70, LVCFMT_LEFT},
    {L"Local address", 150, LVCFMT_LEFT}, {L"Local port", 76, LVCFMT_RIGHT}, {L"Remote address", 170, LVCFMT_LEFT},
    {L"Remote port", 84, LVCFMT_RIGHT}, {L"State", 100, LVCFMT_LEFT},        {L"Exposure", 170, LVCFMT_LEFT},
};
enum : int { IdList = 10, IdFilter, IdScope, IdEnd };
enum : UINT { CmdEnd = 100, CmdOpen, CmdCopy };
enum Scope { ScopeAll, ScopeConnected, ScopeListening, ScopePublic, ScopeUdp };
const wchar_t* kScopes[] = {L"All connections", L"Connected", L"Listening", L"Public listeners", L"UDP endpoints"};

struct Conn {
    DWORD pid = 0;
    std::wstring process, proto, local, remote, state, exposure;
    USHORT localPort = 0, remotePort = 0;
    bool listening = false, connected = false, udp = false, publicListener = false;
};

USHORT Port(DWORD networkOrder) { return static_cast<USHORT>(((networkOrder & 0xFF) << 8) | ((networkOrder >> 8) & 0xFF)); }

const wchar_t* TcpState(DWORD s) {
    switch (s) {
        case MIB_TCP_STATE_CLOSED: return L"Closed";
        case MIB_TCP_STATE_LISTEN: return L"Listening";
        case MIB_TCP_STATE_SYN_SENT: return L"Connecting";
        case MIB_TCP_STATE_SYN_RCVD: return L"Accepting";
        case MIB_TCP_STATE_ESTAB: return L"Established";
        case MIB_TCP_STATE_FIN_WAIT1:
        case MIB_TCP_STATE_FIN_WAIT2:
        case MIB_TCP_STATE_CLOSE_WAIT:
        case MIB_TCP_STATE_CLOSING:
        case MIB_TCP_STATE_LAST_ACK: return L"Closing";
        case MIB_TCP_STATE_TIME_WAIT: return L"Time wait";
    }
    return L"Other";
}

bool IsLoopback4(DWORD a) { return (a & 0xFF) == 127; }
bool IsAny4(DWORD a) { return a == 0; }
bool IsPrivate4(DWORD a) {
    BYTE b0 = a & 0xFF, b1 = (a >> 8) & 0xFF;
    return b0 == 10 || (b0 == 172 && b1 >= 16 && b1 <= 31) || (b0 == 192 && b1 == 168) || (b0 == 169 && b1 == 254) ||
           (b0 == 100 && b1 >= 64 && b1 <= 127);
}
bool IsAny6(const UCHAR* a) {
    for (int i = 0; i < 16; ++i)
        if (a[i]) return false;
    return true;
}
bool IsLoopback6(const UCHAR* a) {
    for (int i = 0; i < 15; ++i)
        if (a[i]) return false;
    return a[15] == 1;
}
bool IsPrivate6(const UCHAR* a) { return (a[0] == 0xFE && (a[1] & 0xC0) == 0x80) || (a[0] & 0xFE) == 0xFC; }

std::wstring ListenerExposure(bool any, bool loopback) {
    if (any) return L"All networks (public)";
    if (loopback) return L"This PC only";
    return L"One network";
}

std::wstring RemoteExposure(bool loopback, bool priv) {
    if (loopback) return L"This PC";
    if (priv) return L"Local network";
    return L"Internet";
}

template <class Table>
std::vector<BYTE> FetchTable(Table fetch) {
    DWORD size = 0;
    fetch(nullptr, &size);
    std::vector<BYTE> buf;
    for (int attempt = 0; attempt < 4; ++attempt) {
        buf.resize(size + 4096);
        size = static_cast<DWORD>(buf.size());
        if (fetch(buf.data(), &size) == NO_ERROR) return buf;
    }
    return {};
}

std::vector<Conn> CollectConnections() {
    std::vector<Conn> out;
    auto tcp4 = FetchTable([](void* b, DWORD* s) { return GetExtendedTcpTable(b, s, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0); });
    if (!tcp4.empty()) {
        auto* t = reinterpret_cast<MIB_TCPTABLE_OWNER_PID*>(tcp4.data());
        for (DWORD i = 0; i < t->dwNumEntries; ++i) {
            const auto& r = t->table[i];
            Conn c;
            c.pid = r.dwOwningPid;
            c.proto = L"TCP";
            c.local = FormatIpv4(&r.dwLocalAddr);
            c.localPort = Port(r.dwLocalPort);
            c.state = TcpState(r.dwState);
            c.listening = r.dwState == MIB_TCP_STATE_LISTEN;
            if (c.listening) {
                c.publicListener = IsAny4(r.dwLocalAddr);
                c.exposure = ListenerExposure(IsAny4(r.dwLocalAddr), IsLoopback4(r.dwLocalAddr));
            } else {
                c.remote = FormatIpv4(&r.dwRemoteAddr);
                c.remotePort = Port(r.dwRemotePort);
                c.connected = r.dwState == MIB_TCP_STATE_ESTAB;
                c.exposure = RemoteExposure(IsLoopback4(r.dwRemoteAddr), IsPrivate4(r.dwRemoteAddr));
            }
            out.push_back(std::move(c));
        }
    }
    auto tcp6 = FetchTable([](void* b, DWORD* s) { return GetExtendedTcpTable(b, s, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_ALL, 0); });
    if (!tcp6.empty()) {
        auto* t = reinterpret_cast<MIB_TCP6TABLE_OWNER_PID*>(tcp6.data());
        for (DWORD i = 0; i < t->dwNumEntries; ++i) {
            const auto& r = t->table[i];
            Conn c;
            c.pid = r.dwOwningPid;
            c.proto = L"TCPv6";
            c.local = FormatIpv6(r.ucLocalAddr);
            c.localPort = Port(r.dwLocalPort);
            c.state = TcpState(r.dwState);
            c.listening = r.dwState == MIB_TCP_STATE_LISTEN;
            if (c.listening) {
                c.publicListener = IsAny6(r.ucLocalAddr);
                c.exposure = ListenerExposure(IsAny6(r.ucLocalAddr), IsLoopback6(r.ucLocalAddr));
            } else {
                c.remote = FormatIpv6(r.ucRemoteAddr);
                c.remotePort = Port(r.dwRemotePort);
                c.connected = r.dwState == MIB_TCP_STATE_ESTAB;
                c.exposure = RemoteExposure(IsLoopback6(r.ucRemoteAddr), IsPrivate6(r.ucRemoteAddr));
            }
            out.push_back(std::move(c));
        }
    }
    auto udp4 = FetchTable([](void* b, DWORD* s) { return GetExtendedUdpTable(b, s, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0); });
    if (!udp4.empty()) {
        auto* t = reinterpret_cast<MIB_UDPTABLE_OWNER_PID*>(udp4.data());
        for (DWORD i = 0; i < t->dwNumEntries; ++i) {
            const auto& r = t->table[i];
            Conn c;
            c.pid = r.dwOwningPid;
            c.proto = L"UDP";
            c.local = FormatIpv4(&r.dwLocalAddr);
            c.localPort = Port(r.dwLocalPort);
            c.udp = true;
            c.publicListener = IsAny4(r.dwLocalAddr);
            c.exposure = ListenerExposure(IsAny4(r.dwLocalAddr), IsLoopback4(r.dwLocalAddr));
            out.push_back(std::move(c));
        }
    }
    auto udp6 = FetchTable([](void* b, DWORD* s) { return GetExtendedUdpTable(b, s, FALSE, AF_INET6, UDP_TABLE_OWNER_PID, 0); });
    if (!udp6.empty()) {
        auto* t = reinterpret_cast<MIB_UDP6TABLE_OWNER_PID*>(udp6.data());
        for (DWORD i = 0; i < t->dwNumEntries; ++i) {
            const auto& r = t->table[i];
            Conn c;
            c.pid = r.dwOwningPid;
            c.proto = L"UDPv6";
            c.local = FormatIpv6(r.ucLocalAddr);
            c.localPort = Port(r.dwLocalPort);
            c.udp = true;
            c.publicListener = IsAny6(r.ucLocalAddr);
            c.exposure = ListenerExposure(IsAny6(r.ucLocalAddr), IsLoopback6(r.ucLocalAddr));
            out.push_back(std::move(c));
        }
    }
    for (auto& c : out) {
        const ProcInfo* p = g_sampler.Find(c.pid);
        c.process = c.pid == 0 ? L"System Idle" : p ? p->name : L"PID " + std::to_wstring(c.pid);
    }
    return out;
}

class ConnectionsPage : public Page {
public:
    const wchar_t* Title() const override { return L"Connections"; }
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
    void OnCreate() override {
        filter_ = CreateFilterBox(hwnd_, IdFilter, L"Filter by process, address or port  (Ctrl+F)");
        scope_ = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, 0, 0, 0,
                                 S(300), hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdScope)), g_inst, nullptr);
        SendMessageW(scope_, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        for (const wchar_t* s : kScopes) SendMessageW(scope_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
        SendMessageW(scope_, CB_SETCURSEL, 0, 0);
        summary_ = CreateLabel(hwnd_, L"");
        endBtn_ = CreateButton(hwnd_, IdEnd, L"End process");
        EnableWindow(endBtn_, FALSE);
        list_ = CreateListView(hwnd_, IdList, kCols, CCount);
        SetSortArrow(list_, sortCol_, sortAsc_, CCount);
    }
    void OnLayout(int w, int h) override {
        int bar = S(28), gap = S(6);
        int fw = std::min(S(300), w / 3);
        MoveWindow(filter_, 0, 0, fw, bar, TRUE);
        MoveWindow(scope_, fw + gap, S(2), S(170), S(300), TRUE);
        MoveWindow(summary_, fw + gap * 2 + S(170), 0, std::max(0, w - fw - S(170) - S(120) - gap * 3), bar, TRUE);
        MoveWindow(endBtn_, w - S(120), 0, S(120), bar, TRUE);
        MoveWindow(list_, 0, bar + gap, w, std::max(0, h - bar - gap), TRUE);
    }

private:
    std::wstring Key(const Conn& c) const {
        return c.proto + L"|" + c.local + L"|" + std::to_wstring(c.localPort) + L"|" + c.remote + L"|" +
               std::to_wstring(c.remotePort) + L"|" + std::to_wstring(c.pid);
    }
    void Reload() {
        all_ = CollectConnections();
        Rebuild();
    }
    void Rebuild() {
        int scope = static_cast<int>(SendMessageW(scope_, CB_GETCURSEL, 0, 0));
        std::wstring f = Lower(WindowText(filter_));
        rows_.clear();
        size_t listeners = 0, publicCount = 0, established = 0;
        for (const auto& c : all_) {
            listeners += c.listening;
            publicCount += c.publicListener && (c.listening || c.udp);
            established += c.connected;
            bool keep = scope == ScopeAll || (scope == ScopeConnected && c.connected) ||
                        (scope == ScopeListening && c.listening) ||
                        (scope == ScopePublic && c.publicListener && (c.listening || c.udp)) ||
                        (scope == ScopeUdp && c.udp);
            if (keep && !f.empty())
                keep = Contains(Lower(c.process), f) || Contains(c.local, f) || Contains(c.remote, f) ||
                       Contains(std::to_wstring(c.localPort), f) || Contains(std::to_wstring(c.remotePort), f) ||
                       Contains(std::to_wstring(c.pid), f);
            if (keep) rows_.push_back(c);
        }
        std::stable_sort(rows_.begin(), rows_.end(), [this](const Conn& a, const Conn& b) {
            int c = 0;
            switch (sortCol_) {
                case CProcess: c = lstrcmpiW(a.process.c_str(), b.process.c_str()); break;
                case CPid: c = Cmp(a.pid, b.pid); break;
                case CProto: c = lstrcmpiW(a.proto.c_str(), b.proto.c_str()); break;
                case CLocal: c = lstrcmpiW(a.local.c_str(), b.local.c_str()); break;
                case CLocalPort: c = Cmp(a.localPort, b.localPort); break;
                case CRemote: c = lstrcmpiW(a.remote.c_str(), b.remote.c_str()); break;
                case CRemotePort: c = Cmp(a.remotePort, b.remotePort); break;
                case CState: c = lstrcmpiW(a.state.c_str(), b.state.c_str()); break;
                case CExposure: c = lstrcmpiW(a.exposure.c_str(), b.exposure.c_str()); break;
            }
            if (c == 0) return Cmp(a.localPort, b.localPort) < 0;
            return sortAsc_ ? c < 0 : c > 0;
        });
        wchar_t buf[160];
        swprintf(buf, 160, L"%u established  ·  %u listening  ·  %u reachable from other networks",
                 static_cast<unsigned>(established), static_cast<unsigned>(listeners), static_cast<unsigned>(publicCount));
        SetWindowTextW(summary_, buf);
        updating_ = true;
        SetListCount(list_, static_cast<int>(rows_.size()));
        int sel = -1;
        for (size_t i = 0; i < rows_.size(); ++i)
            if (Key(rows_[i]) == selKey_) sel = static_cast<int>(i);
        SelectIndex(list_, sel);
        if (sel < 0) selKey_.clear();
        updating_ = false;
        EnableWindow(endBtn_, sel >= 0 && rows_[sel].pid > 4);
    }
    const Conn* Selected() const {
        for (const auto& c : rows_)
            if (Key(c) == selKey_) return &c;
        return nullptr;
    }
    void EndSelected() {
        const Conn* c = Selected();
        if (!c) return;
        const ProcInfo* p = g_sampler.Find(c->pid);
        if (!p) return;
        ProcInfo proc = *p;
        std::wstring who = L"\"" + proc.name + L"\" (PID " + std::to_wstring(proc.pid) + L")";
        if (IsCriticalProcess(proc.pid, proc.name)) {
            InfoBox(g_main, who + L" is critical to Windows or to Taskwatch itself and can't be ended here.");
            return;
        }
        if (!ConfirmBox(g_main, L"End " + who + L"? This closes all of its connections.\n\nAny unsaved data in this program will be lost.",
                        L"End process"))
            return;
        ReportActionError(g_main, TerminatePid(proc.pid, proc.created), who);
        g_sampler.Sample();
        Reload();
    }
    void ShowMenu(LPARAM lp) {
        const Conn* c = Selected();
        if (!c) return;
        const Conn copy = *c;
        const ProcInfo* p = g_sampler.Find(copy.pid);
        std::wstring path = p ? p->path : L"";
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING | (copy.pid > 4 ? 0 : MF_GRAYED), CmdEnd, L"End process");
        AppendMenuW(menu, MF_STRING | (path.empty() ? MF_GRAYED : 0), CmdOpen, L"Open file location");
        AppendMenuW(menu, MF_STRING, CmdCopy, L"Copy row");
        POINT pt = ContextMenuPoint(list_, lp);
        UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
        DestroyMenu(menu);
        if (cmd == CmdEnd) EndSelected();
        if (cmd == CmdOpen) OpenFileLocation(path);
        if (cmd == CmdCopy)
            CopyToClipboard(g_main, copy.process + L"\t" + std::to_wstring(copy.pid) + L"\t" + copy.proto + L"\t" +
                                        copy.local + L":" + std::to_wstring(copy.localPort) + L"\t" + copy.remote +
                                        (copy.remote.empty() ? L"" : L":" + std::to_wstring(copy.remotePort)) + L"\t" +
                                        copy.state + L"\t" + copy.exposure);
    }

    HWND list_ = nullptr, filter_ = nullptr, scope_ = nullptr, summary_ = nullptr, endBtn_ = nullptr;
    std::vector<Conn> all_, rows_;
    std::wstring selKey_;
    bool updating_ = false;
    int sortCol_ = CProcess;
    bool sortAsc_ = true;
};

LRESULT ConnectionsPage::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_COMMAND:
            if (LOWORD(wp) == IdEnd) EndSelected();
            if (LOWORD(wp) == IdFilter && HIWORD(wp) == EN_CHANGE) Rebuild();
            if (LOWORD(wp) == IdScope && HIWORD(wp) == CBN_SELCHANGE) Rebuild();
            return 0;
        case WM_CONTEXTMENU:
            if (reinterpret_cast<HWND>(wp) == list_) ShowMenu(lp);
            return 0;
        case WM_NOTIFY: {
            auto* nm = reinterpret_cast<NMHDR*>(lp);
            if (nm->hwndFrom != list_) return 0;
            if (nm->code == LVN_GETDISPINFOW) {
                LVITEMW& it = reinterpret_cast<NMLVDISPINFOW*>(nm)->item;
                if (!(it.mask & LVIF_TEXT) || it.iItem < 0 || it.iItem >= static_cast<int>(rows_.size())) return 0;
                const Conn& c = rows_[it.iItem];
                std::wstring s;
                switch (it.iSubItem) {
                    case CProcess: s = c.process; break;
                    case CPid: s = std::to_wstring(c.pid); break;
                    case CProto: s = c.proto; break;
                    case CLocal: s = c.local; break;
                    case CLocalPort: s = std::to_wstring(c.localPort); break;
                    case CRemote: s = c.remote; break;
                    case CRemotePort: s = c.remote.empty() ? L"" : std::to_wstring(c.remotePort); break;
                    case CState: s = c.udp ? L"" : c.state; break;
                    case CExposure: s = c.exposure; break;
                }
                lstrcpynW(it.pszText, s.c_str(), it.cchTextMax);
            } else if (nm->code == LVN_COLUMNCLICK) {
                int col = reinterpret_cast<NMLISTVIEW*>(nm)->iSubItem;
                sortAsc_ = col == sortCol_ ? !sortAsc_ : true;
                sortCol_ = col;
                SetSortArrow(list_, sortCol_, sortAsc_, CCount);
                Rebuild();
            } else if (nm->code == LVN_ITEMCHANGED && !updating_) {
                int sel = SelectedIndex(list_);
                selKey_ = sel >= 0 && sel < static_cast<int>(rows_.size()) ? Key(rows_[sel]) : L"";
                EnableWindow(endBtn_, sel >= 0 && sel < static_cast<int>(rows_.size()) && rows_[sel].pid > 4);
            }
            return 0;
        }
    }
    return Page::HandleMessage(msg, wp, lp);
}

}  // namespace

Page* MakeConnectionsPage() { return new ConnectionsPage(); }

}  // namespace tw
