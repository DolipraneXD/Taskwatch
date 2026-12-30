#include "format.h"
#include "page.h"
#include "widgets.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>

namespace tw {
namespace {

constexpr double kGap = 16, kCoreRow = 50;
const QString kDash = QStringLiteral("—");

// A setting of the first processor's clock control, such as "powersave".
QString ClockSetting(const Roots& roots, const char* file) {
    return ReadText(roots.sys + QStringLiteral("/devices/system/cpu/cpu0/cpufreq/") + QLatin1String(file));
}

// Draws the card, its title and a note at the right, and returns the space that is left.
QRectF CardTitle(QPainter& p, const QRectF& r, const QString& title, const QString& note) {
    DrawRoundedPanel(p, r);
    const QRectF in = r.adjusted(16, 12, -16, -12);
    DrawText(p, {in.left(), in.top(), in.width(), 28}, title, Pal().text, Qt::AlignLeft | Qt::AlignVCenter, Face::Title);
    DrawText(p, {in.left() + 160, in.top(), in.width() - 160, 28}, note, Pal().muted, Qt::AlignRight | Qt::AlignVCenter);
    return in.adjusted(0, 36, 0, 0);
}

// Whole-PC and CPU power, the CPU's clock, and each core's load and clock.
class PowerPage : public Page {
public:
    explicit PowerPage(Context& c) : Page(c) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* bar = new QHBoxLayout;
        bar->addStretch();
        AddButton(bar, QStringLiteral("Power estimate..."), this, [this] { EditEstimate(); });
        layout->addLayout(bar);
        canvas_ = new Canvas([this](QPainter& p, const QRectF& r) { Draw(p, r); });
        layout->addWidget(canvas_, 1);
    }
    QString Title() const override { return QStringLiteral("Power & Freq"); }
    bool Framed() const override { return false; }
    // Everything on this page is painted, so it only has to be painted again.
    void OnTick() override { canvas_->update(); }

private:
    void Draw(QPainter& p, const QRectF& r) const {
        const double rows = std::ceil(static_cast<double>(sampler_.Stats().cores.size()) / 4) * kCoreRow + 64;
        const double top = std::max(230.0, r.height() - kGap - std::min(rows, r.height() * 0.6)), half = (r.width() - kGap) / 2;
        DrawPower(p, {0, 0, half, top});
        DrawClock(p, {half + kGap, 0, half, top});
        DrawCores(p, {0, top + kGap, r.width(), r.height() - top - kGap});
    }
    void DrawPower(QPainter& p, const QRectF& r) const;
    void DrawClock(QPainter& p, const QRectF& r) const;
    void DrawCores(QPainter& p, const QRectF& r) const;
    void EditEstimate();
    Canvas* canvas_;
};

// Says why a value is missing, because the reason is often only a permission.
KeyValues PowerFacts(const Sampler& s) {
    const SystemStats& st = s.Stats();
    const QString missing = st.cpuPowerDenied ? QStringLiteral("Only root can read it") : QStringLiteral("Not reported");
    double gpuW = 0;
    for (const Device& g : s.gpus) gpuW += g.powerW;
    return {{QStringLiteral("CPU package"), st.hasCpuPower ? Num(st.cpuPowerW, 1) + QStringLiteral(" W") : missing},
            {QStringLiteral("CPU energy since start"), st.hasCpuPower ? Num(st.cpuEnergyWh, 2) + QStringLiteral(" Wh") : kDash},
            {QStringLiteral("GPU"), gpuW > 0 ? Num(gpuW, 1) + QStringLiteral(" W") : kDash},
            {QStringLiteral("Power source"), s.battery.onAc ? QStringLiteral("Plugged in") : QStringLiteral("Battery")}};
}

// The whole PC in the gauge, and the known parts beside it.
void PowerPage::DrawPower(QPainter& p, const QRectF& r) const {
    const PowerEstimate pc = EstimatePower(sampler_, g_settings.restOfPcW, g_settings.psuEfficiency);
    const QString source = pc.measured ? QStringLiteral("Measured by the battery") : QStringLiteral("Estimate");
    const QRectF in = CardTitle(p, r, QStringLiteral("Power"), pc.known ? source : QString());
    const double side = std::min(in.height(), in.width() * 0.45);
    const double scale = std::max(100.0, std::ceil(pc.watts / 50) * 50);
    DrawArcGauge(p, {in.left(), in.top(), side, side}, pc.watts / scale * 100, pc.known ? Num(pc.watts) : kDash,
                 pc.known ? QStringLiteral("W") : QString(), QStringLiteral("PC"), Pal().accent);
    DrawKeyValues(p, {in.left() + side + 24, in.top(), in.width() - side - 24, in.height()}, PowerFacts(sampler_), 1);
}

// The average clock with the driver and its mode.
void PowerPage::DrawClock(QPainter& p, const QRectF& r) const {
    const double top = std::max(1000.0, sampler_.Cpu().maxMHz);
    const QString note = ClockSetting(sampler_.Root(), "scaling_driver") + QStringLiteral("  •  ") + ClockSetting(sampler_.Root(), "scaling_governor");
    const QRectF in = CardTitle(p, r, QStringLiteral("CPU Clock"), note);
    DrawGraphPanel(p, in, FormatMHz(sampler_.Stats().cpuMHz), {}, {{QStringLiteral("Average clock"), &sampler_.cpuMHz, GraphColor(0)}}, top, FormatMHz(top));
}

void PowerPage::DrawCores(QPainter& p, const QRectF& r) const {
    const SystemStats& st = sampler_.Stats();
    const QString note = st.coreMHz.empty() ? QStringLiteral("Per-core clock speeds aren't reported on this PC.") : QString();
    const QRectF in = CardTitle(p, r, QStringLiteral("Cores"), note);
    const int count = static_cast<int>(st.cores.size()), fit = std::max(1, static_cast<int>((in.height() + 6) / kCoreRow));
    // As many columns as it takes to show every core.
    const int columns = std::max(4, (count + fit - 1) / fit);
    const double w = (in.width() + 20) / columns;
    for (int i = 0; i < count; ++i) {
        const auto n = static_cast<size_t>(i);
        const QRectF cell(in.left() + w * (i % columns), in.top() + kCoreRow * (i / columns), w - 20, kMeterBarHeight);
        const QString clock = n < st.coreMHz.size() ? FormatMHz(st.coreMHz[n]) : QString();
        DrawMeterBar(p, cell, st.cores[n], QStringLiteral("CPU %1  %2").arg(i).arg(clock), Num(st.cores[n]), QStringLiteral("%"));
    }
}

// Lets the user correct the parts that no sensor measures.
void PowerPage::EditEstimate() {
    QDialog d(this);
    d.setWindowTitle(QStringLiteral("Power estimate"));
    auto* form = new QFormLayout(&d);
    form->addRow(MutedLabel(QStringLiteral("CPU and GPU power are measured. These two figures cover the parts that have no sensor.")));
    auto* rest = new QSpinBox;
    rest->setRange(0, 500);
    rest->setSuffix(QStringLiteral(" W"));
    rest->setValue(g_settings.restOfPcW);
    form->addRow(QStringLiteral("Rest of the PC (30 to 60 W is typical)"), rest);
    auto* efficiency = new QSpinBox;
    efficiency->setRange(50, 99);
    efficiency->setSuffix(QStringLiteral(" %"));
    efficiency->setValue(g_settings.psuEfficiency);
    form->addRow(QStringLiteral("Power supply efficiency (85 to 92 % is typical)"), efficiency);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    if (d.exec() != QDialog::Accepted) return;
    g_settings.restOfPcW = rest->value();
    g_settings.psuEfficiency = efficiency->value();
    g_settings.Save();
    OnTick();
}

}  // namespace

Page* MakePowerPage(Context& context) { return new PowerPage(context); }

}  // namespace tw
