#include "chrome.h"

#include <windowsx.h>

#include "graphs.h"
#include "theme.h"
#include "visuals.h"

namespace tw {
namespace {

constexpr wchar_t kSidebarClass[] = L"Taskwatch.Sidebar";
constexpr wchar_t kStatusClass[] = L"Taskwatch.Status";

struct SidebarState {
    int id = 0;
    std::vector<NavItem> items;
    std::vector<RECT> rects;
    RECT settings{}, theme{};
    int current = 0, hot = -1;
    bool tracking = false;
};

SidebarState* Bar(HWND h) { return reinterpret_cast<SidebarState*>(GetWindowLongPtrW(h, GWLP_USERDATA)); }

int WordmarkHeight() { return S(52); }

void Layout(SidebarState* s, const RECT& client) {
    s->rects.clear();
    // Rows shrink (down to 28px) when the window is too short for every page plus Settings and Theme.
    int dividers = 0;
    for (const auto& item : s->items) dividers += item.dividerBefore ? 1 : 0;
    int rows = static_cast<int>(s->items.size()) + 2;
    int room = client.bottom - S(6) - WordmarkHeight() - dividers * S(12) - S(8);
    int itemH = std::clamp(room / std::max(1, rows), S(28), S(40)), y = WordmarkHeight();
    for (const auto& item : s->items) {
        if (item.dividerBefore) y += S(12);
        s->rects.push_back({0, y, client.right, y + itemH});
        y += itemH;
    }
    int bottom = client.bottom - S(6);
    s->theme = {0, bottom - itemH, client.right, bottom};
    s->settings = {0, s->theme.top - itemH, client.right, s->theme.top};
}

// One CAM-style entry: a quiet gray icon and label; the current one turns white with a dot under its icon.
void DrawEntry(HDC dc, const RECT& r, wchar_t glyph, const std::wstring& label, bool cur, bool hot) {
    const Palette& p = Pal();
    COLORREF idle = IsDarkTheme() ? RGB(112, 112, 120) : RGB(120, 120, 128);
    COLORREF hover = IsDarkTheme() ? RGB(190, 190, 196) : RGB(60, 60, 66);
    COLORREF color = cur ? (IsDarkTheme() ? RGB(255, 255, 255) : p.text) : hot ? hover : idle;
    RECT icon{r.left + S(14), r.top, r.left + S(44), r.bottom};
    DrawIconGlyph(dc, icon, glyph, color);
    if (cur) {
        int d = S(4), cx = (icon.left + icon.right) / 2, y = (r.top + r.bottom) / 2 + S(12);
        HBRUSH b = CreateSolidBrush(color);
        HPEN pen = CreatePen(PS_SOLID, 1, color);
        HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, pen);
        Ellipse(dc, cx - d / 2, y, cx - d / 2 + d, y + d);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(b);
        DeleteObject(pen);
    }
    RECT text{icon.right + S(10), r.top, r.right - S(8), r.bottom};
    SelectObject(dc, cur ? g_fontStrong : g_fontUnit);
    SetTextColor(dc, color);
    DrawTextW(dc, label.c_str(), -1, &text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
}

void PaintSidebar(HWND h, SidebarState* s) {
    PaintBuffered(h, [&](HDC dc, const RECT& rc) {
        const Palette& p = Pal();
        HBRUSH bg = CreateSolidBrush(p.sidebar);
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        Layout(s, rc);
        SetBkMode(dc, TRANSPARENT);

        RECT mark{S(16), 0, rc.right, WordmarkHeight()};
        SelectObject(dc, g_fontTitle);
        SetTextColor(dc, IsDarkTheme() ? RGB(255, 255, 255) : p.text);
        DrawTextW(dc, L"TASKWATCH", -1, &mark, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        for (size_t i = 0; i < s->items.size(); ++i) {
            RECT r = s->rects[i];
            if (s->items[i].dividerBefore) {
                RECT line{r.left + S(16), r.top - S(6), r.right - S(16), r.top - S(5)};
                HBRUSH b = CreateSolidBrush(p.border);
                FillRect(dc, &line, b);
                DeleteObject(b);
            }
            DrawEntry(dc, r, s->items[i].glyph, s->items[i].title, static_cast<int>(i) == s->current,
                      static_cast<int>(i) == s->hot);
        }
        DrawEntry(dc, s->settings, 0xE713, L"Settings", false, s->hot == kSidebarSettings);
        DrawEntry(dc, s->theme, 0xE790, L"Theme", false, s->hot == kSidebarTheme);
    });
}

int HitTest(SidebarState* s, LPARAM lp) {
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    for (size_t i = 0; i < s->rects.size(); ++i)
        if (PtInRect(&s->rects[i], pt)) return static_cast<int>(i);
    if (PtInRect(&s->settings, pt)) return kSidebarSettings;
    if (PtInRect(&s->theme, pt)) return kSidebarTheme;
    return -1;
}

LRESULT CALLBACK SidebarProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    SidebarState* s = Bar(h);
    switch (msg) {
        case WM_NCDESTROY: delete s; SetWindowLongPtrW(h, GWLP_USERDATA, 0); break;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: if (s) PaintSidebar(h, s); return 0;
        case WM_SIZE: InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_MOUSEMOVE:
            if (!s) break;
            if (int hot = HitTest(s, lp); hot != s->hot) {
                s->hot = hot;
                InvalidateRect(h, nullptr, FALSE);
            }
            if (!s->tracking) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
                s->tracking = TrackMouseEvent(&tme);
            }
            return 0;
        case WM_MOUSELEAVE:
            if (s) {
                s->tracking = false;
                s->hot = -1;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (s) {
                int i = HitTest(s, lp);
                if (i >= 0) SendMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(s->id, i), reinterpret_cast<LPARAM>(h));
            }
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

struct StatusState {
    std::vector<std::wstring> parts;
    std::wstring lcd;
};

LRESULT CALLBACK StatusProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto* s = reinterpret_cast<StatusState*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (msg) {
        case WM_NCDESTROY: delete s; SetWindowLongPtrW(h, GWLP_USERDATA, 0); break;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
            PaintBuffered(h, [&](HDC dc, const RECT& rc) {
                const Palette& p = Pal();
                FillRect(dc, &rc, SurfaceBrush());
                if (!s) return;
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, p.muted);
                SelectObject(dc, g_fontSmall);
                RECT lcd{rc.right - S(200), rc.top, rc.right - S(16), rc.bottom};
                if (!s->lcd.empty())
                    DrawTextW(dc, (L"Up " + s->lcd).c_str(), -1, &lcd, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                int dot = S(6), cy = (rc.top + rc.bottom) / 2;
                RECT dotRc{rc.left + S(18), cy - dot / 2, rc.left + S(18) + dot, cy - dot / 2 + dot};
                HBRUSH green = CreateSolidBrush(RGB(60, 200, 120));
                HPEN gp = CreatePen(PS_SOLID, 1, RGB(60, 200, 120));
                HGDIOBJ ob = SelectObject(dc, green), op = SelectObject(dc, gp);
                Ellipse(dc, dotRc.left, dotRc.top, dotRc.right, dotRc.bottom);
                SelectObject(dc, ob);
                SelectObject(dc, op);
                DeleteObject(green);
                DeleteObject(gp);
                std::wstring text;
                for (size_t i = 0; i < s->parts.size(); ++i) text += (i ? L"  •  " : L"") + s->parts[i];
                RECT t{dotRc.right + S(10), rc.top, lcd.left - S(10), rc.bottom};
                DrawTextW(dc, text.c_str(), -1, &t, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            });
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void RegisterOnce(const wchar_t* name, WNDPROC proc) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    if (GetClassInfoExW(g_inst, name, &wc)) return;
    wc.lpfnWndProc = proc;
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = name;
    RegisterClassExW(&wc);
}

}  // namespace

HWND CreateSidebar(HWND parent, int id) {
    RegisterOnce(kSidebarClass, SidebarProc);
    HWND h = CreateWindowExW(0, kSidebarClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_inst, nullptr);
    auto* s = new SidebarState();
    s->id = id;
    SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(s));
    return h;
}

void SidebarSetItems(HWND bar, const std::vector<NavItem>& items) {
    if (SidebarState* s = Bar(bar)) {
        s->items = items;
        InvalidateRect(bar, nullptr, FALSE);
    }
}

void SidebarSetCurrent(HWND bar, int index) {
    if (SidebarState* s = Bar(bar)) {
        s->current = index;
        InvalidateRect(bar, nullptr, FALSE);
    }
}

int SidebarWidth() { return S(210); }

HWND CreateStatusStrip(HWND parent) {
    RegisterOnce(kStatusClass, StatusProc);
    HWND h = CreateWindowExW(0, kStatusClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, parent, nullptr, g_inst, nullptr);
    SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(new StatusState()));
    return h;
}

void StatusStripSet(HWND strip, const std::vector<std::wstring>& parts, const std::wstring& lcd) {
    auto* s = reinterpret_cast<StatusState*>(GetWindowLongPtrW(strip, GWLP_USERDATA));
    if (!s || (s->parts == parts && s->lcd == lcd)) return;
    s->parts = parts;
    s->lcd = lcd;
    InvalidateRect(strip, nullptr, FALSE);
}

int StatusStripHeight() { return S(28); }

}  // namespace tw
