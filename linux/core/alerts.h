#pragma once
#include "sampler.h"

namespace tw {

enum class AlertMetric { Cpu, Memory, Gpu, Temperature, Disk, Download, Upload, AppCpu, AppMemory, Count };
// The name for people, such as "CPU usage".
QString MetricName(AlertMetric m);
// The unit that the threshold is entered in.
QString MetricUnit(AlertMetric m);
// True for metrics that look at single programs instead of the whole PC.
bool IsAppMetric(AlertMetric m);

struct AlertRule {
    bool enabled = true;
    AlertMetric metric = AlertMetric::Cpu;
    double threshold = 90;
    int seconds = 30;
    // For app metrics: the program's name, or empty for any program.
    QString app;
    // Not saved: since when the value has been too high, and when the rule last fired.
    qint64 aboveSince = 0, lastFired = 0;
    bool fired = false;
};
// "CPU usage above 90 % for 30 s"
QString RuleText(const AlertRule& r);

struct AlertEvent {
    qint64 timeMs = 0;
    QString title, text;
};

// The user's rules and the history of what they caught, kept in two files.
class AlertBook {
public:
    AlertBook(QString rulesFile, QString historyFile);
    const std::vector<AlertRule>& Rules() const { return rules_; }
    // Saves the rules as well. The clocks inside them start again.
    void SetRules(std::vector<AlertRule> rules);
    // Newest last.
    const std::vector<AlertEvent>& History() const { return history_; }
    // Adds an entry to the history without testing any rule.
    void Log(const AlertEvent& e);
    // Forgets the history in memory and on disk.
    void ClearHistory();
    // Tests every rule against the latest sample and returns what fired.
    std::vector<AlertEvent> Check(const Sampler& s, qint64 nowMs);

private:
    QString rulesFile_, historyFile_;
    std::vector<AlertRule> rules_;
    std::vector<AlertEvent> history_;
};

}  // namespace tw
