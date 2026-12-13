#pragma once
#include "common.h"

namespace tw {

struct Series;

// Whole-PC power. A desktop has no meter for it, so it is estimated from what can be seen: the CPU's measured
// power (Windows' energy counters), each graphics card's load against its rated board power, a fixed share for
// the rest of the PC, and the power supply's losses. On a laptop running on battery the battery's discharge
// rate is the real whole-PC figure, and that is used instead.
struct PowerEstimate {
    double cpuW = 0, gpuW = 0, restW = 0, lossW = 0, totalW = 0;
    bool cpuMeasured = false;  // from the energy counters rather than estimated from load
    bool measured = false;     // the total itself is real (laptop on battery)
    double gpuRatedW = 0;      // the board power used for the estimate (largest card)
    std::wstring gpuName;
};

// Recomputes the estimate; called after each sampler tick.
void UpdatePowerEstimate();
const PowerEstimate& CurrentPowerEstimate();
const Series& WholePcPowerHistory();
double WholePcPeakW();
double WholePcEnergyWh();  // since Taskwatch started

// Rated board power for a graphics card name, from a short list of common cards; 0 when unknown.
double KnownGpuBoardPower(const std::wstring& name);
// The window for correcting the estimate's figures (GPU board power, rest of PC, power supply efficiency).
void ShowPowerEstimateSettings(HWND owner);

}  // namespace tw
