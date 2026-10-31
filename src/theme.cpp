#include "theme.h"

#include <dwmapi.h>
#include <uxtheme.h>
#include <vssym32.h>

#include "graphs.h"
#include "skins.h"
#include "visuals.h"

namespace tw {

namespace colors {
COLORREF Cpu, Mem, DiskRead, DiskWrite, DiskActive, NetRecv, NetSent, Gpu, GpuMem, Freq;
}  // namespace colors

namespace {

constexpr Palette kLight{RGB(255, 255, 255), RGB(244, 244, 246), RGB(255, 255, 255), RGB(28, 28, 32),
                         RGB(110, 110, 118), RGB(230, 230, 234), RGB(214, 214, 220), RGB(230, 226, 250),
                         RGB(236, 236, 240), RGB(124, 77, 255),   RGB(236, 236, 240), RGB(226, 226, 232),
                         RGB(150, 148, 165)};
// Dark palette sampled from NZXT CAM: near-black monochrome, cards outlined rather than filled, one purple accent.
constexpr Palette kDark{RGB(26, 28, 30),  RGB(26, 28, 30),  RGB(36, 38, 42),  RGB(225, 225, 230), RGB(130, 130, 140),
                        RGB(38, 40, 44),  RGB(52, 56, 60),  RGB(40, 42, 48),  RGB(36, 38, 42),    RGB(139, 92, 246),
                        RGB(18, 18, 20),  RGB(18, 18, 20),  RGB(104, 103, 117)};

bool g_dark = false;
bool g_skinned = false;
Palette g_skinPal{};
std::wstring g_skinName;
HBRUSH g_bg = nullptr, g_surface = nullptr, g_control = nullptr;

void SetGraphColors(COLORREF primary, COLORREF secondary, COLORREF tertiary) {
    using namespace colors;
    Cpu = DiskActive = Gpu = Freq = primary;
    Mem = DiskRead = NetRecv = GpuMem = secondary;
    DiskWrite = NetSent = tertiary;
}

// Undocumented but stable uxtheme exports (Windows 10 1903+) that make popup menus and scrollbars follow dark mode.
enum class AppMode { Default, AllowDark, ForceDark, ForceLight };
using SetPreferredAppModeFn = AppMode(WINAPI*)(AppMode);
using FlushMenuThemesFn = void(WINAPI*)();
using AllowDarkModeForWindowFn = bool(WINAPI*)(HWND, bool);

template <class F>
F UxOrdinal(int ordinal) {
    static HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return ux ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(ux, MAKEINTRESOURCEA(ordinal)))) : nullptr;
}

bool SystemUsesDark() {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}

void ResetBrushes() {
    for (HBRUSH* b : {&g_bg, &g_surface, &g_control})
        if (*b) DeleteObject(*b);
    g_bg = CreateSolidBrush(Pal().bg);
    g_surface = CreateSolidBrush(Pal().surface);
    g_control = CreateSolidBrush(Pal().control);
}

void ThemeOne(HWND h) {
    wchar_t cls[64] = L"";
    GetClassNameW(h, cls, 64);
    const wchar_t* dark = nullptr;
    if (lstrcmpiW(cls, WC_LISTVIEWW) == 0) {
        ThemeListView(h);
        return;
    }
    if (lstrcmpiW(cls, WC_BUTTONW) == 0) {
        LONG style = GetWindowLongW(h, GWL_STYLE) & BS_TYPEMASK;
        bool check = style == BS_AUTOCHECKBOX || style == BS_CHECKBOX || style == BS_AUTORADIOBUTTON ||
                     style == BS_RADIOBUTTON;
        // Themed check boxes ignore WM_CTLCOLORBTN text colors, so dark mode draws them unthemed.
        if (style == BS_OWNERDRAW) {
            InvalidateRect(h, nullptr, TRUE);
            return;
        }
        if (check)
            SetWindowTheme(h, g_dark ? L"" : nullptr, g_dark ? L"" : nullptr);
        else
            SetWindowTheme(h, g_dark ? L"DarkMode_Explorer" : nullptr, nullptr);
    } else if (lstrcmpiW(cls, WC_EDITW) == 0 || lstrcmpiW(cls, WC_COMBOBOXW) == 0) {
        // Multi-line edits have scroll bars, which only DarkMode_Explorer draws dark.
        bool multiline = lstrcmpiW(cls, WC_EDITW) == 0 && (GetWindowLongW(h, GWL_STYLE) & ES_MULTILINE);
        dark = multiline ? L"DarkMode_Explorer" : L"DarkMode_CFD";
        SetWindowTheme(h, g_dark ? dark : nullptr, nullptr);
    } else if (lstrcmpiW(cls, WC_LISTBOXW) == 0) {
        SetWindowTheme(h, g_dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    }
    if (auto allow = UxOrdinal<AllowDarkModeForWindowFn>(133)) allow(h, g_dark);
    SendMessageW(h, WM_THEMECHANGED, 0, 0);
    InvalidateRect(h, nullptr, TRUE);
}

}  // namespace

bool IsDarkTheme() { return g_dark; }
const Palette& Pal() { return g_skinned ? g_skinPal : g_dark ? kDark : kLight; }
const Palette& BuiltInPalette(bool dark) { return dark ? kDark : kLight; }
const std::wstring& ActiveSkinName() { return g_skinName; }
HBRUSH BgBrush() { return g_bg; }
HBRUSH SurfaceBrush() { return g_surface; }
HBRUSH ControlBrush() { return g_control; }

namespace colors {
COLORREF Grid() { return Pal().grid; }
COLORREF Border() { return Pal().border; }
COLORREF Text() { return Pal().text; }
COLORREF Muted() { return Pal().muted; }
COLORREF Selection() { return Pal().selection; }
}  // namespace colors

void RefreshTheme() {
    g_dark = g_settings.theme == ThemeDark || (g_settings.theme == ThemeSystem && SystemUsesDark());
    // A skin, when one is chosen and its file still loads, replaces the palette and decides light or dark.
    Skin skin;
    g_skinned = FindSkin(g_settings.skin, skin);
    g_skinName = g_skinned ? skin.name : L"";
    if (g_skinned) {
        g_dark = skin.dark;
        g_skinPal = skin.pal;
        SetGraphColors(skin.graph[0], skin.graph[1], skin.graph[2]);
    } else {
        SetGraphColors(RGB(139, 92, 246), RGB(167, 139, 250), RGB(94, 200, 190));
    }
    ResetBrushes();
    if (auto setMode = UxOrdinal<SetPreferredAppModeFn>(135)) setMode(g_dark ? AppMode::ForceDark : AppMode::ForceLight);
    if (auto flush = UxOrdinal<FlushMenuThemesFn>(136)) flush();
}

void ThemeTopLevel(HWND top) {
    BOOL dark = g_dark;
    DwmSetWindowAttribute(top, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    if (auto allow = UxOrdinal<AllowDarkModeForWindowFn>(133)) allow(top, g_dark);
    ThemeWindowTree(top);
    RedrawWindow(top, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

void ThemeWindowTree(HWND root) {
    EnumChildWindows(
        root,
        [](HWND h, LPARAM) -> BOOL {
            ThemeOne(h);
            return TRUE;
        },
        0);
}

namespace {
// Table headers are painted entirely here, CAM style: card background, plain labels, thin dividers.
void PaintHeader(HWND h) {
    PaintBuffered(h, [h](HDC dc, const RECT& rc) {
        const Palette& p = Pal();
        FillRect(dc, &rc, BgBrush());
        HBRUSH line = CreateSolidBrush(p.border);
        RECT bottom{rc.left, rc.bottom - 1, rc.right, rc.bottom};
        FillRect(dc, &bottom, line);
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, g_font);
        int count = Header_GetItemCount(h);
        for (int i = 0; i < count; ++i) {
            RECT r;
            if (!Header_GetItemRect(h, i, &r)) continue;
            wchar_t text[128] = L"";
            HDITEMW hi{};
            hi.mask = HDI_TEXT | HDI_FORMAT;
            hi.pszText = text;
            hi.cchTextMax = 128;
            Header_GetItem(h, i, &hi);
            std::wstring label = text;
            if (hi.fmt & HDF_SORTUP) label += L"  ↑";
            if (hi.fmt & HDF_SORTDOWN) label += L"  ↓";
            RECT t{r.left + S(8), r.top, r.right - S(8), r.bottom - 1};
            UINT align = (hi.fmt & HDF_RIGHT) ? DT_RIGHT : (hi.fmt & HDF_CENTER) ? DT_CENTER : DT_LEFT;
            SetTextColor(dc, (hi.fmt & (HDF_SORTUP | HDF_SORTDOWN)) ? p.text : Mix(p.text, p.muted, 0.35));
            DrawTextW(dc, label.c_str(), -1, &t, align | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            RECT sep{r.right - 1, r.top + S(7), r.right, r.bottom - S(7)};
            FillRect(dc, &sep, line);
        }
        DeleteObject(line);
    });
}

LRESULT CALLBACK HeaderSubclass(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: PaintHeader(h); return 0;
        case HDM_LAYOUT: {
            // Taller header rows, like CAM's table heading.
            LRESULT r = DefSubclassProc(h, msg, wp, lp);
            auto* layout = reinterpret_cast<HDLAYOUT*>(lp);
            int extra = S(32) - layout->pwpos->cy;
            if (extra > 0) {
                layout->pwpos->cy += extra;
                layout->prc->top += extra;
            }
            return r;
        }
    }
    return DefSubclassProc(h, msg, wp, lp);
}
}  // namespace

void ThemeListView(HWND lv) {
    const Palette& p = Pal();
    SetWindowTheme(lv, g_dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    // The page's card frames the table, so the sunken 3D edge goes.
    LONG_PTR ex = GetWindowLongPtrW(lv, GWL_EXSTYLE);
    if (ex & WS_EX_CLIENTEDGE) {
        SetWindowLongPtrW(lv, GWL_EXSTYLE, ex & ~WS_EX_CLIENTEDGE);
        SetWindowPos(lv, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    // Lists without icons get a 1-pixel-wide image list purely to make their rows taller.
    if (!ListView_GetImageList(lv, LVSIL_SMALL))
        ListView_SetImageList(lv, ImageList_Create(1, S(26), ILC_COLOR32, 1, 0), LVSIL_SMALL);
    if (HWND header = ListView_GetHeader(lv)) {
        SetWindowSubclass(header, HeaderSubclass, 1, 0);
        SetWindowTheme(header, g_dark ? L"DarkMode_ItemsView" : nullptr, nullptr);
        if (auto allow = UxOrdinal<AllowDarkModeForWindowFn>(133)) allow(header, g_dark);
        SendMessageW(header, WM_THEMECHANGED, 0, 0);
        InvalidateRect(header, nullptr, TRUE);
    }
    ListView_SetBkColor(lv, p.bg);
    ListView_SetTextBkColor(lv, p.bg);
    ListView_SetTextColor(lv, p.text);
    InvalidateRect(lv, nullptr, TRUE);
}

bool HandleCtlColor(UINT msg, WPARAM wp, LRESULT& out) {
    HDC dc = reinterpret_cast<HDC>(wp);
    const Palette& p = Pal();
    switch (msg) {
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            SetTextColor(dc, p.text);
            SetBkColor(dc, p.bg);
            out = reinterpret_cast<LRESULT>(g_bg);
            return true;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            if (!g_dark) return false;
            SetTextColor(dc, p.text);
            SetBkColor(dc, p.control);
            out = reinterpret_cast<LRESULT>(g_control);
            return true;
    }
    return false;
}

// Dark menu bar via the undocumented UAH messages Windows sends to let themes paint the menu bar.
namespace {
constexpr UINT WM_UAHDRAWMENU = 0x0091;
constexpr UINT WM_UAHDRAWMENUITEM = 0x0092;
struct UahMenu {
    HMENU hmenu;
    HDC hdc;
    DWORD flags;
};
struct UahMenuItem {
    int position;
    BYTE metrics[32];
    BYTE popupMetrics[20];
};
struct UahDrawMenuItem {
    DRAWITEMSTRUCT dis;
    UahMenu um;
    UahMenuItem umi;
};

void PaintMenuBarLine(HWND hwnd) {
    MENUBARINFO mbi{};
    mbi.cbSize = sizeof(mbi);
    if (!GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi)) return;
    RECT client, window;
    GetClientRect(hwnd, &client);
    MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&client), 2);
    GetWindowRect(hwnd, &window);
    OffsetRect(&client, -window.left, -window.top);
    RECT line = client;
    line.bottom = line.top;
    line.top--;
    HDC dc = GetWindowDC(hwnd);
    FillRect(dc, &line, g_surface);
    ReleaseDC(hwnd, dc);
}
}  // namespace

bool HandleDarkMenuBar(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT& out) {
    if (!g_dark) return false;
    switch (msg) {
        case WM_UAHDRAWMENU: {
            auto* um = reinterpret_cast<UahMenu*>(lp);
            MENUBARINFO mbi{};
            mbi.cbSize = sizeof(mbi);
            GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi);
            RECT window;
            GetWindowRect(hwnd, &window);
            RECT rc = mbi.rcBar;
            OffsetRect(&rc, -window.left, -window.top);
            rc.top -= 1;
            FillRect(um->hdc, &rc, g_surface);
            out = TRUE;
            return true;
        }
        case WM_UAHDRAWMENUITEM: {
            auto* udmi = reinterpret_cast<UahDrawMenuItem*>(lp);
            wchar_t text[128] = L"";
            MENUITEMINFOW mii{};
            mii.cbSize = sizeof(mii);
            mii.fMask = MIIM_STRING;
            mii.dwTypeData = text;
            mii.cch = 127;
            GetMenuItemInfoW(udmi->um.hmenu, udmi->umi.position, TRUE, &mii);
            UINT state = udmi->dis.itemState;
            HBRUSH bg = (state & (ODS_HOTLIGHT | ODS_SELECTED)) ? CreateSolidBrush(Pal().hover) : nullptr;
            FillRect(udmi->um.hdc, &udmi->dis.rcItem, bg ? bg : g_surface);
            if (bg) DeleteObject(bg);
            SetBkMode(udmi->um.hdc, TRANSPARENT);
            SetTextColor(udmi->um.hdc, (state & (ODS_INACTIVE | ODS_GRAYED)) ? Pal().muted : Pal().text);
            UINT flags = DT_CENTER | DT_SINGLELINE | DT_VCENTER | ((state & ODS_NOACCEL) ? DT_HIDEPREFIX : 0);
            HGDIOBJ old = SelectObject(udmi->um.hdc, g_font);
            DrawTextW(udmi->um.hdc, text, -1, &udmi->dis.rcItem, flags);
            SelectObject(udmi->um.hdc, old);
            out = TRUE;
            return true;
        }
        case WM_NCPAINT:
        case WM_NCACTIVATE:
            out = DefWindowProcW(hwnd, msg, wp, lp);
            PaintMenuBarLine(hwnd);
            return true;
    }
    return false;
}

}  // namespace tw
