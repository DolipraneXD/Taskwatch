// Taskwatch: an offline Windows task manager. It never opens a network connection.
#include "sampler.h"

#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlwapi.h>

#include <cwchar>
#include <memory>

#include "alerts.h"
#include "battery.h"
#include "power_estimate.h"
#include "chrome.h"
#include "graphs.h"
#include "hwinfo.h"
#include "resource.h"
#include "rgb.h"
#include "shell.h"
#include "skins.h"
#include "video.h"
#include "theme.h"
#include "trust.h"
#include "update.h"
#include "version.h"
#include "visuals.h"

namespace tw {
namespace {

constexpr wchar_t kAppName[] = L"Taskwatch";
constexpr wchar_t kMainClass[] = L"Taskwatch.Main";
constexpr wchar_t kInstanceMutex[] = L"Local\\Taskwatch.SingleInstance";
constexpr UINT_PTR kTimerId = 1;
constexpr UINT_PTR kVideoTimerId = 2;
constexpr UINT WM_HIDE_TO_TRAY = WM_APP + 30;

enum : UINT {
    IdTabs = 100,
    CmdRun = 40001,
    CmdRestartAdmin,
    CmdExit,
    CmdAlwaysOnTop,
    CmdPerCore,
    CmdTree,
    CmdRefresh,
    CmdNextPage,
    CmdPrevPage,
    CmdFind,
    CmdAbout,
    CmdTrayIcon,
    CmdHideMinimized,
    CmdPopout,
    CmdReplaceTaskMgr,
    CmdTempAlerts,
    CmdSkinFolder,
    CmdSkinReload,
    CmdVideo,
    CmdCheckUpdates,
    CmdAutoUpdate,
    CmdSpeedBase = 40100,
    CmdDefaultPageBase = 40200,
    CmdThemeBase = 40300,
    CmdSkinBase = 40400,  // 0 is the built-in look, then one per skin file
};

struct Speed {
    UINT ms;
    const wchar_t* label;
};
const Speed kSpeeds[] = {
    {250, L"Fast (4 per second)"},     {500, L"High (2 per second)"}, {1000, L"Normal (1 per second)"},
    {2000, L"Slow (every 2 seconds)"}, {0, L"Paused"},
};
const wchar_t* kThemes[] = {L"Use &Windows setting", L"&Light", L"&Dark"};

HWND g_sidebar, g_status;
std::wstring g_ipv4;
ULONGLONG g_samples = 0;
HMENU g_menu, g_speedMenu, g_defaultPageMenu, g_themeMenu, g_skinMenu;
std::vector<Skin> g_skins;
std::vector<std::unique_ptr<Page>> g_pages;
int g_current = -1;
UINT g_showMessage = 0;

void CreateFonts() {
    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW bold = ncm.lfMessageFont;
    bold.lfWeight = FW_SEMIBOLD;
    bold.lfHeight = static_cast<LONG>(bold.lfHeight * 1.25);
    g_fontBold = CreateFontIndirectW(&bold);
    LOGFONTW small = ncm.lfMessageFont;
    small.lfHeight = static_cast<LONG>(small.lfHeight * 0.9);
    g_fontSmall = CreateFontIndirectW(&small);
}

void UpdateStatus() {
    const SystemStats& st = g_sampler.Stats();
    if (g_ipv4.empty() || g_samples % 30 == 0) {
        g_ipv4.clear();
        for (const auto& a : GetNetAdapters())
            if (a.up && !a.ipv4.empty() && g_ipv4.empty()) g_ipv4 = a.ipv4.front();
    }
    std::vector<std::wstring> parts{g_settings.intervalMs ? L"Sampling healthy" : L"Sampling paused",
                                    std::to_wstring(g_sampler.Processes().size()) + L" processes"};
    if (IsVideoRecording()) {
        ULONGLONG rec = VideoRecordingMs() / 1000;
        wchar_t buf[32];
        swprintf(buf, 32, L"● REC %llu:%02llu", rec / 60, rec % 60);
        parts.insert(parts.begin(), buf);
    }
    if (!g_ipv4.empty()) parts.push_back(L"IP " + g_ipv4);
    parts.push_back(L"Sample " + std::to_wstring(g_samples));
    parts.push_back(IsElevated() ? L"Administrator" : L"Standard user");
    if (HasBattery()) {
        const BatteryState& b = CurrentBattery();
        std::wstring bat = L"Battery " + std::to_wstring(b.percent) + L" %";
        if (b.charging)
            bat += L", charging";
        else if (!b.onAc && b.secondsLeft >= 0)
            bat += L", " + std::to_wstring(b.secondsLeft / 3600) + L":" + (b.secondsLeft / 60 % 60 < 10 ? L"0" : L"") +
                   std::to_wstring(b.secondsLeft / 60 % 60) + L" left";
        parts.push_back(bat);
    }
    if (!PendingUpdateVersion().empty()) parts.push_back(L"Update " + PendingUpdateVersion() + L" available (Help menu)");
    // Honest about the one exception to "offline": the update check, and only when it is on.
    parts.push_back(g_settings.autoUpdateCheck ? L"Network: weekly update check only" : L"No network access");
    ULONGLONG s = st.uptimeMs / 1000;
    wchar_t lcd[32];
    swprintf(lcd, 32, L"%llud %02llu:%02llu:%02llu", s / 86400, (s / 3600) % 24, (s / 60) % 60, s % 60);
    StatusStripSet(g_status, parts, lcd);
}

void Tick() {
    g_sampler.Sample();
    ++g_samples;
    RecordFrame();
    UpdateSensorStats();
    UpdateBattery();
    UpdatePowerEstimate();
    if (g_current >= 0 && IsWindowVisible(g_main) && !IsIconic(g_main)) g_pages[g_current]->OnTick();
    UpdateStatus();
    TrayUpdate();
    PopoutTick();
    CheckTemperatureAlerts();
    MaybeAutoCheckForUpdates();
    CheckAlertRules();
}

int HeaderHeight() { return S(48); }

// The card the current page sits in (pages that draw their own cards fill it directly).
RECT PanelRect() {
    RECT rc;
    GetClientRect(g_main, &rc);
    return {SidebarWidth() + S(16), HeaderHeight(), rc.right - S(16), rc.bottom - StatusStripHeight() - S(14)};
}

void Layout() {
    RECT rc;
    GetClientRect(g_main, &rc);
    int statusH = StatusStripHeight();
    MoveWindow(g_sidebar, 0, 0, SidebarWidth(), rc.bottom, TRUE);
    MoveWindow(g_status, SidebarWidth(), rc.bottom - statusH, rc.right - SidebarWidth(), statusH, TRUE);
    RECT panel = PanelRect();
    for (auto& p : g_pages) {
        RECT r = panel;
        if (p->Framed()) InflateRect(&r, -S(10), -S(10));
        MoveWindow(p->Hwnd(), r.left, r.top, std::max<LONG>(0, r.right - r.left), std::max<LONG>(0, r.bottom - r.top), TRUE);
    }
    InvalidateRect(g_main, nullptr, FALSE);
}

void PaintMain() {
    PaintBuffered(g_main, [](HDC dc, const RECT& rc) {
        FillRect(dc, &rc, SurfaceBrush());
        if (g_current < 0) return;
        const Palette& p = Pal();
        RECT title{SidebarWidth() + S(18), 0, rc.right - S(16), HeaderHeight()};
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, p.text);
        SelectObject(dc, g_fontTitle);
        std::wstring text = g_pages[g_current]->Title();
        size_t amp = text.find(L"&&");
        if (amp != std::wstring::npos) text.erase(amp, 1);
        DrawTextW(dc, text.c_str(), -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (g_pages[g_current]->Framed()) DrawRoundedPanel(dc, PanelRect());
    });
}

void ShowPage(int index) {
    if (index < 0 || index >= static_cast<int>(g_pages.size())) return;
    if (g_current >= 0 && g_current != index) ShowWindow(g_pages[g_current]->Hwnd(), SW_HIDE);
    g_current = index;
    SidebarSetCurrent(g_sidebar, index);
    ShowWindow(g_pages[index]->Hwnd(), SW_SHOW);
    g_pages[index]->OnShown();
    InvalidateRect(g_main, nullptr, FALSE);
}

void ShowSettingsMenu() {
    HMENU options = GetSubMenu(g_menu, 1);
    POINT pt;
    GetCursorPos(&pt);
    UINT cmd = TrackPopupMenu(options, TPM_RETURNCMD | TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, g_main, nullptr);
    if (cmd) PostMessageW(g_main, WM_COMMAND, cmd, 0);
}

// Starts or stops recording the window to an MP4 in Videos\Taskwatch.
void ToggleVideoRecording() {
    if (IsVideoRecording()) {
        KillTimer(g_main, kVideoTimerId);
        std::wstring path = StopVideoRecording();
        ModifyMenuW(g_menu, CmdVideo, MF_BYCOMMAND | MF_STRING, CmdVideo, L"Start &video recording\tCtrl+Shift+R");
        UpdateStatus();
        if (!path.empty() && ConfirmBox(g_main, L"Saved the recording to:\n" + path + L"\n\nShow it in its folder?",
                                        L"Video recording"))
            OpenFileLocation(path);
        return;
    }
    std::wstring error;
    if (!StartVideoRecording(g_main, error)) {
        InfoBox(g_main, error, MB_ICONERROR);
        return;
    }
    SetTimer(g_main, kVideoTimerId, 1000 / kVideoFps, nullptr);
    ModifyMenuW(g_menu, CmdVideo, MF_BYCOMMAND | MF_STRING, CmdVideo, L"Stop &video recording\tCtrl+Shift+R");
    UpdateStatus();
}

void ResetTimer() {
    KillTimer(g_main, kTimerId);
    if (g_settings.intervalMs) SetTimer(g_main, kTimerId, g_settings.intervalMs, nullptr);
}

// Options > Skin: the built-in look, every skin file in the Skins folder, and folder shortcuts.
void FillSkinMenu() {
    while (GetMenuItemCount(g_skinMenu) > 0) DeleteMenu(g_skinMenu, 0, MF_BYPOSITION);
    g_skins = LoadSkins();
    AppendMenuW(g_skinMenu, MF_STRING, CmdSkinBase, L"&Built-in (follows Theme)");
    for (size_t i = 0; i < g_skins.size(); ++i)
        AppendMenuW(g_skinMenu, MF_STRING, CmdSkinBase + 1 + static_cast<UINT>(i), g_skins[i].name.c_str());
    AppendMenuW(g_skinMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(g_skinMenu, MF_STRING, CmdSkinFolder, L"&Open skins folder");
    AppendMenuW(g_skinMenu, MF_STRING, CmdSkinReload, L"&Reload skins");
}

HMENU BuildMenu() {
    HMENU bar = CreateMenu();

    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, CmdRun, L"&Run new task...\tCtrl+N");
    AppendMenuW(file, MF_STRING, CmdRestartAdmin, L"Restart as &administrator");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, CmdVideo, L"Start &video recording\tCtrl+Shift+R");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, CmdExit, L"E&xit");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&File");

    HMENU options = CreatePopupMenu();
    g_themeMenu = CreatePopupMenu();
    for (size_t i = 0; i < std::size(kThemes); ++i)
        AppendMenuW(g_themeMenu, MF_STRING, CmdThemeBase + static_cast<UINT>(i), kThemes[i]);
    AppendMenuW(options, MF_POPUP, reinterpret_cast<UINT_PTR>(g_themeMenu), L"&Theme");
    g_skinMenu = CreatePopupMenu();
    FillSkinMenu();
    AppendMenuW(options, MF_POPUP, reinterpret_cast<UINT_PTR>(g_skinMenu), L"&Skin");
    AppendMenuW(options, MF_STRING, CmdAlwaysOnTop, L"&Always on top");
    g_defaultPageMenu = CreatePopupMenu();
    for (size_t i = 0; i < g_pages.size(); ++i)
        AppendMenuW(g_defaultPageMenu, MF_STRING, CmdDefaultPageBase + static_cast<UINT>(i), g_pages[i]->Title());
    AppendMenuW(options, MF_POPUP, reinterpret_cast<UINT_PTR>(g_defaultPageMenu), L"&Default start page");
    AppendMenuW(options, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(options, MF_STRING, CmdTrayIcon, L"Show icon in &notification area");
    AppendMenuW(options, MF_STRING, CmdHideMinimized, L"&Hide when minimized");
    AppendMenuW(options, MF_STRING, CmdTempAlerts, L"&Warn when hardware overheats");
    AppendMenuW(options, MF_STRING, CmdAutoUpdate, L"Check for updates &weekly (contacts GitHub)");
    AppendMenuW(options, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(options, MF_STRING, CmdPerCore, L"Show &per-core CPU graphs");
    AppendMenuW(options, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(options, MF_STRING, CmdReplaceTaskMgr, L"&Replace Windows Task Manager (Ctrl+Shift+Esc)...");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(options), L"&Options");

    HMENU view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, CmdRefresh, L"&Refresh now\tF5");
    g_speedMenu = CreatePopupMenu();
    for (size_t i = 0; i < std::size(kSpeeds); ++i)
        AppendMenuW(g_speedMenu, MF_STRING, CmdSpeedBase + static_cast<UINT>(i), kSpeeds[i].label);
    AppendMenuW(view, MF_POPUP, reinterpret_cast<UINT_PTR>(g_speedMenu), L"&Update speed");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, CmdTree, L"Process &tree");
    AppendMenuW(view, MF_STRING, CmdPopout, L"&Popout window\tCtrl+P");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"&View");

    HMENU help = CreatePopupMenu();
    AppendMenuW(help, MF_STRING, CmdCheckUpdates, L"Check for &updates...");
    AppendMenuW(help, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(help, MF_STRING, CmdAbout, L"&About Taskwatch");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(help), L"&Help");
    return bar;
}

std::wstring Trim(std::wstring s) {
    size_t a = s.find_first_not_of(L" \t"), b = s.find_last_not_of(L" \t");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

bool RunCommand(HWND owner, const std::wstring& text, bool admin) {
    std::wstring line = Trim(text);
    if (line.empty()) return false;
    std::wstring args = PathGetArgsW(line.c_str());
    std::wstring file = line;
    PathRemoveArgsW(file.data());
    file.resize(wcslen(file.c_str()));
    PathUnquoteSpacesW(file.data());
    file.resize(wcslen(file.c_str()));
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOASYNC;
    sei.hwnd = owner;
    sei.lpVerb = admin ? L"runas" : nullptr;
    sei.lpFile = file.c_str();
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&sei)) return true;
    DWORD err = GetLastError();
    if (err != ERROR_CANCELLED) InfoBox(owner, L"Windows couldn't run \"" + line + L"\".\n\n" + ErrorText(err), MB_ICONERROR);
    return false;
}

INT_PTR CALLBACK RunDialogProc(HWND dlg, UINT msg, WPARAM wp, LPARAM) {
    switch (msg) {
        case WM_INITDIALOG:
            if (IsElevated()) {
                CheckDlgButton(dlg, IDC_RUN_ADMIN, BST_CHECKED);
                EnableWindow(GetDlgItem(dlg, IDC_RUN_ADMIN), FALSE);
            }
            SetFocus(GetDlgItem(dlg, IDC_RUN_EDIT));
            return FALSE;
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IDC_RUN_BROWSE: {
                    wchar_t file[MAX_PATH] = L"";
                    OPENFILENAMEW ofn{};
                    ofn.lStructSize = sizeof(ofn);
                    ofn.hwndOwner = dlg;
                    ofn.lpstrFilter = L"Programs (*.exe)\0*.exe\0All files (*.*)\0*.*\0";
                    ofn.lpstrFile = file;
                    ofn.nMaxFile = MAX_PATH;
                    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                    if (GetOpenFileNameW(&ofn))
                        SetDlgItemTextW(dlg, IDC_RUN_EDIT, (L"\"" + std::wstring(file) + L"\"").c_str());
                    return TRUE;
                }
                case IDOK: {
                    std::wstring text = WindowText(GetDlgItem(dlg, IDC_RUN_EDIT));
                    bool admin = IsDlgButtonChecked(dlg, IDC_RUN_ADMIN) == BST_CHECKED && !IsElevated();
                    if (RunCommand(dlg, text, admin)) EndDialog(dlg, IDOK);
                    return TRUE;
                }
                case IDCANCEL: EndDialog(dlg, IDCANCEL); return TRUE;
            }
            break;
    }
    return FALSE;
}

void RestartAsAdmin() {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.hwnd = g_main;
    sei.lpVerb = L"runas";
    sei.lpFile = self;
    sei.lpParameters = L"--restarted";
    sei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&sei))
        DestroyWindow(g_main);
    else if (GetLastError() != ERROR_CANCELLED)
        InfoBox(g_main, L"Couldn't restart as administrator.\n\n" + ErrorText(GetLastError()), MB_ICONERROR);
}

void ApplyTheme() {
    RefreshTheme();
    ThemeTopLevel(g_main);
    for (auto& p : g_pages) InvalidateRect(p->Hwnd(), nullptr, TRUE);
    DrawMenuBar(g_main);
    PopoutRetheme();
}

void OnCommand(UINT id) {
    if (id >= CmdSpeedBase && id < CmdSpeedBase + std::size(kSpeeds)) {
        g_settings.intervalMs = kSpeeds[id - CmdSpeedBase].ms;
        ApplySettings();
        return;
    }
    if (id >= CmdDefaultPageBase && id < CmdDefaultPageBase + g_pages.size()) {
        g_settings.defaultPage = static_cast<int>(id - CmdDefaultPageBase);
        ApplySettings();
        return;
    }
    if (id >= CmdSkinBase && id <= CmdSkinBase + g_skins.size()) {
        g_settings.skin = id == CmdSkinBase ? L"" : g_skins[id - CmdSkinBase - 1].id;
        ApplyTheme();
        ApplySettings();
        return;
    }
    if (id >= CmdThemeBase && id < CmdThemeBase + std::size(kThemes)) {
        g_settings.theme = static_cast<int>(id - CmdThemeBase);
        g_settings.skin.clear();  // picking a theme means leaving any skin
        ApplyTheme();
        ApplySettings();
        return;
    }
    int n = static_cast<int>(g_pages.size());
    switch (id) {
        case CmdRun: DialogBoxW(g_inst, MAKEINTRESOURCEW(IDD_RUNTASK), g_main, RunDialogProc); break;
        case CmdRestartAdmin: RestartAsAdmin(); break;
        case CmdVideo: ToggleVideoRecording(); break;
        case CmdCheckUpdates: ShowUpdateWindow(g_main); break;
        case CmdAutoUpdate:
            g_settings.autoUpdateCheck = !g_settings.autoUpdateCheck;
            ApplySettings();
            break;
        case CmdExit: ExitApp(); break;
        case CmdAlwaysOnTop:
            g_settings.alwaysOnTop = !g_settings.alwaysOnTop;
            ApplySettings();
            break;
        case CmdPerCore:
            g_settings.perCore = !g_settings.perCore;
            ApplySettings();
            break;
        case CmdTree:
            g_settings.treeView = !g_settings.treeView;
            ApplySettings();
            break;
        case CmdTrayIcon:
            g_settings.trayIcon = !g_settings.trayIcon;
            if (!g_settings.trayIcon) g_settings.hideWhenMinimized = false;  // nothing to restore it from
            ApplySettings();
            break;
        case CmdHideMinimized:
            g_settings.hideWhenMinimized = !g_settings.hideWhenMinimized;
            if (g_settings.hideWhenMinimized) g_settings.trayIcon = true;
            ApplySettings();
            break;
        case CmdPopout: TogglePopout(); break;
        case CmdTempAlerts:
            g_settings.tempAlerts = !g_settings.tempAlerts;
            ApplySettings();
            break;
        case CmdReplaceTaskMgr:
            ToggleReplaceTaskManager(g_main);
            ApplySettings();
            break;
        case CmdSkinFolder: {
            std::wstring folder = SkinsFolder();
            ShellExecuteW(g_main, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }
        case CmdSkinReload:
            FillSkinMenu();
            ApplyTheme();
            ApplySettings();
            break;
        case CmdRefresh: Tick(); break;
        case CmdNextPage: ShowPage((g_current + 1) % n); break;
        case CmdPrevPage: ShowPage((g_current + n - 1) % n); break;
        case CmdFind:
            if (g_current >= 0) g_pages[g_current]->FocusFilter();
            break;
        case CmdAbout:
            InfoBox(g_main,
                    std::wstring(L"Taskwatch ") + CurrentVersion() +
                        L"\n\nAn offline task manager for Windows.\n\nIt goes online only to check for updates, "
                        L"and only when you click Help > Check for updates or turn on the weekly check; it then "
                        L"contacts GitHub and nothing else. No telemetry, no license server. Signature checks use "
                        L"only the certificates already on this PC. The Connections page only reads Windows' "
                        L"own connection table. Settings are stored only in HKEY_CURRENT_USER\\Software\\Taskwatch.");
            break;
    }
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    LRESULT handled = 0;
    if (HandleDarkMenuBar(hwnd, msg, wp, lp, handled)) return handled;
    if (TrayHandleMessage(msg, wp, lp)) return 0;
    if (msg == g_showMessage && g_showMessage) {
        ShowMainWindow();
        return 0;
    }
    switch (msg) {
        case WM_CREATE: {
            g_main = hwnd;
            g_sidebar = CreateSidebar(hwnd, IdTabs);
            g_status = CreateStatusStrip(hwnd);
            // Same order and grouping as TMOG's navigation.
            struct Entry {
                Page* page;
                wchar_t glyph;
                bool divider;
            };
            const Entry entries[] = {
                {MakeSummaryPage(), 0xE80F, false},     {MakePerformancePage(), 0xE9D2, false},
                {MakeProcessesPage(), 0xE8FD, false},   {MakeSystemInfoPage(), 0xE946, false},
                {MakeAppHistoryPage(), 0xE81C, false},  {MakeStartupPage(), 0xE768, false},
                {MakeUsersPage(), 0xE716, false},       {MakeServicesPage(), 0xE90F, false},
                {MakePowerPage(), 0xE945, true},        {MakeTempsPage(), 0xE9CA, false},
                {MakeSensorsPage(), 0xE957, false},     {MakeBenchPage(), 0xE916, false},
                {MakeRecorderPage(), 0xE709, false},
                {MakeConnectionsPage(), 0xE774, false}, {MakeAlertsPage(), 0xEA8F, false},
                {MakeEventsPage(), 0xE7BA, false},
            };
            std::vector<NavItem> nav;
            std::vector<Entry> all(std::begin(entries), std::end(entries));
            // Battery and Lighting come last so the other pages keep their numbers (the default page setting uses them).
            if (HasBattery()) all.push_back({MakeBatteryPage(), 0xE83F, false});
            all.push_back({MakeLightingPage(), 0xE781, false});
            for (const Entry& e : all) {
                g_pages.emplace_back(e.page);
                std::wstring title = e.page->Title();
                size_t amp = title.find(L"&&");
                if (amp != std::wstring::npos) title.erase(amp, 1);
                nav.push_back({title, e.glyph, e.divider});
                e.page->Create(hwnd);
            }
            SidebarSetItems(g_sidebar, nav);

            g_menu = BuildMenu();
            SetMenu(hwnd, g_menu);
            if (g_settings.defaultPage < 0 || g_settings.defaultPage >= static_cast<int>(g_pages.size()))
                g_settings.defaultPage = 0;
            g_sampler.Init();
            g_sampler.Sample();
            ApplyTheme();
            ShowPage(g_settings.defaultPage);
            ApplySettings();
            UpdateStatus();
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: PaintMain(); return 0;
        case WM_SIZE:
            // Hiding inside WM_SIZE is undone as the minimize finishes, so hide once it has completed.
            if (wp == SIZE_MINIMIZED && g_settings.hideWhenMinimized && g_settings.trayIcon) {
                PostMessageW(hwnd, WM_HIDE_TO_TRAY, 0, 0);
                return 0;
            }
            Layout();
            return 0;
        case WM_HIDE_TO_TRAY:
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_HIDE);
            return 0;
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize = {S(640), S(460)};
            return 0;
        }
        case WM_SETTINGCHANGE:
            if (lp && lstrcmpiW(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0 &&
                g_settings.theme == ThemeSystem)
                ApplyTheme();
            return 0;
        case WM_TIMER:
            if (wp == kTimerId) Tick();
            if (wp == kVideoTimerId) VideoCaptureFrame();
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == IdTabs && reinterpret_cast<HWND>(lp) == g_sidebar) {
                int index = HIWORD(wp);
                if (index == kSidebarSettings) {
                    ShowSettingsMenu();
                } else if (index == kSidebarTheme) {
                    g_settings.theme = IsDarkTheme() ? ThemeLight : ThemeDark;
                    g_settings.skin.clear();
                    ApplyTheme();
                    ApplySettings();
                } else {
                    ShowPage(index);
                }
                return 0;
            }
            OnCommand(LOWORD(wp));
            return 0;
        case WM_DESTROY: {
            // Remember where the window was, so the next start (including the one after an update) opens there.
            WINDOWPLACEMENT place{};
            place.length = sizeof(place);
            if (GetWindowPlacement(hwnd, &place)) {
                g_settings.window = place.rcNormalPosition;
                g_settings.windowMaximized = place.showCmd == SW_SHOWMAXIMIZED;
                g_settings.Save();
            }
        }
            KillTimer(hwnd, kTimerId);
            KillTimer(hwnd, kVideoTimerId);
            StopVideoRecording();  // finish the file so it stays playable
            TrayRemove();
            g_sampler.Shutdown();
            TrustShutdown();
            RgbShutdown();  // Corsair: iCUE takes its lighting back
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

void ShowMainWindow() {
    if (IsIconic(g_main))
        ShowWindow(g_main, SW_RESTORE);
    else if (!IsWindowVisible(g_main))
        ShowWindow(g_main, SW_SHOW);
    SetForegroundWindow(g_main);
    if (g_current >= 0) g_pages[g_current]->OnShown();
}

void TogglePopout() {
    g_settings.popout = !g_settings.popout;
    ApplySettings();
}

void ExitApp() { DestroyWindow(g_main); }

void RestartAsAdministrator() { RestartAsAdmin(); }

void ApplySettings() {
    CheckMenuItem(g_menu, CmdAlwaysOnTop, g_settings.alwaysOnTop ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(g_menu, CmdPerCore, g_settings.perCore ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(g_menu, CmdTree, g_settings.treeView ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(g_menu, CmdTrayIcon, g_settings.trayIcon ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(g_menu, CmdHideMinimized, g_settings.hideWhenMinimized ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(g_menu, CmdPopout, g_settings.popout ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(g_menu, CmdTempAlerts, g_settings.tempAlerts ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(g_menu, CmdAutoUpdate, g_settings.autoUpdateCheck ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(g_menu, CmdReplaceTaskMgr, QueryReplaceState() == ReplaceState::Ours ? MF_CHECKED : MF_UNCHECKED);
    for (size_t i = 0; i < std::size(kSpeeds); ++i)
        if (kSpeeds[i].ms == g_settings.intervalMs)
            CheckMenuRadioItem(g_speedMenu, CmdSpeedBase, CmdSpeedBase + std::size(kSpeeds) - 1,
                               CmdSpeedBase + static_cast<UINT>(i), MF_BYCOMMAND);
    CheckMenuRadioItem(g_defaultPageMenu, CmdDefaultPageBase, CmdDefaultPageBase + g_pages.size() - 1,
                       CmdDefaultPageBase + g_settings.defaultPage, MF_BYCOMMAND);
    CheckMenuRadioItem(g_themeMenu, CmdThemeBase, CmdThemeBase + std::size(kThemes) - 1,
                       CmdThemeBase + g_settings.theme, MF_BYCOMMAND);
    UINT skinItem = CmdSkinBase;
    for (size_t i = 0; i < g_skins.size(); ++i)
        if (g_skins[i].id == g_settings.skin && !ActiveSkinName().empty()) skinItem = CmdSkinBase + 1 + static_cast<UINT>(i);
    CheckMenuRadioItem(g_skinMenu, CmdSkinBase, CmdSkinBase + static_cast<UINT>(g_skins.size()), skinItem, MF_BYCOMMAND);
    EnableMenuItem(g_menu, CmdRestartAdmin, IsElevated() ? MF_GRAYED : MF_ENABLED);
    SetWindowPos(g_main, g_settings.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    ResetTimer();
    TraySync();
    PopoutSync();
    for (auto& p : g_pages) p->OnSettingsChanged();
    UpdateStatus();
    g_settings.Save();
}

}  // namespace tw

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    using namespace tw;
    g_inst = inst;
    g_scale = GetDpiForSystem() / 96.0;

    int helperExit = 0;
    if (RunReplaceHelper(helperExit)) return helperExit;

    // One instance: a second launch (for example Ctrl+Shift+Esc while Taskwatch runs) brings the first forward.
    // After "Restart as administrator" the old instance is still closing, so wait for it instead.
    g_showMessage = RegisterWindowMessageW(L"Taskwatch.ShowWindow");
    if (wcsstr(GetCommandLineW(), L"--restarted"))
        for (int i = 0; i < 50 && FindWindowW(kMainClass, nullptr); ++i) Sleep(100);
    HANDLE mutex = CreateMutexW(nullptr, FALSE, kInstanceMutex);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(kMainClass, nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(existing, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(existing, g_showMessage, 0, 0);
            if (mutex) CloseHandle(mutex);
            return 0;
        }
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    if (wcsstr(GetCommandLineW(), L"--simulate-battery")) SimulateBattery();  // for testing on PCs without one
    InitGraphics();
    CreateFonts();
    LoadVisualFonts();
    g_settings.Load();
    RefreshTheme();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = MakeAppIcon(GetSystemMetrics(SM_CXICON));
    wc.hIconSm = MakeAppIcon(GetSystemMetrics(SM_CXSMICON));
    wc.lpszClassName = kMainClass;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, kMainClass, kAppName, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
                                CW_USEDEFAULT, S(1000), S(680), nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;
    // Back where it was last time, if that spot is still on a connected screen.
    const RECT& saved = g_settings.window;
    if (saved.right - saved.left >= S(400) && saved.bottom - saved.top >= S(300) &&
        MonitorFromRect(&saved, MONITOR_DEFAULTTONULL)) {
        WINDOWPLACEMENT place{};
        place.length = sizeof(place);
        place.showCmd = SW_HIDE;
        place.rcNormalPosition = saved;
        SetWindowPlacement(hwnd, &place);
        if (g_settings.windowMaximized && (show == SW_SHOWNORMAL || show == SW_SHOWDEFAULT)) show = SW_SHOWMAXIMIZED;
    }
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    ACCEL accels[] = {
        {FVIRTKEY | FCONTROL, VK_TAB, CmdNextPage},
        {FVIRTKEY | FCONTROL | FSHIFT, VK_TAB, CmdPrevPage},
        {FVIRTKEY, VK_F5, CmdRefresh},
        {FVIRTKEY | FCONTROL, 'F', CmdFind},
        {FVIRTKEY | FCONTROL, 'N', CmdRun},
        {FVIRTKEY | FCONTROL, 'P', CmdPopout},
        {FVIRTKEY | FCONTROL | FSHIFT, 'R', CmdVideo},
    };
    HACCEL accel = CreateAcceleratorTableW(accels, static_cast<int>(std::size(accels)));

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (TranslateAcceleratorW(hwnd, accel, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    DestroyAcceleratorTable(accel);
    ShutdownGraphics();
    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return static_cast<int>(m.wParam);
}
