#include "visuals.h"

#include <objidl.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <map>

// gdiplus.h expects min/max, which NOMINMAX removes.
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

#include "theme.h"

namespace tw {

HFONT g_fontTitle = nullptr, g_fontPanelTitle = nullptr, g_fontIcons = nullptr, g_fontHuge = nullptr,
      g_fontLarge = nullptr, g_fontUnit = nullptr, g_fontStrong = nullptr;

namespace {

ULONG_PTR g_gdiplusToken = 0;

Gdiplus::Color ToColor(COLORREF c, BYTE alpha = 255) {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

void RoundedPath(Gdiplus::GraphicsPath& path, const RECT& rc, float radius) {
    float l = static_cast<float>(rc.left), t = static_cast<float>(rc.top);
    float r = static_cast<float>(rc.right - 1), b = static_cast<float>(rc.bottom - 1);
    float d = radius * 2;
    path.AddArc(l, t, d, d, 180, 90);
    path.AddArc(r - d, t, d, d, 270, 90);
    path.AddArc(r - d, b - d, d, d, 0, 90);
    path.AddArc(l, b - d, d, d, 90, 90);
    path.CloseFigure();
}

}  // namespace

COLORREF Mix(COLORREF a, COLORREF b, double t) {
    auto m = [t](int x, int y) { return static_cast<int>(x + (y - x) * t); };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

void InitGraphics() {
    Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&g_gdiplusToken, &input, nullptr);
}

void ShutdownGraphics() {
    if (g_gdiplusToken) Gdiplus::GdiplusShutdown(g_gdiplusToken);
    g_gdiplusToken = 0;
}

void LoadVisualFonts() {
    auto make = [](int px, int weight, const wchar_t* face) {
        LOGFONTW lf{};
        lf.lfHeight = -S(px);
        lf.lfWeight = weight;
        lf.lfQuality = CLEARTYPE_QUALITY;
        lstrcpynW(lf.lfFaceName, face, LF_FACESIZE);
        return CreateFontIndirectW(&lf);
    };
    g_fontTitle = make(20, FW_SEMIBOLD, L"Segoe UI");
    g_fontPanelTitle = make(18, FW_SEMIBOLD, L"Segoe UI");
    g_fontHuge = make(34, FW_LIGHT, L"Segoe UI Light");
    g_fontLarge = make(25, FW_LIGHT, L"Segoe UI Light");
    g_fontUnit = make(15, FW_NORMAL, L"Segoe UI");
    g_fontStrong = make(15, FW_SEMIBOLD, L"Segoe UI");
    // Segoe Fluent Icons on Windows 11, Segoe MDL2 Assets on Windows 10; both share these code points.
    LOGFONTW probe{};
    lstrcpyW(probe.lfFaceName, L"Segoe Fluent Icons");
    HDC dc = GetDC(nullptr);
    bool fluent = false;
    EnumFontFamiliesExW(
        dc, &probe, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lp) -> int {
            *reinterpret_cast<bool*>(lp) = true;
            return 0;
        },
        reinterpret_cast<LPARAM>(&fluent), 0);
    ReleaseDC(nullptr, dc);
    g_fontIcons = make(17, FW_NORMAL, fluent ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets");
}

COLORREF LoadColor(double percent) {
    // Going through amber keeps the middle bright; a straight green-orange mix turns olive.
    const COLORREF green = RGB(72, 199, 116), amber = RGB(236, 196, 64), orange = RGB(255, 128, 32);
    double t = std::clamp(percent, 0.0, 100.0) / 100.0;
    return t < 0.5 ? Mix(green, amber, t * 2) : Mix(amber, orange, (t - 0.5) * 2);
}

void DrawRoundedPanel(HDC dc, const RECT& rc) {
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath path;
    RoundedPath(path, rc, static_cast<float>(S(6)));
    Gdiplus::SolidBrush fill(ToColor(Pal().bg));
    g.FillPath(&fill, &path);
    Gdiplus::Pen pen(ToColor(Pal().border), 1.0f);
    g.DrawPath(&pen, &path);
}

void DrawArcGauge(HDC dc, const RECT& rc, double percent, const std::wstring& value, const std::wstring& unit,
                  const std::wstring& caption, bool byLoad, COLORREF color) {
    const Palette& p = Pal();
    int side = std::min<int>(rc.right - rc.left, rc.bottom - rc.top);
    if (side < S(40)) return;
    float thick = std::max(4.0f, side * 0.075f);
    float cx = (rc.left + rc.right) / 2.0f, cy = (rc.top + rc.bottom) / 2.0f;
    float radius = side / 2.0f - thick / 2.0f - 1;
    Gdiplus::RectF box(cx - radius, cy - radius, radius * 2, radius * 2);
    {
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        // Starts at the bottom left (135°) and runs 270° clockwise, leaving a gap at the bottom right.
        Gdiplus::Pen track(ToColor(p.track), thick);
        g.DrawArc(&track, box, 135.0f, 270.0f);
        float sweep = static_cast<float>(270.0 * std::clamp(percent, 0.0, 100.0) / 100.0);
        if (sweep > 0.5f) {
            Gdiplus::Pen fill(ToColor(color != CLR_INVALID ? color : byLoad ? LoadColor(percent) : p.fill), thick);
            g.DrawArc(&fill, box, 135.0f, sweep);
        }
    }
    RECT center{static_cast<LONG>(cx - radius), static_cast<LONG>(cy - side * 0.16f), static_cast<LONG>(cx + radius),
                static_cast<LONG>(cy + side * 0.14f)};
    DrawValueUnit(dc, center, value, unit, side >= S(120) ? g_fontHuge : g_fontLarge, g_fontUnit, DT_CENTER, p.text);
    if (!caption.empty()) {
        RECT cap{static_cast<LONG>(cx + side * 0.04f), static_cast<LONG>(cy + side * 0.24f), rc.right,
                 static_cast<LONG>(cy + side * 0.24f + S(24))};
        SetBkMode(dc, TRANSPARENT);
        HGDIOBJ old = SelectObject(dc, side >= S(120) ? g_fontPanelTitle : g_fontUnit);
        SetTextColor(dc, Mix(p.text, p.bg, 0.25));
        DrawTextW(dc, caption.c_str(), -1, &cap, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, old);
    }
}

void DrawTrack(HDC dc, const RECT& rc, double percent, COLORREF fill) {
    HBRUSH track = CreateSolidBrush(Pal().track);
    FillRect(dc, &rc, track);
    DeleteObject(track);
    int w = static_cast<int>((rc.right - rc.left) * std::clamp(percent, 0.0, 100.0) / 100.0);
    if (w > 0) {
        RECT f{rc.left, rc.top, rc.left + w, rc.bottom};
        HBRUSH b = CreateSolidBrush(fill);
        FillRect(dc, &f, b);
        DeleteObject(b);
    }
}

int MeterBarHeight() { return S(46); }

void DrawMeterBar(HDC dc, const RECT& rc, double percent, const std::wstring& label, const std::wstring& value,
                  const std::wstring& unit, bool byLoad, COLORREF color) {
    const Palette& p = Pal();
    RECT bar{rc.left, rc.top + S(4), rc.right, rc.top + S(14)};
    DrawTrack(dc, bar, percent, color != CLR_INVALID ? color : byLoad ? LoadColor(percent) : p.fill);
    RECT text{rc.left, bar.bottom + S(4), rc.right, rc.bottom};
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ old = SelectObject(dc, g_fontUnit);
    SetTextColor(dc, p.text);
    DrawTextW(dc, label.c_str(), -1, &text, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
    DrawValueUnit(dc, {text.left, text.top, text.right, text.top + S(22)}, value, unit, g_fontUnit, g_fontSmall,
                  DT_RIGHT, p.text);
}

void DrawValueUnit(HDC dc, const RECT& rc, const std::wstring& value, const std::wstring& unit, HFONT big,
                   HFONT small, UINT align, COLORREF color) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    TEXTMETRICW bigTm{}, smallTm{};
    SIZE bigSz{}, smallSz{};
    HGDIOBJ old = SelectObject(dc, big);
    GetTextMetricsW(dc, &bigTm);
    GetTextExtentPoint32W(dc, value.c_str(), static_cast<int>(value.size()), &bigSz);
    SelectObject(dc, small);
    GetTextMetricsW(dc, &smallTm);
    GetTextExtentPoint32W(dc, unit.c_str(), static_cast<int>(unit.size()), &smallSz);
    int total = bigSz.cx + (unit.empty() ? 0 : smallSz.cx + S(1));
    int x = align == DT_RIGHT ? rc.right - total : align == DT_CENTER ? (rc.left + rc.right - total) / 2 : rc.left;
    int top = rc.top + (rc.bottom - rc.top - bigTm.tmHeight) / 2;
    SelectObject(dc, big);
    TextOutW(dc, x, top, value.c_str(), static_cast<int>(value.size()));
    if (!unit.empty()) {
        SelectObject(dc, small);
        TextOutW(dc, x + bigSz.cx + S(1), top + bigTm.tmAscent - smallTm.tmAscent, unit.c_str(),
                 static_cast<int>(unit.size()));
    }
    SelectObject(dc, old);
}

void DrawSmoothLine(HDC dc, const std::vector<POINT>& pts, int baseline, COLORREF color, bool fill, float width) {
    if (pts.size() < 2) return;
    std::vector<Gdiplus::PointF> pf;
    pf.reserve(pts.size());
    for (const POINT& p : pts) pf.emplace_back(static_cast<float>(p.x), static_cast<float>(p.y));
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    if (fill) {
        float top = pf.front().Y;
        for (const auto& p : pf) top = std::min(top, p.Y);
        std::vector<Gdiplus::PointF> area = pf;
        area.emplace_back(pf.back().X, static_cast<float>(baseline));
        area.emplace_back(pf.front().X, static_cast<float>(baseline));
        Gdiplus::LinearGradientBrush brush(Gdiplus::PointF(0, top - 1), Gdiplus::PointF(0, static_cast<float>(baseline) + 1),
                                           ToColor(color, 110), ToColor(color, 12));
        g.FillPolygon(&brush, area.data(), static_cast<INT>(area.size()));
    }
    Gdiplus::Pen pen(ToColor(color), width);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    g.DrawLines(&pen, pf.data(), static_cast<INT>(pf.size()));
}

void DrawFlatButton(const DRAWITEMSTRUCT* di) {
    const Palette& p = Pal();
    HDC dc = di->hDC;
    RECT rc = di->rcItem;
    bool pressed = di->itemState & ODS_SELECTED, disabled = di->itemState & ODS_DISABLED,
         focus = di->itemState & ODS_FOCUS;
    FillRect(dc, &rc, BgBrush());
    {
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Gdiplus::GraphicsPath path;
        RoundedPath(path, rc, static_cast<float>(S(5)));
        COLORREF fill = pressed ? Mix(p.control, p.text, 0.12) : p.control;
        Gdiplus::SolidBrush b(ToColor(fill));
        g.FillPath(&b, &path);
        Gdiplus::Pen pen(ToColor(focus ? p.accent : p.border), 1.0f);
        g.DrawPath(&pen, &path);
    }
    wchar_t text[128] = L"";
    GetWindowTextW(di->hwndItem, text, 128);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, disabled ? p.muted : p.text);
    HGDIOBJ old = SelectObject(dc, g_font);
    DrawTextW(dc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_HIDEPREFIX);
    SelectObject(dc, old);
}

void DrawIconGlyph(HDC dc, const RECT& rc, wchar_t glyph, COLORREF color) {
    HGDIOBJ old = SelectObject(dc, g_fontIcons);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    RECT r = rc;
    DrawTextW(dc, &glyph, 1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
}

HIMAGELIST ProcessImageList() {
    static HIMAGELIST list = [] {
        int size = GetSystemMetrics(SM_CXSMICON);
        HIMAGELIST il = ImageList_Create(size, size, ILC_COLOR32 | ILC_MASK, 64, 64);
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(L".exe", FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                           SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES)) {
            ImageList_ReplaceIcon(il, -1, sfi.hIcon);
            DestroyIcon(sfi.hIcon);
        }
        return il;
    }();
    return list;
}

int ProcessIconIndex(const std::wstring& path) {
    static std::map<std::wstring, int> cache;
    if (path.empty()) return 0;
    auto it = cache.find(path);
    if (it != cache.end()) return it->second;
    int index = 0;
    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_SMALLICON) && sfi.hIcon) {
        index = ImageList_ReplaceIcon(ProcessImageList(), -1, sfi.hIcon);
        DestroyIcon(sfi.hIcon);
        if (index < 0) index = 0;
    }
    cache[path] = index;
    return index;
}

}  // namespace tw
