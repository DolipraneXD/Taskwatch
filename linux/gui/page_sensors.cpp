#include "format.h"
#include "page.h"
#include "table.h"
#include "widgets.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include <map>

namespace tw {
namespace {

// Each unit has the number of decimals that suits its usual size.
QString ValueText(double v, const QString& unit) {
    static const std::map<QString, int> decimals{{QStringLiteral("MHz"), 0}, {QStringLiteral("RPM"), 0}, {QStringLiteral("MB"), 0}, {QStringLiteral("V"), 3}};
    const auto it = decimals.find(unit);
    return Num(v, it == decimals.end() ? 1 : it->second) + QLatin1Char(' ') + unit;
}

// Every reading the machine offers, with its lowest, highest and average value.
class SensorsPage : public Page {
public:
    explicit SensorsPage(Context& c) : Page(c) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* bar = new QHBoxLayout;
        filter_ = AddFilter(bar, QStringLiteral("Filter by device or sensor  (Ctrl+F)"), this, [this](const QString& t) { table_->SetFilter(t); });
        bar->addStretch();
        AddButton(bar, QStringLiteral("Reset min / max"), this, [this] {
            context_.sensorStats.Reset();
            context_.sensorStats.Add(AllReadings(sampler_));
            OnTick();
        });
        layout->addLayout(bar);
        table_ = new Table({{QStringLiteral("Device"), 230}, {QStringLiteral("Sensor"), 210}, {QStringLiteral("Current"), 110, true},
                            {QStringLiteral("Min"), 110, true}, {QStringLiteral("Max"), 110, true}, {QStringLiteral("Average"), 110, true}}, this);
        table_->SetFixedOrder(true);
        table_->SetEmptyText(QStringLiteral("No sensor matches the filter."));
        layout->addWidget(table_);
    }
    QString Title() const override { return QStringLiteral("Sensors"); }
    // Ctrl+F puts the cursor into the filter box.
    void FocusFilter() override { filter_->setFocus(); }
    // Now, lowest, highest and average since the start or the last reset.
    void OnTick() override {
        std::vector<Row> rows;
        for (const SensorStats::Entry& e : context_.sensorStats.Entries()) {
            Row row{e.now.key, {{e.now.device, {}, Pal().muted, {}}, {e.now.name, {}, {}, {}}}};
            for (const double v : {e.now.value, e.min, e.max, e.Average()}) row.cells.push_back({ValueText(v, e.now.unit), v, {}, {}});
            rows.push_back(std::move(row));
        }
        table_->SetRows(std::move(rows));
    }

private:
    QLineEdit* filter_;
    Table* table_;
};

}  // namespace

Page* MakeSensorsPage(Context& context) { return new SensorsPage(context); }

}  // namespace tw
