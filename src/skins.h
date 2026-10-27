#pragma once
#include "common.h"
#include "theme.h"

namespace tw {

// A colour theme loaded from a JSON file in the Skins folder. Keys it leaves out come from its base theme.
struct Skin {
    std::wstring id;    // file name without ".json"; what Settings::skin stores
    std::wstring name;  // display name ("name" key, else the id)
    bool dark = true;   // "base": "dark" or "light"
    Palette pal{};
    COLORREF graph[3]{};
};

// %LOCALAPPDATA%\Taskwatch\Skins, created with a few sample skins the first time it is needed.
std::wstring SkinsFolder();
std::vector<Skin> LoadSkins();
bool FindSkin(const std::wstring& id, Skin& out);

}  // namespace tw
