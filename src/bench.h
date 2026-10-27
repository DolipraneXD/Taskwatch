#pragma once
#include "common.h"

#include <atomic>
#include <mutex>

namespace tw {

// Local benchmarks. Each runs on its own worker thread; nothing touches the network.
enum class BenchKind { Cpu, Gpu, Disk };

struct BenchMetric {
    std::wstring name, unit;
    double value = 0;
};

struct BenchResult {
    BenchKind kind = BenchKind::Cpu;
    ULONGLONG time = 0;  // FILETIME, UTC
    std::wstring target; // CPU model, GPU name or disk folder
    std::vector<BenchMetric> metrics;
    std::wstring error;  // set when the run failed or was stopped
};

const wchar_t* BenchName(BenchKind k);

class BenchRunner {
public:
    // Starts a test unless one is already running. When it ends, `notify` receives `message`.
    bool Start(BenchKind kind, HWND notify, UINT message, const std::wstring& diskFolder);
    void Stop() { cancel_ = true; }
    bool Running() const { return running_; }
    BenchKind Kind() const { return kind_; }
    double Progress() const { return progress_; }
    std::wstring Phase() const;
    // The finished result; valid after the notify message arrives.
    BenchResult TakeResult();
    ~BenchRunner();

private:
    void Run(BenchKind kind, std::wstring folder, HWND notify, UINT message);
    void SetPhase(const std::wstring& phase, double progress);
    BenchResult RunCpu();
    BenchResult RunGpu();
    BenchResult RunDisk(const std::wstring& folder);

    std::atomic<bool> running_{false}, cancel_{false};
    std::atomic<double> progress_{0};
    BenchKind kind_ = BenchKind::Cpu;
    mutable std::mutex mutex_;
    std::wstring phase_;
    BenchResult result_;
    HANDLE thread_ = nullptr;
    friend DWORD WINAPI BenchThread(void*);
};

// History kept in %LOCALAPPDATA%\Taskwatch\benchmarks.tsv, newest last.
std::vector<BenchResult> LoadBenchHistory();
void AppendBenchHistory(const BenchResult& r);
void ClearBenchHistory();

}  // namespace tw
