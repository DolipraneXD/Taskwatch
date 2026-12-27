#include "format.h"

#include <array>

namespace tw {
namespace {

// Divides by `step` until the number is short, and picks the unit to match.
QString Scale(double v, double step, const std::array<const char*, 5>& units) {
    size_t u = 0;
    while (v >= step && u + 1 < units.size()) {
        v /= step;
        ++u;
    }
    return Num(v, u == 0 ? 0 : 1) + QLatin1Char(' ') + QLatin1String(units[u]);
}

}  // namespace

QString Num(double v, int decimals) { return QString::number(v, 'f', decimals); }

// One decimal from KB up; single bytes are never split.
QString FormatBytes(double bytes, bool perSecond) {
    const QString s = Scale(bytes, 1024.0, {"B", "KB", "MB", "GB", "TB"});
    return perSecond ? s + QStringLiteral("/s") : s;
}

// Network speeds use steps of 1000, as adapters are sold that way.
QString FormatBits(double bitsPerSecond) {
    return Scale(bitsPerSecond, 1000.0, {"bps", "Kbps", "Mbps", "Gbps", "Tbps"});
}

// Switches to GHz from 1000 MHz.
QString FormatMHz(double mhz) {
    return mhz >= 1000 ? Num(mhz / 1000, 2) + QStringLiteral(" GHz") : Num(mhz) + QStringLiteral(" MHz");
}

// Days come first and are never folded away, so the text keeps its shape.
QString FormatDuration(quint64 ms) {
    const quint64 s = ms / 1000;
    const QLatin1Char zero('0');
    return QStringLiteral("%1:%2:%3:%4")
        .arg(s / 86400)
        .arg((s / 3600) % 24, 2, 10, zero)
        .arg((s / 60) % 60, 2, 10, zero)
        .arg(s % 60, 2, 10, zero);
}

// Splits at the last space, because the number itself has none.
std::pair<QString, QString> SplitUnit(const QString& s) {
    const qsizetype sp = s.indexOf(QLatin1Char(' '));
    return sp < 0 ? std::pair{s, QString()} : std::pair{s.left(sp), s.mid(sp + 1)};
}

}  // namespace tw
