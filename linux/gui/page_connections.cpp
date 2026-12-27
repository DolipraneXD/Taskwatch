#include "connections.h"
#include "listpage.h"

#include <QComboBox>
#include <QMenu>

#include <csignal>

namespace tw {
namespace {

enum Scope { ScopeAll, ScopeConnected, ScopeListening, ScopePublic, ScopeUdp };

// Whether a connection belongs to the choice in the box.
bool InScope(const Connection& c, int scope) {
    switch (scope) {
        case ScopeConnected: return c.connected;
        case ScopeListening: return c.listening;
        case ScopePublic: return c.publicListener;
        case ScopeUdp: return c.udp;
        default: return true;
    }
}

QString Port(int port) { return port > 0 ? QString::number(port) : QString(); }

// All of this together identifies a socket. Closed ones share the number 0.
QString KeyOf(const Connection& c) {
    return QStringLiteral("%1 %2:%3 %4:%5 %6").arg(c.protocol, c.local).arg(c.localPort).arg(c.remote).arg(c.remotePort).arg(c.inode);
}

// For sockets without a process in the list. Once a connection is closing, the kernel keeps it without an owner.
QString OwnerText(const Connection& c) {
    if (!c.process.isEmpty()) return c.process;
    return c.inode == 0 ? QStringLiteral("None (closing)") : QStringLiteral("Another user's process");
}

// Every open socket, the program behind it, and who can reach it.
class ConnectionsPage : public ListPage {
public:
    explicit ConnectionsPage(Context& c)
        : ListPage(c, {{QStringLiteral("Process"), 180}, {QStringLiteral("PID"), 80, true}, {QStringLiteral("Protocol"), 74}, {QStringLiteral("Local address"), 140}, {QStringLiteral("Local port"), 86, true}, {QStringLiteral("Remote address"), 140}, {QStringLiteral("Remote port"), 100, true}, {QStringLiteral("State"), 96}, {QStringLiteral("Exposure"), 100}}) {
        AddFilterBox(QStringLiteral("Filter by process, address, port or state"));
        scope_ = new QComboBox(this);
        scope_->addItems({QStringLiteral("All connections"), QStringLiteral("Connected"), QStringLiteral("Listening"), QStringLiteral("Public listeners"), QStringLiteral("UDP endpoints")});
        scope_->setAccessibleName(QStringLiteral("Which connections to show"));
        bar_->addWidget(scope_);
        bar_->addStretch();
        end_ = AddButton(bar_, QStringLiteral("End process"), this, [this] { End(); });
        table_->SortBy(0, Qt::AscendingOrder);
        table_->SetEmptyText(QStringLiteral("No connections."));
        connect(scope_, &QComboBox::currentIndexChanged, this, &ConnectionsPage::Show);
        connect(table_, &Table::SelectionMoved, this, &ConnectionsPage::UpdateButton);
        connect(table_, &Table::MenuRequested, this, &ConnectionsPage::Menu);
        UpdateButton();
    }
    QString Title() const override { return QStringLiteral("Connections"); }
    // A read that is still running is not started twice.
    void OnTick() override {
        Load([roots = sampler_.Root()] { return ReadConnections(roots); }, [this](const std::vector<Connection>& c) {
            all_ = c;
            Show();
        });
    }

private:
    // Applies the choice in the box to the last list.
    void Show() {
        std::vector<Row> rows;
        for (const Connection& c : all_) {
            if (!InScope(c, scope_->currentIndex())) continue;
            const ProcInfo* p = sampler_.Find(c.pid);
            const QString name = p ? p->name : OwnerText(c);
            const QColor nameColor = c.pid > 0 ? QColor() : Pal().muted, exposure = c.publicListener ? QColor(255, 150, 50) : QColor();
            rows.push_back({KeyOf(c), {{name, {}, nameColor, ProgramIcon(name, p ? p->path : QString())}, {Port(c.pid), c.pid, {}, {}}, {c.protocol, {}, {}, {}}, {c.local, {}, {}, {}}, {Port(c.localPort), c.localPort, {}, {}}, {c.remote, {}, {}, {}}, {Port(c.remotePort), c.remotePort, {}, {}}, {c.state, {}, {}, {}}, {c.exposure, {}, exposure, {}}}});
        }
        table_->SetRows(std::move(rows));
        const auto count = [&](bool Connection::*flag) { return std::count_if(all_.begin(), all_.end(), [&](const Connection& c) { return c.*flag; }); };
        note_->setText(QStringLiteral("%1 established · %2 listening · %3 reachable from other networks")
                           .arg(count(&Connection::connected)).arg(count(&Connection::listening)).arg(count(&Connection::publicListener)));
        UpdateButton();
    }
    // The process behind the selected connection, or null.
    const ProcInfo* Selected() const {
        const QString key = table_->SelectedKey();
        const auto it = std::find_if(all_.begin(), all_.end(), [&](const Connection& c) { return KeyOf(c) == key; });
        return key.isEmpty() || it == all_.end() ? nullptr : sampler_.Find(it->pid);
    }
    void UpdateButton() { end_->setEnabled(Selected() != nullptr); }
    // Ends the program and not only the connection.
    void End() {
        if (const ProcInfo* p = Selected()) EndProcess(this, *p, SIGTERM);
    }
    // The menu of one connection.
    void Menu(const QPoint& at) {
        QMenu menu(this);
        const ProcInfo* p = Selected();
        menu.addAction(QStringLiteral("End process"), this, [this] { End(); })->setEnabled(p != nullptr);
        if (p && !p->path.isEmpty()) menu.addAction(QStringLiteral("Open file location"), this, [path = p->path] { OpenLocation(path); });
        menu.addAction(QStringLiteral("Copy row"), this, [text = table_->SelectedText()] { CopyText(text); });
        menu.exec(at);
    }

    std::vector<Connection> all_;
    QComboBox* scope_ = nullptr;
    QPushButton* end_ = nullptr;
};

}  // namespace

Page* MakeConnectionsPage(Context& context) { return new ConnectionsPage(context); }

}  // namespace tw
