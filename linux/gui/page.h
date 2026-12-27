#pragma once
#include "alerts.h"
#include "monitor.h"
#include "recorder.h"
#include "settings.h"
#include "visuals.h"

#include <QWidget>

#include <map>

namespace tw {

// Notices hot sensors and the battery limits from the settings.
class HardwareWatch {
public:
    // What became too hot, or which battery limit was passed, since the last call.
    std::vector<AlertEvent> Check(const Sampler& s, qint64 nowMs);

private:
    // The battery's part of Check.
    void CheckBattery(const BatteryState& b, qint64 nowMs, std::vector<AlertEvent>& out);
    std::map<QString, qint64> lastHot_;
    bool lowTold_ = false, fullTold_ = false;
};

// What the pages show: the sampler, and the records that keep growing while another page is open.
struct Context {
    Sampler sampler;
    SensorStats sensorStats;
    BatteryHistory batteryHistory{AppDataFile(QStringLiteral("battery-history.tsv"))};
    Recorder recorder;
    AlertBook alerts{AppDataFile(QStringLiteral("alert-rules.tsv")), AppDataFile(QStringLiteral("alert-history.tsv"))};
    HardwareWatch watch;
    // Takes one sample and updates every record. Returns what the user should be told about.
    std::vector<AlertEvent> Tick();

private:
    bool warm_ = false;
};

// One entry of the sidebar. The window calls OnTick after every sample while the page is visible.
class Page : public QWidget {
    Q_OBJECT
public:
    explicit Page(Context& context) : context_(context), sampler_(context.sampler) {}
    // The name in the sidebar and above the page.
    virtual QString Title() const = 0;
    // False for pages that draw their own cards; otherwise the window frames the page in one.
    virtual bool Framed() const { return true; }
    virtual void OnTick() { update(); }
    virtual void OnShown() { OnTick(); }
    virtual void FocusFilter() {}

protected:
    Context& context_;
    Sampler& sampler_;
};

// One function per page, so no other file needs to know the classes.
Page* MakeSummaryPage(Context& context);
Page* MakePerformancePage(Context& context);
Page* MakeProcessesPage(Context& context);
Page* MakePowerPage(Context& context);
Page* MakeTempsPage(Context& context);
Page* MakeSensorsPage(Context& context);
Page* MakeBatteryPage(Context& context);
Page* MakeSystemInfoPage(Context& context);
Page* MakeStartupPage(Context& context);
Page* MakeUsersPage(Context& context);
Page* MakeServicesPage(Context& context);
Page* MakeBenchmarksPage(Context& context);
Page* MakeRecorderPage(Context& context);
Page* MakeConnectionsPage(Context& context);
Page* MakeAlertsPage(Context& context);
Page* MakeEventsPage(Context& context);

// Asks first, then sends the signal. Takes a copy, because samples keep arriving while the question is open.
void EndProcess(QWidget* owner, ProcInfo p, int signal);
// A window with everything about one process.
void ShowProcessDetails(QWidget* owner, const Sampler& sampler, const ProcInfo& p);
// The limit a temperature is judged by: the device's own, or a cautious default for its kind.
double WarningLimit(const TempSensor& s);

}  // namespace tw
