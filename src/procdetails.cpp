// The process details window: what the process is, where its file lives and whether its signature checks out.
#include "sampler.h"

#include <shellapi.h>

#include <cwchar>

#include "graphs.h"
#include "theme.h"
#include "trust.h"
#include "visuals.h"

namespace tw {
namespace {

enum : int { IdLocation = 10, IdProperties, IdCopy, IdClose };
constexpr UINT_PTR kRefreshTimer = 1;
constexpr wchar_t kClass[] = L"Taskwatch.Details";

std::wstring VersionString(const std::wstring& path, const wchar_t* name) {
    DWORD dummy = 0, size = GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (!size) return L"";
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return L"";
    struct LangCp {
        WORD lang, cp;
    }* trans = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&trans), &len) ||
        len < sizeof(LangCp))
        return L"";
    wchar_t key[96];
    swprintf(key, 96, L"\\StringFileInfo\\%04x%04x\\%ls", trans[0].lang, trans[0].cp, name);
    wchar_t* value = nullptr;
    if (!VerQueryValueW(data.data(), key, reinterpret_cast<void**>(&value), &len) || !value) return L"";
    return value;
}

// The full command line, read from the process itself (Windows 8.1 and later).
std::wstring CommandLine(DWORD pid) {
    using QueryFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    static auto query = reinterpret_cast<QueryFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess")));
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h || !query) {
        if (h) CloseHandle(h);
        return L"";
    }
    struct UnicodeString {
        USHORT length, maximum;
        PWSTR buffer;
    };
    std::vector<BYTE> buf(8192);
    ULONG needed = 0;
    LONG st = query(h, 60 /* ProcessCommandLineInformation */, buf.data(), static_cast<ULONG>(buf.size()), &needed);
    if (st < 0 && needed > buf.size()) {
        buf.resize(needed);
        st = query(h, 60, buf.data(), static_cast<ULONG>(buf.size()), &needed);
    }
    CloseHandle(h);
    if (st < 0) return L"";
    auto* us = reinterpret_cast<UnicodeString*>(buf.data());
    return std::wstring(us->buffer, us->length / sizeof(wchar_t));
}

std::wstring LocalTime(ULONGLONG ft) {
    if (!ft) return L"";
    FILETIME utc{static_cast<DWORD>(ft), static_cast<DWORD>(ft >> 32)};
    SYSTEMTIME st, local;
    FileTimeToSystemTime(&utc, &st);
    SystemTimeToTzSpecificLocalTime(nullptr, &st, &local);
    wchar_t date[64], time[64];
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &local, nullptr, time, 64);
    return std::wstring(date) + L" " + time;
}

// "12 s", "5 min", "3 h 20 min", "2 days 4 h".
std::wstring Elapsed(ULONGLONG ms) {
    ULONGLONG s = ms / 1000, m = s / 60, h = m / 60, d = h / 24;
    if (d) return std::to_wstring(d) + (d == 1 ? L" day " : L" days ") + std::to_wstring(h % 24) + L" h";
    if (h) return std::to_wstring(h) + L" h " + std::to_wstring(m % 60) + L" min";
    if (m) return std::to_wstring(m) + L" min";
    return std::to_wstring(s) + L" s";
}

std::wstring TrustExplanation(TrustState s) {
    switch (s) {
        case TrustState::Microsoft:
            return L"Signed by Microsoft and verified against Microsoft's own root certificate.";
        case TrustState::Signed:
            return L"Signed with a certificate Windows trusts, and unchanged since it was signed.";
        case TrustState::Unsigned:
            return L"No digital signature. Common for small tools and game helpers, but check where it came from "
                   L"if you don't recognise it.";
        case TrustState::Untrusted:
            return L"The signature doesn't check out: the file may have been changed, or its certificate isn't "
                   L"trusted. Be careful with this program.";
        default: return L"The file couldn't be checked.";
    }
}

struct Row {
    std::wstring label, value;
    COLORREF color = CLR_INVALID;
    int lines = 1;
    bool path = false;
};
struct Section {
    std::wstring title;
    std::vector<Row> rows;
};

class DetailsWindow {
public:
    explicit DetailsWindow(const ProcInfo& p) : p_(p) {
        cmdline_ = CommandLine(p.pid);
        description_ = p.path.empty() ? L"" : VersionString(p.path, L"FileDescription");
        company_ = p.path.empty() ? L"" : VersionString(p.path, L"CompanyName");
        version_ = p.path.empty() ? L"" : VersionString(p.path, L"FileVersion");
        trust_ = FileTrust(p.path, true);
        SHFILEINFOW sfi{};
        if (!p.path.empty() && SHGetFileInfoW(p.path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON))
            icon_ = sfi.hIcon;
    }
    ~DetailsWindow() {
        if (icon_) DestroyIcon(icon_);
    }

    void Run(HWND owner) {
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = Proc;
            wc.hInstance = g_inst;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kClass;
            RegisterClassExW(&wc);
            registered = true;
        }
        RECT orc;
        GetWindowRect(owner, &orc);
        RECT rc{0, 0, S(640), S(660)};
        AdjustWindowRectEx(&rc, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME);
        int w = rc.right - rc.left, h = rc.bottom - rc.top;
        HWND wnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kClass,
                                   (p_.name + L" - Details").c_str(), WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
                                   orc.left + (orc.right - orc.left - w) / 2, orc.top + (orc.bottom - orc.top - h) / 2,
                                   w, h, owner, nullptr, g_inst, this);
        if (!wnd) return;
        RunModal(wnd, owner);
    }

private:
    static LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<DetailsWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<DetailsWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->hwnd_ = h;
        }
        return self ? self->Handle(msg, wp, lp) : DefWindowProcW(h, msg, wp, lp);
    }

    LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_CREATE: {
                buttons_[0] = CreateButton(hwnd_, IdLocation, L"Open file location");
                buttons_[1] = CreateButton(hwnd_, IdProperties, L"Properties");
                buttons_[2] = CreateButton(hwnd_, IdCopy, L"Copy details");
                buttons_[3] = CreateButton(hwnd_, IdClose, L"Close");
                EnableWindow(buttons_[0], !p_.path.empty());
                EnableWindow(buttons_[1], !p_.path.empty());
                RECT rc;
                GetClientRect(hwnd_, &rc);
                int bw = S(140), bh = S(30), gap = S(8), y = rc.bottom - S(16) - bh;
                for (int i = 0; i < 3; ++i) MoveWindow(buttons_[i], S(16) + i * (bw + gap), y, bw, bh, FALSE);
                MoveWindow(buttons_[3], rc.right - S(16) - S(100), y, S(100), bh, FALSE);
                ThemeTopLevel(hwnd_);
                SetTimer(hwnd_, kRefreshTimer, 1000, nullptr);
                SetFocus(buttons_[3]);
                return 0;
            }
            case WM_ERASEBKGND: return 1;
            case WM_PAINT:
                PaintBuffered(hwnd_, [this](HDC dc, const RECT& rc) { Paint(dc, rc); });
                return 0;
            case WM_TIMER:
                // Live numbers, as long as the same process (not a reused PID) is still running.
                if (const ProcInfo* now = g_sampler.Find(p_.pid); now && now->created == p_.created) {
                    p_ = *now;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                } else if (!exited_) {
                    exited_ = true;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return 0;
            case WM_DRAWITEM:
                if (auto* di = reinterpret_cast<DRAWITEMSTRUCT*>(lp); di->CtlType == ODT_BUTTON) {
                    DrawFlatButton(di);
                    return TRUE;
                }
                break;
            case WM_COMMAND:
                switch (LOWORD(wp)) {
                    case IdLocation: OpenFileLocation(p_.path); break;
                    case IdProperties: ShowFileProperties(hwnd_, p_.path); break;
                    case IdCopy: CopyToClipboard(hwnd_, AsText()); break;
                    case IdClose:
                    case IDCANCEL: DestroyWindow(hwnd_); break;
                }
                return 0;
            case WM_CLOSE: DestroyWindow(hwnd_); return 0;
            case WM_DESTROY: KillTimer(hwnd_, kRefreshTimer); return 0;
        }
        return DefWindowProcW(hwnd_, msg, wp, lp);
    }

    std::vector<Section> Sections() const {
        std::wstring parent = L"PID " + std::to_wstring(p_.ppid);
        if (const ProcInfo* pp = g_sampler.Find(p_.ppid); pp && pp->created <= p_.created)
            parent = pp->name + L"  (PID " + std::to_wstring(p_.ppid) + L")";
        else if (p_.ppid)
            parent += L"  (no longer running)";
        wchar_t cpu[32];
        swprintf(cpu, 32, L"%.1f %%", p_.cpu);
        std::wstring started = LocalTime(p_.created);
        if (p_.created) {
            FILETIME now;
            GetSystemTimeAsFileTime(&now);
            started += L"  (running " + Elapsed((ToU64(now) - p_.created) / 10000) + L")";
        }
        std::vector<Section> s;
        s.push_back({L"Process",
                     {{L"PID", std::to_wstring(p_.pid) + (exited_ ? L"  (exited)" : L"")},
                      {L"Parent", parent},
                      {L"User", p_.user.empty() ? L"-" : p_.user},
                      {L"Started", started.empty() ? L"-" : started},
                      {L"CPU · Memory", std::wstring(cpu) + L"  ·  " + FormatBytes(static_cast<double>(p_.memory), false)},
                      {L"Threads · Handles", std::to_wstring(p_.threads) + L"  ·  " + std::to_wstring(p_.handles)},
                      {L"Network",
                       g_sampler.HasProcessNetwork()
                           ? L"↓ " + FormatBytes(p_.netRecv, true) + L"   ↑ " + FormatBytes(p_.netSent, true)
                           : L"Needs administrator"}}});
        s.push_back({L"File",
                     {{L"Path", p_.path.empty() ? L"Access denied" : p_.path, CLR_INVALID, 1, true},
                      {L"Command line", cmdline_.empty() ? L"Not available" : cmdline_, CLR_INVALID, 2},
                      {L"Description", description_.empty() ? L"-" : description_},
                      {L"Company", company_.empty() ? L"-" : company_},
                      {L"Version", version_.empty() ? L"-" : version_}}});
        s.push_back({L"Signature",
                     {{L"Status", TrustLabel(trust_), TrustColor(trust_.state)},
                      {L"Signed by", trust_.signer.empty() ? L"-" : trust_.signer},
                      {L"", TrustExplanation(trust_.state), CLR_INVALID, 2}}});
        return s;
    }

    std::wstring AsText() const {
        std::wstring out = p_.name + L"\r\n";
        for (const auto& sec : Sections()) {
            out += L"\r\n[" + sec.title + L"]\r\n";
            for (const auto& r : sec.rows) out += (r.label.empty() ? L"" : r.label + L": ") + r.value + L"\r\n";
        }
        return out;
    }

    void Paint(HDC dc, const RECT& rc) {
        const Palette& p = Pal();
        FillRect(dc, &rc, SurfaceBrush());
        SetBkMode(dc, TRANSPARENT);
        int pad = S(16), x = rc.left + pad, y = rc.top + pad;
        if (icon_) DrawIconEx(dc, x, y + S(2), icon_, S(32), S(32), 0, nullptr, DI_NORMAL);
        int tx = x + (icon_ ? S(44) : 0);
        RECT title{tx, y - S(2), rc.right - pad, y + S(22)};
        SelectObject(dc, g_fontTitle);
        SetTextColor(dc, p.text);
        DrawTextW(dc, p_.name.c_str(), -1, &title, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT sub{tx, y + S(22), rc.right - pad, y + S(40)};
        SelectObject(dc, g_font);
        SetTextColor(dc, p.muted);
        std::wstring subtitle = description_.empty() ? p_.path : description_;
        DrawTextW(dc, subtitle.c_str(), -1, &sub, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        y += S(52);

        int rowH = S(22), labelW = S(140);
        for (const auto& sec : Sections()) {
            int lines = 0;
            for (const auto& r : sec.rows) lines += r.lines;
            RECT card{x, y, rc.right - pad, y + S(34) + lines * rowH + S(8)};
            DrawRoundedPanel(dc, card);
            RECT head{card.left + S(14), card.top + S(8), card.right - S(14), card.top + S(30)};
            SelectObject(dc, g_fontStrong);
            SetTextColor(dc, p.text);
            DrawTextW(dc, sec.title.c_str(), -1, &head, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            int ry = card.top + S(34);
            for (const auto& r : sec.rows) {
                int h = rowH * r.lines;
                RECT lab{card.left + S(14), ry, card.left + S(14) + labelW, ry + rowH};
                SelectObject(dc, g_font);
                SetTextColor(dc, p.muted);
                DrawTextW(dc, r.label.c_str(), -1, &lab, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
                RECT val{r.label.empty() ? lab.left : lab.right, ry + (r.lines > 1 ? S(3) : 0), card.right - S(14),
                         ry + h};
                SetTextColor(dc, r.color != CLR_INVALID ? r.color : p.text);
                UINT flags = DT_LEFT | DT_NOPREFIX;
                if (r.lines > 1)
                    flags |= DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS;
                else
                    flags |= DT_SINGLELINE | DT_VCENTER | (r.path ? DT_PATH_ELLIPSIS : DT_END_ELLIPSIS);
                DrawTextW(dc, r.value.c_str(), -1, &val, flags);
                ry += h;
            }
            y = card.bottom + S(10);
        }
    }

    ProcInfo p_;
    HWND hwnd_ = nullptr;
    HWND buttons_[4]{};
    HICON icon_ = nullptr;
    std::wstring cmdline_, description_, company_, version_;
    TrustInfo trust_;
    bool exited_ = false;
};

}  // namespace

void ShowProcessDetails(HWND owner, const ProcInfo& p) {
    DetailsWindow w(p);
    w.Run(owner);
}

}  // namespace tw
