#include "visuals.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QPainterPath>
#include <QSettings>
#include <QStandardPaths>

#include <cmath>
#include <map>

namespace tw {
namespace {

// Pixel sizes, so the layout is the same with every font.
QFont MakeFont(int px, QFont::Weight weight) {
    QFont f = QApplication::font();
    f.setPixelSize(px);
    f.setWeight(weight);
    return f;
}

// Line drawings on a 24 by 24 grid: "M x y" starts a line, "L x y" continues it, "O x y r" is a circle, "Z" closes.
const char* GlyphPath(Glyph g) {
    static const std::map<Glyph, const char*> paths{
        {Glyph::Home, "M 4 11 L 12 4 L 20 11 M 6 10 L 6 20 L 18 20 L 18 10 M 10 20 L 10 14 L 14 14 L 14 20"},
        {Glyph::Chart, "M 4 4 L 4 20 L 20 20 M 7 15 L 11 10 L 14 13 L 20 6"},
        {Glyph::List, "M 9 6 L 20 6 M 9 12 L 20 12 M 9 18 L 20 18 M 4 6 L 5 6 M 4 12 L 5 12 M 4 18 L 5 18"},
        {Glyph::Info, "O 12 12 9 M 12 11 L 12 17 M 12 7 L 12 8"},
        {Glyph::Play, "M 7 4 L 19 12 L 7 20 Z"},
        {Glyph::People, "O 9 8 3.5 M 3 20 L 3 17 L 6 14 L 12 14 L 15 17 L 15 20 M 15 5 L 18 6 L 18 10 L 15 11 M 18 14 L 21 17 L 21 20"},
        {Glyph::Gear, "O 12 12 3.5 O 12 12 7 M 12 2 L 12 5 M 12 19 L 12 22 M 2 12 L 5 12 M 19 12 L 22 12 M 5 5 L 7 7 M 17 17 L 19 19 M 19 5 L 17 7 M 7 17 L 5 19"},
        {Glyph::Bolt, "M 13 3 L 5 14 L 11 14 L 10 21 L 19 10 L 13 10 Z"},
        {Glyph::Thermometer, "O 12 17 4 M 10 13.5 L 10 5 L 11 3.5 L 13 3.5 L 14 5 L 14 13.5 M 12 16 L 12 9"},
        {Glyph::Pulse, "M 2 12 L 7 12 L 10 5 L 14 19 L 17 12 L 22 12"},
        {Glyph::Stopwatch, "O 12 14 7.5 M 12 14 L 12 9 M 9 3 L 15 3 M 12 3 L 12 6"},
        {Glyph::Record, "O 12 12 9 O 12 12 3.5"},
        {Glyph::Globe, "O 12 12 9 M 3 12 L 21 12 M 12 3 L 8.5 7 L 8.5 17 L 12 21 L 15.5 17 L 15.5 7 Z"},
        {Glyph::Bell, "M 5 17 L 7 15 L 7 10 L 9 6 L 12 5 L 15 6 L 17 10 L 17 15 L 19 17 Z M 10 20 L 14 20"},
        {Glyph::Warning, "M 12 4 L 21 20 L 3 20 Z M 12 10 L 12 15 M 12 17 L 12 17.6"},
        {Glyph::Battery, "M 3 8 L 18 8 L 18 16 L 3 16 Z M 21 11 L 21 13 M 6 11 L 6 13 M 9 11 L 9 13 M 12 11 L 12 13"},
        {Glyph::Palette, "O 12 12 9 O 8.5 9 1 O 14 7.5 1 O 16.5 12 1 O 9 15 1"},
        {Glyph::Down, "M 12 4 L 12 20 M 5 13 L 12 20 L 19 13"},
        {Glyph::Up, "M 12 20 L 12 4 M 5 11 L 12 4 L 19 11"}};
    return paths.at(g);
}

// The icons are drawn from short path texts, so no icon font has to be installed.
QPainterPath ParseGlyph(const char* text) {
    QPainterPath path;
    const QList<QByteArray> t = QByteArray(text).split(' ');
    for (qsizetype i = 0; i < t.size();) {
        const char op = t[i].at(0);
        if (op == 'Z') {
            path.closeSubpath();
            ++i;
            continue;
        }
        const QPointF at(t[i + 1].toDouble(), t[i + 2].toDouble());
        if (op == 'O') {
            const double r = t[i + 3].toDouble();
            path.addEllipse(at, r, r);
            i += 4;
            continue;
        }
        if (op == 'M') path.moveTo(at);
        else path.lineTo(at);
        i += 3;
    }
    return path;
}

using IconNames = std::map<QString, QString>;

// Maps a program's file name to the icon its .desktop file asks for.
IconNames ReadDesktopIcons() {
    IconNames icons;
    for (const QString& dir : QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation)) {
        for (const QFileInfo& file : QDir(dir).entryInfoList({QStringLiteral("*.desktop")}, QDir::Files)) {
            QSettings entry(file.filePath(), QSettings::IniFormat);
            entry.beginGroup(QStringLiteral("Desktop Entry"));
            const QString icon = entry.value(QStringLiteral("Icon")).toString();
            // Commas make QSettings return a list, hence the join.
            const QString exec = entry.value(QStringLiteral("Exec")).toStringList().join(QLatin1Char(','));
            const QString program = QFileInfo(exec.section(QLatin1Char(' '), 0, 0)).fileName().toLower();
            if (icon.isEmpty()) continue;
            icons.emplace(program, icon);
            icons.emplace(file.completeBaseName().section(QLatin1Char('.'), -1).toLower(), icon);
        }
    }
    return icons;
}

// Icon themes name icons after the program most of the time.
QIcon LoadProgramIcon(const QString& program) {
    static const IconNames names = ReadDesktopIcons();
    const auto it = names.find(program);
    const QString icon = it != names.end() ? it->second : program;
    if (icon.startsWith(QLatin1Char('/'))) return QIcon(icon);
    return QIcon::hasThemeIcon(icon) ? QIcon::fromTheme(icon) : QIcon();
}

// For programs without an icon of their own.
QIcon PlainIcon() {
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(120, 120, 130), 2));
    p.drawRoundedRect(QRectF(4, 6, 24, 20), 3, 3);
    p.drawLine(4, 12, 28, 12);
    return pm;
}

// The frame and the texts around a graph.
QRectF GraphChrome(QPainter& p, const QRectF& rc, const QString& title, const QString& subtitle,
                   const std::vector<Line>& lines, const QString& maxLabel) {
    const Palette& c = Pal();
    constexpr double line = 22;
    const QRectF head(rc.left(), rc.top(), rc.width(), line);
    DrawText(p, head, title, c.text, Qt::AlignLeft | Qt::AlignVCenter, Face::Strong);
    DrawText(p, head, subtitle, c.text, Qt::AlignRight | Qt::AlignVCenter);
    double x = rc.left();
    const bool legend = lines.size() > 1;
    for (const Line& l : lines) {
        if (!legend) break;
        p.fillRect(QRectF(x, head.bottom() + 9, 14, 4), l.color);
        const double w = QFontMetricsF(FontFor(Face::Small)).horizontalAdvance(l.label) + 8;
        DrawText(p, {x + 20, head.bottom(), w, line}, l.label, c.muted, Qt::AlignLeft | Qt::AlignVCenter, Face::Small);
        x += w + 30;
    }
    const QRectF foot(rc.left(), rc.bottom() - line, rc.width(), line);
    DrawText(p, foot, QStringLiteral("60 seconds"), c.muted, Qt::AlignLeft | Qt::AlignVCenter, Face::Small);
    DrawText(p, foot, QStringLiteral("Max ") + maxLabel, c.muted, Qt::AlignRight | Qt::AlignVCenter, Face::Small);
    const double top = head.bottom() + (legend ? line : 0) + 4;
    return {rc.left(), top, rc.width(), foot.top() - top};
}

// Faint lines at every quarter.
void DrawGrid(QPainter& p, const QRectF& rc) {
    p.setPen(QPen(Pal().grid, 1));
    for (int i = 1; i < 4; ++i) {
        const double y = std::round(rc.top() + rc.height() * i / 4) + 0.5;
        p.drawLine(QPointF(rc.left(), y), QPointF(rc.right(), y));
    }
}

}  // namespace

// Each font is made once.
const QFont& FontFor(Face face) {
    static const std::map<Face, QFont> fonts{
        {Face::Small, MakeFont(12, QFont::Normal)},       {Face::Normal, MakeFont(13, QFont::Normal)},
        {Face::Unit, MakeFont(15, QFont::Normal)},        {Face::Strong, MakeFont(15, QFont::DemiBold)},
        {Face::PanelTitle, MakeFont(18, QFont::DemiBold)}, {Face::Title, MakeFont(20, QFont::DemiBold)},
        {Face::Large, MakeFont(25, QFont::Light)},        {Face::Huge, MakeFont(34, QFont::Light)}};
    return fonts.at(face);
}

// Scales with the size, so it stays sharp on every display.
void DrawGlyph(QPainter& p, const QRectF& rc, Glyph glyph, const QColor& color, double size) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(rc.center() - QPointF(size / 2, size / 2));
    p.scale(size / 24, size / 24);
    p.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(ParseGlyph(GlyphPath(glyph)));
    p.restore();
}

// The same picture as the file that gets installed.
QIcon AppIcon() {
    QPixmap pm(64, 64);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(18, 18, 20));
    p.drawRoundedRect(QRectF(2, 2, 60, 60), 12, 12);
    DrawGlyph(p, {0, 0, 64, 64}, Glyph::Pulse, QColor(139, 92, 246), 46);
    return pm;
}

// Remembered, because searching the icon theme takes time.
const QIcon& ProgramIcon(const QString& name, const QString& path) {
    static std::map<QString, QIcon> cache;
    static const QIcon plain = PlainIcon();
    const QString program = (path.isEmpty() ? name : QFileInfo(path).fileName()).toLower();
    const auto it = cache.find(program);
    if (it != cache.end()) return it->second;
    QIcon icon = LoadProgramIcon(program);
    if (icon.isNull()) icon = LoadProgramIcon(name.toLower());
    return cache[program] = icon.isNull() ? plain : icon;
}

// Text that doesn't fit ends in dots.
void DrawText(QPainter& p, const QRectF& rc, const QString& text, const QColor& color, int flags, Face face) {
    p.setFont(FontFor(face));
    p.setPen(color);
    p.drawText(rc, flags | Qt::TextSingleLine, QFontMetricsF(FontFor(face)).elidedText(text, Qt::ElideRight, rc.width()));
}

// The background of every card.
void DrawRoundedPanel(QPainter& p, const QRectF& rc) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Pal().border, 1));
    p.setBrush(Pal().bg);
    p.drawRoundedRect(rc.adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
    p.restore();
}

// The unit is smaller than the number and shares its base line.
void DrawValueUnit(QPainter& p, const QRectF& rc, const QString& value, const QString& unit, Face big, Face small,
                   Qt::Alignment align, const QColor& color) {
    const QFontMetricsF bm(FontFor(big)), sm(FontFor(small));
    const double valueW = bm.horizontalAdvance(value);
    const double total = valueW + (unit.isEmpty() ? 0 : sm.horizontalAdvance(unit) + 2);
    double x = rc.left();
    if (align & Qt::AlignRight) x = rc.right() - total;
    if (align & Qt::AlignHCenter) x = rc.center().x() - total / 2;
    const double baseline = rc.top() + (rc.height() - bm.height()) / 2 + bm.ascent();
    p.setPen(color);
    p.setFont(FontFor(big));
    p.drawText(QPointF(x, baseline), value);
    p.setFont(FontFor(small));
    p.drawText(QPointF(x + valueW + 2, baseline), unit);
}

// Too small a gauge is left out, because it couldn't be read.
void DrawArcGauge(QPainter& p, const QRectF& rc, double percent, const QString& value, const QString& unit,
                  const QString& caption, const QColor& color) {
    const double side = std::min(rc.width(), rc.height());
    if (side < 40) return;
    const double thick = std::max(4.0, side * 0.075), radius = side / 2 - thick / 2 - 1;
    const QPointF c = rc.center();
    const QRectF box(c.x() - radius, c.y() - radius, radius * 2, radius * 2);
    const double pct = std::clamp(percent, 0.0, 100.0);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    // Starts at the bottom left and runs 270° clockwise. Qt counts anticlockwise in sixteenths of a degree.
    p.setPen(QPen(Pal().track, thick, Qt::SolidLine, Qt::FlatCap));
    p.drawArc(box, 225 * 16, -270 * 16);
    p.setPen(QPen(color.isValid() ? color : LoadColor(pct), thick, Qt::SolidLine, Qt::FlatCap));
    if (pct > 0.2) p.drawArc(box, 225 * 16, static_cast<int>(-270 * 16 * pct / 100));
    p.restore();
    const bool large = side >= 120;
    DrawValueUnit(p, {c.x() - radius, c.y() - side * 0.16, radius * 2, side * 0.30}, value, unit,
                  large ? Face::Huge : Face::Large, Face::Unit, Qt::AlignHCenter, Pal().text);
    DrawText(p, {c.x() - radius, c.y() + side * 0.24, radius * 2, 24}, caption, Mix(Pal().text, Pal().bg, 0.25),
             Qt::AlignHCenter | Qt::AlignTop, large ? Face::PanelTitle : Face::Unit);
}

// A plain bar with its filled part.
void DrawTrack(QPainter& p, const QRectF& rc, double percent, const QColor& fill) {
    p.fillRect(rc, Pal().track);
    p.fillRect(QRectF(rc.left(), rc.top(), rc.width() * std::clamp(percent, 0.0, 100.0) / 100.0, rc.height()), fill);
}

// A bar with the name and value below it.
void DrawMeterBar(QPainter& p, const QRectF& rc, double percent, const QString& label, const QString& value,
                  const QString& unit, const QColor& color) {
    DrawTrack(p, {rc.left(), rc.top() + 4, rc.width(), 10}, percent, color.isValid() ? color : LoadColor(percent));
    const QRectF text(rc.left(), rc.top() + 18, rc.width(), 22);
    DrawText(p, text, label, Pal().text, Qt::AlignLeft | Qt::AlignVCenter, Face::Unit);
    DrawValueUnit(p, text, value, unit, Face::Unit, Face::Small, Qt::AlignRight, Pal().text);
}

// The next round number above, so the scale doesn't change with every sample.
double NiceMax(double v) {
    double unit = 1;
    while (v > unit * 1000) unit *= 1024;
    for (const double m : {1, 2, 5, 10, 20, 50, 100, 200, 500})
        if (m * unit >= v) return m * unit;
    return 1000 * unit;
}

// The newest value is at the right edge. A new graph grows from there.
void DrawSeries(QPainter& p, const QRectF& rc, const Series& s, double maxValue, const QColor& color, double width) {
    if (s.filled < 2 || maxValue <= 0) return;
    QPolygonF line;
    for (int i = 0; i < s.filled; ++i) {
        const double v = s.v[static_cast<size_t>(kHistory - s.filled + i)];
        line << QPointF(rc.right() - rc.width() * (s.filled - 1 - i) / (kHistory - 1),
                        rc.bottom() - rc.height() * std::clamp(v / maxValue, 0.0, 1.0));
    }
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    QPolygonF area = line;
    area << QPointF(line.last().x(), rc.bottom()) << QPointF(line.first().x(), rc.bottom());
    QLinearGradient shade(0, line.boundingRect().top() - 1, 0, rc.bottom() + 1);
    QColor from = color, to = color;
    from.setAlpha(110);
    to.setAlpha(12);
    shade.setColorAt(0, from);
    shade.setColorAt(1, to);
    p.setPen(Qt::NoPen);
    p.setBrush(shade);
    p.drawPolygon(area);
    p.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolyline(line);
    p.restore();
}

// A complete graph with its title, scale and lines.
void DrawGraphPanel(QPainter& p, const QRectF& rc, const QString& title, const QString& subtitle,
                    const std::vector<Line>& lines, double maxValue, const QString& maxLabel) {
    const QRectF graph = GraphChrome(p, rc, title, subtitle, lines, maxLabel);
    if (graph.height() < 20) return;
    p.fillRect(graph, Pal().track);
    DrawGrid(p, graph);
    p.save();
    p.setClipRect(graph);
    for (const Line& l : lines)
        if (l.series) DrawSeries(p, graph, *l.series, maxValue, l.color);
    p.restore();
}

// One small graph per core. The number of columns follows the shape of the space.
void DrawCoreGrid(QPainter& p, const QRectF& rc, const std::vector<Series>& cores) {
    if (cores.empty()) return;
    const double n = static_cast<double>(cores.size());
    const int cols = std::max(1, static_cast<int>(std::ceil(std::sqrt(n * rc.width() / std::max(1.0, rc.height()) / 2))));
    const int rows = static_cast<int>(std::ceil(n / cols));
    const double w = (rc.width() + 6) / cols, h = (rc.height() + 6) / rows;
    for (size_t i = 0; i < cores.size(); ++i) {
        const int at = static_cast<int>(i);
        const QRectF cell(rc.left() + w * (at % cols), rc.top() + h * (at / cols), w - 6, h - 6);
        p.fillRect(cell, Pal().track);
        DrawSeries(p, cell, cores[i], 100, GraphColor(0), 1);
        DrawText(p, cell.adjusted(6, 3, -6, 0), QStringLiteral("CPU %1").arg(at), Pal().muted, Qt::AlignLeft | Qt::AlignTop,
                 Face::Small);
        DrawText(p, cell.adjusted(6, 3, -6, 0), QStringLiteral("%1 %").arg(cores[i].last(), 0, 'f', 0), Pal().text,
                 Qt::AlignRight | Qt::AlignTop, Face::Small);
    }
}

// Names in grey with the values below them.
void DrawKeyValues(QPainter& p, const QRectF& rc, const KeyValues& items, int columns) {
    const int count = static_cast<int>(items.size());
    const int rows = std::max(1, (count + columns - 1) / columns);
    const double w = rc.width() / columns;
    for (int i = 0; i < count; ++i) {
        const QRectF cell(rc.left() + w * (i / rows), rc.top() + kKeyValueRow * (i % rows), w - 10, kKeyValueRow);
        if (cell.bottom() > rc.bottom() + 1) continue;
        const auto& [label, value] = items[static_cast<size_t>(i)];
        DrawText(p, {cell.left(), cell.top(), cell.width(), 18}, label, Pal().muted, Qt::AlignLeft | Qt::AlignVCenter,
                 Face::Small);
        DrawText(p, {cell.left(), cell.top() + 17, cell.width(), 22}, value, Pal().text, Qt::AlignLeft | Qt::AlignVCenter,
                 Face::Unit);
    }
}

}  // namespace tw
