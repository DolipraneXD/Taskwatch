#pragma once
#include "common.h"

namespace tw {

struct Palette {
    COLORREF bg, surface, control, text, muted, grid, border, selection, hover, accent;
    COLORREF sidebar;  // navigation background
    COLORREF track;    // empty part of gauges and bars
    COLORREF fill;     // filled part of gauges and bars
};

enum ThemeChoice { ThemeSystem = 0, ThemeLight = 1, ThemeDark = 2 };

bool IsDarkTheme();
const Palette& Pal();
const Palette& BuiltInPalette(bool dark);
// Name of the skin in use, or empty when the built-in look (or a missing skin file) is active.
const std::wstring& ActiveSkinName();
HBRUSH BgBrush();
HBRUSH SurfaceBrush();
HBRUSH ControlBrush();

// Re-reads the setting and the Windows app theme, then restyles every window passed in (and its children).
void RefreshTheme();
void ThemeTopLevel(HWND top);
void ThemeWindowTree(HWND root);
void ThemeListView(HWND lv);

// For WM_CTLCOLOR* messages; returns true and sets `out` when the theme supplies colors.
bool HandleCtlColor(UINT msg, WPARAM wp, LRESULT& out);
// Paints the menu bar in dark mode; returns true when the message was handled.
bool HandleDarkMenuBar(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT& out);

}  // namespace tw
