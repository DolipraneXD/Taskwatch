#include "common.h"

#include "theme.h"
#include "visuals.h"

#include <shellapi.h>
#include <shlobj.h>
#include <uxtheme.h>
#include <windowsx.h>
#include <winver.h>

#include <algorithm>
#include <cwchar>

namespace tw {

HINSTANCE g_inst;
HWND g_main;
HFONT g_font, g_fontBold, g_fontSmall;
double g_scale = 1.0;
Settings g_settings;

std::wstring FormatBytes(double bytes, bool perSecond) {
    static const wchar_t* units[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
    int u = 0;
    while (bytes >= 1024.0 && u < 4) {
        bytes /= 1024.0;
        ++u;
    }
    wchar_t buf[48];
    swprintf(buf, 48, u == 0 ? L"%.0f %ls%ls" : L"%.1f %ls%ls", bytes, units[u], perSecond ? L"/s" : L"");
    return buf;
}

std::wstring FormatDuration(ULONGLONG ms) {
    ULONGLONG s = ms / 1000;
    wchar_t buf[64];
    swprintf(buf, 64, L"%llu:%02llu:%02llu:%02llu", s / 86400, (s / 3600) % 24, (s / 60) % 60, s % 60);
    return buf;
}

std::wstring ErrorText(DWORD err) {
    wchar_t* msg = nullptr;
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_ALLOCATE_BUFFER, nullptr,
                   err, 0, reinterpret_cast<LPWSTR>(&msg), 0, nullptr);
    std::wstring s = msg ? msg : L"Unknown error";
    if (msg) LocalFree(msg);
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L' ')) s.pop_back();
    return s + L" (error " + std::to_wstring(err) + L")";
}

std::wstring Lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    return s;
}

bool Contains(const std::wstring& haystackLower, const std::wstring& needleLower) {
    return haystackLower.find(needleLower) != std::wstring::npos;
}

bool IsElevated() {
    static int cached = -1;
    if (cached >= 0) return cached == 1;
    HANDLE token = nullptr;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    cached = 0;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        if (GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size))
            cached = elevation.TokenIsElevated ? 1 : 0;
        CloseHandle(token);
    }
    return cached == 1;
}

bool ConfirmBox(HWND owner, const std::wstring& text, const wchar_t* title) {
    return MessageBoxW(owner, text.c_str(), title, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

void InfoBox(HWND owner, const std::wstring& text, UINT icon) {
    MessageBoxW(owner, text.c_str(), L"Taskwatch", MB_OK | icon);
}

void ReportActionError(HWND owner, DWORD err, const std::wstring& subject) {
    if (err == ERROR_SUCCESS) return;
    if (err == ERROR_ACCESS_DENIED)
        InfoBox(owner,
                L"Windows denied access to " + subject +
                    L".\n\nUse File > Restart as administrator, then try again.",
                MB_ICONERROR);
    else if (err == ERROR_NOT_FOUND || err == ERROR_INVALID_PARAMETER)
        InfoBox(owner, subject + L" no longer exists.");
    else
        InfoBox(owner, L"Couldn't complete the action on " + subject + L".\n\n" + ErrorText(err), MB_ICONERROR);
}

void CopyToClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* p = GlobalLock(mem)) {
            memcpy(p, text.c_str(), bytes);
            GlobalUnlock(mem);
            if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

void OpenFileLocation(const std::wstring& path) {
    if (path.empty()) return;
    std::wstring args = L"/select,\"" + path + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

void ShowFileProperties(HWND owner, const std::wstring& path) {
    if (!path.empty()) SHObjectProperties(owner, SHOP_FILEPATH, path.c_str(), nullptr);
}

std::wstring FilePublisher(const std::wstring& path) {
    DWORD dummy = 0;
    DWORD size = GetFileVersionInfoSizeW(path.c_str(), &dummy);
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
    wchar_t key[64];
    swprintf(key, 64, L"\\StringFileInfo\\%04x%04x\\CompanyName", trans[0].lang, trans[0].cp);
    wchar_t* value = nullptr;
    if (!VerQueryValueW(data.data(), key, reinterpret_cast<void**>(&value), &len) || !value) return L"";
    return value;
}

void SetCtrlFont(HWND h) { SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE); }

HWND CreateListView(HWND parent, int id, const ColumnDef* cols, int count) {
    HWND lv = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL |
                                  LVS_SHOWSELALWAYS,
                              0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_inst, nullptr);
    ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);
    ThemeListView(lv);
    for (int i = 0; i < count; ++i) {
        LVCOLUMNW c{};
        c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
        c.pszText = const_cast<wchar_t*>(cols[i].title);
        c.cx = S(cols[i].width);
        c.fmt = cols[i].fmt;
        c.iSubItem = i;
        ListView_InsertColumn(lv, i, &c);
    }
    SetCtrlFont(lv);
    return lv;
}

HWND CreateButton(HWND parent, int id, const wchar_t* text) {
    // Owner-drawn so it can be flat and rounded; Page::HandleMessage paints it with DrawFlatButton.
    HWND b = CreateWindowExW(0, WC_BUTTONW, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0,
                             parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_inst, nullptr);
    SetCtrlFont(b);
    return b;
}

HWND CreateCheckbox(HWND parent, int id, const wchar_t* text) {
    HWND b = CreateWindowExW(0, WC_BUTTONW, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 0, 0,
                             parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_inst, nullptr);
    SetCtrlFont(b);
    return b;
}

HWND CreateLabel(HWND parent, const wchar_t* text) {
    HWND l = CreateWindowExW(0, WC_STATICW, text, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS, 0,
                             0, 0, 0, parent, nullptr, g_inst, nullptr);
    SetCtrlFont(l);
    return l;
}

// Repaints the edit's 2px client edge as a flat 1px border with the field colour inside.
LRESULT CALLBACK FlatEditSubclass(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_NCPAINT) {
        RECT rc;
        GetWindowRect(h, &rc);
        OffsetRect(&rc, -rc.left, -rc.top);
        HDC dc = GetWindowDC(h);
        bool focused = GetFocus() == h;
        HBRUSH edge = CreateSolidBrush(focused ? Pal().accent : Pal().border);
        HBRUSH inner = CreateSolidBrush(IsDarkTheme() ? Pal().control : Pal().bg);
        FrameRect(dc, &rc, edge);
        InflateRect(&rc, -1, -1);
        FrameRect(dc, &rc, inner);
        DeleteObject(edge);
        DeleteObject(inner);
        ReleaseDC(h, dc);
        return 0;
    }
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
        LRESULT r = DefSubclassProc(h, msg, wp, lp);
        RedrawWindow(h, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
        return r;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

HWND CreateFilterBox(HWND parent, int id, const wchar_t* cue) {
    HWND e = CreateWindowExW(WS_EX_CLIENTEDGE, WC_EDITW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0,
                             0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_inst, nullptr);
    SetCtrlFont(e);
    SetWindowSubclass(e, FlatEditSubclass, 1, 0);
    SendMessageW(e, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
    return e;
}

void SetSortArrow(HWND lv, int col, bool asc, int count) {
    HWND header = ListView_GetHeader(lv);
    for (int i = 0; i < count; ++i) {
        HDITEMW hi{};
        hi.mask = HDI_FORMAT;
        Header_GetItem(header, i, &hi);
        hi.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if (i == col) hi.fmt |= asc ? HDF_SORTUP : HDF_SORTDOWN;
        Header_SetItem(header, i, &hi);
    }
}

void SetListCount(HWND lv, int count) {
    ListView_SetItemCountEx(lv, count, LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    InvalidateRect(lv, nullptr, FALSE);
}

void SelectIndex(HWND lv, int index) {
    ListView_SetItemState(lv, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    if (index >= 0) {
        ListView_SetItemState(lv, index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
}

int SelectedIndex(HWND lv) { return ListView_GetNextItem(lv, -1, LVNI_SELECTED); }

POINT ContextMenuPoint(HWND lv, LPARAM lp) {
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (pt.x == -1 && pt.y == -1) {
        RECT rc{};
        int sel = SelectedIndex(lv);
        if (sel >= 0 && ListView_GetItemRect(lv, sel, &rc, LVIR_LABEL)) {
            pt = {rc.left + S(8), rc.bottom};
        } else {
            pt = {S(8), S(8)};
        }
        ClientToScreen(lv, &pt);
    }
    return pt;
}

std::wstring WindowText(HWND h) {
    int len = GetWindowTextLengthW(h);
    std::wstring s(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(h, s.data(), len + 1);
    s.resize(static_cast<size_t>(len));
    return s;
}

void RunModal(HWND wnd, HWND owner) {
    EnableWindow(owner, FALSE);
    ShowWindow(wnd, SW_SHOW);
    MSG m;
    while (IsWindow(wnd)) {
        if (GetMessageW(&m, nullptr, 0, 0) <= 0) {
            PostQuitMessage(static_cast<int>(m.wParam));  // the app is exiting; let the main loop see it too
            break;
        }
        if (IsDialogMessageW(wnd, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    EnableWindow(owner, TRUE);
    SetActiveWindow(owner);
}

std::wstring AppDataFile(const wchar_t* name) {
    PWSTR base = nullptr;
    std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &base))) {
        path = std::wstring(base) + L"\\Taskwatch";
        CreateDirectoryW(path.c_str(), nullptr);
        path += L"\\";
        path += name;
    }
    CoTaskMemFree(base);
    return path;
}

// ---------- Settings (HKCU\Software\Taskwatch) ----------

namespace {
constexpr wchar_t kSettingsKey[] = L"Software\\Taskwatch";

DWORD ReadDword(const wchar_t* name, DWORD fallback) {
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS)
        return value;
    return fallback;
}

void WriteDword(const wchar_t* name, DWORD value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name, REG_DWORD, &value, sizeof(value));
}

std::wstring ReadString(const wchar_t* name) {
    wchar_t buf[512] = L"";
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS)
        return buf;
    return L"";
}

void WriteString(const wchar_t* name, const std::wstring& value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name, REG_SZ, value.c_str(),
                    static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}
}  // namespace

void Settings::Load() {
    intervalMs = ReadDword(L"IntervalMs", 1000);
    if (intervalMs != 0 && intervalMs != 250 && intervalMs != 500 && intervalMs != 1000 && intervalMs != 2000)
        intervalMs = 1000;
    alwaysOnTop = ReadDword(L"AlwaysOnTop", 0) != 0;
    perCore = ReadDword(L"PerCoreCpu", 0) != 0;
    treeView = ReadDword(L"ProcessTree", 0) != 0;
    defaultPage = static_cast<int>(ReadDword(L"DefaultPage", 0));
    theme = static_cast<int>(std::min<DWORD>(ReadDword(L"Theme", 2), 2));
    trayIcon = ReadDword(L"TrayIcon", 1) != 0;
    hideWhenMinimized = ReadDword(L"HideWhenMinimized", 0) != 0;
    popout = ReadDword(L"Popout", 0) != 0;
    popoutX = static_cast<int>(ReadDword(L"PopoutX", static_cast<DWORD>(-1)));
    popoutY = static_cast<int>(ReadDword(L"PopoutY", static_cast<DWORD>(-1)));
    popoutOpacity = std::clamp(static_cast<int>(ReadDword(L"PopoutOpacity", 100)), 30, 100);
    tempAlerts = ReadDword(L"TempAlerts", 1) != 0;
    skin = ReadString(L"Skin");
    batteryLowAlert = ReadDword(L"BatteryLowAlert", 1) != 0;
    batteryFullAlert = ReadDword(L"BatteryFullAlert", 0) != 0;
    batteryLowPercent = std::clamp(static_cast<int>(ReadDword(L"BatteryLowPercent", 20)), 5, 50);
    batteryFullPercent = std::clamp(static_cast<int>(ReadDword(L"BatteryFullPercent", 80)), 50, 100);
    autoUpdateCheck = ReadDword(L"AutoUpdateCheck", 0) != 0;
    lastUpdateCheckDay = ReadDword(L"LastUpdateCheckDay", 0);
    window = {static_cast<LONG>(ReadDword(L"WindowLeft", 0)), static_cast<LONG>(ReadDword(L"WindowTop", 0)),
              static_cast<LONG>(ReadDword(L"WindowRight", 0)), static_cast<LONG>(ReadDword(L"WindowBottom", 0))};
    windowMaximized = ReadDword(L"WindowMaximized", 0) != 0;
    gpuBoardW = std::clamp(static_cast<int>(ReadDword(L"GpuBoardW", 0)), 0, 1000);
    restOfPcW = std::clamp(static_cast<int>(ReadDword(L"RestOfPcW", 40)), 0, 500);
    psuEfficiency = std::clamp(static_cast<int>(ReadDword(L"PsuEfficiency", 88)), 50, 99);
}

void Settings::Save() const {
    WriteDword(L"IntervalMs", intervalMs);
    WriteDword(L"AlwaysOnTop", alwaysOnTop);
    WriteDword(L"PerCoreCpu", perCore);
    WriteDword(L"ProcessTree", treeView);
    WriteDword(L"DefaultPage", static_cast<DWORD>(defaultPage));
    WriteDword(L"Theme", static_cast<DWORD>(theme));
    WriteDword(L"TrayIcon", trayIcon);
    WriteDword(L"HideWhenMinimized", hideWhenMinimized);
    WriteDword(L"Popout", popout);
    WriteDword(L"PopoutX", static_cast<DWORD>(popoutX));
    WriteDword(L"PopoutY", static_cast<DWORD>(popoutY));
    WriteDword(L"PopoutOpacity", static_cast<DWORD>(popoutOpacity));
    WriteDword(L"TempAlerts", tempAlerts);
    WriteString(L"Skin", skin);
    WriteDword(L"BatteryLowAlert", batteryLowAlert);
    WriteDword(L"BatteryFullAlert", batteryFullAlert);
    WriteDword(L"BatteryLowPercent", static_cast<DWORD>(batteryLowPercent));
    WriteDword(L"BatteryFullPercent", static_cast<DWORD>(batteryFullPercent));
    WriteDword(L"AutoUpdateCheck", autoUpdateCheck);
    WriteDword(L"LastUpdateCheckDay", lastUpdateCheckDay);
    WriteDword(L"GpuBoardW", static_cast<DWORD>(gpuBoardW));
    WriteDword(L"RestOfPcW", static_cast<DWORD>(restOfPcW));
    WriteDword(L"PsuEfficiency", static_cast<DWORD>(psuEfficiency));
    if (window.right > window.left) {
        WriteDword(L"WindowLeft", static_cast<DWORD>(window.left));
        WriteDword(L"WindowTop", static_cast<DWORD>(window.top));
        WriteDword(L"WindowRight", static_cast<DWORD>(window.right));
        WriteDword(L"WindowBottom", static_cast<DWORD>(window.bottom));
        WriteDword(L"WindowMaximized", windowMaximized);
    }
}

// ---------- Page container ----------

LRESULT CALLBACK PageProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* page = reinterpret_cast<Page*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        page = static_cast<Page*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(page));
        page->hwnd_ = hwnd;
    }
    if (page) return page->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void Page::Create(HWND parent) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PageProc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = L"Taskwatch.Page";
        RegisterClassExW(&wc);
        registered = true;
    }
    CreateWindowExW(WS_EX_CONTROLPARENT, L"Taskwatch.Page", Title(), WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent,
                    nullptr, g_inst, this);
    OnCreate();
}

LRESULT Page::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SIZE: OnLayout(LOWORD(lp), HIWORD(lp)); return 0;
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
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

}  // namespace tw
