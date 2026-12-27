#include "bench.h"
#include "desktop.h"
#include "mainwindow.h"
#include "table.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <csignal>

using namespace tw;

// Clicks through the pages the way a user does. Only a process that the test starts itself is ever ended, and
// nothing on this PC is changed.
class TestActions : public QObject {
    Q_OBJECT
    QTemporaryDir home_;
    std::unique_ptr<Context> context_;
    std::unique_ptr<MainWindow> window_;

    Page* Open(const QString& title) {
        for (int i = 0; i < window_->PageCount(); ++i) {
            if (window_->PageAt(i)->Title() != title) continue;
            window_->ShowPage(i);
            return window_->PageAt(i);
        }
        return nullptr;
    }
    static QPushButton* Button(QWidget* in, const QString& text) {
        for (QPushButton* b : in->findChildren<QPushButton*>())
            if (b->text() == text) return b;
        return nullptr;
    }
    // Answers the next dialog once it opens.
    static void Answer(const std::function<void(QWidget*)>& answer) {
        QTimer::singleShot(150, qApp, [answer] {
            QWidget* dialog = QApplication::activeModalWidget();
            QVERIFY(dialog);
            answer(dialog);
        });
    }
    static void Press(QWidget* dialog, bool yes) {
        auto* box = qobject_cast<QMessageBox*>(dialog);
        QVERIFY(box);
        box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel)->click();
    }

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, home_.path());
        QApplication::setStyle(QStringLiteral("Fusion"));
        QApplication::setQuitOnLastWindowClosed(false);
        for (const char* name : {"alert-rules.tsv", "alert-history.tsv", "benchmarks.tsv"}) QFile::remove(AppDataFile(QLatin1String(name)));
        g_settings = {};
        g_settings.tempAlerts = g_settings.batteryLowAlert = g_settings.trayIcon = false;
        g_settings.intervalMs = 0;
        RefreshTheme();
        context_ = std::make_unique<Context>();
        window_ = std::make_unique<MainWindow>(*context_);
        window_->show();
        window_->Tick();
    }
    void endTaskAsksFirst() {
        QProcess child;
        child.start("sleep", {"600"});
        QVERIFY(child.waitForStarted());
        Page* page = Open("Processes");
        window_->Tick();
        const ProcInfo* p = context_->sampler.Find(static_cast<int>(child.processId()));
        QVERIFY(p);
        auto* table = page->findChild<Table*>();
        table->SelectKey(QStringLiteral("%1.%2").arg(p->pid).arg(p->started));
        QVERIFY(table->SelectedText().contains("sleep"));
        Answer([](QWidget* d) { Press(d, false); });
        Button(page, "End task")->click();
        QVERIFY(!child.waitForFinished(200));
        Answer([](QWidget* d) { Press(d, true); });
        Button(page, "End task")->click();
        QVERIFY(child.waitForFinished(3000));
    }
    void criticalProcessesAreRefused() {
        ProcInfo init;
        init.pid = 1;
        init.name = "init";
        bool refused = false;
        Answer([&](QWidget* d) {
            refused = qobject_cast<QMessageBox*>(d)->text().contains("critical");
            d->close();
        });
        EndProcess(window_.get(), init, SIGTERM);
        QVERIFY(refused);
    }
    void filterNarrowsTheList() {
        Page* page = Open("Services");
        auto* table = page->findChild<Table*>();
        QTest::qWait(500);
        page->FocusFilter();
        page->findChild<QLineEdit*>()->setText("no-such-service-name");
        QCOMPARE(table->VisibleRows(), 0);
        QVERIFY(!Button(page, "Stop")->isEnabled());
    }
    void alertRuleLifeCycle() {
        Page* page = Open("Alerts");
        Answer([](QWidget* d) {
            d->findChild<QComboBox*>()->setCurrentIndex(static_cast<int>(AlertMetric::AppMemory));
            // Any program above 0 MB: true on every PC.
            d->findChild<QAbstractSpinBox*>()->findChild<QLineEdit*>()->setText("0");
            const QString shots = qEnvironmentVariable("TW_SHOTS");
            if (!shots.isEmpty()) d->grab().save(shots + "/rule.png");
            qobject_cast<QDialog*>(d)->accept();
        });
        Button(page, "Add rule")->click();
        QCOMPARE(context_->alerts.Rules().size(), size_t(1));
        QCOMPARE(context_->alerts.Rules()[0].metric, AlertMetric::AppMemory);
        auto* table = page->findChild<Table*>();
        table->SelectKey("0");
        Answer([](QWidget* d) { qobject_cast<QDialog*>(d)->accept(); });
        Button(page, "Edit")->click();
        Button(page, "Turn off")->click();
        QVERIFY(!context_->alerts.Rules()[0].enabled);
        table->SelectKey("0");
        Button(page, "Turn on")->click();
        QVERIFY(context_->alerts.Rules()[0].enabled);
        table->SelectKey("0");
        Button(page, "Remove")->click();
        QVERIFY(context_->alerts.Rules().empty());
        Button(page, "Clear history")->click();
    }
    void recorderPausesAndFollows() {
        Page* page = Open("Flight Recorder");
        const size_t before = context_->recorder.Frames().size();
        window_->Tick();
        QCOMPARE(context_->recorder.Frames().size(), before + 1);
        auto* slider = page->findChild<QSlider*>();
        QCOMPARE(slider->value(), slider->maximum());
        Button(page, "Pause recording")->click();
        window_->Tick();
        QCOMPARE(context_->recorder.Frames().size(), before + 1);
        Button(page, "Resume recording")->click();
        slider->setValue(0);
        window_->Tick();
        QCOMPARE(slider->value(), 0);
        Answer([](QWidget* d) { Press(d, true); });
        Button(page, "Clear")->click();
        QVERIFY(context_->recorder.Frames().empty());
    }
    void benchmarkStops() {
        Page* page = Open("Benchmarks");
        Button(page, "CPU")->click();
        QVERIFY(!Button(page, "Run all")->isEnabled());
        QTest::qWait(150);
        Button(page, "Stop")->click();
        QTRY_VERIFY_WITH_TIMEOUT(Button(page, "Run all")->isEnabled(), 5000);
        QVERIFY(LoadBenchHistory(AppDataFile("benchmarks.tsv")).empty());
    }
    void eventsAndConnectionsFilter() {
        Page* events = Open("Crashes & events");
        QTRY_VERIFY_WITH_TIMEOUT(events->findChildren<QComboBox*>().at(1)->count() > 0, 10000);
        events->findChild<QComboBox*>()->setCurrentIndex(0);
        Page* connections = Open("Connections");
        QTest::qWait(400);
        for (int i = 0; i < 5; ++i) connections->findChild<QComboBox*>()->setCurrentIndex(i);
    }
    void treeViewKeepsEveryProcess() {
        Page* page = Open("Processes");
        page->findChild<QCheckBox*>()->setChecked(true);
        window_->Tick();
        QCOMPARE(page->findChild<Table*>()->VisibleRows(), static_cast<int>(context_->sampler.Processes().size()));
        page->findChild<QCheckBox*>()->setChecked(false);
    }
    void detailsWindowOpens() {
        const ProcInfo* self = context_->sampler.Find(static_cast<int>(QCoreApplication::applicationPid()));
        QVERIFY(self);
        ShowProcessDetails(window_.get(), context_->sampler, *self);
        QTest::qWait(100);
        for (QDialog* d : window_->findChildren<QDialog*>()) d->close();
    }
    void hardwareWatchTellsOnce() {
        g_settings.batteryLowAlert = g_settings.batteryFullAlert = g_settings.tempAlerts = true;
        Sampler s;
        s.battery.present = true;
        s.battery.percent = 10;
        TempSensor hot;
        hot.key = hot.name = "x";
        hot.celsius = 101;
        s.sensors = {hot};
        HardwareWatch watch;
        QCOMPARE(watch.Check(s, 1000).size(), size_t(2));
        QCOMPARE(watch.Check(s, 2000).size(), size_t(0));
        // Ten minutes later the sensor is still hot, but the battery was already mentioned.
        QCOMPARE(watch.Check(s, 700000).size(), size_t(1));
        s.sensors.clear();
        s.battery.onAc = true;
        s.battery.percent = 90;
        QCOMPARE(watch.Check(s, 800000).size(), size_t(1));
        g_settings.batteryLowAlert = g_settings.batteryFullAlert = g_settings.tempAlerts = false;
    }
    void settingsSurviveARestart() {
        g_settings.restOfPcW = 77;
        g_settings.Save();
        g_settings = {};
        g_settings.Load();
        QCOMPARE(g_settings.restOfPcW, 77);
        // The test's folder, and not the user's own configuration.
        QVERIFY(QDir(home_.path()).exists("Taskwatch"));
    }
    void trayHidesAndExitStillQuits() {
        window_->ToggleVisible();
        QVERIFY(!window_->isVisible());
        const size_t before = context_->recorder.Frames().size();
        window_->Tick();
        QCOMPARE(context_->recorder.Frames().size(), before + 1);
        window_->ToggleVisible();
        QVERIFY(window_->isVisible());
        window_->hide();
        // Leaves the event loop only when closing the hidden window quits the program.
        QTimer::singleShot(0, window_.get(), [this] { window_->close(); });
        bool timedOut = false;
        QTimer::singleShot(3000, qApp, [&] {
            timedOut = true;
            QApplication::exit();
        });
        QApplication::exec();
        QVERIFY(!timedOut);
    }
    void runCommandNeedsAProgram() {
        QVERIFY(!RunCommand("  "));
        QVERIFY(!RunCommand("no-such-program-at-all"));
        QVERIFY(RunCommand("true"));
    }
};

QTEST_MAIN(TestActions)
#include "test_actions.moc"
