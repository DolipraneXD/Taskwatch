#pragma once
#include "common.h"

namespace tw {

// Fonts for the CAM-style look: light numerals with small units, semibold card titles.
extern HFONT g_fontTitle, g_fontPanelTitle, g_fontIcons, g_fontHuge, g_fontLarge, g_fontUnit, g_fontStrong;
void LoadVisualFonts();
void InitGraphics();      // GDI+ for anti-aliased gauges and cards
void ShutdownGraphics();

COLORREF Mix(COLORREF a, COLORREF b, double t);  // t=0 -> a, t=1 -> b
COLORREF LoadColor(double percent);              // green at 0%, through amber, to orange at 100%

// A card: rounded, anti-aliased, filled with the card colour and outlined by a 1px border.
void DrawRoundedPanel(HDC dc, const RECT& rc);

// A 270° arc gauge opening at the bottom right, with the value centred and a caption in the gap.
// `byLoad` colours the arc green-to-orange by `percent`; otherwise it uses the theme fill (for clocks).
// A `color` other than CLR_INVALID overrides both (meter bars take the same two options).
void DrawArcGauge(HDC dc, const RECT& rc, double percent, const std::wstring& value, const std::wstring& unit,
                  const std::wstring& caption, bool byLoad = true, COLORREF color = CLR_INVALID);

// A slim horizontal bar with its label below on the left and value + unit below on the right.
void DrawMeterBar(HDC dc, const RECT& rc, double percent, const std::wstring& label, const std::wstring& value,
                  const std::wstring& unit, bool byLoad = true, COLORREF color = CLR_INVALID);
int MeterBarHeight();

// A number in `big` followed by a smaller unit sharing its baseline. `align` is DT_LEFT, DT_CENTER or DT_RIGHT.
void DrawValueUnit(HDC dc, const RECT& rc, const std::wstring& value, const std::wstring& unit, HFONT big,
                   HFONT small, UINT align, COLORREF color);

// A rounded horizontal track with a filled portion (no text).
void DrawTrack(HDC dc, const RECT& rc, double percent, COLORREF fill);

// An anti-aliased graph line through `pts`, optionally over a fill that fades toward `baseline`.
void DrawSmoothLine(HDC dc, const std::vector<POINT>& pts, int baseline, COLORREF color, bool fill, float width);

// A flat CAM-style push button for BS_OWNERDRAW buttons (WM_DRAWITEM).
void DrawFlatButton(const DRAWITEMSTRUCT* di);

// Draws one glyph from the icon font, centered in rc.
void DrawIconGlyph(HDC dc, const RECT& rc, wchar_t glyph, COLORREF color);

// Small program icons for process lists, cached by executable path.
HIMAGELIST ProcessImageList();
int ProcessIconIndex(const std::wstring& path);

}  // namespace tw
