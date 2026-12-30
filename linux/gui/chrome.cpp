#include "chrome.h"

#include <QKeyEvent>
#include <QMouseEvent>

namespace tw {
namespace {

constexpr int kSidebarWidth = 210, kStatusHeight = 28;
constexpr double kWordmark = 52, kDivider = 12;

}  // namespace

// Takes the keyboard focus, so the pages can be reached without a mouse.
Sidebar::Sidebar(QWidget* parent) : QWidget(parent) {
    setFixedWidth(kSidebarWidth);
    setMouseTracking(true);
    setFocusPolicy(Qt::TabFocus);
    setAccessibleName(QStringLiteral("Pages"));
}

// Replaces the whole list.
void Sidebar::SetItems(std::vector<NavItem> items) {
    items_ = std::move(items);
    update();
}

// Only marks the entry; the window changes the page.
void Sidebar::SetCurrent(int index) {
    current_ = index;
    setAccessibleDescription(items_.at(static_cast<size_t>(index)).title);
    update();
}

// Pages from the top, Settings and Theme at the bottom.
std::vector<QRectF> Sidebar::Rows() const {
    const auto dividers = std::count_if(items_.begin(), items_.end(), [](const NavItem& i) { return i.dividerBefore; });
    const double room = height() - 6 - kWordmark - static_cast<double>(dividers) * kDivider - 8;
    const double h = std::clamp(room / static_cast<double>(items_.size() + 2), 24.0, 40.0);
    std::vector<QRectF> rows;
    double y = kWordmark;
    for (const NavItem& item : items_) {
        if (item.dividerBefore) y += kDivider;
        rows.emplace_back(0, y, width(), h);
        y += h;
    }
    rows.emplace_back(0, height() - 6 - 2 * h, width(), h);
    rows.emplace_back(0, height() - 6 - h, width(), h);
    return rows;
}

// The entry under the mouse, or -1.
int Sidebar::HitTest(const QPointF& at) const {
    const auto rows = Rows();
    const auto it = std::find_if(rows.begin(), rows.end(), [&](const QRectF& r) { return r.contains(at); });
    return it == rows.end() ? -1 : static_cast<int>(it - rows.begin());
}

// One entry: the bar for the current page, the icon and the name.
void Sidebar::DrawEntry(QPainter& p, const QRectF& r, const NavItem& item, bool current, bool hot) const {
    const bool dark = IsDarkTheme();
    QColor color = Pal().muted;
    if (hot) color = dark ? QColor(190, 190, 196) : QColor(60, 60, 66);
    if (current) color = dark ? QColor(Qt::white) : Pal().text;
    const QRectF icon(r.left() + 14, r.top(), 30, r.height());
    DrawGlyph(p, icon, item.glyph, color);
    if (current) {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(Pal().accent);
        p.drawRoundedRect(QRectF(r.left() + 4, r.center().y() - 8, 3, 16), 1.5, 1.5);
    }
    DrawText(p, {icon.right() + 10, r.top(), r.right() - icon.right() - 16, r.height()}, item.title, color,
             Qt::AlignLeft | Qt::AlignVCenter, current ? Face::Strong : Face::Unit);
}

// Background, title, entries and the lines between groups.
void Sidebar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Pal().sidebar);
    DrawText(p, {16, 0, width() - 16.0, kWordmark}, QStringLiteral("TASKWATCH"), Pal().text, Qt::AlignLeft | Qt::AlignVCenter,
             Face::Title);
    std::vector<NavItem> all = items_;
    all.push_back({QStringLiteral("Settings"), Glyph::Gear, false});
    all.push_back({QStringLiteral("Theme"), Glyph::Palette, false});
    const auto rows = Rows();
    for (size_t i = 0; i < all.size(); ++i) {
        if (all[i].dividerBefore) p.fillRect(QRectF(16, rows[i].top() - 6, width() - 32, 1), Pal().border);
        DrawEntry(p, rows[i], all[i], static_cast<int>(i) == current_, static_cast<int>(i) == hot_);
    }
}

// Lights up the entry under the mouse.
void Sidebar::mouseMoveEvent(QMouseEvent* e) {
    hot_ = HitTest(e->position());
    update();
}

// Takes the light away again.
void Sidebar::leaveEvent(QEvent*) {
    hot_ = -1;
    update();
}

// A click on an entry opens it.
void Sidebar::mousePressEvent(QMouseEvent* e) {
    const int hit = HitTest(e->position()), pages = static_cast<int>(items_.size());
    if (e->button() != Qt::LeftButton || hit < 0) return;
    if (hit < pages) emit PageChosen(hit);
    else if (hit == pages) emit SettingsClicked();
    else emit ThemeClicked();
}

// Up and Down move through the pages.
void Sidebar::keyPressEvent(QKeyEvent* e) {
    const int step = e->key() == Qt::Key_Down ? 1 : e->key() == Qt::Key_Up ? -1 : 0;
    const int next = current_ + step;
    if (step == 0) QWidget::keyPressEvent(e);
    else if (next >= 0 && next < static_cast<int>(items_.size())) emit PageChosen(next);
}

StatusStrip::StatusStrip(QWidget* parent) : QWidget(parent) { setFixedHeight(kStatusHeight); }

// Draws again only through the event loop, so it is cheap to call.
void StatusStrip::Set(const QStringList& parts, const QString& uptime) {
    parts_ = parts;
    uptime_ = uptime;
    update();
}

// The dot, the facts with dots between them, and the uptime at the right.
void StatusStrip::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(60, 200, 120));
    p.drawEllipse(QRectF(18, height() / 2.0 - 3, 6, 6));
    DrawText(p, {32, 0, width() - 240.0, double(height())}, parts_.join(QStringLiteral("  •  ")), Pal().muted,
             Qt::AlignLeft | Qt::AlignVCenter, Face::Small);
    DrawText(p, {width() - 200.0, 0, 184, double(height())}, QStringLiteral("Up ") + uptime_, Pal().muted,
             Qt::AlignRight | Qt::AlignVCenter, Face::Small);
}

}  // namespace tw
