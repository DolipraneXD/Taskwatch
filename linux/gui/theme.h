#pragma once
#include <QColor>
#include <QString>

#include <array>
#include <vector>

namespace tw {

// bg is the colour of cards, surface the window behind them.
struct Palette {
    QColor bg, surface, control, text, muted, grid, border, selection, hover, accent, sidebar, track, fill;
};
struct Skin {
    QString id, name;
    bool dark = true;
    Palette pal;
    std::array<QColor, 3> graph;
};

// The colours in use.
const Palette& Pal();
// The dark or light look that comes with Taskwatch.
const Palette& BuiltInPalette(bool dark);
// True for dark skins too.
bool IsDarkTheme();
// Graph colours: the main one, the second and the third.
const QColor& GraphColor(int index);
// A colour between two others.
QColor Mix(const QColor& a, const QColor& b, double t);
// Green over amber to orange as a load goes from 0 to 100 %.
QColor LoadColor(double percent);

// Applies g_settings.theme and g_settings.skin to the whole application.
void RefreshTheme();

// Skins are JSON files in ~/.local/share/Taskwatch/Skins, in the same format as on Windows.
QString SkinsFolder();
// Every skin in the folder.
std::vector<Skin> LoadSkins();
// False when the file isn't a skin.
bool LoadSkinFile(const QString& path, Skin& skin);

}  // namespace tw
