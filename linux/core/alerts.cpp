#include "alerts.h"

#include "format.h"

#include <QFile>
#include <QSaveFile>

namespace tw {
namespace {

// The same rule stays quiet this long after it fired.
constexpr qint64 kRepeatMs = 10 * 60 * 1000;
constexpr size_t kHistoryLimit = 500;

struct MetricInfo {
    const char* key;
    const char* name;
    const char* unit;
};
constexpr MetricInfo kMetrics[] = {{"cpu", "CPU usage", "%"},           {"memory", "Memory usage", "%"},     {"gpu", "GPU usage", "%"},
                                   {"temperature", "Hottest temperature", "°C"}, {"disk", "Disk activity", "MB/s"}, {"download", "Download speed", "KB/s"},
                                   {"upload", "Upload speed", "KB/s"},  {"app-cpu", "App CPU usage", "%"},   {"app-memory", "App memory", "MB"}};
static_assert(std::size(kMetrics) == static_cast<size_t>(AlertMetric::Count));

const MetricInfo& Info(AlertMetric m) { return kMetrics[static_cast<size_t>(m)]; }

// Reads one line of the rules file. Lines that don't fit are skipped, so a damaged file costs only those rules.
std::optional<AlertRule> ParseRule(const QByteArray& line) {
    const QList<QByteArray> f = line.split('\t');
    if (f.size() != 5) return std::nullopt;
    for (size_t i = 0; i < std::size(kMetrics); ++i) {
        if (f[1] != kMetrics[i].key) continue;
        AlertRule r;
        r.enabled = f[0] == "1";
        r.metric = static_cast<AlertMetric>(i);
        r.threshold = f[2].toDouble();
        r.seconds = std::clamp(f[3].toInt(), 1, 3600);
        r.app = QString::fromUtf8(f[4]);
        return r;
    }
    return std::nullopt;
}

// Tabs and line ends separate fields and lines in the files.
QByteArray Clean(QString s) { return s.replace(QLatin1Char('\t'), QLatin1Char(' ')).replace(QLatin1Char('\n'), QLatin1Char(' ')).toUtf8(); }

QByteArray EventLine(const AlertEvent& e) { return QByteArray::number(e.timeMs) + '\t' + Clean(e.title) + '\t' + Clean(e.text) + '\n'; }

struct Measured {
    double value = 0;
    QString app;
};

// The program that uses the most of what an app rule watches, among those the rule is about.
Measured MeasureApp(const AlertRule& r, const Sampler& s) {
    Measured best;
    for (const ProcInfo& p : s.Processes()) {
        if (!r.app.isEmpty() && p.name.compare(r.app, Qt::CaseInsensitive) != 0) continue;
        const double v = r.metric == AlertMetric::AppCpu ? p.cpu : p.memory / (1024.0 * 1024.0);
        if (v > best.value) best = {v, p.name};
    }
    return best;
}

// The value a rule watches right now, and for app rules the program it belongs to.
Measured Measure(const AlertRule& r, const Sampler& s) {
    const SystemStats& st = s.Stats();
    const Device* gpu = s.MainGpu();
    switch (r.metric) {
        case AlertMetric::Cpu: return {st.cpu, {}};
        case AlertMetric::Memory: return {st.mem.percent(), {}};
        case AlertMetric::Gpu: return {gpu ? gpu->v1 : 0, {}};
        case AlertMetric::Temperature: return {s.HottestCelsius(), {}};
        case AlertMetric::Disk: return {(st.diskRead + st.diskWrite) / (1024.0 * 1024.0), {}};
        case AlertMetric::Download: return {st.netRecv / 1024.0, {}};
        case AlertMetric::Upload: return {st.netSent / 1024.0, {}};
        default: return MeasureApp(r, s);
    }
}

// Moves the rule's clock on and says whether it fires now.
bool Advance(AlertRule& r, bool above, qint64 nowMs) {
    if (!r.enabled || !above) {
        r.aboveSince = 0;
        r.fired = false;
        return false;
    }
    if (r.aboveSince == 0) r.aboveSince = nowMs;
    if (r.fired || nowMs - r.aboveSince < qint64(r.seconds) * 1000) return false;
    r.fired = true;
    if (r.lastFired != 0 && nowMs - r.lastFired < kRepeatMs) return false;
    r.lastFired = nowMs;
    return true;
}

}  // namespace

QString MetricName(AlertMetric m) { return QLatin1String(Info(m).name); }
QString MetricUnit(AlertMetric m) { return QString::fromUtf8(Info(m).unit); }
bool IsAppMetric(AlertMetric m) { return m == AlertMetric::AppCpu || m == AlertMetric::AppMemory; }

// Doubles as the notification's title, so it has to make sense on its own.
QString RuleText(const AlertRule& r) {
    const QString who = !IsAppMetric(r.metric) ? QString() : r.app.isEmpty() ? QStringLiteral(" of any program") : QStringLiteral(" of ") + r.app;
    return QStringLiteral("%1%2 above %3 %4 for %5 s").arg(MetricName(r.metric), who, QString::number(r.threshold), MetricUnit(r.metric)).arg(r.seconds);
}

// Loads both files. Missing files are normal: they mean no rules and no history yet.
AlertBook::AlertBook(QString rulesFile, QString historyFile) : rulesFile_(std::move(rulesFile)), historyFile_(std::move(historyFile)) {
    for (const QByteArray& line : ReadBytes(rulesFile_).split('\n'))
        if (const auto r = ParseRule(line)) rules_.push_back(*r);
    for (const QByteArray& line : ReadBytes(historyFile_).split('\n')) {
        const QList<QByteArray> f = line.split('\t');
        if (f.size() == 3) history_.push_back({f[0].toLongLong(), QString::fromUtf8(f[1]), QString::fromUtf8(f[2])});
    }
    if (history_.size() > kHistoryLimit) history_.erase(history_.begin(), history_.end() - kHistoryLimit);
}

// Replaces the rules and writes them at once. The old file stays when the new one can't be written completely.
void AlertBook::SetRules(std::vector<AlertRule> rules) {
    rules_ = std::move(rules);
    QSaveFile f(rulesFile_);
    if (!f.open(QIODevice::WriteOnly)) return;
    for (const AlertRule& r : rules_)
        f.write(QByteArray(r.enabled ? "1" : "0") + '\t' + Info(r.metric).key + '\t' + QByteArray::number(r.threshold) + '\t' +
                QByteArray::number(r.seconds) + '\t' + Clean(r.app) + '\n');
    f.commit();
}

// Appends to the file instead of rewriting it, so a long history costs nothing.
void AlertBook::Log(const AlertEvent& e) {
    history_.push_back(e);
    QFile f(historyFile_);
    if (f.open(QIODevice::WriteOnly | QIODevice::Append)) f.write(EventLine(e));
}

// Removes the file too, so the history doesn't come back after a restart.
void AlertBook::ClearHistory() {
    history_.clear();
    QFile::remove(historyFile_);
}

// Called after every sample, also while the window is hidden.
std::vector<AlertEvent> AlertBook::Check(const Sampler& s, qint64 nowMs) {
    std::vector<AlertEvent> out;
    for (AlertRule& r : rules_) {
        const Measured m = Measure(r, s);
        if (!Advance(r, m.value > r.threshold, nowMs)) continue;
        const QString who = m.app.isEmpty() ? QString() : m.app + QStringLiteral(": ");
        out.push_back({nowMs, RuleText(r), QStringLiteral("%1now %2 %3").arg(who, Num(m.value), MetricUnit(r.metric))});
        Log(out.back());
    }
    return out;
}

}  // namespace tw
