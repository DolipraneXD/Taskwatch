#include "format.h"
#include "page.h"
#include "widgets.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>

namespace tw {
namespace {

constexpr double kGap = 16;
constexpr qint64 kHour = 3600 * 1000, kBreak = 5 * 60 * 1000;

// Hours and minutes, or a dash while there is nothing to tell.
QString TimeText(qint64 seconds) {
    return seconds < 0 ? QStringLiteral("—") : QStringLiteral("%1 h %2 min").arg(seconds / 3600).arg(seconds / 60 % 60);
}

// What the battery is doing, in one or two words.
QString StateText(const BatteryState& b) {
    if (b.charging) return QStringLiteral("Charging");
    if (b.full) return QStringLiteral("Full");
    return b.onAc ? QStringLiteral("Plugged in, not charging") : QStringLiteral("On battery");
}

QString WattHours(double v) { return v > 0 ? Num(v, 1) + QStringLiteral(" Wh") : QStringLiteral("—"); }

// Draws the card and its title, and returns the space that is left.
QRectF CardTitle(QPainter& p, const QRectF& r, const QString& title) {
    DrawRoundedPanel(p, r);
    const QRectF in = r.adjusted(16, 12, -16, -12);
    DrawText(p, {in.left(), in.top(), in.width(), 28}, title, Pal().text, Qt::AlignLeft | Qt::AlignVCenter, Face::Title);
    return in.adjusted(0, 36, 0, 0);
}

// Charge, health, history and the two battery reminders.
class BatteryPage : public Page {
public:
    explicit BatteryPage(Context& c) : Page(c) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(12);
        canvas_ = new Canvas([this](QPainter& p, const QRectF& r) { Draw(p, r); });
        layout->addWidget(canvas_, 1);
        auto* bar = new QHBoxLayout;
        AddReminder(bar, QStringLiteral("Notify when the battery drops to"), g_settings.batteryLowAlert, g_settings.batteryLowPercent);
        bar->addSpacing(20);
        AddReminder(bar, QStringLiteral("Remind me to unplug at"), g_settings.batteryFullAlert, g_settings.batteryFullPercent);
        bar->addStretch();
        range_ = new QComboBox;
        range_->setAccessibleName(QStringLiteral("History range"));
        range_->addItem(QStringLiteral("1 hour"), 1);
        range_->addItem(QStringLiteral("24 hours"), 24);
        range_->addItem(QStringLiteral("7 days"), 168);
        range_->setCurrentIndex(1);
        connect(range_, &QComboBox::currentIndexChanged, this, [this] { canvas_->update(); });
        bar->addWidget(range_);
        layout->addLayout(bar);
    }
    QString Title() const override { return QStringLiteral("Battery"); }
    bool Framed() const override { return false; }
    // Everything on this page is painted, so it only has to be painted again.
    void OnTick() override { canvas_->update(); }

private:
    void AddReminder(QHBoxLayout* bar, const QString& text, bool& on, int& percent);
    void Draw(QPainter& p, const QRectF& r) const;
    void DrawCharge(QPainter& p, const QRectF& r) const;
    void DrawHealth(QPainter& p, const QRectF& r) const;
    void DrawHistory(QPainter& p, const QRectF& r) const;
    Canvas* canvas_;
    QComboBox* range_;
};

// `on` and `percent` are fields of g_settings, which outlives every page.
void BatteryPage::AddReminder(QHBoxLayout* bar, const QString& text, bool& on, int& percent) {
    AddCheck(bar, text, on, this, [&on](bool v) {
        on = v;
        g_settings.Save();
    });
    auto* spin = new QSpinBox;
    spin->setAccessibleName(text);
    spin->setRange(5, 100);
    spin->setSuffix(QStringLiteral(" %"));
    spin->setValue(percent);
    connect(spin, &QSpinBox::valueChanged, this, [&percent](int v) {
        percent = v;
        g_settings.Save();
    });
    bar->addWidget(spin);
}

// Charge and health side by side, with the history below.
void BatteryPage::Draw(QPainter& p, const QRectF& r) const {
    const double top = std::max(230.0, r.height() * 0.42), half = (r.width() - kGap) / 2;
    DrawCharge(p, {0, 0, half, top});
    DrawHealth(p, {half + kGap, 0, half, top});
    DrawHistory(p, {0, top + kGap, r.width(), r.height() - top - kGap});
}

// How full the battery is, and for how long it lasts.
void BatteryPage::DrawCharge(QPainter& p, const QRectF& r) const {
    const BatteryState& b = sampler_.battery;
    const QRectF in = CardTitle(p, r, QStringLiteral("Charge"));
    const double side = std::min(in.height(), in.width() * 0.45);
    // A low battery is the bad end here, so the load colours are turned around.
    DrawArcGauge(p, {in.left(), in.top(), side, side}, b.percent, QString::number(b.percent), QStringLiteral("%"), QStringLiteral("Charge"),
                 LoadColor(100 - b.percent));
    const KeyValues facts{{QStringLiteral("State"), StateText(b)},
                          {b.charging ? QStringLiteral("Time to full") : QStringLiteral("Time left"), TimeText(b.onAc && !b.charging ? -1 : b.secondsLeft)},
                          {QStringLiteral("Power"), Num(std::abs(b.watts), 1) + QStringLiteral(" W")},
                          {QStringLiteral("Voltage"), Num(b.volts, 2) + QStringLiteral(" V")}};
    DrawKeyValues(p, {in.left() + side + 24, in.top(), in.width() - side - 24, in.height()}, facts, 1);
}

// How much of its first capacity the battery still has.
void BatteryPage::DrawHealth(QPainter& p, const QRectF& r) const {
    const BatteryInfo b = ReadBatteryInfo(sampler_.Root()).value_or(BatteryInfo{});
    const QRectF in = CardTitle(p, r, QStringLiteral("Health"));
    const double side = std::min(in.height(), in.width() * 0.45), health = b.HealthPercent();
    DrawArcGauge(p, {in.left(), in.top(), side, side}, health, health > 0 ? Num(health) : QStringLiteral("—"), QStringLiteral("%"),
                 QStringLiteral("of new"), health < 60 ? QColor(255, 150, 50) : QColor(72, 199, 116));
    const KeyValues facts{{QStringLiteral("Holds now"), WattHours(b.fullWh)},
                          {QStringLiteral("When new"), WattHours(b.designWh)},
                          {QStringLiteral("Charge cycles"), b.cycles > 0 ? QString::number(b.cycles) : QStringLiteral("Not reported")},
                          {QStringLiteral("Battery"), QStringLiteral("%1 %2 %3").arg(b.maker, b.model, b.chemistry).simplified()}};
    DrawKeyValues(p, {in.left() + side + 24, in.top(), in.width() - side - 24, in.height()}, facts, 1);
}

// The line changes its colour while the battery charges.
void BatteryPage::DrawHistory(QPainter& p, const QRectF& r) const {
    const QRectF in = CardTitle(p, r, QStringLiteral("Charge history")).adjusted(0, 0, 0, -20);
    p.fillRect(in, Pal().track);
    const qint64 now = QDateTime::currentMSecsSinceEpoch(), span = range_->currentData().toLongLong() * kHour;
    const auto at = [&](const BatterySample& x) {
        const double age = static_cast<double>(now - x.timeMs) / static_cast<double>(span);
        return QPointF(in.right() - in.width() * age, in.bottom() - in.height() * x.percent / 100.0);
    };
    p.setRenderHint(QPainter::Antialiasing);
    const BatterySample* last = nullptr;
    int lines = 0;
    for (const BatterySample& s : context_.batteryHistory.Samples()) {
        if (now - s.timeMs > span) continue;
        p.setPen(QPen(GraphColor(s.watts > 0 ? 2 : 0), 2));
        // A longer gap means the PC was off, so the line breaks there.
        if (last && s.timeMs - last->timeMs <= kBreak) {
            p.drawLine(at(*last), at(s));
            ++lines;
        }
        last = &s;
    }
    const QRectF foot(in.left(), in.bottom() + 2, in.width(), 20);
    DrawText(p, foot, range_->currentText() + QStringLiteral(" ago"), Pal().muted, Qt::AlignLeft | Qt::AlignVCenter, Face::Small);
    DrawText(p, foot, QStringLiteral("Now"), Pal().muted, Qt::AlignRight | Qt::AlignVCenter, Face::Small);
    if (lines == 0) DrawText(p, in, QStringLiteral("The history fills in while Taskwatch runs."), Pal().muted, Qt::AlignCenter, Face::Unit);
}

}  // namespace

Page* MakeBatteryPage(Context& context) { return new BatteryPage(context); }

}  // namespace tw
