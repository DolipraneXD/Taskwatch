#pragma once
#include "theme.h"
#include "types.h"

#include <QFont>
#include <QIcon>
#include <QPainter>

namespace tw {

enum class Face { Small, Normal, Unit, Strong, PanelTitle, Title, Large, Huge };
// The font for one of the text styles.
const QFont& FontFor(Face face);

enum class Glyph {
    Home, Chart, List, Info, Play, People, Gear, Bolt, Thermometer, Pulse, Stopwatch, Record, Globe, Bell, Warning,
    Battery, Palette, Down, Up
};
// Draws an icon in the middle of the rectangle.
void DrawGlyph(QPainter& p, const QRectF& rc, Glyph glyph, const QColor& color, double size = 18);
// The app's own icon.
QIcon AppIcon();
// The icon of a program, found through its .desktop file; a plain one when there is none.
const QIcon& ProgramIcon(const QString& name, const QString& path);

// Draws one line of text.
void DrawText(QPainter& p, const QRectF& rc, const QString& text, const QColor& color, int flags, Face face = Face::Normal);
// Draws the background of a card.
void DrawRoundedPanel(QPainter& p, const QRectF& rc);
// A number with a smaller unit behind it, on one baseline.
void DrawValueUnit(QPainter& p, const QRectF& rc, const QString& value, const QString& unit, Face big, Face small,
                   Qt::Alignment align, const QColor& color);
// A 270° gauge. An invalid `color` means coloured by load.
void DrawArcGauge(QPainter& p, const QRectF& rc, double percent, const QString& value, const QString& unit,
                  const QString& caption, const QColor& color = {});
// Draws a bar.
void DrawTrack(QPainter& p, const QRectF& rc, double percent, const QColor& fill);
constexpr double kMeterBarHeight = 46;
// Draws a bar with its name and value.
void DrawMeterBar(QPainter& p, const QRectF& rc, double percent, const QString& label, const QString& value,
                  const QString& unit, const QColor& color = {});

struct Line {
    QString label;
    const Series* series = nullptr;
    QColor color;
};
// Rounds up to a tidy axis limit: 1, 2, 5, 10... times a power of 1024.
double NiceMax(double v);
// Draws one line with a shade below it.
void DrawSeries(QPainter& p, const QRectF& rc, const Series& s, double maxValue, const QColor& color, double width = 2);
// Draws a graph with all of its texts.
void DrawGraphPanel(QPainter& p, const QRectF& rc, const QString& title, const QString& subtitle,
                    const std::vector<Line>& lines, double maxValue, const QString& maxLabel);
// Draws one graph per core.
void DrawCoreGrid(QPainter& p, const QRectF& rc, const std::vector<Series>& cores);

using KeyValues = std::vector<std::pair<QString, QString>>;
constexpr double kKeyValueRow = 42;
// Label over value, filled column by column.
void DrawKeyValues(QPainter& p, const QRectF& rc, const KeyValues& items, int columns);

}  // namespace tw
