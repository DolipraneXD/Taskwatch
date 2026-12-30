#pragma once
#include <QString>

#include <utility>

namespace tw {

// A number with a fixed count of decimals and a decimal point.
QString Num(double v, int decimals = 0);
// "3.2 KB", or "3.2 KB/s" for speeds.
QString FormatBytes(double bytes, bool perSecond = false);
// "1.0 Gbps" and so on.
QString FormatBits(double bitsPerSecond);
// "800 MHz" or "4.50 GHz".
QString FormatMHz(double mhz);
// "days:hh:mm:ss"
QString FormatDuration(quint64 ms);
// Splits "3.2 KB/s" into {"3.2", "KB/s"} so the unit can be drawn smaller.
std::pair<QString, QString> SplitUnit(const QString& s);

}  // namespace tw
