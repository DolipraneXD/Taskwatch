#include "format.h"
#include "page.h"
#include "table.h"
#include "widgets.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QShortcut>
#include <QVBoxLayout>

#include <csignal>
#include <map>

namespace tw {
namespace {

const QString kDash = QStringLiteral("—");
constexpr int kCpuColumn = 4;

// The kernel's letters in plain words.
QString StateText(char state) {
    static const std::map<char, QString> names{
        {'R', QStringLiteral("Running")}, {'S', QStringLiteral("Sleeping")},       {'D', QStringLiteral("Waiting for disk")},
        {'T', QStringLiteral("Paused")},  {'t', QStringLiteral("Being debugged")}, {'Z', QStringLiteral("Ended (zombie)")},
        {'I', QStringLiteral("Idle")}};
    const auto it = names.find(state);
    return it == names.end() ? QString(QLatin1Char(state)) : it->second;
}

// Windows' priority names on Linux's scale, where a lower number runs first.
struct Priority {
    const char* name;
    int nice;
};
constexpr Priority kPriorities[] = {{"High", -10}, {"Above normal", -5}, {"Normal", 0}, {"Below normal", 5}, {"Low", 19}};

// Every running process, as a list or as a tree of parents and children.
class ProcessesPage : public Page {
public:
    explicit ProcessesPage(Context& c);
    QString Title() const override { return QStringLiteral("Processes"); }
    void OnTick() override;
    // Ctrl+F puts the cursor into the filter box.
    void FocusFilter() override { filter_->setFocus(); }

private:
    std::vector<std::pair<const ProcInfo*, int>> TreeOrder() const;
    Row MakeRow(const ProcInfo& p, int depth) const;
    const ProcInfo* Selected() const;
    void Menu(const QPoint& at);
    void End(int signal);
    void Pause(bool resume);
    // Runs an action on the selected process and explains a failure.
    void Change(const std::function<int(const ProcInfo&)>& action, const QString& failure);
    void Details();
    void UpdateButtons();
    Table* table_;
    QLineEdit* filter_;
    QLabel* count_;
    QPushButton* end_;
    QPushButton* details_;
};

ProcessesPage::ProcessesPage(Context& c) : Page(c) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new QHBoxLayout;
    filter_ = AddFilter(bar, QStringLiteral("Filter by name, PID or user  (Ctrl+F)"), this, [this](const QString& t) {
        table_->SetFilter(t);
        UpdateButtons();
    });
    AddCheck(bar, QStringLiteral("Tree view"), g_settings.treeView, this, [this](bool on) {
        g_settings.treeView = on;
        g_settings.Save();
        table_->SetFixedOrder(on);
        OnTick();
    });
    bar->addStretch();
    count_ = MutedLabel({});
    count_->setWordWrap(false);
    bar->addWidget(count_);
    details_ = AddButton(bar, QStringLiteral("Details"), this, [this] { Details(); });
    end_ = AddButton(bar, QStringLiteral("End task"), this, [this] { End(SIGTERM); });
    layout->addLayout(bar);
    table_ = new Table({{QStringLiteral("Name"), 250}, {QStringLiteral("PID"), 70, true}, {QStringLiteral("User"), 100},
                        {QStringLiteral("Status"), 110}, {QStringLiteral("CPU"), 70, true}, {QStringLiteral("GPU"), 70, true},
                        {QStringLiteral("Memory"), 90, true}, {QStringLiteral("Disk"), 90, true},
                        {QStringLiteral("Threads"), 75, true}, {QStringLiteral("Files"), 70, true}}, this);
    table_->SortBy(kCpuColumn, Qt::DescendingOrder);
    table_->SetFixedOrder(g_settings.treeView);
    table_->SetEmptyText(QStringLiteral("No process matches the filter."));
    layout->addWidget(table_);
    connect(table_, &Table::SelectionMoved, this, &ProcessesPage::UpdateButtons);
    connect(table_, &Table::MenuRequested, this, &ProcessesPage::Menu);
    connect(table_, &QTableView::doubleClicked, this, &ProcessesPage::Details);
    auto* del = new QShortcut(QKeySequence::Delete, table_);
    del->setContext(Qt::WidgetShortcut);
    connect(del, &QShortcut::activated, this, [this] { End(SIGTERM); });
    UpdateButtons();
}

// Checks the start time too: the number may belong to a new process by now.
const ProcInfo* ProcessesPage::Selected() const {
    const QStringList key = table_->SelectedKey().split(QLatin1Char('.'));
    const ProcInfo* p = sampler_.Find(key[0].toInt());
    // The key also holds the start time, so a new process with the same pid is not mistaken for this one.
    return p && key.size() == 2 && p->started == key[1].toULongLong() ? p : nullptr;
}

// Parents before their children, each with its depth. The kernel gives orphans a new parent, so every chain ends.
std::vector<std::pair<const ProcInfo*, int>> ProcessesPage::TreeOrder() const {
    std::map<int, std::vector<const ProcInfo*>> children;
    for (const ProcInfo& p : sampler_.Processes()) children[sampler_.Find(p.ppid) ? p.ppid : 0].push_back(&p);
    std::vector<std::pair<const ProcInfo*, int>> out, stack;
    const auto push = [&](int parent, int depth) {
        const auto& list = children[parent];
        for (auto it = list.rbegin(); it != list.rend(); ++it) stack.emplace_back(*it, depth);
    };
    push(0, 0);
    while (!stack.empty()) {
        const auto [p, depth] = stack.back();
        stack.pop_back();
        out.emplace_back(p, depth);
        push(p->pid, depth + 1);
    }
    return out;
}

// One line of the table. Values that Linux hides are shown as a dash.
Row ProcessesPage::MakeRow(const ProcInfo& p, int depth) const {
    const QString indent(depth * 4, QLatin1Char(' '));
    return {QStringLiteral("%1.%2").arg(p.pid).arg(p.started),
            {{indent + p.name, p.name.toLower(), {}, ProgramIcon(p.name, p.path)},
             {QString::number(p.pid), p.pid, {}, {}},
             {p.user, {}, {}, {}},
             {StateText(p.state), {}, {}, {}},
             {Num(p.cpu, 1) + QStringLiteral(" %"), p.cpu, p.cpu >= 25 ? LoadColor(p.cpu) : QColor(), {}},
             {Num(p.gpu, 1) + QStringLiteral(" %"), p.gpu, {}, {}},
             {FormatBytes(p.memory), p.memory, {}, {}},
             {p.io ? FormatBytes(*p.io, true) : kDash, p.io.value_or(-1), {}, {}},
             {QString::number(p.threads), p.threads, {}, {}},
             {p.handles ? QString::number(*p.handles) : kDash, p.handles.value_or(-1), {}, {}}}};
}

// Either a tree or a sorted list.
void ProcessesPage::OnTick() {
    std::vector<Row> rows;
    if (g_settings.treeView)
        for (const auto& [p, depth] : TreeOrder()) rows.push_back(MakeRow(*p, depth));
    else
        for (const ProcInfo& p : sampler_.Processes()) rows.push_back(MakeRow(p, 0));
    table_->SetRows(std::move(rows));
    UpdateButtons();
}

// The buttons need a selected process.
void ProcessesPage::UpdateButtons() {
    const bool any = !table_->SelectedKey().isEmpty();
    end_->setEnabled(any);
    details_->setEnabled(any);
    count_->setText(QStringLiteral("%1 shown").arg(table_->VisibleRows()));
}

// Runs an action on the selected process and explains a failure.
void ProcessesPage::Change(const std::function<int(const ProcInfo&)>& action, const QString& failure) {
    const ProcInfo* selected = Selected();
    if (!selected) return;
    // The dialogs let new samples in, so work on a copy.
    const ProcInfo p = *selected;
    if (const int err = action(p)) ShowError(this, failure.arg(p.name) + QStringLiteral("\n\n") + ErrorText(err));
}

// Ends the selected process after a question.
void ProcessesPage::End(int signal) {
    if (const ProcInfo* p = Selected()) EndProcess(this, *p, signal);
}

// A paused program keeps its memory but gets no processor time.
void ProcessesPage::Pause(bool resume) {
    const auto pause = [this, resume](const ProcInfo& p) {
        const QString question = QStringLiteral("Pause %1? It stops responding until you resume it.").arg(p.name);
        if (!resume && (IsCriticalProcess(p) || !Confirm(this, QStringLiteral("Pause"), question))) return 0;
        return SignalProcess(p.pid, p.started, resume ? SIGCONT : SIGSTOP);
    };
    Change(pause, QStringLiteral("Couldn't pause or resume %1."));
}

// Opens the window with everything about the process.
void ProcessesPage::Details() {
    if (const ProcInfo* p = Selected()) ShowProcessDetails(this, sampler_, *p);
}

// The menu of one process.
void ProcessesPage::Menu(const QPoint& at) {
    const ProcInfo* selected = Selected();
    if (!selected) return;
    const ProcInfo p = *selected;
    QMenu menu(this);
    menu.addAction(QStringLiteral("Details"), this, &ProcessesPage::Details);
    menu.addSeparator();
    menu.addAction(QStringLiteral("End task"), this, [this] { End(SIGTERM); });
    menu.addAction(QStringLiteral("Force to quit"), this, [this] { End(SIGKILL); });
    const bool paused = p.state == 'T';
    menu.addAction(paused ? QStringLiteral("Resume") : QStringLiteral("Pause"), this, [this, paused] { Pause(paused); });
    QMenu* priority = menu.addMenu(QStringLiteral("Priority"));
    for (const Priority& level : kPriorities) {
        QAction* a = priority->addAction(QLatin1String(level.name), this, [this, nice = level.nice] {
            Change([nice](const ProcInfo& q) { return SetNice(q.pid, q.started, nice); }, QStringLiteral("Couldn't change the priority of %1."));
        });
        a->setCheckable(true);
        a->setChecked(level.nice == p.nice);
    }
    menu.addSeparator();
    menu.addAction(QStringLiteral("Open file location"), this, [p] { OpenLocation(p.path); })->setEnabled(!p.path.isEmpty());
    menu.addAction(QStringLiteral("Copy command line"), this, [p] { CopyText(p.command); });
    menu.exec(at);
}

}  // namespace

// Used by every page that can end a program, so they all follow the same rules.
void EndProcess(QWidget* owner, ProcInfo p, int signal) {
    if (IsCriticalProcess(p)) {
        ShowError(owner, QStringLiteral("%1 is critical to Linux or to your session and can't be ended here.").arg(p.name));
        return;
    }
    const QString how = signal == SIGKILL ? QStringLiteral("It gets no chance to save anything.")
                                          : QStringLiteral("It is asked to close. Unsaved work may be lost.");
    if (!Confirm(owner, QStringLiteral("End task"), QStringLiteral("End %1 (PID %2)?\n\n%3").arg(p.name).arg(p.pid).arg(how))) return;
    if (const int err = SignalProcess(p.pid, p.started, signal))
        ShowError(owner, QStringLiteral("Couldn't end %1.\n\n%2").arg(p.name, ErrorText(err)));
}

Page* MakeProcessesPage(Context& context) { return new ProcessesPage(context); }

}  // namespace tw
