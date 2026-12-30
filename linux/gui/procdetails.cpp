#include "format.h"
#include "page.h"
#include "widgets.h"

#include <QDateTime>
#include <QDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QVBoxLayout>

namespace tw {
namespace {

// The systemd unit or container the process belongs to.
QString ControlGroup(const Sampler& s, int pid) {
    const QByteArray text = ReadBytes(s.Root().proc + QStringLiteral("/%1/cgroup").arg(pid)).trimmed();
    return QString::fromUtf8(text.mid(text.lastIndexOf(':') + 1)).section(QLatin1Char('/'), -1);
}

QString OrDash(const QString& s) { return s.isEmpty() ? QStringLiteral("—") : s; }

// Everything Linux tells about the process, in the order people look for it.
KeyValues Facts(const Sampler& s, const ProcInfo& p) {
    const ProcInfo* parent = s.Find(p.ppid);
    const QDateTime started = QDateTime::fromMSecsSinceEpoch(StartTimeMs(s.Root(), p.started));
    return {{QStringLiteral("PID"), QString::number(p.pid)},
            {QStringLiteral("Parent"), parent ? QStringLiteral("%1 (PID %2)").arg(parent->name).arg(p.ppid) : QStringLiteral("None")},
            {QStringLiteral("User"), p.user},
            {QStringLiteral("Started"), QLocale::c().toString(started, QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
            {QStringLiteral("Program file"), OrDash(p.path)},
            {QStringLiteral("Command line"), p.command},
            {QStringLiteral("Unit"), OrDash(ControlGroup(s, p.pid))},
            {QStringLiteral("CPU"), Num(p.cpu, 1) + QStringLiteral(" %")},
            {QStringLiteral("Memory"), FormatBytes(p.memory)},
            {QStringLiteral("Threads"), QString::number(p.threads)},
            {QStringLiteral("Open files"), p.handles ? QString::number(*p.handles) : QStringLiteral("Not visible to you")},
            {QStringLiteral("Nice value"), QString::number(p.nice)}};
}

}  // namespace

// Shows the values of this moment; the window doesn't follow the process.
void ShowProcessDetails(QWidget* owner, const Sampler& sampler, const ProcInfo& p) {
    auto* d = new QDialog(owner);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(p.name);
    d->setMinimumWidth(560);
    auto* layout = new QVBoxLayout(d);
    auto* form = new QFormLayout;
    form->setHorizontalSpacing(24);
    QStringList text;
    for (const auto& [name, value] : Facts(sampler, p)) {
        auto* v = new QLabel(value);
        // Command lines can hold anything, so nothing in them may be taken as markup.
        v->setTextFormat(Qt::PlainText);
        v->setTextInteractionFlags(Qt::TextSelectableByMouse);
        v->setWordWrap(true);
        form->addRow(MutedLabel(name), v);
        text << name + QStringLiteral(": ") + value;
    }
    layout->addLayout(form);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    AddButton(buttons, QStringLiteral("Copy all"), d, [text] { CopyText(text.join(QLatin1Char('\n'))); });
    AddButton(buttons, QStringLiteral("Close"), d, [d] { d->close(); })->setDefault(true);
    layout->addLayout(buttons);
    d->show();
}

}  // namespace tw
