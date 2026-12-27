#include "format.h"
#include "listpage.h"

#include <QDateTime>
#include <QFileDialog>
#include <QLocale>
#include <QSaveFile>
#include <QSlider>

namespace tw {
namespace {

QString TimeText(qint64 ms, const QString& format) { return QLocale::c().toString(QDateTime::fromMSecsSinceEpoch(ms), format); }

// Looks back at the last hour, or at a saved recording: the graph, and the busiest programs at one moment.
class RecorderPage : public ListPage {
public:
    explicit RecorderPage(Context& c)
        : ListPage(c, {{QStringLiteral("Busiest programs then"), 320}, {QStringLiteral("PID"), 90, true}, {QStringLiteral("CPU"), 90, true}, {QStringLiteral("Memory"), 120, true}}) {
        pause_ = AddButton(bar_, QStringLiteral("Pause recording"), this, [this] { TogglePause(); });
        AddButton(bar_, QStringLiteral("Save"), this, [this] { Save(); });
        AddButton(bar_, QStringLiteral("Open"), this, [this] { Open(); });
        live_ = AddButton(bar_, QStringLiteral("Back to live"), this, [this] { BackToLive(); });
        AddButton(bar_, QStringLiteral("Clear"), this, [this] { Clear(); });
        bar_->addStretch();
        canvas_ = new Canvas([this](QPainter& p, const QRectF& r) { Draw(p, r); }, this);
        canvas_->setMinimumHeight(260);
        slider_ = new QSlider(Qt::Horizontal, this);
        slider_->setMaximum(0);
        slider_->setAccessibleName(QStringLiteral("Moment to look at"));
        column_->insertWidget(1, canvas_, 2);
        column_->insertWidget(2, slider_);
        table_->SortBy(2, Qt::DescendingOrder);
        connect(slider_, &QSlider::valueChanged, this, &RecorderPage::ShowMoment);
        live_->setEnabled(false);
    }
    QString Title() const override { return QStringLiteral("Flight Recorder"); }
    void OnTick() override {
        if (opened_) return;
        // At the right end the slider keeps following the newest sample.
        const bool follow = slider_->value() == slider_->maximum();
        const QSignalBlocker quiet(slider_);
        slider_->setMaximum(std::max(0, static_cast<int>(Frames().size()) - 1));
        if (follow) slider_->setValue(slider_->maximum());
        ShowMoment();
    }

private:
    const std::deque<Frame>& Frames() const { return opened_ ? *opened_ : context_.recorder.Frames(); }
    // The sample under the slider, or null when nothing was recorded.
    const Frame* Current() const {
        const auto i = static_cast<size_t>(slider_->value());
        return i < Frames().size() ? &Frames()[i] : nullptr;
    }
    // Fills the table and the line of text for the chosen moment.
    void ShowMoment() {
        std::vector<Row> rows;
        const Frame* f = Current();
        if (f)
            for (const TopProc& t : f->top)
                rows.push_back({QStringLiteral("%1 %2").arg(t.pid).arg(t.name), {{t.name, {}, {}, ProgramIcon(t.name, {})}, {QString::number(t.pid), t.pid, {}, {}}, {Num(t.cpu, 1) + QStringLiteral(" %"), t.cpu, {}, {}}, {FormatBytes(t.memory), t.memory, {}, {}}}});
        table_->SetRows(std::move(rows));
        note_->setText(f ? QStringLiteral("%1 · CPU %2 % · Memory %3 % · Disk %4 read, %5 write · Network %6 down, %7 up")
                               .arg(TimeText(f->timeMs, QStringLiteral("yyyy-MM-dd HH:mm:ss")), Num(f->cpu), Num(f->mem), FormatBytes(f->diskRead, true), FormatBytes(f->diskWrite, true), FormatBytes(f->netRecv, true), FormatBytes(f->netSent, true))
                         : QStringLiteral("Nothing recorded yet."));
        canvas_->update();
    }
    void DrawLine(QPainter& p, const QRectF& r, double Frame::*value, const QColor& color) const {
        const auto& frames = Frames();
        // One point per pixel is all the screen can show.
        const size_t step = std::max<size_t>(1, frames.size() / static_cast<size_t>(std::max(1.0, r.width())));
        QPolygonF line;
        for (size_t i = 0; i < frames.size(); i += step)
            line << QPointF(r.left() + r.width() * static_cast<double>(i) / static_cast<double>(std::max<size_t>(1, frames.size() - 1)), r.bottom() - r.height() * std::clamp(frames[i].*value / 100, 0.0, 1.0));
        p.setPen(QPen(color, 2));
        p.drawPolyline(line);
    }
    // The graph with a mark at the chosen moment.
    void Draw(QPainter& p, const QRectF& r) const {
        const QRectF in = r.adjusted(0, 26, 0, -20);
        p.fillRect(in, Pal().track);
        p.setRenderHint(QPainter::Antialiasing);
        DrawText(p, {in.left(), 0, 80, 22}, QStringLiteral("CPU"), GraphColor(0), Qt::AlignLeft | Qt::AlignVCenter, Face::Strong);
        DrawText(p, {in.left() + 60, 0, 120, 22}, QStringLiteral("Memory"), GraphColor(2), Qt::AlignLeft | Qt::AlignVCenter, Face::Strong);
        DrawText(p, {in.left(), 0, in.width(), 22}, QStringLiteral("100 %"), Pal().muted, Qt::AlignRight | Qt::AlignVCenter, Face::Small);
        const auto& frames = Frames();
        if (frames.empty()) return;
        DrawLine(p, in, &Frame::cpu, GraphColor(0));
        DrawLine(p, in, &Frame::mem, GraphColor(2));
        const double x = in.left() + in.width() * slider_->value() / std::max(1, slider_->maximum());
        p.setPen(QPen(Pal().text, 1, Qt::DashLine));
        p.drawLine(QPointF(x, in.top()), QPointF(x, in.bottom()));
        const QRectF foot(in.left(), in.bottom(), in.width(), 20);
        const QString clock = QStringLiteral("HH:mm:ss");
        DrawText(p, foot, TimeText(frames.front().timeMs, clock), Pal().muted, Qt::AlignLeft | Qt::AlignVCenter, Face::Small);
        DrawText(p, foot, TimeText(frames.back().timeMs, clock), Pal().muted, Qt::AlignRight | Qt::AlignVCenter, Face::Small);
    }
    // Pausing keeps what was recorded.
    void TogglePause() {
        bool& on = context_.recorder.recording;
        on = !on;
        pause_->setText(on ? QStringLiteral("Pause recording") : QStringLiteral("Resume recording"));
    }
    // Doesn't touch an opened file.
    void Clear() {
        if (opened_ || !Confirm(this, QStringLiteral("Clear"), QStringLiteral("Forget everything recorded so far? Saved files stay."))) return;
        context_.recorder.Clear();
        OnTick();
    }
    // The same format as on Windows, so recordings can be exchanged.
    void Save() {
        const QString name = QStringLiteral("Taskwatch-recording-%1.csv").arg(TimeText(QDateTime::currentMSecsSinceEpoch(), QStringLiteral("yyyyMMdd-HHmmss")));
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save recording"), name, QStringLiteral("Recordings (*.csv)"));
        if (path.isEmpty()) return;
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(RecordingToCsv(Frames())) < 0 || !f.commit()) ShowError(this, QStringLiteral("Couldn't save the recording.\n\n") + f.errorString());
    }
    // Recording goes on in the background while a file is shown.
    void Open() {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Open recording"), {}, QStringLiteral("Recordings (*.csv)"));
        if (path.isEmpty()) return;
        auto frames = RecordingFromCsv(ReadBytes(path));
        if (!frames || frames->empty()) return ShowError(this, QStringLiteral("That file isn't a Taskwatch recording: ") + path);
        opened_ = std::move(frames);
        live_->setEnabled(true);
        slider_->setMaximum(static_cast<int>(opened_->size()) - 1);
        slider_->setValue(slider_->maximum());
        ShowMoment();
    }
    // Closes the opened recording.
    void BackToLive() {
        opened_.reset();
        live_->setEnabled(false);
        slider_->setValue(slider_->maximum());
        OnTick();
    }

    std::optional<std::deque<Frame>> opened_;
    Canvas* canvas_;
    QSlider* slider_;
    QPushButton *pause_ = nullptr, *live_ = nullptr;
};

}  // namespace

Page* MakeRecorderPage(Context& context) { return new RecorderPage(context); }

}  // namespace tw
