#pragma once
#include "visuals.h"

#include <QWidget>

namespace tw {

struct NavItem {
    QString title;
    Glyph glyph = Glyph::Home;
    // Draws a thin line above this entry.
    bool dividerBefore = false;
};

// The page list at the left, with Settings and Theme at the bottom.
class Sidebar : public QWidget {
    Q_OBJECT
public:
    explicit Sidebar(QWidget* parent = nullptr);
    // The pages from top to bottom.
    void SetItems(std::vector<NavItem> items);
    // Marks the page that is open.
    void SetCurrent(int index);

signals:
    // The user picked a page.
    void PageChosen(int index);
    // The user wants the settings menu.
    void SettingsClicked();
    // The user wants the theme menu.
    void ThemeClicked();

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    // One rectangle per page, then Settings, then Theme.
    std::vector<QRectF> Rows() const;
    // Which entry lies at this point.
    int HitTest(const QPointF& at) const;
    // Draws one line of the sidebar.
    void DrawEntry(QPainter& p, const QRectF& r, const NavItem& item, bool current, bool hot) const;
    std::vector<NavItem> items_;
    int current_ = 0, hot_ = -1;
};

// The line at the bottom: a green dot, short facts, and the uptime at the right.
class StatusStrip : public QWidget {
public:
    explicit StatusStrip(QWidget* parent = nullptr);
    // Changes the text of the strip.
    void Set(const QStringList& parts, const QString& uptime);

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QStringList parts_;
    QString uptime_;
};

}  // namespace tw
