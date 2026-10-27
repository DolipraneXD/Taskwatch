#pragma once
#include "common.h"

namespace tw {

struct NavItem {
    std::wstring title;
    wchar_t glyph = 0;
    bool dividerBefore = false;
};

constexpr int kSidebarSettings = 1000;
constexpr int kSidebarTheme = 1001;

// Left navigation in the TMOG style. Clicking an item sends WM_COMMAND(MAKEWPARAM(id, index), hwnd) to the
// parent; the bottom buttons send kSidebarSettings / kSidebarTheme as the index.
HWND CreateSidebar(HWND parent, int id);
void SidebarSetItems(HWND bar, const std::vector<NavItem>& items);
void SidebarSetCurrent(HWND bar, int index);
int SidebarWidth();

// Status bar: a green health dot, text parts joined by bullets, and an LCD readout on the right.
HWND CreateStatusStrip(HWND parent);
void StatusStripSet(HWND strip, const std::vector<std::wstring>& parts, const std::wstring& lcd);
int StatusStripHeight();

}  // namespace tw
