#include "listpage.h"
#include "systemd.h"

#include <QMenu>

namespace tw {
namespace {

constexpr qint64 kRefreshMs = 5000;
const QString kStart = QStringLiteral("StartUnit"), kStop = QStringLiteral("StopUnit"), kRestart = QStringLiteral("RestartUnit");

// The system's services from systemd.
class ServicesPage : public ListPage {
public:
    explicit ServicesPage(Context& c)
        : ListPage(c, {{QStringLiteral("Name"), 240}, {QStringLiteral("Description"), 380}, {QStringLiteral("PID"), 80, true}, {QStringLiteral("Status"), 100}, {QStringLiteral("Startup type"), 160}}) {
        AddFilterBox(QStringLiteral("Filter by name, description or PID"));
        bar_->addStretch();
        start_ = AddButton(bar_, QStringLiteral("Start"), this, [this] { Change(kStart); });
        stop_ = AddButton(bar_, QStringLiteral("Stop"), this, [this] { Change(kStop); });
        restart_ = AddButton(bar_, QStringLiteral("Restart"), this, [this] { Change(kRestart); });
        table_->SortBy(0, Qt::AscendingOrder);
        table_->SetEmptyText(QStringLiteral("Reading services…"));
        connect(table_, &Table::SelectionMoved, this, &ServicesPage::UpdateButtons);
        connect(table_, &Table::MenuRequested, this, &ServicesPage::Menu);
        UpdateButtons();
    }
    QString Title() const override { return QStringLiteral("Services"); }
    // Services change rarely, so every few seconds is enough.
    void OnTick() override {
        if (Older(kRefreshMs)) Load(ReadServices, [this](const Listing<Service>& l) { Show(l); });
    }

private:
    // The selected service, or null.
    const Service* Selected() const {
        const QString key = table_->SelectedKey();
        const auto it = std::find_if(list_.items.begin(), list_.items.end(), [&](const Service& s) { return s.unit == key; });
        return key.isEmpty() || it == list_.items.end() ? nullptr : &*it;
    }
    // Fills the table and keeps the selection.
    void Show(const Listing<Service>& l) {
        list_ = l;
        std::vector<Row> rows;
        int running = 0, failed = 0;
        for (const Service& s : l.items) {
            running += s.running;
            failed += s.failed;
            const QColor color = s.failed ? QColor(255, 120, 60) : s.running ? QColor() : Pal().muted;
            rows.push_back({s.unit, {{s.unit, {}, {}, {}}, {s.description, {}, {}, {}}, {s.pid > 0 ? QString::number(s.pid) : QString(), s.pid, {}, {}}, {s.status, {}, color, {}}, {s.startup, {}, {}, {}}}});
        }
        table_->SetEmptyText(l.error.isEmpty() ? QStringLiteral("No service matches.") : l.error);
        table_->SetRows(std::move(rows));
        note_->setText(QStringLiteral("%1 services · %2 running · %3 failed").arg(l.items.size()).arg(running).arg(failed));
        UpdateButtons();
    }
    // Only actions that make sense for the service are offered.
    void UpdateButtons() {
        const Service* s = Selected();
        start_->setEnabled(s && !s->running);
        stop_->setEnabled(s && s->running);
        restart_->setEnabled(s && s->running);
    }
    // Names everything that stops along with the service.
    static QString Question(const QString& verb, const QString& unit) {
        QString text = verb == kStop ? QStringLiteral("Stop %1? Programs that use it may stop working.") : QStringLiteral("Restart %1? It stops for a moment.");
        text = text.arg(unit);
        if (EndsSession(unit)) text += QStringLiteral("\n\nThis ends your session. Unsaved work in every open program is lost.");
        const QStringList others = RunningDependents(unit);
        if (!others.isEmpty()) text += QStringLiteral("\n\nThese running services stop with it: ") + others.join(QStringLiteral(", "));
        return text;
    }
    // Runs on another thread, because the system may wait for the user's password.
    void Change(const QString& verb) {
        const Service* s = Selected();
        if (!s) return;
        const QString unit = s->unit;
        if (verb != kStart && !Confirm(this, QStringLiteral("Services"), Question(verb, unit))) return;
        note_->setText(QStringLiteral("Waiting for the system…"));
        RunAsync(this, [verb, unit] { return ChangeService(verb, unit); }, [this, unit](const QString& error) {
            if (!error.isEmpty()) ShowError(this, QStringLiteral("Couldn't change %1.\n\n%2").arg(unit, error));
            Expire();
        });
    }
    // The menu of one service.
    void Menu(const QPoint& at) {
        const Service* s = Selected();
        if (!s) return;
        QMenu menu(this);
        menu.addAction(QStringLiteral("Start"), this, [this] { Change(kStart); })->setEnabled(!s->running);
        menu.addAction(QStringLiteral("Stop"), this, [this] { Change(kStop); })->setEnabled(s->running);
        menu.addAction(QStringLiteral("Restart"), this, [this] { Change(kRestart); })->setEnabled(s->running);
        menu.addSeparator();
        menu.addAction(QStringLiteral("Copy name"), this, [name = s->unit] { CopyText(name); });
        menu.exec(at);
    }

    Listing<Service> list_;
    QPushButton *start_ = nullptr, *stop_ = nullptr, *restart_ = nullptr;
};

}  // namespace

Page* MakeServicesPage(Context& context) { return new ServicesPage(context); }

}  // namespace tw
