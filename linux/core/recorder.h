#pragma once
#include "sampler.h"

#include <deque>

namespace tw {

struct TopProc {
    QString name;
    int pid = 0;
    double cpu = 0, memory = 0;
};
struct Frame {
    qint64 timeMs = 0;
    double cpu = 0, mem = 0, diskRead = 0, diskWrite = 0, netRecv = 0, netSent = 0;
    std::vector<TopProc> top;
};

// Keeps the last 3600 samples in memory, so a slowdown can be looked at after it happened.
class Recorder {
public:
    // Adds one sample, and drops the oldest once an hour's worth is kept.
    void Record(const Sampler& s, qint64 nowMs);
    const std::deque<Frame>& Frames() const { return frames_; }
    void Clear() { frames_.clear(); }
    bool recording = true;

private:
    std::deque<Frame> frames_;
};

// The same CSV layout as the Windows app, so either one can open the other's recordings.
QByteArray RecordingToCsv(const std::deque<Frame>& frames);
// Nothing when the text isn't a recording.
std::optional<std::deque<Frame>> RecordingFromCsv(const QByteArray& csv);

}  // namespace tw
