#include "alerts.h"
#include "bench.h"
#include "connections.h"
#include "events.h"
#include "fixture.h"
#include "monitor.h"
#include "recorder.h"
#include "startup.h"
#include "sysinfo.h"
#include "systemd.h"

#include <QTest>

#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace tw;

// Checks the readers and records behind the system and tools pages.
class TestSystem : public QObject {
    Q_OBJECT
private slots:
    void socketTables() {
        const auto t = ParseSocketTable("head\n"
                                        "0: 0100007F:0277 00000000:0000 0A 0:0 0:0 0 0 0 11 1\n"
                                        "1: 00000000:0016 00000000:0000 0A 0:0 0:0 0 0 0 12 1\n"
                                        "2: 0A01A8C0:C000 08080808:01BB 01 0:0 0:0 0 1000 0 13 1\n"
                                        "3: 0A01A8C0:C001 0101A8C0:01BB 06 0:0 0:0 0 1000 0 14 1\nbad\n", "TCP");
        QCOMPARE(t.size(), size_t(4));
        QCOMPARE(t[0].local, QString("127.0.0.1"));
        QCOMPARE(t[0].localPort, 631);
        QCOMPARE(t[0].exposure, QString("This PC only"));
        QVERIFY(t[1].publicListener);
        QCOMPARE(t[2].remote, QString("8.8.8.8"));
        QCOMPARE(t[2].exposure, QString("Internet"));
        QVERIFY(t[2].connected);
        QCOMPARE(t[3].exposure, QString("Local network"));
        QCOMPARE(t[3].state, QString("Closing"));
        const auto v6 = ParseSocketTable("head\n0: 00000000000000000000000001000000:0050 0000000000000000FFFF00000101A8C0:0001 01 0:0 0:0 0 0 0 1 1\n", "TCPv6");
        QCOMPARE(v6[0].local, QString("::1"));
        QCOMPARE(v6[0].exposure, QString("Local network"));
        // A socket of this process must be found with its owner.
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof(at);
        QVERIFY(bind(fd, reinterpret_cast<sockaddr*>(&at), size) == 0 && listen(fd, 1) == 0);
        QVERIFY(getsockname(fd, reinterpret_cast<sockaddr*>(&at), &size) == 0);
        const auto all = ReadConnections({});
        close(fd);
        const auto mine = std::find_if(all.begin(), all.end(), [&](const Connection& c) { return c.listening && c.localPort == ntohs(at.sin_port); });
        QVERIFY(mine != all.end());
        QCOMPARE(mine->pid, static_cast<int>(getpid()));
    }
    void unitWords() {
        QCOMPARE(StartupText("enabled"), QString("Automatic"));
        QCOMPARE(StartupText("odd"), QString("odd"));
        QCOMPARE(StatusText("active", "running"), QString("Running"));
        QCOMPARE(StatusText("active", "exited"), QString("Finished"));
        QCOMPARE(StatusText("failed", "failed"), QString("Failed"));
        QCOMPARE(StatusText("inactive", "dead"), QString("Stopped"));
    }
    void systemdListsOrExplains() {
        const auto services = ReadServices();
        QVERIFY(!services.items.empty() || !services.error.isEmpty());
        const auto sessions = ReadSessions();
        QVERIFY(sessions.error.isEmpty() || sessions.items.empty());
        ReadUserStartupServices();
    }
    void startupChangesOnlyTheUsersFolder() {
        Fixture f;
        const QByteArray original = "[Desktop Entry]\nName=Tool\nExec=tool --x\n[Desktop Action a]\nHidden=true\nName=No\n";
        f.Write("etc/tool.desktop", original);
        const QString user = f.Path("home/autostart");
        auto items = ReadStartupItems(user, {f.Path("etc")});
        QCOMPARE(items.size(), size_t(1));
        QCOMPARE(items[0].name, QString("Tool"));
        QVERIFY(items[0].enabled && items[0].systemWide);
        QVERIFY(SetStartupEnabled(items[0], user, false));
        QCOMPARE(ReadBytes(f.Path("etc/tool.desktop")), original);
        items = ReadStartupItems(user, {f.Path("etc")});
        QVERIFY(!items.at(0).enabled && !items[0].systemWide);
        QVERIFY(SetStartupEnabled(items[0], user, true));
        QVERIFY(ReadStartupItems(user, {f.Path("etc")}).at(0).enabled);
        QCOMPARE(DesktopValue(ReadBytes(user + "/tool.desktop"), "Exec"), QString("tool --x"));
        QVERIFY(!SetStartupEnabled({}, user, true));
    }
    void journalLines() {
        const auto crash = ParseJournalLine(R"({"MESSAGE":"Process 5 (app) dumped core.\nStack","MESSAGE_ID":"fc2e22bc6ee647b6b90729ab34a250b1",
            "__REALTIME_TIMESTAMP":"2000000","COREDUMP_COMM":"app","COREDUMP_SIGNAL_NAME":"SIGSEGV"})");
        QCOMPARE(crash->kind, QString("App crash"));
        QCOMPARE(crash->timeMs, qint64(2000));
        QCOMPARE(crash->source, QString("app"));
        QCOMPARE(ParseJournalLine(R"({"MESSAGE":"Out of memory: Killed process 7"})")->kind, QString("Out of memory"));
        QCOMPARE(ParseJournalLine(R"({"MESSAGE":"something odd"})")->kind, QString("Kernel error"));
        QCOMPARE(ParseJournalLine(R"({"MESSAGE":[104,105]})")->summary, QString("hi"));
        QCOMPARE(ParseJournalLine(R"({"MESSAGE":"x","MESSAGE_ID":"d9b373ed55a64feb8242e02dbe79a49c","UNIT":"a.service"})")->source, QString("a.service"));
        const auto huge = ParseJournalLine(R"({"MESSAGE":null,"MESSAGE_ID":"fc2e22bc6ee647b6b90729ab34a250b1","COREDUMP_COMM":"big"})");
        QVERIFY(huge && huge->source == "big");
        QVERIFY(!ParseJournalLine("").has_value());
        QVERIFY(EventReport({*crash}).contains("App crash"));
    }
    void bootsWithoutShutdown() {
        const auto e = UncleanBoots(R"([{"boot_id":"a","last_entry":1000000},{"boot_id":"b","last_entry":2000000},{"boot_id":"c","last_entry":3000000}])",
                                    R"({"_BOOT_ID":"a"})");
        QCOMPARE(e.size(), size_t(1));
        QCOMPARE(e[0].timeMs, qint64(2000));
        QVERIFY(UncleanBoots(R"([{"boot_id":"a"},{"boot_id":"b"}])", "").empty());
    }
    void readsTheRealJournal() {
        const EventList l = ReadEvents(1);
        QVERIFY(std::is_sorted(l.events.begin(), l.events.end(), [](const Event& a, const Event& b) { return a.timeMs > b.timeMs; }));
    }
    void pciNames() {
        const QByteArray ids = "# x\n10de  NVIDIA\n\t25a2  GA107M [GeForce RTX 3050 Mobile]\n\t\t1234 5678  Sub\n8086  Intel\n\t46a6  Iris Xe\n";
        QCOMPARE(PciName(ids, "10de", "25a2"), QString("GA107M [GeForce RTX 3050 Mobile]"));
        QCOMPARE(PciName(ids, "8086", "46a6"), QString("Iris Xe"));
        QCOMPARE(PciName(ids, "10de", "46a6"), QString());
        QCOMPARE(PciName(ids, "", ""), QString());
    }
    void systemInfoHasEveryCard() {
        Sampler s;
        s.Sample();
        const auto cards = ReadSystemInfo(s);
        QCOMPARE(cards.size(), size_t(7));
        QVERIFY(!cards[2].facts[0].second.isEmpty());
    }
    void alertsWaitFireAndRest() {
        Fixture f;
        f.Write("proc/meminfo", "MemTotal: 100 kB\nMemAvailable: 5 kB\n");
        Sampler s(f.Roots());
        s.SampleAfter(1);
        AlertBook book(f.Path("rules.tsv"), f.Path("history.tsv"));
        AlertRule rule;
        rule.metric = AlertMetric::Memory;
        rule.seconds = 10;
        AlertRule app;
        app.metric = AlertMetric::AppCpu;
        app.app = "tab\there";
        book.SetRules({rule, app});
        QVERIFY(book.Check(s, 1000).empty());
        QVERIFY(book.Check(s, 10000).empty());
        QCOMPARE(book.Check(s, 11000).size(), size_t(1));
        QVERIFY(book.Check(s, 60000).empty());
        const AlertBook again(f.Path("rules.tsv"), f.Path("history.tsv"));
        QCOMPARE(again.Rules().size(), size_t(2));
        QCOMPARE(again.Rules()[0].seconds, 10);
        QCOMPARE(again.Rules()[1].app, QString("tab here"));
        QCOMPARE(again.History().size(), size_t(1));
        QCOMPARE(RuleText(rule), QString("Memory usage above 90 % for 10 s"));
        QVERIFY(RuleText(app).contains("of tab"));
        book.ClearHistory();
        QVERIFY(book.History().empty());
    }
    void recordingsKeepTheWindowsLayout() {
        const QByteArray csv = "utc_filetime,cpu_percent,x\r\n133500000000000000,12.5,40,1,2,3,4,2024-01-17 10:40:00,a.exe|7|3.5|1000;b|8|1|2\r\nbad\n";
        const auto frames = RecordingFromCsv(csv);
        QCOMPARE(frames->size(), size_t(1));
        QCOMPARE(frames->front().cpu, 12.5);
        QCOMPARE(frames->front().timeMs, qint64(1705526400000));
        QCOMPARE(frames->front().top[0].memory, 1000.0);
        const auto again = RecordingFromCsv(RecordingToCsv(*frames));
        QCOMPARE(again->front().timeMs, frames->front().timeMs);
        QCOMPARE(again->front().top.size(), size_t(2));
        QVERIFY(!RecordingFromCsv("hello").has_value());
        Sampler s;
        s.Sample();
        Recorder r;
        for (int i = 0; i < 3601; ++i) r.Record(s, i);
        QCOMPARE(r.Frames().size(), size_t(3600));
        QCOMPARE(r.Frames().front().timeMs, qint64(1));
        r.recording = false;
        r.Record(s, 9999);
        QCOMPARE(r.Frames().back().timeMs, qint64(3600));
    }
    void benchmarksRunAndAreRemembered() {
        Fixture f;
        BenchControl control;
        const BenchSize small{0.05, 0.05, 4 * 1024 * 1024};
        const BenchResult cpu = RunCpuBench(control, small);
        QVERIFY(cpu.error.isEmpty() && cpu.metrics[1].value > 0);
        // A temporary folder may be in memory, which has no direct access, so the build folder is used.
        const BenchResult disk = RunDiskBench(QDir::currentPath(), control, small);
        QVERIFY2(disk.error.isEmpty(), qPrintable(disk.error));
        QVERIFY(disk.metrics[0].value > 0 && disk.metrics[2].value > 0);
        QVERIFY(QDir().entryList({".taskwatch-benchmark*"}, QDir::Files | QDir::Hidden).isEmpty());
        QVERIFY(!RunDiskBench(QDir::currentPath(), control, {1, 1, qint64(1) << 60}).error.isEmpty());
        control.cancel = true;
        QCOMPARE(RunCpuBench(control, small).error, QString("Stopped."));
        AppendBenchHistory(f.Path("b.tsv"), cpu);
        AppendBenchHistory(f.Path("b.tsv"), disk);
        const auto history = LoadBenchHistory(f.Path("b.tsv"));
        QCOMPARE(history.size(), size_t(2));
        QCOMPARE(history[1].metrics[2].unit, QString("per second"));
    }
    void sensorStatsAndBatteryHistory() {
        SensorStats stats;
        stats.Add({{"k", "c", "d", "n", "%", 10}});
        stats.Add({{"k", "c", "d", "n", "%", 30}});
        QCOMPARE(stats.Entries()[0].min, 10.0);
        QCOMPARE(stats.Entries()[0].max, 30.0);
        QCOMPARE(stats.Entries()[0].Average(), 20.0);
        Fixture f;
        BatteryState b;
        b.present = true;
        b.percent = 80;
        BatteryHistory h(f.Path("h.tsv"));
        h.Add(b, 1000000);
        h.Add(b, 1000500);
        h.Add(b, 1060000);
        QCOMPARE(h.Samples().size(), size_t(2));
        h.Add(b, 1000000 + qint64(9) * 24 * 3600 * 1000);
        QCOMPARE(BatteryHistory(f.Path("h.tsv")).Samples().size(), size_t(1));
    }
    void powerUsesTheBatteryWhenItDrains() {
        Fixture f;
        Sampler s(f.Roots());
        QVERIFY(!EstimatePower(s, 40, 88).known);
        s.battery = {true, false, false, false, 50, -12, 0, 0, -1};
        QCOMPARE(EstimatePower(s, 40, 88).watts, 12.0);
        QVERIFY(EstimatePower(s, 40, 88).measured);
        QVERIFY(!AllReadings(s).empty());
    }
};

QTEST_GUILESS_MAIN(TestSystem)
#include "test_system.moc"
