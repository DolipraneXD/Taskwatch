#include "alerts.h"

#include <cwchar>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "sampler.h"
#include "shell.h"

namespace tw {
namespace {

constexpr ULONGLONG kRepeatMs = 5 * 60 * 1000;  // a rule that re-arms quickly still alerts at most every 5 minutes
constexpr size_t kHistoryMax = 500;

struct MetricDef {
    const wchar_t* name;
    const wchar_t* unit;
    bool perApp;
};
const MetricDef kMetrics[] = {
    {L"CPU usage", L"%", false},          {L"Memory usage", L"%", false},     {L"GPU usage", L"%", false},
    {L"Hottest temperature", L"°C", false}, {L"Disk activity", L"MB/s", false}, {L"Download speed", L"KB/s", false},
    {L"Upload speed", L"KB/s", false},    {L"App CPU usage", L"%", true},     {L"App memory", L"MB", true},
    {L"App download speed", L"KB/s", true}, {L"App upload speed", L"KB/s", true},
};
static_assert(std::size(kMetrics) == static_cast<size_t>(AlertMetric::Count));

std::string ToUtf8(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring FromUtf8(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::vector<std::vector<std::wstring>> ReadTsv(const std::wstring& path) {
    std::vector<std::vector<std::wstring>> rows;
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::wstring> f;
        std::stringstream ss(line);
        std::string cell;
        while (std::getline(ss, cell, '\t')) f.push_back(FromUtf8(cell));
        rows.push_back(f);
    }
    return rows;
}

std::wstring Clean(std::wstring s) {
    for (auto& c : s)
        if (c == L'\t' || c == L'\r' || c == L'\n') c = L' ';
    return s;
}

std::wstring Number(double v) {
    wchar_t b[32];
    swprintf(b, 32, v == static_cast<long long>(v) ? L"%.0f" : L"%.1f", v);
    return b;
}

std::wstring Duration(int seconds) {
    if (seconds >= 60 && seconds % 60 == 0) return std::to_wstring(seconds / 60) + L" min";
    return std::to_wstring(seconds) + L" s";
}

std::vector<AlertRule> DefaultRules() {
    std::vector<AlertRule> r(4);
    r[0] = {true, AlertMetric::Cpu, 90, 30, L""};
    r[1] = {true, AlertMetric::Memory, 90, 30, L""};
    r[2] = {false, AlertMetric::AppUpload, 5120, 60, L""};
    r[3] = {false, AlertMetric::AppCpu, 80, 60, L""};
    return r;
}

std::vector<AlertRule> g_rules;
std::vector<AlertEvent> g_history;
bool g_loaded = false;

void Load() {
    if (g_loaded) return;
    g_loaded = true;
    std::wstring path = AppDataFile(L"alert-rules.tsv");
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        g_rules = DefaultRules();
    } else {
        for (const auto& f : ReadTsv(path)) {
            if (f.size() < 4) continue;
            int m = _wtoi(f[1].c_str());
            if (m < 0 || m >= static_cast<int>(AlertMetric::Count)) continue;
            AlertRule r;
            r.enabled = f[0] == L"1";
            r.metric = static_cast<AlertMetric>(m);
            r.threshold = _wtof(f[2].c_str());
            r.seconds = std::clamp(_wtoi(f[3].c_str()), 1, 3600);
            if (f.size() > 4) r.app = f[4];
            g_rules.push_back(r);
        }
    }
    for (const auto& f : ReadTsv(AppDataFile(L"alert-history.tsv")))
        if (f.size() >= 3) g_history.push_back({_wcstoui64(f[0].c_str(), nullptr, 10), f[1], f[2]});
    if (g_history.size() > kHistoryMax) g_history.erase(g_history.begin(), g_history.end() - kHistoryMax);
    for (auto& r : g_rules) {
        std::wstring d = DescribeRule(r);
        for (const auto& e : g_history)
            if (e.rule == d) r.lastFiredTime = e.time;
    }
}

bool AppMatches(const std::wstring& nameLower, const std::wstring& app) {
    if (app.empty()) return true;
    std::wstring a = Lower(app);
    return nameLower == a || nameLower == a + L".exe";
}

// The rule's current value; for per-app rules, the highest matching process and its name.
double Measure(const AlertRule& r, std::wstring& who) {
    const Sampler& s = g_sampler;
    switch (r.metric) {
        case AlertMetric::Cpu: return s.cpu.last();
        case AlertMetric::Memory: return s.mem.last();
        case AlertMetric::Gpu: {
            double v = 0;
            for (const auto& g : s.gpus) v = std::max(v, g.s1.last());
            return v;
        }
        case AlertMetric::Temperature: return s.HottestCelsius();
        case AlertMetric::Disk: return (s.diskRead.last() + s.diskWrite.last()) / (1024.0 * 1024.0);
        case AlertMetric::Download: return s.netRecv.last() / 1024.0;
        case AlertMetric::Upload: return s.netSent.last() / 1024.0;
        default: break;
    }
    double best = 0;
    for (const auto& p : s.Processes()) {
        if (!AppMatches(Lower(p.name), r.app)) continue;
        double v = 0;
        switch (r.metric) {
            case AlertMetric::AppCpu: v = p.cpu; break;
            case AlertMetric::AppMemory: v = static_cast<double>(p.memory) / (1024.0 * 1024.0); break;
            case AlertMetric::AppDownload: v = p.netRecv / 1024.0; break;
            case AlertMetric::AppUpload: v = p.netSent / 1024.0; break;
            default: break;
        }
        if (v > best) {
            best = v;
            who = p.name;
        }
    }
    return best;
}

void Fire(AlertRule& r, double value, const std::wstring& who) {
    std::wstring rule = DescribeRule(r);
    std::wstring detail = (who.empty() ? L"" : who + L": ") + MetricName(r.metric) + L" was " + Number(value) + L" " +
                          MetricUnit(r.metric) + L" (limit " + Number(r.threshold) + L" " + MetricUnit(r.metric) +
                          L" for " + Duration(r.seconds) + L")";
    r.lastFiredTime = LogAlert(rule, L"Taskwatch alert", detail);
}

}  // namespace

ULONGLONG LogAlert(const std::wstring& rule, const std::wstring& title, const std::wstring& detail) {
    Load();
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULONGLONG t = ToU64(now);
    g_history.push_back({t, rule, detail});
    if (g_history.size() > kHistoryMax) g_history.erase(g_history.begin());
    std::ofstream o(std::filesystem::path(AppDataFile(L"alert-history.tsv")), std::ios::binary | std::ios::app);
    o << ToUtf8(std::to_wstring(t) + L"\t" + Clean(rule) + L"\t" + Clean(detail)) << "\n";
    TrayNotify(title, detail);
    return t;
}

const wchar_t* MetricName(AlertMetric m) { return kMetrics[static_cast<size_t>(m)].name; }
const wchar_t* MetricUnit(AlertMetric m) { return kMetrics[static_cast<size_t>(m)].unit; }
bool MetricPerApp(AlertMetric m) { return kMetrics[static_cast<size_t>(m)].perApp; }

std::wstring DescribeRule(const AlertRule& r) {
    std::wstring s = MetricName(r.metric);
    if (MetricPerApp(r.metric)) s += r.app.empty() ? L" (any app)" : L" (" + r.app + L")";
    return s + L" above " + Number(r.threshold) + L" " + MetricUnit(r.metric) + L" for " + Duration(r.seconds);
}

std::vector<AlertRule>& AlertRules() {
    Load();
    return g_rules;
}

void SaveAlertRules() {
    std::ofstream o(std::filesystem::path(AppDataFile(L"alert-rules.tsv")), std::ios::binary | std::ios::trunc);
    o << "# Taskwatch alert rules: enabled, metric, threshold, seconds, app\n";
    for (const auto& r : g_rules) {
        wchar_t t[32];
        swprintf(t, 32, L"%g", r.threshold);
        o << ToUtf8(std::wstring(r.enabled ? L"1" : L"0") + L"\t" + std::to_wstring(static_cast<int>(r.metric)) + L"\t" +
                    t + L"\t" + std::to_wstring(r.seconds) + L"\t" + Clean(r.app))
          << "\n";
    }
}

const std::vector<AlertEvent>& AlertHistory() {
    Load();
    return g_history;
}

void ClearAlertHistory() {
    g_history.clear();
    DeleteFileW(AppDataFile(L"alert-history.tsv").c_str());
    for (auto& r : g_rules) r.lastFiredTime = 0;
}

void CheckAlertRules() {
    Load();
    ULONGLONG now = GetTickCount64();
    for (auto& r : g_rules) {
        if (!r.enabled) {
            r.aboveSince = 0;
            r.fired = false;
            continue;
        }
        std::wstring who;
        double v = Measure(r, who);
        if (v <= r.threshold) {
            r.aboveSince = 0;
            r.fired = false;  // re-arm
            continue;
        }
        if (!r.aboveSince) r.aboveSince = now;
        if (r.fired || now - r.aboveSince < static_cast<ULONGLONG>(r.seconds) * 1000) continue;
        r.fired = true;
        if (r.lastFired && now - r.lastFired < kRepeatMs) continue;
        r.lastFired = now;
        Fire(r, v, who);
    }
}

}  // namespace tw
