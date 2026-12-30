#include "recorder.h"

#include <QDateTime>
#include <QLocale>
#include <QRegularExpression>

namespace tw {
namespace {

constexpr size_t kCapacity = 3600, kTopCount = 8;
// Windows counts time in 100 ns steps since 1601; Linux in milliseconds since 1970.
constexpr qint64 kEpochGapMs = 11644473600000, kTicksPerMs = 10000;
const QByteArray kHeader =
    "utc_filetime,cpu_percent,memory_percent,disk_read_bps,disk_write_bps,net_recv_bps,net_sent_bps,local_time,top_processes";

// Characters that separate fields are replaced, because the format has no way to quote them.
QByteArray TopText(const Frame& f) {
    static const QRegularExpression separators(QStringLiteral("[;|,\\r\\n]"));
    QList<QByteArray> items;
    for (const TopProc& t : f.top)
        items << QString(t.name).replace(separators, QStringLiteral("_")).toUtf8() + '|' + QByteArray::number(t.pid) + '|' +
                     QByteArray::number(t.cpu) + '|' + QByteArray::number(t.memory, 'f', 0);
    return items.join(';');
}

// Skips entries that don't have all four parts.
std::vector<TopProc> ParseTop(const QByteArray& text) {
    std::vector<TopProc> out;
    for (const QByteArray& item : text.split(';')) {
        const QList<QByteArray> f = item.split('|');
        if (f.size() == 4) out.push_back({QString::fromUtf8(f[0]), f[1].toInt(), f[2].toDouble(), f[3].toDouble()});
    }
    return out;
}

}  // namespace

// Keeps only the busiest programs: a full list for an hour would take hundreds of megabytes.
void Recorder::Record(const Sampler& s, qint64 nowMs) {
    if (!recording) return;
    const SystemStats& st = s.Stats();
    Frame f{nowMs, st.cpu, st.mem.percent(), st.diskRead, st.diskWrite, st.netRecv, st.netSent, {}};
    std::vector<const ProcInfo*> procs;
    for (const ProcInfo& p : s.Processes()) procs.push_back(&p);
    const size_t n = std::min(kTopCount, procs.size());
    std::partial_sort(procs.begin(), procs.begin() + static_cast<qsizetype>(n), procs.end(), [](const ProcInfo* a, const ProcInfo* b) { return a->cpu > b->cpu; });
    for (size_t i = 0; i < n; ++i) f.top.push_back({procs[i]->name, procs[i]->pid, procs[i]->cpu, procs[i]->memory});
    frames_.push_back(std::move(f));
    if (frames_.size() > kCapacity) frames_.pop_front();
}

// Always uses decimal points, so the file opens in the same way in every country.
QByteArray RecordingToCsv(const std::deque<Frame>& frames) {
    QByteArray out = kHeader + '\n';
    for (const Frame& f : frames) {
        out += QByteArray::number((f.timeMs + kEpochGapMs) * kTicksPerMs);
        for (const double v : {f.cpu, f.mem, f.diskRead, f.diskWrite, f.netRecv, f.netSent}) out += ',' + QByteArray::number(v, 'g', 10);
        out += ',' + QLocale::c().toString(QDateTime::fromMSecsSinceEpoch(f.timeMs), QStringLiteral("yyyy-MM-dd HH:mm:ss")).toUtf8() + ',' + TopText(f) + '\n';
    }
    return out;
}

// Accepts Windows line ends and files without the list of programs.
std::optional<std::deque<Frame>> RecordingFromCsv(const QByteArray& csv) {
    if (!csv.startsWith("utc_filetime,")) return std::nullopt;
    std::deque<Frame> out;
    const QList<QByteArray> lines = csv.split('\n');
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QList<QByteArray> f = lines[i].trimmed().split(',');
        if (f.size() < 8) continue;
        out.push_back({f[0].toLongLong() / kTicksPerMs - kEpochGapMs, f[1].toDouble(), f[2].toDouble(), f[3].toDouble(), f[4].toDouble(), f[5].toDouble(),
                       f[6].toDouble(), f.size() > 8 ? ParseTop(f[8]) : std::vector<TopProc>{}});
    }
    return out;
}

}  // namespace tw
