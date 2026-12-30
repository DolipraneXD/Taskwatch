#include "theme.h"

#include "settings.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPalette>
#include <QStyleHints>

#include <algorithm>

namespace tw {
namespace {

const Palette kLight{{255, 255, 255}, {244, 244, 246}, {255, 255, 255}, {28, 28, 32},    {110, 110, 118},
                     {230, 230, 234}, {214, 214, 220}, {230, 226, 250}, {236, 236, 240}, {124, 77, 255},
                     {236, 236, 240}, {226, 226, 232}, {150, 148, 165}};
// Near-black monochrome, cards outlined rather than filled, one purple accent.
const Palette kDark{{26, 28, 30}, {26, 28, 30}, {36, 38, 42}, {225, 225, 230}, {130, 130, 140},
                    {38, 40, 44}, {52, 56, 60}, {40, 42, 48}, {36, 38, 42},    {139, 92, 246},
                    {18, 18, 20}, {18, 18, 20}, {104, 103, 117}};
const std::array<QColor, 3> kGraph{QColor(139, 92, 246), QColor(167, 139, 250), QColor(94, 200, 190)};

// The four sample skins that the Windows app writes on first use. Order: window, card, control, text, muted, grid,
// border, selection, hover, accent, sidebar, track, fill, graph1, graph2, graph3.
constexpr const char* kSkinKeys[] = {"window", "card",    "control", "text",  "muted", "grid",   "border", "selection",
                                     "hover",  "accent",  "sidebar", "track", "fill",  "graph1", "graph2", "graph3"};
struct Sample {
    const char* name;
    const char* base;
    const char* colors;
};
constexpr Sample kSamples[] = {
    {"Midnight Blue", "dark",
     "#0f141c #151b26 #1d2533 #dfe6f0 #7d8a9e #1f2836 #2a3546 #22314a #1d2533 #4f8cff #0b0f15 #0b0f15 #4a5a78 "
     "#4f8cff #7fb2ff #4fd1c5"},
    {"Ember", "dark",
     "#1a1614 #1f1a17 #2a2420 #f0e6df #9a8a7e #2c2420 #3d322b #3a2a20 #2a2420 #ff7a3d #120e0c #120e0c #7a5a48 "
     "#ff7a3d #ffb27a #ffd166"},
    {"Mint", "light",
     "#eef3f1 #ffffff #ffffff #1b2b26 #5f7770 #e1ebe7 #cfdcd7 #d5f0e6 #e6efeb #10a37f #e3ece8 #dde8e4 #8fb3a7 "
     "#10a37f #4cc9a6 #3b82f6"},
    {"Phosphor", "dark",
     "#000000 #050805 #0d140d #c8f7c5 #5f8f5c #0f1f0f #1f3a1f #123012 #0d140d #39ff14 #000000 #071007 #2f6b2a "
     "#39ff14 #a6ff8f #ffd23f"}};

struct Active {
    Palette pal = kDark;
    std::array<QColor, 3> graph = kGraph;
    bool dark = true;
};
Active g_active;

// Dark unless the desktop asks for light. Qt before 6.5 can't tell.
bool SystemUsesDark() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Light;
#else
    return true;
#endif
}

// Two skins to start from. They are written once and never overwritten.
void WriteSamples(const QString& folder) {
    for (const Sample& sample : kSamples) {
        QJsonObject o{{QStringLiteral("name"), QLatin1String(sample.name)}, {QStringLiteral("base"), QLatin1String(sample.base)}};
        const QStringList colors = QString::fromLatin1(sample.colors).split(QLatin1Char(' '));
        for (qsizetype i = 0; i < colors.size(); ++i) o[QLatin1String(kSkinKeys[i])] = colors[i];
        QFile f(folder + QLatin1Char('/') + QLatin1String(sample.name) + QStringLiteral(".json"));
        if (f.open(QIODevice::WriteOnly)) f.write(QJsonDocument(o).toJson());
    }
}

// For the few widgets that the style sheet doesn't reach.
void SetPalette(const Palette& p) {
    QPalette q;
    q.setColor(QPalette::Window, p.surface);
    q.setColor(QPalette::Base, p.bg);
    q.setColor(QPalette::AlternateBase, p.bg);
    q.setColor(QPalette::Button, p.control);
    q.setColor(QPalette::ToolTipBase, p.control);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText})
        q.setColor(role, p.text);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        q.setColor(QPalette::Disabled, role, p.muted);
    q.setColor(QPalette::PlaceholderText, p.muted);
    q.setColor(QPalette::Highlight, p.accent);
    q.setColor(QPalette::HighlightedText, Qt::white);
    QApplication::setPalette(q);
}

// One text for all standard widgets, with the theme's colours filled in.
QString StyleSheet(const Palette& p) {
    QString css = QStringLiteral(R"(
QTableView, QTreeView, QPlainTextEdit, QListView { background: @bg; border: none; outline: 0; color: @text; }
QTableView::item, QTreeView::item { border: none; padding: 0 8px; }
QTableView::item:selected, QTreeView::item:selected, QListView::item:selected { background: @selection; color: @text; }
QTableView::item:hover:!selected { background: @hover; }
QHeaderView { background: @bg; }
QHeaderView::section { background: @bg; color: @text; border: none; border-bottom: 1px solid @border;
  border-right: 1px solid @border; padding: 6px 8px; }
QHeaderView::section:last { border-right: none; }
QPushButton { background: @control; color: @text; border: 1px solid @border; border-radius: 5px; padding: 6px 14px; }
QPushButton:hover { background: @hover; border-color: @accent; }
QPushButton:pressed { background: @selection; }
QPushButton:disabled { color: @muted; background: @bg; }
QPushButton:focus { border-color: @accent; }
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { background: @control; color: @text; border: 1px solid @border;
  border-radius: 5px; padding: 5px 8px; selection-background-color: @accent; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: @accent; }
QCheckBox { color: @text; spacing: 8px; }
QCheckBox::indicator { width: 14px; height: 14px; border: 1px solid @muted; border-radius: 3px; background: @control; }
QCheckBox::indicator:hover, QCheckBox:focus::indicator { border-color: @accent; }
QCheckBox::indicator:checked { background: @accent; border-color: @accent; image: url(:/icons/check.svg); }
QComboBox::drop-down { border: none; width: 22px; }
QComboBox::down-arrow { image: url(:/icons/down.svg); width: 10px; height: 10px; }
QComboBox QAbstractItemView { background: @control; color: @text; border: 1px solid @border; selection-background-color: @selection; selection-color: @text; }
QSpinBox::up-button, QDoubleSpinBox::up-button { subcontrol-position: top right; border: none; width: 18px; }
QSpinBox::down-button, QDoubleSpinBox::down-button { subcontrol-position: bottom right; border: none; width: 18px; }
QSpinBox::up-arrow, QDoubleSpinBox::up-arrow { image: url(:/icons/up.svg); width: 9px; height: 9px; }
QSpinBox::down-arrow, QDoubleSpinBox::down-arrow { image: url(:/icons/down.svg); width: 9px; height: 9px; }
QHeaderView::up-arrow { image: url(:/icons/up.svg); width: 9px; height: 9px; subcontrol-origin: padding; subcontrol-position: top center; }
QHeaderView::down-arrow { image: url(:/icons/down.svg); width: 9px; height: 9px; subcontrol-origin: padding; subcontrol-position: top center; }
QScrollArea, QScrollArea > QWidget > QWidget#cards { background: transparent; border: none; }
QFrame#card { background: @bg; border: 1px solid @border; border-radius: 8px; }
QFrame#card QLabel { background: transparent; }
QProgressBar { background: @control; border: 1px solid @border; border-radius: 5px; height: 10px; }
QProgressBar::chunk { background: @accent; border-radius: 4px; }
QSlider::groove:horizontal { background: @fill; height: 4px; border-radius: 2px; }
QSlider::handle:horizontal { background: @accent; width: 14px; margin: -5px 0; border-radius: 7px; }
QMenu { background: @control; color: @text; border: 1px solid @border; padding: 4px; }
QMenu::item { padding: 6px 24px 6px 12px; border-radius: 4px; }
QMenu::item:selected { background: @selection; }
QMenu::item:disabled { color: @muted; }
QMenu::separator { height: 1px; background: @border; margin: 4px 8px; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
QScrollBar::handle { background: @fill; border-radius: 4px; margin: 1px; min-height: 28px; min-width: 28px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QToolTip { background: @control; color: @text; border: 1px solid @border; padding: 4px; }
QTableCornerButton::section { background: @bg; border: none; }
)");
    const std::pair<const char*, QColor> names[] = {
        {"@bg", p.bg},         {"@selection", p.selection}, {"@text", p.text},     {"@hover", p.hover}, {"@border", p.border},
        {"@control", p.control}, {"@accent", p.accent},     {"@muted", p.muted}, {"@fill", p.fill}};
    for (const auto& [name, color] : names) css.replace(QLatin1String(name), color.name());
    return css;
}

}  // namespace

const Palette& Pal() { return g_active.pal; }
const Palette& BuiltInPalette(bool dark) { return dark ? kDark : kLight; }
bool IsDarkTheme() { return g_active.dark; }
const QColor& GraphColor(int index) { return g_active.graph.at(static_cast<size_t>(index)); }

// t = 0 gives a, and t = 1 gives b.
QColor Mix(const QColor& a, const QColor& b, double t) {
    const auto part = [t](int x, int y) { return static_cast<int>(x + (y - x) * t + 0.5); };
    return {part(a.red(), b.red()), part(a.green(), b.green()), part(a.blue(), b.blue())};
}

// Moves from green over yellow to orange, so a glance is enough.
QColor LoadColor(double percent) {
    // Going through amber keeps the middle bright; a straight green-orange mix turns olive.
    const QColor green(72, 199, 116), amber(236, 196, 64), orange(255, 128, 32);
    const double t = std::clamp(percent, 0.0, 100.0) / 100.0;
    return t < 0.5 ? Mix(green, amber, t * 2) : Mix(amber, orange, (t - 0.5) * 2);
}

// Falls back to the built-in look when a skin is missing or damaged.
void RefreshTheme() {
    Skin skin;
    // A skin's id comes from a settings file, so it may only name a file inside the skins folder.
    const bool plain = !g_settings.skin.isEmpty() && !g_settings.skin.contains(QLatin1Char('/'));
    if (plain && LoadSkinFile(SkinsFolder() + QLatin1Char('/') + g_settings.skin + QStringLiteral(".json"), skin)) {
        g_active = {skin.pal, skin.graph, skin.dark};
    } else {
        const bool dark = g_settings.theme == ThemeDark || (g_settings.theme == ThemeSystem && SystemUsesDark());
        g_active = {BuiltInPalette(dark), kGraph, dark};
    }
    SetPalette(g_active.pal);
    qApp->setStyleSheet(StyleSheet(g_active.pal));
}

// Made on first use, with two samples inside.
QString SkinsFolder() {
    const QString folder = AppDataFile(QStringLiteral("Skins"));
    if (!QFileInfo::exists(folder) && QDir().mkpath(folder)) WriteSamples(folder);
    return folder;
}

// Colours that are missing or wrong keep the built-in value.
bool LoadSkinFile(const QString& path, Skin& skin) {
    QFile f(path);
    // A skin is a few hundred bytes; refuse anything odd.
    if (!f.open(QIODevice::ReadOnly) || f.size() > 64 * 1024) return false;
    QByteArray bytes = f.readAll();
    if (bytes.startsWith("\xEF\xBB\xBF")) bytes.remove(0, 3);
    const QJsonDocument doc = QJsonDocument::fromJson(bytes);
    if (!doc.isObject()) return false;
    const QJsonObject o = doc.object();
    skin.id = QFileInfo(path).completeBaseName();
    skin.name = o.value(QStringLiteral("name")).toString(skin.id);
    skin.dark = o.value(QStringLiteral("base")).toString().toLower() != QLatin1String("light");
    Palette& p = skin.pal = BuiltInPalette(skin.dark);
    skin.graph = {QColor(), QColor(), kGraph[2]};
    QColor* targets[] = {&p.surface, &p.bg,     &p.control, &p.text,  &p.muted, &p.grid,         &p.border,        &p.selection,
                         &p.hover,   &p.accent, &p.sidebar, &p.track, &p.fill,  &skin.graph[0], &skin.graph[1], &skin.graph[2]};
    for (size_t i = 0; i < std::size(targets); ++i) {
        const QColor c(o.value(QLatin1String(kSkinKeys[i])).toString());
        if (c.isValid()) *targets[i] = c;
    }
    if (!skin.graph[0].isValid()) skin.graph[0] = p.accent;
    if (!skin.graph[1].isValid()) skin.graph[1] = Mix(p.accent, Qt::white, 0.35);
    return true;
}

// Damaged files are left out of the menu.
std::vector<Skin> LoadSkins() {
    std::vector<Skin> out;
    const QDir folder(SkinsFolder());
    for (const QString& name : folder.entryList({QStringLiteral("*.json")}, QDir::Files)) {
        Skin s;
        if (LoadSkinFile(folder.filePath(name), s)) out.push_back(s);
    }
    std::sort(out.begin(), out.end(), [](const Skin& a, const Skin& b) { return a.name.toLower() < b.name.toLower(); });
    return out;
}

}  // namespace tw
