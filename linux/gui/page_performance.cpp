#include "format.h"
#include "page.h"

#include <QKeyEvent>
#include <QMouseEvent>

#include <cmath>

namespace tw {
namespace {

constexpr double kListWidth = 230, kItem = 62;

// One thing that can be graphed: the CPU, the memory, or a device.
struct Item {
    QString key, title, line;
    const Series* mini = nullptr;
    double max = 100;
};

QString Percent(double v) { return Num(v) + QStringLiteral(" %"); }

// A list of devices with small graphs at the left, and the chosen one in full at the right.
class PerformancePage : public Page {
public:
    explicit PerformancePage(Context& c) : Page(c) { setFocusPolicy(Qt::StrongFocus); }
    QString Title() const override { return QStringLiteral("Performance"); }

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    std::vector<Item> Items() const;
    int Current(const std::vector<Item>& items) const;
    void Choose(int index);
    void DrawItem(QPainter& p, const QRectF& r, const Item& item, bool current) const;
    void DrawCpu(QPainter& p, const QRectF& r) const;
    void DrawMemory(QPainter& p, const QRectF& r) const;
    void DrawDisk(QPainter& p, const QRectF& r, const Device& d) const;
    void DrawNet(QPainter& p, const QRectF& r, const Device& d) const;
    void DrawGpu(QPainter& p, const QRectF& r, const Device& d) const;
    void DrawDevice(QPainter& p, const QRectF& r) const;
    QString selected_ = QStringLiteral("cpu");
};

// Splits the page into a graph above and rows of facts below.
std::pair<QRectF, QRectF> Split(const QRectF& r, size_t facts, int columns) {
    const double below = std::ceil(static_cast<double>(facts) / columns) * kKeyValueRow;
    return {{r.left(), r.top(), r.width(), r.height() - below - 12}, {r.left(), r.bottom() - below, r.width(), below}};
}

// The list at the left: processor, memory, then every device.
std::vector<Item> PerformancePage::Items() const {
    const SystemStats& st = sampler_.Stats();
    std::vector<Item> items{
        {QStringLiteral("cpu"), QStringLiteral("CPU"), Percent(st.cpu) + QStringLiteral("  ") + FormatMHz(st.cpuMHz), &sampler_.cpu},
        {QStringLiteral("mem"), QStringLiteral("Memory"),
         FormatBytes(st.mem.used()) + QStringLiteral(" / ") + FormatBytes(st.mem.total), &sampler_.mem}};
    for (const Device& d : sampler_.disks) items.push_back({d.key, d.label, Percent(d.v3), &d.s3});
    for (const Device& d : sampler_.nets)
        items.push_back({d.key, d.label, QStringLiteral("↓ %1  ↑ %2").arg(FormatBits(d.v1 * 8), FormatBits(d.v2 * 8)), &d.s1,
                         NiceMax(d.s1.peak())});
    for (const Device& d : sampler_.gpus)
        items.push_back({d.key, d.label, d.asleep ? QStringLiteral("Asleep") : Percent(d.v1), &d.s1});
    return items;
}

// The chosen entry. Devices can disappear, so it falls back to the first one.
int PerformancePage::Current(const std::vector<Item>& items) const {
    for (size_t i = 0; i < items.size(); ++i)
        if (items[i].key == selected_) return static_cast<int>(i);
    return 0;
}

// Remembers the device by its key, because positions change when something is plugged in.
void PerformancePage::Choose(int index) {
    const auto items = Items();
    if (index < 0 || index >= static_cast<int>(items.size())) return;
    selected_ = items[static_cast<size_t>(index)].key;
    update();
}

// A click on the list chooses the device.
void PerformancePage::mousePressEvent(QMouseEvent* e) {
    if (e->position().x() < kListWidth) Choose(static_cast<int>(e->position().y() / kItem));
}

// Up and Down do the same for the keyboard.
void PerformancePage::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Down)
        Choose(Current(Items()) + 1);
    else if (e->key() == Qt::Key_Up)
        Choose(Current(Items()) - 1);
    else
        Page::keyPressEvent(e);
}

// Double-clicking the CPU graph switches between one graph and one per core.
void PerformancePage::mouseDoubleClickEvent(QMouseEvent* e) {
    if (e->position().x() < kListWidth || selected_ != QLatin1String("cpu")) return;
    g_settings.perCore = !g_settings.perCore;
    g_settings.Save();
    update();
}

// A small graph with a name and the newest value.
void PerformancePage::DrawItem(QPainter& p, const QRectF& r, const Item& item, bool current) const {
    if (current) p.fillRect(r, Pal().selection);
    const QRectF graph(r.left() + 8, r.top() + 10, 60, r.height() - 20);
    p.fillRect(graph, Pal().track);
    DrawSeries(p, graph, *item.mini, item.max, GraphColor(0), 1);
    const double x = graph.right() + 10, w = r.right() - x - 6;
    DrawText(p, {x, r.top() + 10, w, 20}, item.title, Pal().text, Qt::AlignLeft | Qt::AlignVCenter, current ? Face::Strong : Face::Unit);
    DrawText(p, {x, r.top() + 30, w, 20}, item.line, Pal().muted, Qt::AlignLeft | Qt::AlignVCenter, Face::Small);
}

// The list and the details of the chosen entry.
void PerformancePage::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const auto items = Items();
    const int current = Current(items);
    for (size_t i = 0; i < items.size(); ++i)
        DrawItem(p, {0, kItem * static_cast<double>(i), kListWidth, kItem}, items[i], static_cast<int>(i) == current);
    p.fillRect(QRectF(kListWidth + 8, 0, 1, height()), Pal().border);
    const QRectF right(kListWidth + 24, 4, width() - kListWidth - 32, height() - 8);
    if (current == 0)
        DrawCpu(p, right);
    else if (current == 1)
        DrawMemory(p, right);
    else
        DrawDevice(p, right);
}

// Each kind of device has its own details.
void PerformancePage::DrawDevice(QPainter& p, const QRectF& r) const {
    for (const Device& d : sampler_.disks)
        if (d.key == selected_) DrawDisk(p, r, d);
    for (const Device& d : sampler_.nets)
        if (d.key == selected_) DrawNet(p, r, d);
    for (const Device& d : sampler_.gpus)
        if (d.key == selected_) DrawGpu(p, r, d);
}

// One graph for the whole processor, or one per core.
void PerformancePage::DrawCpu(QPainter& p, const QRectF& r) const {
    const SystemStats& st = sampler_.Stats();
    const CpuInfo& cpu = sampler_.Cpu();
    KeyValues facts{{QStringLiteral("Utilization"), Percent(st.cpu)},
                    {QStringLiteral("Speed"), FormatMHz(st.cpuMHz)},
                    {QStringLiteral("Processes"), QString::number(st.processes)},
                    {QStringLiteral("Threads"), QString::number(st.threads)},
                    {QStringLiteral("Up time"), FormatDuration(st.uptimeMs)},
                    {QStringLiteral("Maximum speed"), FormatMHz(cpu.maxMHz)},
                    {QStringLiteral("Cores"), QString::number(cpu.cores)},
                    {QStringLiteral("Logical processors"), QString::number(cpu.threads)},
                    {QStringLiteral("Kernel time"), Percent(st.kernel)}};
    for (const auto& [name, size] : cpu.caches) facts.emplace_back(name + QStringLiteral(" cache"), FormatBytes(size));
    const auto [graph, below] = Split(r, facts.size(), 4);
    if (g_settings.perCore) {
        DrawText(p, {graph.left(), graph.top(), graph.width(), 24}, cpu.name, Pal().text, Qt::AlignLeft | Qt::AlignVCenter, Face::Strong);
        DrawCoreGrid(p, graph.adjusted(0, 30, 0, 0), sampler_.cores);
    } else {
        DrawGraphPanel(p, graph, QStringLiteral("CPU"), cpu.name,
                       {{QStringLiteral("Utilization"), &sampler_.cpu, GraphColor(0)}, {QStringLiteral("Kernel"), &sampler_.kernel, GraphColor(2)}},
                       100, QStringLiteral("100 %"));
    }
    DrawKeyValues(p, below, facts, 4);
}

// How the memory is used, and what could be given back.
void PerformancePage::DrawMemory(QPainter& p, const QRectF& r) const {
    const MemInfo& m = sampler_.Stats().mem;
    const KeyValues facts{{QStringLiteral("In use"), FormatBytes(m.used())},
                          {QStringLiteral("Available"), FormatBytes(m.available)},
                          {QStringLiteral("Cached"), FormatBytes(m.cached)},
                          {QStringLiteral("Buffers"), FormatBytes(m.buffers)},
                          {QStringLiteral("Committed"), FormatBytes(m.committed)},
                          {QStringLiteral("Commit limit"), FormatBytes(m.commitLimit)},
                          {QStringLiteral("Swap in use"), FormatBytes(m.swapTotal - m.swapFree)},
                          {QStringLiteral("Swap size"), FormatBytes(m.swapTotal)},
                          {QStringLiteral("Kernel (slab)"), FormatBytes(m.slab)},
                          {QStringLiteral("Waiting to be written"), FormatBytes(m.dirty)}};
    const auto [graph, below] = Split(r, facts.size(), 4);
    DrawGraphPanel(p, graph, QStringLiteral("Memory"), FormatBytes(m.total), {{QStringLiteral("In use"), &sampler_.mem, GraphColor(1)}}, 100,
                   FormatBytes(m.total));
    DrawKeyValues(p, below, facts, 4);
}

// Activity on top, speeds below.
void PerformancePage::DrawDisk(QPainter& p, const QRectF& r, const Device& d) const {
    const KeyValues facts{{QStringLiteral("Active time"), Percent(d.v3)},
                          {QStringLiteral("Average response time"), Num(d.v4, 1) + QStringLiteral(" ms")},
                          {QStringLiteral("Read speed"), FormatBytes(d.v1, true)},
                          {QStringLiteral("Write speed"), FormatBytes(d.v2, true)}};
    const auto [graphs, below] = Split(r, facts.size(), 4);
    const double half = (graphs.height() - 12) / 2, top = NiceMax(std::max(d.s1.peak(), d.s2.peak()));
    DrawGraphPanel(p, {graphs.left(), graphs.top(), graphs.width(), half}, d.label, d.detail,
                   {{QStringLiteral("Active time"), &d.s3, GraphColor(0)}}, 100, QStringLiteral("100 %"));
    DrawGraphPanel(p, {graphs.left(), graphs.bottom() - half, graphs.width(), half}, QStringLiteral("Transfer rate"), {},
                   {{QStringLiteral("Read"), &d.s1, GraphColor(1)}, {QStringLiteral("Write"), &d.s2, GraphColor(2)}}, top, FormatBytes(top, true));
    DrawKeyValues(p, below, facts, 4);
}

// Both directions share a scale, so they can be compared.
void PerformancePage::DrawNet(QPainter& p, const QRectF& r, const Device& d) const {
    const KeyValues facts{{QStringLiteral("Receive"), FormatBits(d.v1 * 8)},
                          {QStringLiteral("Send"), FormatBits(d.v2 * 8)},
                          {QStringLiteral("Link speed"), d.v4 > 0 ? FormatBits(d.v4) : QStringLiteral("Not reported")}};
    const auto [graph, below] = Split(r, facts.size(), 4);
    const double top = NiceMax(std::max(d.s1.peak(), d.s2.peak()));
    DrawGraphPanel(p, graph, d.label, {},
                   {{QStringLiteral("Receive"), &d.s1, GraphColor(1)}, {QStringLiteral("Send"), &d.s2, GraphColor(2)}}, top, FormatBytes(top, true));
    DrawKeyValues(p, below, facts, 4);
}

// Load and memory of the card.
void PerformancePage::DrawGpu(QPainter& p, const QRectF& r, const Device& d) const {
    // Sensors that a card doesn't have read 0.
    const auto known = [](double v, const QString& text) { return v > 0 ? text : QStringLiteral("—"); };
    const KeyValues facts{{QStringLiteral("Utilization"), d.asleep ? QStringLiteral("Asleep") : Percent(d.v1)},
                          {QStringLiteral("Dedicated GPU memory"), known(d.v4, FormatBytes(d.v2) + QStringLiteral(" / ") + FormatBytes(d.v4))},
                          {QStringLiteral("Temperature"), known(d.celsius, Num(d.celsius) + QStringLiteral(" °C"))},
                          {QStringLiteral("Power"), known(d.powerW, Num(d.powerW, 1) + QStringLiteral(" W"))},
                          {QStringLiteral("Fan speed"), known(d.fanRpm, Num(d.fanRpm) + QStringLiteral(" RPM"))},
                          {QStringLiteral("PCI address"), d.key}};
    const auto [graph, below] = Split(r, facts.size(), 4);
    DrawGraphPanel(p, graph, d.label, d.detail, {{QStringLiteral("Utilization"), &d.s1, GraphColor(0)}}, 100, QStringLiteral("100 %"));
    DrawKeyValues(p, below, facts, 4);
}

}  // namespace

Page* MakePerformancePage(Context& context) { return new PerformancePage(context); }

}  // namespace tw
