#pragma once
#include "common.h"

namespace tw {

// Rules like "CPU above 90 % for 30 s" or "any app uploading more than 5 MB/s for a minute". A rule fires once
// when its condition has held for the whole duration, then re-arms after the value drops back below.
enum class AlertMetric { Cpu, Memory, Gpu, Temperature, Disk, Download, Upload, AppCpu, AppMemory, AppDownload, AppUpload, Count };

struct AlertRule {
    bool enabled = true;
    AlertMetric metric = AlertMetric::Cpu;
    double threshold = 90;
    int seconds = 30;
    std::wstring app;  // per-app metrics only; empty means any app

    // Runtime state, not saved.
    ULONGLONG aboveSince = 0, lastFired = 0;  // GetTickCount64
    bool fired = false;
    ULONGLONG lastFiredTime = 0;  // FILETIME, for display
};

struct AlertEvent {
    ULONGLONG time = 0;  // FILETIME
    std::wstring rule, detail;
};

const wchar_t* MetricName(AlertMetric m);
const wchar_t* MetricUnit(AlertMetric m);
bool MetricPerApp(AlertMetric m);
std::wstring DescribeRule(const AlertRule& r);  // "CPU usage above 90 % for 30 s"

// Loaded from %LOCALAPPDATA%\Taskwatch\alert-rules.tsv on first use (defaults when the file doesn't exist).
std::vector<AlertRule>& AlertRules();
void SaveAlertRules();
const std::vector<AlertEvent>& AlertHistory();
void ClearAlertHistory();

// Adds an entry to the alert history and shows it as a tray notification; returns its time (FILETIME).
// Used by the rules here and by other built-in alerts such as the battery ones.
ULONGLONG LogAlert(const std::wstring& rule, const std::wstring& title, const std::wstring& detail);

// Evaluates every enabled rule against the latest sample; called after each sampler tick.
void CheckAlertRules();

}  // namespace tw
