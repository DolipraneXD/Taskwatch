#include "page.h"

#include "format.h"

#include <QDateTime>

#include <utility>

namespace tw {
namespace {

// The same sensor is reported at most this often.
constexpr qint64 kHotRepeatMs = 10 * 60 * 1000;

}  // namespace

// Sensors first, then the battery.
std::vector<AlertEvent> HardwareWatch::Check(const Sampler& s, qint64 nowMs) {
    std::vector<AlertEvent> out;
    for (const TempSensor& t : s.sensors) {
        const double limit = WarningLimit(t);
        if (!g_settings.tempAlerts || t.celsius < limit) continue;
        const auto [it, first] = lastHot_.try_emplace(t.key, nowMs);
        if (!first && nowMs - it->second < kHotRepeatMs) continue;
        it->second = nowMs;
        out.push_back({nowMs, QStringLiteral("Hardware is running hot"),
                       QStringLiteral("%1 is at %2 °C (warning at %3 °C).").arg(t.name, Num(t.celsius), Num(limit))});
    }
    CheckBattery(s.battery, nowMs, out);
    return out;
}

// Each limit is reported once, and again only after the battery left that range.
void HardwareWatch::CheckBattery(const BatteryState& b, qint64 nowMs, std::vector<AlertEvent>& out) {
    const bool low = b.present && !b.onAc && b.percent <= g_settings.batteryLowPercent;
    const bool full = b.present && b.onAc && b.percent >= g_settings.batteryFullPercent;
    if (low && !lowTold_ && g_settings.batteryLowAlert)
        out.push_back({nowMs, QStringLiteral("Battery is low"), QStringLiteral("%1 % left. Connect the charger.").arg(b.percent)});
    if (full && !fullTold_ && g_settings.batteryFullAlert)
        out.push_back({nowMs, QStringLiteral("Battery is charged"), QStringLiteral("It is at %1 %. Unplugging now helps it last longer.").arg(b.percent)});
    lowTold_ = low;
    fullTold_ = full;
}

// The records grow with every sample, whichever page is open.
std::vector<AlertEvent> Context::Tick() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    sampler.Sample();
    sensorStats.Add(AllReadings(sampler));
    batteryHistory.Add(sampler.battery, now);
    // The first sample only sets the counters, so it is neither kept nor judged.
    if (!std::exchange(warm_, true)) return {};
    recorder.Record(sampler, now);
    std::vector<AlertEvent> news = alerts.Check(sampler, now);
    for (const AlertEvent& e : watch.Check(sampler, now)) {
        alerts.Log(e);
        news.push_back(e);
    }
    return news;
}

// Devices often report only the point where they switch off, so the warning comes 5 degrees earlier.
double WarningLimit(const TempSensor& s) {
    if (s.warning > 0) return s.warning;
    if (s.critical > 0) return s.critical - 5;
    return s.kind == QLatin1String("Disk") ? 70 : 90;
}

}  // namespace tw
