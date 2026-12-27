#include "format.h"
#include "page.h"

#include <QElapsedTimer>
#include <QStorageInfo>

namespace tw {
namespace {

const QString kDash = QStringLiteral("—");
constexpr double kGap = 16;

struct Volume {
    QString name;
    double used = 0, total = 0;
};

// Mounted drives, one line per device: Btrfs subvolumes are the same space under several names.
std::vector<Volume> ReadVolumes() {
    std::vector<Volume> out;
    QList<QByteArray> seen;
    for (const QStorageInfo& v : QStorageInfo::mountedVolumes()) {
        const bool real = v.isValid() && v.isReady() && v.bytesTotal() > 0 && v.device().startsWith("/dev/");
        if (!real || v.device().startsWith("/dev/loop") || seen.contains(v.device())) continue;
        seen << v.device();
        out.push_back({v.rootPath(), static_cast<double>(v.bytesTotal() - v.bytesFree()), static_cast<double>(v.bytesTotal())});
    }
    return out;
}

// The overview: CPU and GPU on top, memory, network and storage below, then the busiest programs.
class SummaryPage : public Page {
public:
    using Page::Page;
    QString Title() const override { return QStringLiteral("Summary"); }
    bool Framed() const override { return false; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QRectF Card(QPainter& p, const QRectF& r, const QString& title) const;
    void Footer(QPainter& p, const QRectF& in, const QString& name, const QString& value, const QString& unit) const;
    void DrawCpu(QPainter& p, const QRectF& r) const;
    void DrawGpu(QPainter& p, const QRectF& r) const;
    void DrawRam(QPainter& p, const QRectF& r) const;
    void DrawNetwork(QPainter& p, const QRectF& r) const;
    void DrawStorage(QPainter& p, const QRectF& r);
    void DrawTop(QPainter& p, const QRectF& r) const;
    void DrawTopRow(QPainter& p, const QRectF& row, const ProcInfo& pr, double column) const;
    const ProcInfo* TopBy(double ProcInfo::*field) const;

    std::vector<Volume> volumes_;
    QElapsedTimer volumesAge_;
};

// A gauge at the left of a card and three bars beside it.
struct GaugeAndBars {
    QRectF gauge, bars[3];
    int visible = 3;
};
// Places a gauge at the left and three bars beside it. Low cards show only two bars.
GaugeAndBars Arrange(const QRectF& in) {
    GaugeAndBars a;
    const double h = in.height() - 28, side = std::min(h, in.width() * 0.45);
    a.gauge = {in.left() + 8, in.top(), side, side};
    const double left = a.gauge.right() + 24, top = in.top() + 6;
    const double step = std::max(kMeterBarHeight, (h - 6) / 3);
    for (int i = 0; i < 3; ++i) a.bars[i] = {left, top + step * i, in.right() - 4 - left, kMeterBarHeight};
    if (a.bars[2].bottom() > in.top() + h + 4) a.visible = 2;
    return a;
}

// Draws every card in its place.
void SummaryPage::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const double w = width(), h = height();
    const double top = std::max(200.0, (h - 2 * kGap) * 0.4), mid = std::max(170.0, (h - 2 * kGap) * 0.3);
    const double half = (w - kGap) / 2, third = (w - 2 * kGap) / 3, y2 = top + kGap, y3 = y2 + mid + kGap;
    DrawCpu(p, {0, 0, half, top});
    DrawGpu(p, {w - half, 0, half, top});
    DrawRam(p, {0, y2, third, mid});
    DrawNetwork(p, {third + kGap, y2, third, mid});
    DrawStorage(p, {w - third, y2, third, mid});
    if (h - y3 > 60) DrawTop(p, {0, y3, w, h - y3});
}

// Draws the card and its title, and returns the space that is left.
QRectF SummaryPage::Card(QPainter& p, const QRectF& r, const QString& title) const {
    DrawRoundedPanel(p, r);
    const QRectF in = r.adjusted(16, 12, -16, -12);
    DrawText(p, {in.left(), in.top(), in.width(), 28}, title, Pal().text, Qt::AlignLeft | Qt::AlignVCenter, Face::Title);
    return in.adjusted(0, 32, 0, 0);
}

// The bottom line of a card: a small square, the busiest program's name, and its share on the right.
void SummaryPage::Footer(QPainter& p, const QRectF& in, const QString& name, const QString& value, const QString& unit) const {
    const QRectF line(in.left(), in.bottom() - 22, in.width(), 22);
    p.fillRect(QRectF(line.left(), line.center().y() - 4, 9, 9), Mix(Pal().fill, Pal().bg, 0.3));
    DrawText(p, line.adjusted(17, 0, -90, 0), name, Pal().muted, Qt::AlignLeft | Qt::AlignVCenter, Face::Unit);
    DrawValueUnit(p, line, value, unit, Face::Unit, Face::Small, Qt::AlignRight, Pal().muted);
}

// The program that uses the most of one thing, or null.
const ProcInfo* SummaryPage::TopBy(double ProcInfo::*field) const {
    const auto& procs = sampler_.Processes();
    const auto it = std::max_element(procs.begin(), procs.end(),
                                     [field](const ProcInfo& a, const ProcInfo& b) { return a.*field < b.*field; });
    return it == procs.end() ? nullptr : &*it;
}

void SummaryPage::DrawCpu(QPainter& p, const QRectF& r) const {
    const SystemStats& st = sampler_.Stats();
    const QRectF in = Card(p, r, QStringLiteral("CPU"));
    const GaugeAndBars a = Arrange(in);
    DrawArcGauge(p, a.gauge, st.cpu, Num(st.cpu), QStringLiteral("%"), QStringLiteral("Load"));
    const double c = sampler_.CpuCelsius();
    DrawMeterBar(p, a.bars[0], c, QStringLiteral("Temperature"), c > 0 ? Num(c) : kDash, c > 0 ? QStringLiteral("°") : QString());
    const double limit = std::max(sampler_.Cpu().maxMHz, sampler_.cpuMHz.peak());
    DrawMeterBar(p, a.bars[1], limit > 0 ? st.cpuMHz / limit * 100 : 0, QStringLiteral("Clock"),
                 st.cpuMHz > 0 ? Num(st.cpuMHz) : kDash, QStringLiteral("MHz"), Pal().fill);
    if (a.visible > 2)
        DrawMeterBar(p, a.bars[2], st.kernel, QStringLiteral("Kernel"), Num(st.kernel), QStringLiteral("%"));
    if (const ProcInfo* top = TopBy(&ProcInfo::cpu)) Footer(p, in, top->name, Num(top->cpu), QStringLiteral("%"));
}

void SummaryPage::DrawGpu(QPainter& p, const QRectF& r) const {
    const QRectF in = Card(p, r, QStringLiteral("GPU"));
    const GaugeAndBars a = Arrange(in);
    const Device* found = sampler_.MainGpu();
    const Device gpu = found ? *found : Device{};
    DrawArcGauge(p, a.gauge, gpu.v1, found ? Num(gpu.v1) : kDash, found ? QStringLiteral("%") : QString(), QStringLiteral("Load"));
    // Sensors a card doesn't have read 0, and show as a dash.
    const auto bar = [&](int i, double percent, const QString& label, double raw, const QString& value, const QString& unit) {
        if (i < a.visible) DrawMeterBar(p, a.bars[i], percent, label, raw > 0 ? value : kDash, raw > 0 ? unit : QString());
    };
    const auto [mem, memUnit] = SplitUnit(FormatBytes(gpu.v2));
    bar(0, gpu.celsius, QStringLiteral("Temperature"), gpu.celsius, Num(gpu.celsius), QStringLiteral("°"));
    bar(1, gpu.v4 > 0 ? gpu.v2 / gpu.v4 * 100 : 0, QStringLiteral("Memory"), gpu.v2, mem, memUnit);
    if (gpu.fanRpm > 0)
        bar(2, gpu.fanRpm / 30, QStringLiteral("Fan"), gpu.fanRpm, Num(gpu.fanRpm), QStringLiteral("RPM"));
    else
        bar(2, gpu.powerW / 2, QStringLiteral("Power"), gpu.powerW, Num(gpu.powerW), QStringLiteral("W"));
    const ProcInfo* top = TopBy(&ProcInfo::gpu);
    if (top && top->gpu >= 0.5)
        Footer(p, in, top->name, Num(top->gpu), QStringLiteral("%"));
    else
        Footer(p, in, found ? gpu.detail : QStringLiteral("No GPU found"), {}, {});
}

void SummaryPage::DrawRam(QPainter& p, const QRectF& r) const {
    const MemInfo& m = sampler_.Stats().mem;
    const QRectF in = Card(p, r, QStringLiteral("RAM"));
    const QRectF body = in.adjusted(0, -8, 0, -26);
    const double side = std::min(body.width(), body.height());
    DrawArcGauge(p, {body.center().x() - side / 2, body.top(), side, side}, m.percent(), Num(m.percent()),
                 QStringLiteral("%"), QStringLiteral("Load"));
    const ProcInfo* top = TopBy(&ProcInfo::memory);
    const auto [v, u] = SplitUnit(FormatBytes(top ? top->memory : 0));
    Footer(p, in, top ? top->name : QString(), v, u);
}

void SummaryPage::DrawNetwork(QPainter& p, const QRectF& r) const {
    const SystemStats& st = sampler_.Stats();
    const QRectF in = Card(p, r, QStringLiteral("Network"));
    const double mid = in.center().y() - 14, lineH = 46;
    const auto row = [&](double y, double bytes, Glyph glyph) {
        const auto [v, u] = SplitUnit(FormatBytes(bytes, true));
        DrawValueUnit(p, {in.left(), y, in.width() - 36, lineH}, v, u, Face::Huge, Face::PanelTitle, Qt::AlignRight, Pal().text);
        DrawGlyph(p, {in.right() - 30, y, 30, lineH}, glyph, Pal().fill);
    };
    row(mid - lineH, st.netRecv, Glyph::Down);
    row(mid, st.netSent, Glyph::Up);
    const auto [v, u] = SplitUnit(FormatBytes(st.diskRead + st.diskWrite, true));
    Footer(p, in, QStringLiteral("Disk activity"), v, u);
}

void SummaryPage::DrawStorage(QPainter& p, const QRectF& r) {
    if (!volumesAge_.isValid() || volumesAge_.hasExpired(10000)) {
        volumes_ = ReadVolumes();
        volumesAge_.start();
    }
    const QRectF in = Card(p, r, QStringLiteral("Storage"));
    double y = in.top() + 4;
    for (const Volume& v : volumes_) {
        if (y + 34 > in.bottom() + 4) break;
        const double pct = v.used / v.total * 100;
        const double nameW = in.width() * 0.3;
        DrawText(p, {in.left(), y, nameW - 8, 34}, v.name, Pal().muted, Qt::AlignLeft | Qt::AlignVCenter, Face::Unit);
        const QRectF bar(in.left() + nameW, y + 6, in.width() - nameW, 22);
        DrawTrack(p, bar, pct, LoadColor(pct));
        // Dark text on the bright bar and light text on the dark track would need two passes; an outline-free
        // label at the right end only meets the bar on a nearly full drive.
        const QColor ink = pct > 60 ? QColor(20, 20, 22) : Pal().text;
        DrawText(p, bar.adjusted(10, 0, -10, 0), FormatBytes(v.used) + QStringLiteral(" / ") + FormatBytes(v.total), ink,
                 Qt::AlignRight | Qt::AlignVCenter, Face::Small);
        y += 38;
    }
}

void SummaryPage::DrawTop(QPainter& p, const QRectF& r) const {
    DrawRoundedPanel(p, r);
    const QRectF in = r.adjusted(1, 1, -1, -1);
    constexpr double headH = 34, rowH = 30, pad = 12;
    const QStringList heads{QStringLiteral("CPU ↓"), QStringLiteral("GPU"), QStringLiteral("RAM"), QStringLiteral("Disk")};
    const double column = std::min(130.0, in.width() / 7);
    p.fillRect(QRectF(in.left(), in.top() + headH - 1, in.width(), 1), Pal().border);
    DrawText(p, {in.left() + pad, in.top(), in.width() / 2, headH}, QStringLiteral("Top Processes"), Pal().text,
             Qt::AlignLeft | Qt::AlignVCenter, Face::Unit);
    for (int c = 0; c < 4; ++c) {
        const double x = in.right() - (4 - c) * column;
        p.fillRect(QRectF(x, in.top(), 1, headH), Pal().border);
        DrawText(p, {x + pad, in.top(), column - 2 * pad, headH}, heads[c], Pal().text, Qt::AlignLeft | Qt::AlignVCenter, Face::Unit);
    }
    std::vector<const ProcInfo*> procs;
    for (const ProcInfo& pr : sampler_.Processes()) procs.push_back(&pr);
    const size_t n = std::min(static_cast<size_t>(std::max(0.0, (in.height() - headH) / rowH)), procs.size());
    std::partial_sort(procs.begin(), procs.begin() + static_cast<qsizetype>(n), procs.end(), [](const ProcInfo* a, const ProcInfo* b) {
        return a->cpu != b->cpu ? a->cpu > b->cpu : a->memory > b->memory;
    });
    for (size_t i = 0; i < n; ++i)
        DrawTopRow(p, {in.left() + pad, in.top() + headH + rowH * static_cast<double>(i), in.width() - 2 * pad, rowH}, *procs[i], column);
}

void SummaryPage::DrawTopRow(QPainter& p, const QRectF& row, const ProcInfo& pr, double column) const {
    ProgramIcon(pr.name, pr.path).paint(&p, QRect(static_cast<int>(row.left()), static_cast<int>(row.top()) + 7, 16, 16));
    DrawText(p, {row.left() + 26, row.top(), row.width() - 4 * column - 40, row.height()}, pr.name, Pal().text,
             Qt::AlignLeft | Qt::AlignVCenter, Face::Unit);
    const std::pair<QString, QString> cells[] = {{Num(pr.cpu, pr.cpu < 10 ? 1 : 0), QStringLiteral("%")},
                                                 {Num(pr.gpu), QStringLiteral("%")},
                                                 SplitUnit(FormatBytes(pr.memory)),
                                                 pr.io ? SplitUnit(FormatBytes(*pr.io, true)) : std::pair{kDash, QString()}};
    for (int c = 0; c < 4; ++c)
        DrawValueUnit(p, {row.right() - (4 - c) * column + 12, row.top(), column - 12, row.height()}, cells[c].first,
                      cells[c].second, Face::Unit, Face::Small, Qt::AlignRight, Pal().text);
}

}  // namespace

Page* MakeSummaryPage(Context& context) { return new SummaryPage(context); }

}  // namespace tw
