#include "format.h"
#include "listpage.h"
#include "systemd.h"

#include <QDateTime>

namespace tw {
namespace {

constexpr qint64 kRefreshMs = 5000;

struct Usage {
    double cpu = 0, memory = 0;
    int processes = 0;
};

// Who is signed in, and how much their programs use.
class UsersPage : public ListPage {
public:
    explicit UsersPage(Context& c)
        : ListPage(c, {{QStringLiteral("User"), 200}, {QStringLiteral("Session"), 90}, {QStringLiteral("Type"), 140}, {QStringLiteral("State"), 110}, {QStringLiteral("Idle"), 110}, {QStringLiteral("CPU"), 80, true}, {QStringLiteral("Memory"), 110, true}, {QStringLiteral("Processes"), 100, true}}) {
        bar_->addStretch();
        signOff_ = AddButton(bar_, QStringLiteral("Sign off"), this, [this] { SignOff(); });
        table_->SortBy(0, Qt::AscendingOrder);
        table_->SetEmptyText(QStringLiteral("No sessions."));
        note_->setText(QStringLiteral("CPU, memory and processes count everything the user runs, in all of their sessions."));
        connect(table_, &Table::SelectionMoved, this, &UsersPage::UpdateButton);
        UpdateButton();
    }
    QString Title() const override { return QStringLiteral("Users"); }
    // The numbers follow every sample, and the list of sessions every few seconds.
    void OnTick() override {
        Show();
        if (Older(kRefreshMs))
            Load(ReadSessions, [this](const Listing<Session>& l) {
                list_ = l;
                if (!l.error.isEmpty()) table_->SetEmptyText(l.error);
                Show();
            });
    }

private:
    // The selected session, or null.
    const Session* Selected() const {
        const QString key = table_->SelectedKey();
        const auto it = std::find_if(list_.items.begin(), list_.items.end(), [&](const Session& s) { return s.id == key; });
        return key.isEmpty() || it == list_.items.end() ? nullptr : &*it;
    }
    // How long nobody has touched the PC; empty while it is in use.
    static QString Idle(const Session& s) {
        const qint64 ms = s.idleSinceMs > 0 ? QDateTime::currentMSecsSinceEpoch() - s.idleSinceMs : 0;
        return ms > 0 ? FormatDuration(static_cast<quint64>(ms)) : QString();
    }
    // Adds up what each user's programs need.
    void Show() {
        std::map<uint, Usage> usage;
        for (const ProcInfo& p : sampler_.Processes()) {
            Usage& u = usage[p.uid];
            u.cpu += p.cpu;
            u.memory += p.memory;
            ++u.processes;
        }
        std::vector<Row> rows;
        for (const Session& s : list_.items) {
            const Usage u = usage[s.uid];
            const QString type = s.remote ? s.type + QStringLiteral(" (remote)") : s.type, state = s.active ? QStringLiteral("Active") : QStringLiteral("Connected");
            rows.push_back({s.id, {{s.user, {}, {}, {}}, {s.id, {}, {}, {}}, {type, {}, {}, {}}, {state, {}, {}, {}}, {Idle(s), s.idleSinceMs, {}, {}}, {Num(u.cpu, 1) + QStringLiteral(" %"), u.cpu, {}, {}}, {FormatBytes(u.memory), u.memory, {}, {}}, {QString::number(u.processes), u.processes, {}, {}}}});
        }
        table_->SetRows(std::move(rows));
        UpdateButton();
    }
    void UpdateButton() { signOff_->setEnabled(Selected() != nullptr); }
    // Names the session, because one user can have several.
    void SignOff() {
        const Session* selected = Selected();
        if (!selected) return;
        const Session s = *selected;
        const QString question = QStringLiteral("Sign off %1 (session %2)?\n\nEvery program in that session is closed and unsaved work is lost.").arg(s.user, s.id);
        if (!Confirm(this, QStringLiteral("Sign off"), question)) return;
        RunAsync(this, [id = s.id] { return EndSession(id); }, [this](const QString& error) {
            if (!error.isEmpty()) ShowError(this, QStringLiteral("Couldn't end the session.\n\n") + error);
            Expire();
        });
    }

    Listing<Session> list_;
    QPushButton* signOff_ = nullptr;
};

}  // namespace

Page* MakeUsersPage(Context& context) { return new UsersPage(context); }

}  // namespace tw
