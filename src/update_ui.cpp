// The update window (Help > Check for updates) and the optional weekly background check.
#include "update.h"

#include <shellapi.h>
#include <windowsx.h>

#include <memory>
#include <mutex>
#include <thread>

#include "graphs.h"
#include "shell.h"
#include "theme.h"
#include "visuals.h"

namespace tw {
namespace {

constexpr UINT WM_UPDATE_CHECKED = WM_APP + 90;     // lParam: UpdateInfo*
constexpr UINT WM_UPDATE_PROGRESS = WM_APP + 91;    // wParam: permille
constexpr UINT WM_UPDATE_DOWNLOADED = WM_APP + 92;  // lParam: Downloaded*
constexpr DWORD kCheckEveryDays = 7;
constexpr ULONGLONG kFileTimePerDay = 864000000000ULL;
constexpr wchar_t kClass[] = L"Taskwatch.Update";
constexpr wchar_t kReleasesPage[] = L"https://github.com/DolipraneXD/Taskwatch-releases/releases";

enum : int { IdInstall = 10, IdPage, IdClose, IdAuto, IdNotes };

struct Downloaded {
    bool ok = false;
    std::wstring path, error;
};

// Shared with the worker threads, which outlive the window if it closes mid-download.
struct Job {
    std::atomic<bool> cancel{false};
    std::atomic<HWND> wnd{nullptr};
};

std::wstring WithCrLf(const std::wstring& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\n' && (i == 0 || s[i - 1] != L'\r')) out += L'\r';
        out += s[i];
    }
    return out;
}

DWORD Today() {
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    return static_cast<DWORD>(ToU64(now) / kFileTimePerDay);
}

class UpdateWindow {
public:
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
        RECT rc{0, 0, S(560), S(440)};
        AdjustWindowRectEx(&rc, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME);
        int w = rc.right - rc.left, h = rc.bottom - rc.top;
        HWND wnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kClass, L"Taskwatch updates",
                                   WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, orc.left + (orc.right - orc.left - w) / 2,
                                   orc.top + (orc.bottom - orc.top - h) / 2, w, h, owner, nullptr, g_inst, this);
        if (wnd) RunModal(wnd, owner);
    }

private:
    enum class State { Checking, UpToDate, Available, Failed, Downloading, Starting };

    static LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<UpdateWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<UpdateWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->hwnd_ = h;
        }
        return self ? self->Handle(msg, wp, lp) : DefWindowProcW(h, msg, wp, lp);
    }

    void StartCheck() {
        state_ = State::Checking;
        job_ = std::make_shared<Job>();
        job_->wnd = hwnd_;
        std::shared_ptr<Job> job = job_;
        std::thread([job] {
            auto* info = new UpdateInfo(CheckForUpdate());
            HWND wnd = job->wnd.load();
            if (!wnd || !PostMessageW(wnd, WM_UPDATE_CHECKED, 0, reinterpret_cast<LPARAM>(info))) delete info;
        }).detach();
        Sync();
    }

    void StartDownload() {
        state_ = State::Downloading;
        progress_ = 0;
        std::shared_ptr<Job> job = job_;
        UpdateInfo info = info_;
        std::thread([job, info] {
            auto* result = new Downloaded;
            result->ok = DownloadUpdate(
                info, result->path, result->error,
                [job](double p) {
                    if (HWND wnd = job->wnd.load()) PostMessageW(wnd, WM_UPDATE_PROGRESS, static_cast<WPARAM>(p * 1000), 0);
                },
                job->cancel);
            HWND wnd = job->wnd.load();
            if (!wnd || !PostMessageW(wnd, WM_UPDATE_DOWNLOADED, 0, reinterpret_cast<LPARAM>(result))) delete result;
        }).detach();
        Sync();
    }

    // Buttons and notes follow the state.
    void Sync() {
        EnableWindow(install_, state_ == State::Available);
        EnableWindow(page_, state_ != State::Checking);
        SetWindowTextW(close_, state_ == State::Downloading ? L"Cancel" : L"Close");
        std::wstring notes;
        if (state_ == State::Available || state_ == State::UpToDate)
            notes = info_.notes.empty() ? L"No release notes." : WithCrLf(info_.notes);
        SetWindowTextW(notes_, notes.c_str());
        ShowWindow(notes_, notes.empty() ? SW_HIDE : SW_SHOW);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void Paint(HDC dc, const RECT& rc) {
        const Palette& p = Pal();
        FillRect(dc, &rc, BgBrush());
        SetBkMode(dc, TRANSPARENT);
        std::wstring title, sub;
        COLORREF subColor = p.muted;
        switch (state_) {
            case State::Checking: title = L"Checking for updates…"; sub = L"Asking GitHub for the latest release."; break;
            case State::UpToDate:
                title = L"Taskwatch is up to date";
                sub = std::wstring(L"You have version ") + CurrentVersion() + L", the latest release.";
                break;
            case State::Available:
                title = L"Taskwatch " + info_.latest + L" is available";
                sub = std::wstring(L"You have ") + CurrentVersion() + L". Installing closes Taskwatch for a moment and "
                      L"starts it again.";
                break;
            case State::Failed:
                title = L"Couldn't update";
                sub = error_;
                subColor = RGB(240, 80, 80);
                break;
            case State::Downloading: title = L"Downloading Taskwatch " + info_.latest + L"…"; break;
            case State::Starting: title = L"Installing…"; sub = L"Taskwatch will close and start again."; break;
        }
        RECT t{S(20), S(16), rc.right - S(20), S(48)};
        SelectObject(dc, g_fontTitle);
        SetTextColor(dc, p.text);
        DrawTextW(dc, title.c_str(), -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT s{S(20), S(50), rc.right - S(20), S(90)};
        SelectObject(dc, g_font);
        SetTextColor(dc, subColor);
        DrawTextW(dc, sub.c_str(), -1, &s, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
        if (state_ == State::Downloading) {
            RECT bar{S(20), S(100), rc.right - S(20), S(110)};
            DrawTrack(dc, bar, progress_ / 10.0, p.accent);
            wchar_t pct[16];
            swprintf(pct, 16, L"%d %%", progress_ / 10);
            RECT pt{S(20), S(114), rc.right - S(20), S(134)};
            SetTextColor(dc, p.muted);
            DrawTextW(dc, pct, -1, &pt, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
        }
        RECT privacy{S(20), rc.bottom - S(96), rc.right - S(20), rc.bottom - S(60)};
        SelectObject(dc, g_fontSmall);
        SetTextColor(dc, p.muted);
        DrawTextW(dc,
                  L"Checking contacts GitHub (api.github.com) and nothing else; no information about this PC is sent. "
                  L"Downloads are checked against the release's SHA-256 checksum before they run.",
                  -1, &privacy, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    }

    LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_CREATE: {
                RECT rc;
                GetClientRect(hwnd_, &rc);
                notes_ = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                         S(20), S(96), rc.right - S(40), rc.bottom - S(96) - S(140), hwnd_,
                                         reinterpret_cast<HMENU>(IdNotes), g_inst, nullptr);
                SendMessageW(notes_, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
                SendMessageW(notes_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(S(6), S(6)));
                auto_ = CreateCheckbox(hwnd_, IdAuto, L"Check for updates automatically once a week");
                MoveWindow(auto_, S(20), rc.bottom - S(124), rc.right - S(40), S(24), FALSE);
                Button_SetCheck(auto_, g_settings.autoUpdateCheck ? BST_CHECKED : BST_UNCHECKED);
                install_ = CreateButton(hwnd_, IdInstall, L"Install update");
                page_ = CreateButton(hwnd_, IdPage, L"Release page");
                close_ = CreateButton(hwnd_, IdClose, L"Close");
                int bh = S(30), by = rc.bottom - S(16) - bh;
                MoveWindow(install_, S(20), by, S(150), bh, FALSE);
                MoveWindow(page_, S(178), by, S(130), bh, FALSE);
                MoveWindow(close_, rc.right - S(20) - S(100), by, S(100), bh, FALSE);
                ThemeTopLevel(hwnd_);
                StartCheck();
                SetFocus(close_);
                return 0;
            }
            case WM_ERASEBKGND: return 1;
            case WM_PAINT:
                PaintBuffered(hwnd_, [this](HDC dc, const RECT& rc) { Paint(dc, rc); });
                return 0;
            case WM_CTLCOLORSTATIC:
            case WM_CTLCOLORBTN:
            case WM_CTLCOLOREDIT: {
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
            case WM_UPDATE_CHECKED: {
                std::unique_ptr<UpdateInfo> info(reinterpret_cast<UpdateInfo*>(lp));
                info_ = *info;
                error_ = info_.error;
                state_ = !info_.ok ? State::Failed : info_.newer ? State::Available : State::UpToDate;
                Sync();
                return 0;
            }
            case WM_UPDATE_PROGRESS:
                progress_ = static_cast<int>(std::min<WPARAM>(wp, 1000));
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            case WM_UPDATE_DOWNLOADED: {
                std::unique_ptr<Downloaded> d(reinterpret_cast<Downloaded*>(lp));
                if (!d->ok) {
                    state_ = State::Failed;
                    error_ = d->error;
                    Sync();
                    return 0;
                }
                state_ = State::Starting;
                Sync();
                ::UpdateWindow(hwnd_);  // paint "Installing…" before the installer starts
                std::wstring error;
                if (!LaunchInstaller(d->path, error)) {
                    state_ = State::Failed;
                    error_ = error;
                    Sync();
                    return 0;
                }
                ExitApp();  // the installer waits for Taskwatch to close, then starts it again
                return 0;
            }
            case WM_COMMAND:
                switch (LOWORD(wp)) {
                    case IdInstall: StartDownload(); break;
                    case IdPage: {
                        std::wstring url = info_.pageUrl.rfind(kReleasesPage, 0) == 0 ? info_.pageUrl : kReleasesPage;
                        ShellExecuteW(hwnd_, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                        break;
                    }
                    case IdAuto:
                        g_settings.autoUpdateCheck = Button_GetCheck(auto_) == BST_CHECKED;
                        ApplySettings();
                        break;
                    case IdClose:
                    case IDCANCEL: Close(); break;
                }
                return 0;
            case WM_CLOSE: Close(); return 0;
        }
        return DefWindowProcW(hwnd_, msg, wp, lp);
    }

    void Close() {
        if (job_) {
            job_->cancel = true;
            job_->wnd = nullptr;
        }
        DestroyWindow(hwnd_);
    }

    HWND hwnd_ = nullptr, notes_ = nullptr, auto_ = nullptr, install_ = nullptr, page_ = nullptr, close_ = nullptr;
    State state_ = State::Checking;
    UpdateInfo info_;
    std::wstring error_;
    int progress_ = 0;
    std::shared_ptr<Job> job_;
};

// Weekly background check.
std::mutex g_autoLock;
std::unique_ptr<UpdateInfo> g_autoResult;
bool g_autoRunning = false;
std::wstring g_pending;

void OpenFromNotification() { ShowUpdateWindow(g_main); }

}  // namespace

void ShowUpdateWindow(HWND owner) {
    static bool open = false;  // one at a time, even when a notification is clicked while it's open
    if (open) return;
    open = true;
    UpdateWindow w;
    w.Run(owner);
    open = false;
}

void MaybeAutoCheckForUpdates() {
    std::unique_ptr<UpdateInfo> result;
    {
        std::lock_guard<std::mutex> lock(g_autoLock);
        result = std::move(g_autoResult);
    }
    if (result && result->ok && result->newer && result->latest != g_pending) {
        g_pending = result->latest;
        TrayNotify(L"Taskwatch " + g_pending + L" is available", L"Click to see what's new and install it.",
                   OpenFromNotification);
    }
    if (!g_settings.autoUpdateCheck) return;
    DWORD today = Today();
    if (today - g_settings.lastUpdateCheckDay < kCheckEveryDays) return;
    {
        std::lock_guard<std::mutex> lock(g_autoLock);
        if (g_autoRunning) return;
        g_autoRunning = true;
    }
    g_settings.lastUpdateCheckDay = today;
    g_settings.Save();
    std::thread([] {
        auto info = std::make_unique<UpdateInfo>(CheckForUpdate());
        std::lock_guard<std::mutex> lock(g_autoLock);
        g_autoResult = std::move(info);
        g_autoRunning = false;
    }).detach();
}

const std::wstring& PendingUpdateVersion() { return g_pending; }

}  // namespace tw
