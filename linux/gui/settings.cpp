#include "settings.h"

#include <QDir>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>

namespace tw {

Settings g_settings;

namespace {

// Calls visit(key, field) for every setting, so loading and saving can't drift apart.
template <class T, class F>
void ForEach(T& s, F visit) {
    visit("intervalMs", s.intervalMs);
    visit("perCore", s.perCore);
    visit("treeView", s.treeView);
    visit("defaultPage", s.defaultPage);
    visit("theme", s.theme);
    visit("skin", s.skin);
    visit("trayIcon", s.trayIcon);
    visit("hideWhenMinimized", s.hideWhenMinimized);
    visit("tempAlerts", s.tempAlerts);
    visit("batteryLowAlert", s.batteryLowAlert);
    visit("batteryFullAlert", s.batteryFullAlert);
    visit("batteryLowPercent", s.batteryLowPercent);
    visit("batteryFullPercent", s.batteryFullPercent);
    visit("restOfPcW", s.restOfPcW);
    visit("psuEfficiency", s.psuEfficiency);
    visit("geometry", s.geometry);
}

QSettings Store() { return QSettings(QStringLiteral("Taskwatch"), QStringLiteral("Taskwatch")); }

}  // namespace

// Values from a damaged or hand-edited file are brought back into their range.
void Settings::Load() {
    QSettings store = Store();
    ForEach(*this, [&store](const char* key, auto& field) {
        using T = std::decay_t<decltype(field)>;
        field = store.value(QLatin1String(key), field).template value<T>();
    });
    // The file can be edited by hand; keep values the program can work with. An interval of 0 means paused.
    if (intervalMs != 0) intervalMs = std::clamp(intervalMs, 250, 60000);
    theme = std::clamp<int>(theme, ThemeSystem, ThemeDark);
    psuEfficiency = std::clamp(psuEfficiency, 50, 100);
}

// Called after every change, so nothing is lost in a crash.
void Settings::Save() const {
    QSettings store = Store();
    ForEach(*this, [&store](const char* key, const auto& field) { store.setValue(QLatin1String(key), field); });
}

// Callers pass fixed names only, and never text from the user.
QString AppDataFile(const QString& name) {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/Taskwatch");
    QDir().mkpath(dir);
    return dir + QLatin1Char('/') + name;
}

}  // namespace tw
