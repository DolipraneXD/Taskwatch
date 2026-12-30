#include "events.h"
#include "listpage.h"

#include <QComboBox>
#include <QDateTime>
#include <QFileDialog>
#include <QLocale>
#include <QPlainTextEdit>
#include <QSaveFile>

#include <set>

namespace tw {
namespace {

// Crashes and problems from the systemd journal, each with an explanation in plain words.
class EventsPage : public ListPage {
public:
    explicit EventsPage(Context& c)
        : ListPage(c, {{QStringLiteral("Time"), 160}, {QStringLiteral("Type"), 170}, {QStringLiteral("Source"), 200}, {QStringLiteral("What happened"), 200}}) {
        AddFilterBox(QStringLiteral("Filter by text"));
        range_ = new QComboBox(this);
        const std::pair<QString, int> ranges[] = {{QStringLiteral("Last 24 hours"), 1}, {QStringLiteral("Last 7 days"), 7}, {QStringLiteral("Last 30 days"), 30}, {QStringLiteral("Last 90 days"), 90}, {QStringLiteral("Everything in the logs"), 0}};
        for (const auto& [text, days] : ranges) range_->addItem(text, days);
        range_->setCurrentIndex(1);
        range_->setAccessibleName(QStringLiteral("Time range"));
        type_ = new QComboBox(this);
        type_->setMinimumWidth(180);
        type_->setAccessibleName(QStringLiteral("Type of event"));
        bar_->addWidget(range_);
        bar_->addWidget(type_);
        bar_->addStretch();
        AddButton(bar_, QStringLiteral("Refresh"), this, [this] { Reload(); });
        AddButton(bar_, QStringLiteral("Save report"), this, [this] { SaveReport(); });
        details_ = new QPlainTextEdit(this);
        details_->setReadOnly(true);
        details_->setMaximumHeight(170);
        details_->setAccessibleName(QStringLiteral("Details of the selected event"));
        column_->insertWidget(2, details_);
        table_->SortBy(0, Qt::DescendingOrder);
        connect(range_, &QComboBox::currentIndexChanged, this, &EventsPage::Reload);
        connect(type_, &QComboBox::currentIndexChanged, this, &EventsPage::Show);
        connect(table_, &Table::SelectionMoved, this, &EventsPage::ShowDetails);
    }
    QString Title() const override { return QStringLiteral("Crashes & events"); }
    // The journal is far too slow to read with every sample.
    void OnTick() override {}
    // The last list is still good for a minute.
    void OnShown() override {
        if (Older(60000)) Reload();
    }

private:
    // Reads the journal for the chosen range.
    void Reload() {
        const int days = range_->currentData().toInt();
        table_->SetEmptyText(QStringLiteral("Reading the journal…"));
        Load([days] { return ReadEvents(days); }, [this, days](const EventList& l) {
            // The range changed while this one was read.
            if (days != range_->currentData().toInt()) return Reload();
            list_ = l;
            FillTypes();
            Show();
        });
    }
    // Offers only the types that occur, and keeps the user's choice if it still exists.
    void FillTypes() {
        const QString before = type_->currentText();
        std::set<QString> kinds;
        for (const Event& e : list_.events) kinds.insert(e.kind);
        const QSignalBlocker quiet(type_);
        type_->clear();
        type_->addItem(QStringLiteral("All types"));
        for (const QString& k : kinds) type_->addItem(k);
        type_->setCurrentIndex(std::max(0, type_->findText(before)));
    }
    bool InType(const Event& e) const { return type_->currentIndex() <= 0 || e.kind == type_->currentText(); }
    // Fills the table with the chosen type.
    void Show() {
        std::vector<Row> rows;
        for (size_t i = 0; i < list_.events.size(); ++i) {
            const Event& e = list_.events[i];
            if (!InType(e)) continue;
            const QString time = QLocale::c().toString(QDateTime::fromMSecsSinceEpoch(e.timeMs), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
            rows.push_back({QString::number(i), {{time, e.timeMs, {}, {}}, {e.kind, {}, {}, {}}, {e.source, {}, {}, {}}, {e.summary, {}, {}, {}}}});
        }
        const size_t shown = rows.size();
        table_->SetEmptyText(list_.error.isEmpty() ? QStringLiteral("No crashes or problems logged in this range.") : list_.error);
        // The keys are positions in the list, so old rows must not be matched with new ones.
        table_->SetRows({});
        table_->SetRows(std::move(rows));
        note_->setText(QStringLiteral("%1 entries%2").arg(shown).arg(list_.cut ? QStringLiteral(" · only the newest 5000 lines of each kind were read") : QString()));
        ShowDetails();
    }
    // The explanation first, then the original message.
    void ShowDetails() {
        const QString key = table_->SelectedKey();
        const size_t i = key.toULongLong();
        const bool valid = !key.isEmpty() && i < list_.events.size();
        details_->setPlainText(valid ? list_.events[i].explanation + QStringLiteral("\n\n") + list_.events[i].details : QStringLiteral("Select an entry to see what it means."));
    }
    // Saves what the filters show, and not the whole list.
    void SaveReport() {
        const QString text = filter_->text().trimmed();
        std::vector<Event> chosen;
        for (const Event& e : list_.events)
            if (InType(e) && (e.kind + e.source + e.summary).contains(text, Qt::CaseInsensitive)) chosen.push_back(e);
        const QString name = QStringLiteral("Taskwatch-crash-report-%1.txt").arg(QLocale::c().toString(QDate::currentDate(), QStringLiteral("yyyyMMdd")));
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save report"), name, QStringLiteral("Text files (*.txt)"));
        if (path.isEmpty()) return;
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(EventReport(chosen).toUtf8()) < 0 || !f.commit()) ShowError(this, QStringLiteral("Couldn't save the report.\n\n") + f.errorString());
    }

    EventList list_;
    QComboBox *range_ = nullptr, *type_ = nullptr;
    QPlainTextEdit* details_ = nullptr;
};

}  // namespace

Page* MakeEventsPage(Context& context) { return new EventsPage(context); }

}  // namespace tw
