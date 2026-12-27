#include "listpage.h"

#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLocale>

namespace tw {
namespace {

// Edits a copy of the rule and returns it, or nothing when the user cancels.
std::optional<AlertRule> EditRule(QWidget* owner, AlertRule rule) {
    QDialog dialog(owner);
    dialog.setWindowTitle(QStringLiteral("Alert rule"));
    auto* form = new QFormLayout(&dialog);
    auto* metric = new QComboBox;
    for (int i = 0; i < static_cast<int>(AlertMetric::Count); ++i) metric->addItem(MetricName(static_cast<AlertMetric>(i)));
    auto* app = new QLineEdit(rule.app);
    app->setPlaceholderText(QStringLiteral("Any program"));
    auto* limit = new QDoubleSpinBox;
    limit->setRange(0, 10000000);
    limit->setDecimals(0);
    limit->setValue(rule.threshold);
    auto* seconds = new QSpinBox;
    seconds->setRange(1, 3600);
    seconds->setValue(rule.seconds);
    seconds->setSuffix(QStringLiteral(" seconds"));
    const auto adapt = [=](int i) {
        const auto m = static_cast<AlertMetric>(i);
        limit->setSuffix(QLatin1Char(' ') + MetricUnit(m));
        app->setEnabled(IsAppMetric(m));
    };
    QObject::connect(metric, &QComboBox::currentIndexChanged, &dialog, adapt);
    metric->setCurrentIndex(static_cast<int>(rule.metric));
    adapt(metric->currentIndex());
    form->addRow(QStringLiteral("When"), metric);
    form->addRow(QStringLiteral("of program"), app);
    form->addRow(QStringLiteral("is above"), limit);
    form->addRow(QStringLiteral("for at least"), seconds);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted) return std::nullopt;
    AlertRule out;
    out.enabled = rule.enabled;
    out.metric = static_cast<AlertMetric>(metric->currentIndex());
    out.threshold = limit->value();
    out.seconds = seconds->value();
    if (IsAppMetric(out.metric)) out.app = app->text().trimmed();
    return out;
}

// The rules at the top and what they caught below.
class AlertsPage : public ListPage {
public:
    explicit AlertsPage(Context& c) : ListPage(c, {{QStringLiteral("Rule"), 560}, {QStringLiteral("State"), 160}}) {
        AddButton(bar_, QStringLiteral("Add rule"), this, [this] { Add(); });
        edit_ = AddButton(bar_, QStringLiteral("Edit"), this, [this] { Edit(); });
        toggle_ = AddButton(bar_, QStringLiteral("Turn off"), this, [this] { Toggle(); });
        remove_ = AddButton(bar_, QStringLiteral("Remove"), this, [this] { Remove(); });
        bar_->addStretch();
        AddButton(bar_, QStringLiteral("Clear history"), this, [this] {
            context_.alerts.ClearHistory();
            Show();
        });
        table_->SetEmptyText(QStringLiteral("No rules yet. Add one, such as CPU usage above 90 % for 30 seconds."));
        table_->SetFixedOrder(true);
        history_ = new Table({{QStringLiteral("Time"), 160}, {QStringLiteral("Alert"), 420}, {QStringLiteral("Details"), 200}}, this);
        history_->SetEmptyText(QStringLiteral("Nothing has happened yet."));
        history_->SortBy(0, Qt::DescendingOrder);
        column_->insertWidget(2, history_, 2);
        note_->setText(QStringLiteral("Taskwatch checks the rules while it runs, also from the tray. A rule stays quiet for 10 minutes after it fired."));
        connect(table_, &Table::SelectionMoved, this, &AlertsPage::UpdateButtons);
        connect(table_, &Table::doubleClicked, this, &AlertsPage::Edit);
    }
    QString Title() const override { return QStringLiteral("Alerts"); }
    // A rule's state can change with every sample.
    void OnTick() override { Show(); }

private:
    // The selected rule's position, or -1.
    int Selected() const {
        const QString key = table_->SelectedKey();
        const int i = key.isEmpty() ? -1 : key.toInt();
        return i < static_cast<int>(context_.alerts.Rules().size()) ? i : -1;
    }
    // What the rule is doing now.
    static QString State(const AlertRule& r) {
        if (!r.enabled) return QStringLiteral("Off");
        return r.fired ? QStringLiteral("Above the limit") : QStringLiteral("Watching");
    }
    // Fills both tables from the alert book.
    void Show() {
        std::vector<Row> rules, events;
        for (const AlertRule& r : context_.alerts.Rules())
            rules.push_back({QString::number(rules.size()), {{RuleText(r), {}, r.enabled ? QColor() : Pal().muted, {}}, {State(r), {}, r.fired ? QColor(255, 150, 50) : QColor(), {}}}});
        for (const AlertEvent& e : context_.alerts.History()) {
            const QString time = QLocale::c().toString(QDateTime::fromMSecsSinceEpoch(e.timeMs), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
            events.push_back({QString::number(events.size()), {{time, e.timeMs, {}, {}}, {e.title, {}, {}, {}}, {e.text, {}, {}, {}}}});
        }
        table_->SetRows(std::move(rules));
        history_->SetRows(std::move(events));
        UpdateButtons();
    }
    // The buttons need a selected rule.
    void UpdateButtons() {
        const int i = Selected();
        for (QPushButton* b : {edit_, toggle_, remove_}) b->setEnabled(i >= 0);
        const bool off = i >= 0 && !context_.alerts.Rules()[static_cast<size_t>(i)].enabled;
        toggle_->setText(off ? QStringLiteral("Turn on") : QStringLiteral("Turn off"));
    }
    // Writes the rules and shows the result.
    void Save(std::vector<AlertRule> rules) {
        context_.alerts.SetRules(std::move(rules));
        Show();
    }
    // New rules go to the end of the list.
    void Add() {
        const auto r = EditRule(this, {});
        if (!r) return;
        auto rules = context_.alerts.Rules();
        rules.push_back(*r);
        Save(std::move(rules));
    }
    // Also reached with a double click.
    void Edit() {
        const int i = Selected();
        if (i < 0) return;
        const auto r = EditRule(this, context_.alerts.Rules()[static_cast<size_t>(i)]);
        if (!r) return;
        auto rules = context_.alerts.Rules();
        rules[static_cast<size_t>(i)] = *r;
        Save(std::move(rules));
    }
    // A rule that is off keeps its settings.
    void Toggle() {
        auto rules = context_.alerts.Rules();
        AlertRule& r = rules.at(static_cast<size_t>(Selected()));
        r.enabled = !r.enabled;
        Save(std::move(rules));
    }
    // Goes without a question, because a rule is made again in seconds.
    void Remove() {
        auto rules = context_.alerts.Rules();
        rules.erase(rules.begin() + Selected());
        Save(std::move(rules));
    }

    Table* history_;
    QPushButton *edit_ = nullptr, *toggle_ = nullptr, *remove_ = nullptr;
};

}  // namespace

Page* MakeAlertsPage(Context& context) { return new AlertsPage(context); }

}  // namespace tw
