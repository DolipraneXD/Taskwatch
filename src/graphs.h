#pragma once
#include <functional>
#include <utility>

#include "sampler.h"

namespace tw {

namespace colors {
// Graph series colours. They follow the active skin (graph1/graph2/graph3); by default CAM's nearly monochrome set:
// the purple accent, a lighter violet, and a soft teal for second series. Set in RefreshTheme().
extern COLORREF Cpu, Mem, DiskRead, DiskWrite, DiskActive, NetRecv, NetSent, Gpu, GpuMem, Freq;
// Theme-dependent; defined in theme.cpp.
COLORREF Grid();
COLORREF Border();
COLORREF Text();
COLORREF Muted();
COLORREF Selection();
}  // namespace colors

struct Line {
    const Series* series;
    COLORREF color;
    std::wstring label;
};

using KeyValues = std::vector<std::pair<std::wstring, std::wstring>>;

double NiceMax(double bytesPerSecond);
COLORREF Tint(COLORREF c, double towardWhite);
void DrawSeries(HDC dc, const RECT& area, const Series& s, double maxValue, COLORREF color, bool fill, int width);
void DrawGrid(HDC dc, const RECT& r, int rows, int cols);
void FrameBox(HDC dc, const RECT& r, COLORREF color = colors::Border());
void DrawPanel(HDC dc, const RECT& rc, const wchar_t* title, const std::wstring& subtitle,
               const std::vector<Line>& lines, double maxValue, const std::wstring& maxLabel);
void DrawCoreGrid(HDC dc, const RECT& rc, const wchar_t* title, const std::wstring& subtitle,
                  const std::vector<Line>& lines);
void DrawKeyValues(HDC dc, const RECT& area, const KeyValues& items, int columns);
int KeyValueRows(size_t count, int columns);
int KeyValueRowHeight();
void PaintBuffered(HWND hwnd, const std::function<void(HDC, const RECT&)>& draw);

}  // namespace tw
