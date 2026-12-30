#include "format.h"
#include "page.h"
#include "widgets.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QVBoxLayout>

namespace tw {
namespace {

constexpr double kCardH = 124, kCardGap = 12, kMinCard = 300;

// Green, orange close to the limit, and red above it.
QColor StatusColor(double celsius, double limit) {
    if (celsius >= limit) return {235, 80, 80};
    return celsius >= limit - 10 ? QColor(255, 150, 50) : QColor(60, 200, 120);
}

// The value, the last minute, and the limits of one sensor.
void DrawCard(QPainter& p, const QRectF& r, const TempSensor& s) {
    DrawRoundedPanel(p, r);
    const QRectF in = r.adjusted(14, 10, -14, -8);
    const double limit = WarningLimit(s);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(StatusColor(s.celsius, limit));
    p.drawEllipse(QRectF(in.left(), in.top() + 8, 8, 8));
    DrawText(p, {in.left() + 16, in.top(), in.width() - 84, 24}, s.name, Pal().text, Qt::AlignLeft | Qt::AlignVCenter, Face::Unit);
    DrawValueUnit(p, {in.left(), in.top(), in.width(), 24}, Num(s.celsius), QStringLiteral("°C"), Face::Large, Face::Small, Qt::AlignRight, Pal().text);
    const QRectF graph(in.left(), in.top() + 34, in.width(), 44);
    p.fillRect(graph, Pal().track);
    DrawSeries(p, graph, s.history, std::max(100.0, limit), GraphColor(0), 1.5);
    const QRectF foot(in.left(), in.bottom() - 20, in.width(), 20);
    DrawText(p, foot, QStringLiteral("Min %1°   Max %2°").arg(Num(s.minSeen), Num(s.maxSeen)), Pal().muted, Qt::AlignLeft | Qt::AlignVCenter, Face::Small);
    const QString own = s.warning > 0 || s.critical > 0 ? QString() : QStringLiteral(" (default)");
    DrawText(p, foot, QStringLiteral("Warning %1°%2").arg(Num(limit), own), Pal().muted, Qt::AlignRight | Qt::AlignVCenter, Face::Small);
}

// One card per temperature sensor.
class TempsPage : public Page {
public:
    explicit TempsPage(Context& c) : Page(c) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* bar = new QHBoxLayout;
        AddCheck(bar, QStringLiteral("Warn me when a sensor overheats"), g_settings.tempAlerts, this, [](bool on) {
            g_settings.tempAlerts = on;
            g_settings.Save();
        });
        bar->addStretch();
        layout->addLayout(bar);
        canvas_ = new Canvas([this](QPainter& p, const QRectF& r) { Draw(p, r); });
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidget(canvas_);
        layout->addWidget(scroll);
    }
    QString Title() const override { return QStringLiteral("Temperatures"); }
    bool Framed() const override { return false; }
    // The number of cards decides the height, so the page can scroll.
    void OnTick() override {
        const int rows = (static_cast<int>(sampler_.sensors.size()) + Columns() - 1) / Columns();
        canvas_->setMinimumHeight(static_cast<int>(rows * (kCardH + kCardGap)));
        canvas_->update();
    }

private:
    int Columns() const { return std::max(1, static_cast<int>((canvas_->width() + kCardGap) / (kMinCard + kCardGap))); }
    // As many columns as fit.
    void Draw(QPainter& p, const QRectF& r) const {
        const int columns = Columns();
        const double w = (r.width() + kCardGap) / columns;
        int i = 0;
        for (const TempSensor& s : sampler_.sensors) {
            DrawCard(p, {w * (i % columns), (kCardH + kCardGap) * (i / columns), w - kCardGap, kCardH}, s);
            ++i;
        }
        if (i == 0)
            DrawText(p, r, QStringLiteral("No temperature sensors are reported to Linux on this PC."), Pal().muted, Qt::AlignCenter, Face::Unit);
    }
    Canvas* canvas_;
};

}  // namespace

Page* MakeTempsPage(Context& context) { return new TempsPage(context); }

}  // namespace tw
