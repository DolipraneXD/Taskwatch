#include "listpage.h"
#include "startup.h"
#include "systemd.h"

#include <QMenu>
#include <QStandardPaths>

namespace tw {
namespace {

// What starts at login: programs from autostart folders, and the user's own systemd services.
struct Entry {
    StartupItem item;
    // Empty for autostart programs.
    QString unit;
    QString Key() const { return unit.isEmpty() ? item.id : unit; }
};

QString UserFolder() { return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + QStringLiteral("/autostart"); }

// Where distributions and programs put their entries. The variable can name several places.
QStringList SystemFolders() {
    QStringList out;
    for (const QString& dir : qEnvironmentVariable("XDG_CONFIG_DIRS", QStringLiteral("/etc/xdg")).split(QLatin1Char(':'), Qt::SkipEmptyParts))
        out << dir + QStringLiteral("/autostart");
    return out;
}

// Programs first, then services.
std::vector<Entry> ReadEntries() {
    std::vector<Entry> out;
    const QStringList desktops = qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(QLatin1Char(':'), Qt::SkipEmptyParts);
    for (StartupItem& i : ReadStartupItems(UserFolder(), SystemFolders(), desktops)) out.push_back({std::move(i), {}});
    for (const Service& s : ReadUserStartupServices().items) {
        Entry e;
        e.unit = s.unit;
        e.item.name = s.unit;
        e.item.enabled = s.startup == QLatin1String("enabled");
        out.push_back(std::move(e));
    }
    return out;
}

class StartupPage : public ListPage {
public:
    explicit StartupPage(Context& c)
        : ListPage(c, {{QStringLiteral("Name"), 300}, {QStringLiteral("Status"), 170}, {QStringLiteral("Location"), 200}, {QStringLiteral("Command"), 200}}) {
        AddFilterBox(QStringLiteral("Filter by name or command"));
        bar_->addStretch();
        toggle_ = AddButton(bar_, QStringLiteral("Disable"), this, [this] { Toggle(); });
        table_->SortBy(0, Qt::AscendingOrder);
        table_->SetEmptyText(QStringLiteral("Nothing starts at login."));
        note_->setText(QStringLiteral("A change here applies to your account only, from the next login."));
        connect(table_, &Table::SelectionMoved, this, &StartupPage::UpdateButton);
        connect(table_, &Table::MenuRequested, this, &StartupPage::Menu);
        UpdateButton();
    }
    QString Title() const override { return QStringLiteral("Startup"); }
    // Nothing here changes with a sample.
    void OnTick() override {}
    // Reads again each time, as programs add themselves at any moment.
    void OnShown() override {
        Load(ReadEntries, [this](const std::vector<Entry>& e) { Show(e); });
    }

private:
    // The selected entry, or null.
    const Entry* Selected() const {
        const QString key = table_->SelectedKey();
        const auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.Key() == key; });
        return key.isEmpty() || it == entries_.end() ? nullptr : &*it;
    }
    // Where the entry comes from, in the user's words.
    static QString Location(const Entry& e) {
        if (!e.unit.isEmpty()) return QStringLiteral("Your systemd services");
        return e.item.systemWide ? QStringLiteral("All users") : QStringLiteral("Your autostart folder");
    }
    // An entry can be on and still be meant for another desktop.
    static QString Status(const StartupItem& i) {
        if (!i.enabled) return QStringLiteral("Disabled");
        return i.applies ? QStringLiteral("Enabled") : QStringLiteral("Not in this desktop");
    }
    // Fills the table. Entries that won't start are grey.
    void Show(const std::vector<Entry>& entries) {
        entries_ = entries;
        std::vector<Row> rows;
        for (const Entry& e : entries_) {
            const bool on = e.item.enabled && e.item.applies;
            const QString name = e.unit.isEmpty() ? e.item.name : e.unit.chopped(8);
            rows.push_back({e.Key(), {{name, {}, {}, ProgramIcon(e.item.icon.isEmpty() ? name : e.item.icon, {})}, {Status(e.item), {}, on ? QColor() : Pal().muted, {}}, {Location(e), {}, {}, {}}, {e.item.command, {}, {}, {}}}});
        }
        table_->SetRows(std::move(rows));
        UpdateButton();
    }
    // The button says what it will do.
    void UpdateButton() {
        const Entry* e = Selected();
        toggle_->setEnabled(e != nullptr);
        toggle_->setText(e && !e->item.enabled ? QStringLiteral("Enable") : QStringLiteral("Disable"));
    }
    // Reads the list again afterwards, so the page shows what was really saved.
    void Toggle() {
        const Entry* selected = Selected();
        if (!selected) return;
        const Entry e = *selected;
        const auto work = [e] {
            if (!e.unit.isEmpty()) return SetUserServiceEnabled(e.unit, !e.item.enabled);
            return SetStartupEnabled(e.item, UserFolder(), !e.item.enabled) ? QString() : QStringLiteral("The file in your autostart folder can't be written.");
        };
        RunAsync(this, work, [this, name = e.item.name](const QString& error) {
            if (!error.isEmpty()) ShowError(this, QStringLiteral("Couldn't change %1.\n\n%2").arg(name, error));
            OnShown();
        });
    }
    // The menu of one entry.
    void Menu(const QPoint& at) {
        const Entry* e = Selected();
        if (!e) return;
        QMenu menu(this);
        menu.addAction(toggle_->text(), this, [this] { Toggle(); });
        if (e->unit.isEmpty()) {
            menu.addAction(QStringLiteral("Open file location"), this, [path = e->item.source] { OpenLocation(path); });
            menu.addAction(QStringLiteral("Copy command"), this, [command = e->item.command] { CopyText(command); });
        }
        menu.exec(at);
    }

    std::vector<Entry> entries_;
    QPushButton* toggle_ = nullptr;
};

}  // namespace

Page* MakeStartupPage(Context& context) { return new StartupPage(context); }

}  // namespace tw
