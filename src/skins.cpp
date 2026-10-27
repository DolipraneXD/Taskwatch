#include "skins.h"

#include "visuals.h"

#include <shlobj.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace tw {
namespace {

// Written once, when the Skins folder doesn't exist yet, so there is something to pick and to copy from.
const char* const kSamples[][2] = {
    {"Midnight Blue", R"({
  "name": "Midnight Blue",
  "base": "dark",
  "window": "#0f141c", "card": "#151b26", "control": "#1d2533",
  "text": "#dfe6f0", "muted": "#7d8a9e", "grid": "#1f2836", "border": "#2a3546",
  "selection": "#22314a", "hover": "#1d2533", "accent": "#4f8cff",
  "sidebar": "#0b0f15", "track": "#0b0f15", "fill": "#4a5a78",
  "graph1": "#4f8cff", "graph2": "#7fb2ff", "graph3": "#4fd1c5"
}
)"},
    {"Ember", R"({
  "name": "Ember",
  "base": "dark",
  "window": "#1a1614", "card": "#1f1a17", "control": "#2a2420",
  "text": "#f0e6df", "muted": "#9a8a7e", "grid": "#2c2420", "border": "#3d322b",
  "selection": "#3a2a20", "hover": "#2a2420", "accent": "#ff7a3d",
  "sidebar": "#120e0c", "track": "#120e0c", "fill": "#7a5a48",
  "graph1": "#ff7a3d", "graph2": "#ffb27a", "graph3": "#ffd166"
}
)"},
    {"Mint", R"({
  "name": "Mint",
  "base": "light",
  "window": "#eef3f1", "card": "#ffffff", "control": "#ffffff",
  "text": "#1b2b26", "muted": "#5f7770", "grid": "#e1ebe7", "border": "#cfdcd7",
  "selection": "#d5f0e6", "hover": "#e6efeb", "accent": "#10a37f",
  "sidebar": "#e3ece8", "track": "#dde8e4", "fill": "#8fb3a7",
  "graph1": "#10a37f", "graph2": "#4cc9a6", "graph3": "#3b82f6"
}
)"},
    {"Phosphor", R"({
  "name": "Phosphor",
  "base": "dark",
  "window": "#000000", "card": "#050805", "control": "#0d140d",
  "text": "#c8f7c5", "muted": "#5f8f5c", "grid": "#0f1f0f", "border": "#1f3a1f",
  "selection": "#123012", "hover": "#0d140d", "accent": "#39ff14",
  "sidebar": "#000000", "track": "#071007", "fill": "#2f6b2a",
  "graph1": "#39ff14", "graph2": "#a6ff8f", "graph3": "#ffd23f"
}
)"},
};

std::wstring FromUtf8(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

// Reads the "key": "value" string pairs of a flat JSON object. Anything else (numbers, nesting) is ignored.
std::map<std::wstring, std::wstring> ParseFlatJson(const std::wstring& text) {
    std::map<std::wstring, std::wstring> out;
    std::vector<std::pair<std::wstring, size_t>> strings;  // string, index just past its closing quote
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != L'"') continue;
        std::wstring s;
        size_t j = i + 1;
        for (; j < text.size() && text[j] != L'"'; ++j) {
            if (text[j] == L'\\' && j + 1 < text.size()) ++j;
            s += text[j];
        }
        strings.push_back({s, j + 1});
        i = j;
    }
    for (size_t k = 0; k + 1 < strings.size(); ++k) {
        size_t p = strings[k].second;
        while (p < text.size() && iswspace(text[p])) ++p;
        if (p < text.size() && text[p] == L':') {
            out[Lower(strings[k].first)] = strings[k + 1].first;
            ++k;
        }
    }
    return out;
}

bool ParseColor(const std::wstring& s, COLORREF& out) {
    if (s.size() != 7 || s[0] != L'#') return false;
    for (size_t i = 1; i < 7; ++i)
        if (!iswxdigit(s[i])) return false;
    unsigned long v = wcstoul(s.c_str() + 1, nullptr, 16);
    out = RGB((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff);
    return true;
}

bool LoadSkinFile(const std::filesystem::path& path, Skin& skin) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::stringstream ss;
    ss << in.rdbuf();
    std::string bytes = ss.str();
    if (bytes.size() > 64 * 1024) return false;  // a skin is a few hundred bytes; refuse anything odd
    if (bytes.rfind("\xEF\xBB\xBF", 0) == 0) bytes.erase(0, 3);
    auto keys = ParseFlatJson(FromUtf8(bytes));
    skin.id = path.stem().wstring();
    skin.name = keys.count(L"name") ? keys[L"name"] : skin.id;
    skin.dark = Lower(keys[L"base"]) != L"light";
    skin.pal = BuiltInPalette(skin.dark);
    COLORREF defaultsGraph[3] = {skin.pal.accent, Mix(skin.pal.accent, RGB(255, 255, 255), 0.35), RGB(94, 200, 190)};
    struct Field {
        const wchar_t* key;
        COLORREF* target;
    } fields[] = {{L"card", &skin.pal.bg},           {L"window", &skin.pal.surface}, {L"control", &skin.pal.control},
                  {L"text", &skin.pal.text},         {L"muted", &skin.pal.muted},    {L"grid", &skin.pal.grid},
                  {L"border", &skin.pal.border},     {L"selection", &skin.pal.selection},
                  {L"hover", &skin.pal.hover},       {L"accent", &skin.pal.accent},  {L"sidebar", &skin.pal.sidebar},
                  {L"track", &skin.pal.track},       {L"fill", &skin.pal.fill},      {L"graph1", &skin.graph[0]},
                  {L"graph2", &skin.graph[1]},       {L"graph3", &skin.graph[2]}};
    for (int i = 0; i < 3; ++i) skin.graph[i] = defaultsGraph[i];
    for (const Field& f : fields) {
        auto it = keys.find(f.key);
        if (it != keys.end()) ParseColor(it->second, *f.target);
    }
    if (!keys.count(L"graph1")) skin.graph[0] = skin.pal.accent;
    return true;
}

}  // namespace

std::wstring SkinsFolder() {
    PWSTR base = nullptr;
    std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &base))) path = std::wstring(base) + L"\\Taskwatch";
    CoTaskMemFree(base);
    if (path.empty()) return path;
    CreateDirectoryW(path.c_str(), nullptr);
    path += L"\\Skins";
    if (CreateDirectoryW(path.c_str(), nullptr)) {
        for (const auto& sample : kSamples) {
            std::ofstream out(std::filesystem::path(path) / (std::string(sample[0]) + ".json"), std::ios::binary);
            out << sample[1];
        }
    }
    return path;
}

std::vector<Skin> LoadSkins() {
    std::vector<Skin> out;
    std::wstring folder = SkinsFolder();
    if (folder.empty()) return out;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        if (!entry.is_regular_file(ec) || Lower(entry.path().extension().wstring()) != L".json") continue;
        Skin s;
        if (LoadSkinFile(entry.path(), s)) out.push_back(std::move(s));
    }
    std::sort(out.begin(), out.end(), [](const Skin& a, const Skin& b) { return Lower(a.name) < Lower(b.name); });
    return out;
}

bool FindSkin(const std::wstring& id, Skin& out) {
    if (id.empty() || id.find_first_of(L"\\/:") != std::wstring::npos) return false;
    std::wstring folder = SkinsFolder();
    return !folder.empty() && LoadSkinFile(std::filesystem::path(folder) / (id + L".json"), out);
}

}  // namespace tw
