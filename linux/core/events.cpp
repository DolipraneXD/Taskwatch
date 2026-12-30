#include "events.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QProcess>
#include <QSet>

#include <algorithm>
#include <map>

namespace tw {
namespace {

// systemd's fixed numbers for a crash dump, a unit that failed, and the start of a shutdown or restart. ("Journal
// stopped" is no sign of a shutdown: the journal also restarts early in every start.)
const QString kCoredump = QStringLiteral("fc2e22bc6ee647b6b90729ab34a250b1");
const QString kUnitFailed = QStringLiteral("d9b373ed55a64feb8242e02dbe79a49c");
const QString kShutdown = QStringLiteral("98268866d1d54a499c4e98921d93bc40");
constexpr int kMaxLines = 5000, kTimeoutMs = 30000;

constexpr const char* kHardwareError = "Hardware error";
constexpr const char* kDriverReset = "Display driver reset";
constexpr const char* kDiskError = "Disk error";

struct Pattern {
    const char* text;
    const char* kind;
    const char* explanation;
};
// Kernel messages, most specific first.
constexpr Pattern kKernel[] = {
    {"Out of memory", "Out of memory", "The PC ran out of memory, so Linux ended a program to keep the rest running."},
    {"Hardware Error", kHardwareError, "The processor or memory reported a fault. If it comes back, check cooling and test the memory."},
    {"Machine check", kHardwareError, "The processor or memory reported a fault. If it comes back, check cooling and test the memory."},
    {"NVRM: Xid", kDriverReset, "The NVIDIA driver reported a fault. A driver update often helps."},
    {"GPU HANG", kDriverReset, "The graphics card stopped answering and was reset."},
    {"ring gfx", kDriverReset, "The graphics card stopped answering and was reset."},
    {"I/O error", kDiskError, "A drive couldn't read or write. Back up your files and check the drive's health."},
    {"EXT4-fs error", kDiskError, "The file system found damage. Back up your files and check the drive."},
    {"BTRFS error", kDiskError, "The file system found damage. Back up your files and check the drive."},
    {"XFS (", kDiskError, "The file system reported a problem. Back up your files and check the drive."},
    {"BUG:", "Kernel fault", "Linux itself hit a bug. The PC may be unstable until you restart it."},
    {"Oops", "Kernel fault", "Linux itself hit a bug. The PC may be unstable until you restart it."},
    {"usb ", "Device error", "A USB device didn't answer properly. Try another port or cable."}};

// What a crash signal says about the cause, in plain words.
QString SignalMeaning(const QString& signal) {
    static const std::map<QString, QString> names{
        {QStringLiteral("SIGSEGV"), QStringLiteral("It used memory that isn't its own, which is a bug in the program.")},
        {QStringLiteral("SIGABRT"), QStringLiteral("It stopped itself after finding an internal error.")},
        {QStringLiteral("SIGBUS"), QStringLiteral("It read a file or memory that was no longer there.")},
        {QStringLiteral("SIGILL"), QStringLiteral("It ran an instruction this processor doesn't know, or it was damaged.")},
        {QStringLiteral("SIGFPE"), QStringLiteral("It made an impossible calculation, such as dividing by zero.")},
        {QStringLiteral("SIGTRAP"), QStringLiteral("It stopped itself after finding an internal error.")}};
    const auto it = names.find(signal);
    return it == names.end() ? QStringLiteral("It ended without warning.") : it->second;
}

// Messages that aren't plain text arrive as a list of byte values.
QString Text(const QJsonValue& v) {
    if (!v.isArray()) return v.toString();
    QByteArray bytes;
    for (const QJsonValue& b : v.toArray()) bytes.append(static_cast<char>(b.toInt()));
    return QString::fromUtf8(bytes);
}

// Sorts a kernel message into a kind that people recognize.
void DescribeKernel(const QString& message, Event& e) {
    e.source = QStringLiteral("Linux kernel");
    e.kind = QStringLiteral("Kernel error");
    e.explanation = QStringLiteral("The kernel logged an error. A single one is often harmless.");
    const auto it = std::find_if(std::begin(kKernel), std::end(kKernel), [&](const Pattern& p) { return message.contains(QLatin1String(p.text)); });
    if (it == std::end(kKernel)) return;
    e.kind = QLatin1String(it->kind);
    e.explanation = QString::fromUtf8(it->explanation);
}

struct Output {
    QByteArray text;
    QString error;
};

// Runs journalctl, which reads everything the user may see. The time limit guards against a damaged journal.
Output Journal(const QStringList& arguments) {
    QProcess p;
    p.start(QStringLiteral("journalctl"), QStringList{QStringLiteral("--no-pager"), QStringLiteral("-q"), QStringLiteral("--all")} + arguments);
    if (!p.waitForStarted(kTimeoutMs)) return {{}, QStringLiteral("The systemd journal isn't available on this PC.")};
    if (!p.waitForFinished(kTimeoutMs)) {
        p.kill();
        p.waitForFinished();
        return {{}, QStringLiteral("Reading the journal took too long. Try a shorter time range.")};
    }
    return {p.readAllStandardOutput(), {}};
}

// The oldest time that a range covers.
qint64 SinceMs(int days) { return days > 0 ? QDateTime::currentMSecsSinceEpoch() - qint64(days) * 24 * 3600 * 1000 : 0; }

}  // namespace

// The two known message numbers come first; everything else is a kernel error.
std::optional<Event> ParseJournalLine(const QByteArray& json) {
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    const QString message = Text(o.value(QLatin1String("MESSAGE"))), id = o.value(QLatin1String("MESSAGE_ID")).toString();
    // A crash is worth showing even when its long message couldn't be read.
    if (message.isEmpty() && id != kCoredump) return std::nullopt;
    Event e;
    e.timeMs = o.value(QLatin1String("__REALTIME_TIMESTAMP")).toString().toLongLong() / 1000;
    e.summary = message.section(QLatin1Char('\n'), 0, 0);
    e.details = message;
    if (id == kCoredump) {
        const QString signal = o.value(QLatin1String("COREDUMP_SIGNAL_NAME")).toString();
        e.kind = QStringLiteral("App crash");
        e.source = o.value(QLatin1String("COREDUMP_COMM")).toString();
        e.summary = QStringLiteral("%1 crashed (%2)").arg(e.source, signal);
        e.explanation = SignalMeaning(signal);
    } else if (id == kUnitFailed) {
        e.kind = QStringLiteral("Service failure");
        const QString user = o.value(QLatin1String("USER_UNIT")).toString();
        e.source = user.isEmpty() ? o.value(QLatin1String("UNIT")).toString() : user;
        e.explanation = QStringLiteral("A background service stopped with an error. The Services page can start it again.");
    } else {
        DescribeKernel(message, e);
    }
    return e;
}

// Compares the list of starts with the shutdown requests. A start without a request ended some other way.
std::vector<Event> UncleanBoots(const QByteArray& bootsJson, const QByteArray& shutdownLines) {
    QSet<QString> clean;
    for (const QByteArray& line : shutdownLines.split('\n'))
        clean << QJsonDocument::fromJson(line).object().value(QLatin1String("_BOOT_ID")).toString();
    std::vector<Event> out;
    // No shutdown at all in the journal means it can't be read or isn't kept, and not that every start crashed.
    clean.remove(QString());
    if (clean.isEmpty()) return out;
    const QJsonArray boots = QJsonDocument::fromJson(bootsJson).array();
    // The last one is the boot we are in.
    for (qsizetype i = 0; i + 1 < boots.size(); ++i) {
        const QJsonObject boot = boots[i].toObject();
        if (clean.contains(boot.value(QLatin1String("boot_id")).toString())) continue;
        out.push_back({static_cast<qint64>(boot.value(QLatin1String("last_entry")).toDouble() / 1000), QStringLiteral("Unexpected shutdown"),
                       QStringLiteral("Linux"), QStringLiteral("The PC stopped without shutting down"),
                       QStringLiteral("It lost power, froze, or was switched off with the power button."),
                       QStringLiteral("The journal of this start ends without a request to shut down or restart. Boot ID: ") +
                           boot.value(QLatin1String("boot_id")).toString()});
    }
    return out;
}

// Three questions to the journal: kernel errors, crashes with failed services, and how each start ended.
EventList ReadEvents(int days) {
    const qint64 since = SinceMs(days);
    const QString limit = QStringLiteral("--since=@%1").arg(since / 1000), count = QString::number(kMaxLines);
    const QStringList json{QStringLiteral("-o"), QStringLiteral("json")};
    const QStringList range = QStringList{limit, QStringLiteral("-n"), count, QStringLiteral("--output-fields=MESSAGE,MESSAGE_ID,COREDUMP_COMM,COREDUMP_SIGNAL_NAME,UNIT,USER_UNIT")} + json;
    EventList out;
    const QString id = QStringLiteral("MESSAGE_ID=");
    for (const QStringList& query : {QStringList{QStringLiteral("_TRANSPORT=kernel"), QStringLiteral("-p"), QStringLiteral("3")},
                                     QStringList{id + kCoredump, id + kUnitFailed}}) {
        const Output o = Journal(range + query);
        if (!o.error.isEmpty()) return {{}, o.error};
        const QList<QByteArray> lines = o.text.split('\n');
        out.cut = out.cut || lines.size() > kMaxLines;
        for (const QByteArray& line : lines)
            if (auto e = ParseJournalLine(line)) out.events.push_back(std::move(*e));
    }
    const Output boots = Journal(QStringList{QStringLiteral("--list-boots")} + json);
    const Output stops = Journal(QStringList{id + kShutdown} + json);
    for (Event& e : UncleanBoots(boots.text, stops.text))
        if (e.timeMs >= since) out.events.push_back(std::move(e));
    std::stable_sort(out.events.begin(), out.events.end(), [](const Event& a, const Event& b) { return a.timeMs > b.timeMs; });
    return out;
}

// Plain text on purpose, so it can be pasted into a forum or an e-mail.
QString EventReport(const std::vector<Event>& events) {
    QString out = QStringLiteral("Taskwatch crash report\n%1 entries, newest first\n").arg(events.size());
    for (const Event& e : events)
        out += QStringLiteral("\n%1  %2  %3\n%4\n%5\n")
                   .arg(QLocale::c().toString(QDateTime::fromMSecsSinceEpoch(e.timeMs), QStringLiteral("yyyy-MM-dd HH:mm:ss")), e.kind, e.source,
                        e.explanation, e.details);
    return out;
}

}  // namespace tw
