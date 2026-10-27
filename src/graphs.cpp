#include "graphs.h"

#include "theme.h"
#include "visuals.h"

#include <cmath>

namespace tw {

double NiceMax(double v) {
    double unit = 1024.0;
    while (v > unit * 1000.0) unit *= 1024.0;
    for (double m : {1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0})
        if (m * unit >= v) return m * unit;
    return 1000.0 * unit;
}

COLORREF Tint(COLORREF c, double towardWhite) {
    auto mix = [&](int x) { return static_cast<int>(x + (255 - x) * towardWhite); };
    return RGB(mix(GetRValue(c)), mix(GetGValue(c)), mix(GetBValue(c)));
}

void DrawSeries(HDC dc, const RECT& area, const Series& s, double maxValue, COLORREF color, bool fill, int width) {
    if (s.filled < 2 || maxValue <= 0) return;
    int w = area.right - area.left, h = area.bottom - area.top;
    std::vector<POINT> pts;
    for (int i = kHistory - s.filled; i < kHistory; ++i) {
        double x = area.left + static_cast<double>(w) * i / (kHistory - 1);
        double y = area.bottom - std::clamp(s.v[i] / maxValue, 0.0, 1.0) * h;
        pts.push_back({static_cast<LONG>(std::lround(x)), static_cast<LONG>(std::lround(y))});
    }
    DrawSmoothLine(dc, pts, area.bottom, color, fill, static_cast<float>(width));
}

void DrawGrid(HDC dc, const RECT& g, int rows, int cols) {
    HPEN gridPen = CreatePen(PS_SOLID, 1, colors::Grid());
    HGDIOBJ oldPen = SelectObject(dc, gridPen);
    for (int i = 1; i < rows; ++i) {
        int y = g.top + (g.bottom - g.top) * i / rows;
        MoveToEx(dc, g.left, y, nullptr);
        LineTo(dc, g.right, y);
    }
    for (int i = 1; i < cols; ++i) {
        int x = g.left + (g.right - g.left) * i / cols;
        MoveToEx(dc, x, g.top, nullptr);
        LineTo(dc, x, g.bottom);
    }
    SelectObject(dc, oldPen);
    DeleteObject(gridPen);
}

void FrameBox(HDC dc, const RECT& r, COLORREF color) {
    HBRUSH b = CreateSolidBrush(color);
    FrameRect(dc, &r, b);
    DeleteObject(b);
}

namespace {
RECT DrawPanelChrome(HDC dc, const RECT& rc, const wchar_t* title, const std::wstring& subtitle,
                     const std::vector<Line>& lines, const std::wstring& maxLabel) {
    SetBkMode(dc, TRANSPARENT);
    int lineH = S(22);
    RECT titleRc{rc.left, rc.top, rc.right, rc.top + lineH};
    SelectObject(dc, g_fontStrong);
    SetTextColor(dc, colors::Text());
    DrawTextW(dc, title, -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SIZE titleSize{};
    GetTextExtentPoint32W(dc, title, static_cast<int>(wcslen(title)), &titleSize);
    SelectObject(dc, g_font);
    SetTextColor(dc, colors::Muted());
    RECT subRc{rc.left + titleSize.cx + S(16), rc.top, rc.right, rc.top + lineH};
    DrawTextW(dc, subtitle.c_str(), -1, &subRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    int x = rc.left;
    RECT legend{rc.left, titleRc.bottom, rc.right, titleRc.bottom + lineH};
    for (const Line& l : lines) {
        // A short rounded stroke in the series colour, like CAM's legends.
        int sw = S(14), sh = S(4);
        RECT swatch{x, legend.top + (lineH - sh) / 2, x + sw, legend.top + (lineH - sh) / 2 + sh};
        HBRUSH b = CreateSolidBrush(l.color);
        FillRect(dc, &swatch, b);
        DeleteObject(b);
        x += sw + S(6);
        RECT textRc{x, legend.top, rc.right, legend.bottom};
        SetTextColor(dc, colors::Text());
        DrawTextW(dc, l.label.c_str(), -1, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SIZE sz{};
        GetTextExtentPoint32W(dc, l.label.c_str(), static_cast<int>(l.label.size()), &sz);
        x += sz.cx + S(18);
    }

    RECT graph{rc.left, legend.bottom + S(4), rc.right, rc.bottom - lineH};
    SelectObject(dc, g_fontSmall);
    SetTextColor(dc, colors::Muted());
    RECT axis{graph.left, graph.bottom, graph.right, rc.bottom};
    DrawTextW(dc, L"60 seconds", -1, &axis, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    DrawTextW(dc, (L"Max " + maxLabel).c_str(), -1, &axis, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, g_font);
    return graph;
}
}  // namespace

void DrawPanel(HDC dc, const RECT& rc, const wchar_t* title, const std::wstring& subtitle,
               const std::vector<Line>& lines, double maxValue, const std::wstring& maxLabel) {
    RECT graph = DrawPanelChrome(dc, rc, title, subtitle, lines, maxLabel);
    if (graph.bottom - graph.top < S(20)) return;
    // A recessed plot with only horizontal guides keeps graphs as quiet as CAM's.
    HBRUSH plot = CreateSolidBrush(Pal().track);
    FillRect(dc, &graph, plot);
    DeleteObject(plot);
    DrawGrid(dc, graph, 4, 1);
    int saved = SaveDC(dc);
    IntersectClipRect(dc, graph.left, graph.top, graph.right, graph.bottom);
    for (const Line& l : lines) DrawSeries(dc, graph, *l.series, maxValue, l.color, true, std::max(1, S(2)));
    RestoreDC(dc, saved);
}

void DrawCoreGrid(HDC dc, const RECT& rc, const wchar_t* title, const std::wstring& subtitle,
                  const std::vector<Line>& lines) {
    RECT area = DrawPanelChrome(dc, rc, title, subtitle, lines, L"100% per core");
    const auto& cores = g_sampler.cores;
    int n = static_cast<int>(cores.size());
    if (n == 0 || area.bottom - area.top < S(20)) return;
    double aspect = static_cast<double>(area.right - area.left) / std::max<LONG>(1, area.bottom - area.top);
    int cols = std::max(1, static_cast<int>(std::ceil(std::sqrt(n * aspect))));
    int rows = (n + cols - 1) / cols;
    int gap = S(3);
    int cw = (area.right - area.left - gap * (cols - 1)) / cols;
    int ch = (area.bottom - area.top - gap * (rows - 1)) / rows;
    for (int i = 0; i < n; ++i) {
        int r = i / cols, c = i % cols;
        RECT cell{area.left + c * (cw + gap), area.top + r * (ch + gap), area.left + c * (cw + gap) + cw,
                  area.top + r * (ch + gap) + ch};
        HBRUSH plot = CreateSolidBrush(Pal().track);
        FillRect(dc, &cell, plot);
        DeleteObject(plot);
        int saved = SaveDC(dc);
        IntersectClipRect(dc, cell.left, cell.top, cell.right, cell.bottom);
        DrawSeries(dc, cell, cores[i], 100.0, colors::Cpu, true, std::max(1, S(1)));
        RestoreDC(dc, saved);
    }
}

int KeyValueRowHeight() { return S(42); }

int KeyValueRows(size_t count, int columns) {
    return static_cast<int>((count + static_cast<size_t>(columns) - 1) / static_cast<size_t>(columns));
}

void DrawKeyValues(HDC dc, const RECT& area, const KeyValues& items, int columns) {
    SetBkMode(dc, TRANSPARENT);
    int rowH = KeyValueRowHeight();
    int colW = (area.right - area.left) / std::max(1, columns);
    int rows = KeyValueRows(items.size(), columns);
    for (size_t i = 0; i < items.size(); ++i) {
        // Fill column by column so related values stay together.
        int col = static_cast<int>(i) / std::max(1, rows), row = static_cast<int>(i) % std::max(1, rows);
        RECT cell{area.left + col * colW, area.top + row * rowH, area.left + (col + 1) * colW - S(10),
                  area.top + (row + 1) * rowH};
        if (cell.bottom > area.bottom) continue;
        RECT label{cell.left, cell.top, cell.right, cell.top + rowH / 2};
        RECT value{cell.left, cell.top + rowH / 2 - S(2), cell.right, cell.bottom};
        SelectObject(dc, g_fontSmall);
        SetTextColor(dc, colors::Muted());
        DrawTextW(dc, items[i].first.c_str(), -1, &label, DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(dc, g_fontUnit);
        SetTextColor(dc, colors::Text());
        DrawTextW(dc, items[i].second.c_str(), -1, &value, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
}

void PaintBuffered(HWND hwnd, const std::function<void(HDC, const RECT&)>& draw) {
    PAINTSTRUCT ps;
    HDC wdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    if (rc.right > 0 && rc.bottom > 0) {
        HDC dc = CreateCompatibleDC(wdc);
        HBITMAP bmp = CreateCompatibleBitmap(wdc, rc.right, rc.bottom);
        HGDIOBJ oldBmp = SelectObject(dc, bmp);
        HGDIOBJ oldFont = SelectObject(dc, g_font);
        FillRect(dc, &rc, BgBrush());
        draw(dc, rc);
        BitBlt(wdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldFont);
        SelectObject(dc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(dc);
    }
    EndPaint(hwnd, &ps);
}

}  // namespace tw
