#include "format.h"
#include "gpubench.h"
#include "listpage.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QLocale>
#include <QOffscreenSurface>
#include <QProgressBar>
#include <QTimer>

#include <memory>

namespace tw {
namespace {

// The name in the table and in messages.
QString KindName(BenchKind k) {
    if (k == BenchKind::Cpu) return QStringLiteral("CPU");
    return k == BenchKind::Gpu ? QStringLiteral("GPU") : QStringLiteral("Disk");
}

// All values of one result in a single line.
QString MetricsText(const BenchResult& r) {
    QStringList parts;
    for (const BenchMetric& m : r.metrics) parts << QStringLiteral("%1 %2 %3").arg(m.name, Num(m.value, m.value < 100 ? 1 : 0), m.unit);
    return parts.join(QStringLiteral("  ·  "));
}

// Runs the tests one after another on another thread and lists every result.
class BenchmarksPage : public ListPage {
public:
    explicit BenchmarksPage(Context& c)
        : ListPage(c, {{QStringLiteral("Time"), 150}, {QStringLiteral("Test"), 70}, {QStringLiteral("On"), 280}, {QStringLiteral("Result"), 200}}) {
        const auto run = [this](const QString& text, std::deque<BenchKind> kinds) {
            starts_.push_back(AddButton(bar_, text, this, [this, kinds] { Start(kinds); }));
        };
        run(QStringLiteral("Run all"), {BenchKind::Cpu, BenchKind::Gpu, BenchKind::Disk});
        run(QStringLiteral("CPU"), {BenchKind::Cpu});
        run(QStringLiteral("GPU"), {BenchKind::Gpu});
        run(QStringLiteral("Disk"), {BenchKind::Disk});
        starts_.push_back(AddButton(bar_, QStringLiteral("Disk test folder…"), this, [this] { ChooseFolder(); }));
        stop_ = AddButton(bar_, QStringLiteral("Stop"), this, [this] { Stop(); });
        bar_->addStretch();
        starts_.push_back(AddButton(bar_, QStringLiteral("Clear history"), this, [this] { ClearHistory(); }));
        progress_ = new QProgressBar(this);
        progress_->setTextVisible(false);
        progress_->setRange(0, 1000);
        progress_->setAccessibleName(QStringLiteral("Test progress"));
        column_->insertWidget(1, progress_);
        table_->SortBy(0, Qt::DescendingOrder);
        table_->SetEmptyText(QStringLiteral("No results yet. Close other programs first for steady numbers."));
        poll_.setInterval(100);
        connect(&poll_, &QTimer::timeout, this, [this] { progress_->setValue(static_cast<int>(control_->progress * 1000)); });
        SetRunning(false);
        Show();
    }
    // A test still running keeps its own reference to the controls and stops soon after.
    ~BenchmarksPage() override { control_->cancel = true; }
    QString Title() const override { return QStringLiteral("Benchmarks"); }
    // Samples don't matter here.
    void OnTick() override {}

private:
    // Only one test may run at a time, or they would slow each other down.
    void SetRunning(bool on) {
        for (QPushButton* b : starts_) b->setEnabled(!on);
        stop_->setEnabled(on);
        progress_->setValue(0);
        if (on) return poll_.start();
        poll_.stop();
        note_->setText(QStringLiteral("Benchmarks run on this PC only; nothing is uploaded. The disk test writes 1 GB to %1.").arg(QDir::toNativeSeparators(folder_)));
    }
    // Takes the tests one by one from a queue.
    void Start(std::deque<BenchKind> kinds) {
        queue_ = std::move(kinds);
        control_ = std::make_shared<BenchControl>();
        SetRunning(true);
        Next();
    }
    // Starts the next test, or ends the run when there is none or the user pressed Stop.
    void Next() {
        if (queue_.empty() || control_->cancel) return SetRunning(false);
        const BenchKind kind = queue_.front();
        queue_.pop_front();
        note_->setText(QStringLiteral("Testing the %1…").arg(KindName(kind)));
        std::shared_ptr<QOffscreenSurface> surface;
        if (kind == BenchKind::Gpu) surface = MakeSurface();
        const auto work = [kind, surface, control = control_, folder = folder_] {
            if (kind == BenchKind::Cpu) return RunCpuBench(*control);
            return kind == BenchKind::Gpu ? RunGpuBench(*surface, *control) : RunDiskBench(folder, *control);
        };
        // Holding the surface here too makes the UI thread the last to let go of it.
        RunAsync(this, work, [this, surface](const BenchResult& r) { Finish(r); });
    }
    // OpenGL needs something to draw on, even when nobody sees it.
    static std::shared_ptr<QOffscreenSurface> MakeSurface() {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        // deleteLater, because the last reference may be dropped on the test's thread.
        std::shared_ptr<QOffscreenSurface> surface(new QOffscreenSurface, [](QOffscreenSurface* s) { s->deleteLater(); });
        surface->setFormat(format);
        surface->create();
        return surface;
    }
    // Stopped tests leave no result, because half a test says nothing.
    void Finish(const BenchResult& r) {
        if (r.error.isEmpty()) {
            AppendBenchHistory(file_, r);
            Show();
        } else if (!control_->cancel) {
            ShowError(this, QStringLiteral("The %1 test failed.\n\n%2").arg(KindName(r.kind), r.error));
        }
        Next();
    }
    void Stop() { control_->cancel = true; }
    // The folder decides which drive is tested.
    void ChooseFolder() {
        const QString folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Folder on the drive to test"), folder_);
        if (!folder.isEmpty()) folder_ = folder;
        SetRunning(false);
    }
    // Can't be undone, so it asks first.
    void ClearHistory() {
        if (!Confirm(this, QStringLiteral("Clear history"), QStringLiteral("Delete all earlier results?"))) return;
        QFile::remove(file_);
        Show();
    }
    // Reads the file each time; it is short.
    void Show() {
        std::vector<Row> rows;
        for (const BenchResult& r : LoadBenchHistory(file_)) {
            const QString time = QLocale::c().toString(QDateTime::fromMSecsSinceEpoch(r.timeMs), QStringLiteral("yyyy-MM-dd HH:mm"));
            rows.push_back({QStringLiteral("%1 %2").arg(r.timeMs).arg(rows.size()), {{time, r.timeMs, {}, {}}, {KindName(r.kind), {}, {}, {}}, {r.target, {}, {}, {}}, {MetricsText(r), {}, {}, {}}}});
        }
        table_->SetRows(std::move(rows));
    }

    const QString file_ = AppDataFile(QStringLiteral("benchmarks.tsv"));
    QString folder_ = QDir::homePath();
    std::shared_ptr<BenchControl> control_ = std::make_shared<BenchControl>();
    std::deque<BenchKind> queue_;
    std::vector<QPushButton*> starts_;
    QPushButton* stop_ = nullptr;
    QProgressBar* progress_;
    QTimer poll_;
};

}  // namespace

Page* MakeBenchmarksPage(Context& context) { return new BenchmarksPage(context); }

}  // namespace tw
