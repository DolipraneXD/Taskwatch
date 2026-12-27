#include "cpu.h"
#include "devices.h"
#include "fixture.h"
#include "format.h"
#include "gpu.h"
#include "memory.h"
#include "power.h"
#include "processes.h"
#include "sampler.h"
#include "sensors.h"

#include <QTest>

#include <cerrno>
#include <csignal>
#include <unistd.h>

using namespace tw;

// Checks each reader against small fixture trees with known answers.
class TestReaders : public QObject {
    Q_OBJECT
private slots:
    void formatsNumbers() {
        QCOMPARE(FormatBytes(512), QString("512 B"));
        QCOMPARE(FormatBytes(1536, true), QString("1.5 KB/s"));
        QCOMPARE(FormatBits(866e6), QString("866.0 Mbps"));
        QCOMPARE(FormatMHz(3200), QString("3.20 GHz"));
        QCOMPARE(FormatMHz(800), QString("800 MHz"));
        QCOMPARE(FormatDuration(90061000), QString("1:01:01:01"));
        QCOMPARE(SplitUnit("3.2 KB/s").second, QString("KB/s"));
        QCOMPARE(SplitUnit("x").first, QString("x"));
    }
    void cpuLoad() {
        const auto a = ParseCpuTimes("cpu  100 0 50 800 50 0 0 0 0 0\ncpu0 1 2 3 4 5 6 7 8\nintr 5\n");
        const auto b = ParseCpuTimes("cpu  130 0 70 840 60 0 0 0 0 0\n");
        QCOMPARE(a.size(), size_t(2));
        const CpuLoad load = LoadBetween(a[0], b[0]);
        QCOMPARE(load.busy, 50.0);
        QCOMPARE(load.kernel, 20.0);
        QCOMPARE(LoadBetween(b[0], a[0]).busy, 0.0);
    }
    void cpuInfoCountsSharedCachesOnce() {
        Fixture f;
        f.Write("proc/cpuinfo", "processor : 0\nmodel name : Test CPU\nflags : fpu avx2\ncpu MHz : 1234.5\n\n"
                                "processor : 1\ncpu MHz : 1000\n");
        for (const char* n : {"0", "1"}) {
            const QString cpu = QString("sys/devices/system/cpu/cpu%1/").arg(n);
            f.Write(cpu + "topology/physical_package_id", "0\n");
            f.Write(cpu + "topology/core_id", "0\n");
            f.Write(cpu + "cache/index0/level", "3\n");
            f.Write(cpu + "cache/index0/type", "Unified\n");
            f.Write(cpu + "cache/index0/size", "2M\n");
            f.Write(cpu + "cache/index0/shared_cpu_list", "0-1\n");
        }
        const CpuInfo info = ReadCpuInfo(f.Roots());
        QCOMPARE(info.name, QString("Test CPU"));
        QCOMPARE(info.threads, 2);
        QCOMPARE(info.cores, 1);
        QCOMPARE(info.caches.at(0).second, 2.0 * 1024 * 1024);
        QCOMPARE(ReadCoreMHz(f.Roots(), 2).at(0), 1234.5);
        f.Write("sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", "3200000\n");
        QCOMPARE(ReadCoreMHz(f.Roots(), 1).at(0), 3200.0);
    }
    void memory() {
        const MemInfo m = ParseMemInfo("MemTotal: 1000 kB\nMemAvailable: 250 kB\nBad\n");
        QCOMPARE(m.used(), 750.0 * 1024);
        QCOMPARE(m.percent(), 75.0);
        QCOMPARE(MemInfo{}.percent(), 0.0);
    }
    void diskAndNetworkRates() {
        Fixture f;
        f.Link("sys/block/sda/device", "sys/devices/sda");
        f.Write("sys/devices/sda/model", "Test Disk\n");
        f.Link("sys/class/net/eth0/device", "sys/devices/eth0");
        f.Write("sys/class/net/eth0/speed", "1000\n");
        f.Write("proc/diskstats", "8 0 sda 10 0 100 5 10 0 100 5 0 100 10\n8 1 sda1 1 0 1 1 1 0 1 1 0 1 1\n");
        f.Write("proc/net/dev", "h\n lo: 9 0 0 0 0 0 0 0 9 0\n eth0: 1000 0 0 0 0 0 0 0 500 0\n");
        DeviceReader reader(f.Roots());
        std::vector<Device> disks, nets;
        SystemStats stats;
        reader.Sample(0, disks, nets, stats);
        f.Write("proc/diskstats", "8 0 sda 12 0 104 9 12 0 108 9 0 600 10\n");
        f.Write("proc/net/dev", "h\n eth0:3000 0 0 0 0 0 0 0 1500 0\n");
        reader.Sample(2, disks, nets, stats);
        QCOMPARE(disks.size(), size_t(1));
        QCOMPARE(disks[0].detail, QString("Test Disk"));
        QCOMPARE(disks[0].v1, 1024.0);
        QCOMPARE(disks[0].v2, 2048.0);
        QCOMPARE(disks[0].v3, 25.0);
        QCOMPARE(disks[0].v4, 2.0);
        QCOMPARE(nets.size(), size_t(1));
        QCOMPARE(stats.netRecv, 1000.0);
        QCOMPARE(stats.netSent, 500.0);
        QCOMPARE(nets[0].v4, 1e9);
        f.Write("proc/diskstats", "");
        reader.Sample(1, disks, nets, stats);
        QVERIFY(disks.empty());
    }
    void processNamesWithBrackets() {
        const auto s = ParseProcStat("42 (a) b (c)) S 7 1 1 0 -1 0 0 0 0 0 30 12 0 0 20 5 3 0 999 0 0");
        QVERIFY(s.has_value());
        QCOMPARE(s->name, QString("a) b (c)"));
        QCOMPARE(s->ppid, 7);
        QCOMPARE(s->cpuTicks, quint64(42));
        QCOMPARE(s->nice, 5);
        QCOMPARE(s->threads, 3);
        QCOMPARE(s->started, quint64(999));
        QVERIFY(!ParseProcStat("").has_value());
        QVERIFY(!ParseProcStat("1 (x) S 1").has_value());
    }
    void processCpuShareAndPidReuse() {
        Fixture f;
        const QByteArray tail = " 0 0 20 0 1 0 ";
        f.Write("proc/42/stat", "42 (worker) S 1 1 1 0 -1 0 0 0 0 0 100 0" + tail + "500 0 0");
        f.Write("proc/42/io", "rchar: 9\nread_bytes: 100\nwrite_bytes: 0\n");
        f.Write("proc/42/statm", "100 50 10 0 0 0 0\n");
        ProcessReader reader(f.Roots());
        QCOMPARE(reader.Sample(1000, 0).at(0).cpu, 0.0);
        f.Write("proc/42/stat", "42 (worker) S 1 1 1 0 -1 0 0 0 0 0 150 0" + tail + "500 0 0");
        f.Write("proc/42/io", "read_bytes: 300\nwrite_bytes: 0\n");
        const ProcInfo p = reader.Sample(1200, 2).at(0);
        QCOMPARE(p.cpu, 25.0);
        QCOMPARE(p.io.value(), 100.0);
        QCOMPARE(p.memory, 40.0 * static_cast<double>(sysconf(_SC_PAGESIZE)));
        QCOMPARE(p.command, QString("[worker]"));
        f.Write("proc/42/stat", "42 (other) S 1 1 1 0 -1 0 0 0 0 0 900 0" + tail + "800 0 0");
        QCOMPARE(reader.Sample(1400, 2).at(0).cpu, 0.0);
    }
    void actionsRefuseReusedPid() {
        const auto self = ParseProcStat(ReadBytes("/proc/self/stat"));
        QCOMPARE(SignalProcess(getpid(), self->started, 0), 0);
        QCOMPARE(SignalProcess(getpid(), self->started + 1, SIGKILL), ESRCH);
        QCOMPARE(SetNice(getpid(), self->started + 1, 5), ESRCH);
        QCOMPARE(SetNice(getpid(), self->started, self->nice), 0);
        ProcInfo init;
        init.pid = 1;
        QVERIFY(IsCriticalProcess(init));
        QVERIFY(StartTimeMs({}, self->started) > 0);
    }
    void sensorsKeepTheirNamesAndDropFakeLimits() {
        Fixture f;
        f.Link("sys/class/hwmon/hwmon3/device", "sys/devices/nvme1");
        f.Write("sys/class/hwmon/hwmon3/name", "nvme\n");
        f.Write("sys/class/hwmon/hwmon3/temp1_input", "41850\n");
        f.Write("sys/class/hwmon/hwmon3/temp1_label", "Composite\n");
        f.Write("sys/class/hwmon/hwmon3/temp1_max", "65261850\n");
        f.Write("sys/class/hwmon/hwmon3/temp1_crit", "84850\n");
        f.Write("sys/class/hwmon/hwmon3/fan1_input", "1200\n");
        const auto r = ReadSensors(f.Roots());
        QCOMPARE(r.size(), size_t(2));
        QCOMPARE(r[1].key, QString("nvme/nvme1/temp1"));
        QCOMPARE(r[1].value, 41.85);
        QCOMPARE(r[1].warning, 0.0);
        QCOMPARE(r[1].critical, 84.85);
        std::vector<TempSensor> list;
        UpdateTemperatures(list, r);
        UpdateTemperatures(list, r);
        QCOMPARE(list.size(), size_t(1));
        QCOMPARE(list[0].kind, QString("Disk"));
        QCOMPARE(list[0].history.filled, 2);
        QCOMPARE(SensorKind("BAT0"), QString("Battery"));
    }
    void cpuPowerSkipsTheRepeatedPackageAndFollowsWrap() {
        Fixture f;
        const auto zone = [&](const QString& id, const QByteArray& name, const QByteArray& uj) {
            f.Write("sys/class/powercap/" + id + "/name", name);
            f.Write("sys/class/powercap/" + id + "/energy_uj", uj);
            f.Write("sys/class/powercap/" + id + "/max_energy_range_uj", "100000000");
        };
        zone("intel-rapl:0", "package-0", "90000000");
        zone("intel-rapl:0:0", "core", "1000000");
        zone("intel-rapl:1", "psys", "5");
        zone("intel-rapl-mmio:0", "package-0", "90000000");
        PowerReader reader(f.Roots());
        SystemStats stats;
        reader.Sample(0, stats);
        zone("intel-rapl:0", "package-0", "10000000");
        zone("intel-rapl:0:0", "core", "11000000");
        reader.Sample(2, stats);
        QVERIFY(stats.hasCpuPower);
        QCOMPARE(stats.cpuPowerW, 10.0);
        QCOMPARE(stats.coresPowerW, 5.0);
        QFile::remove(f.Path("sys/class/powercap/intel-rapl:0/energy_uj"));
        reader.Sample(1, stats);
        QVERIFY(!stats.hasCpuPower);
        QVERIFY(stats.cpuPowerDenied);
    }
    void batteryIgnoresPhonesAndConvertsCharge() {
        Fixture f;
        QVERIFY(!ReadBatteryInfo(f.Roots()).has_value());
        QVERIFY(ReadBatteryState(f.Roots()).onAc);
        f.Write("sys/class/power_supply/AAA/type", "Battery\n");
        f.Write("sys/class/power_supply/AAA/scope", "Device\n");
        f.Write("sys/class/power_supply/AC/type", "Mains\n");
        f.Write("sys/class/power_supply/AC/online", "0\n");
        const QString b = "sys/class/power_supply/BAT0/";
        f.Write(b + "type", "Battery\n");
        f.Write(b + "status", "Discharging\n");
        f.Write(b + "capacity", "50\n");
        f.Write(b + "voltage_min_design", "10000000\n");
        f.Write(b + "voltage_now", "10000000\n");
        f.Write(b + "current_now", "1000000\n");
        f.Write(b + "charge_full_design", "4000000\n");
        f.Write(b + "charge_full", "2000000\n");
        f.Write(b + "charge_now", "1000000\n");
        QCOMPARE(ReadBatteryInfo(f.Roots())->HealthPercent(), 50.0);
        const BatteryState s = ReadBatteryState(f.Roots());
        QVERIFY(s.present && !s.onAc);
        QCOMPARE(s.watts, -10.0);
        QCOMPARE(s.secondsLeft, qint64(3600));
    }
    void gpuTextFormats() {
        const auto n = ParseNvidiaSmi("00000000:01:00.0, 37, 512, 4096, 55, 22.5, NVIDIA GeForce RTX 3050\n");
        QCOMPARE(n.at("0000:01:00.0").load, 37.0);
        QCOMPARE(n.at("0000:01:00.0").powerW, 22.5);
        const auto u = ParseDrmFdinfo("drm-pdev:\t0000:00:02.0\ndrm-client-id:\t7\ndrm-engine-render:\t500 ns\n"
                                      "drm-engine-capacity-video:\t2\ndrm-engine-video:\t100 ns\n");
        QCOMPARE(u->busyNs, quint64(600));
        QVERIFY(!ParseDrmFdinfo("pos: 0\n").has_value());
    }
    void sleepingGpuIsLeftAlone() {
        Fixture f;
        f.Link("sys/class/drm/card0/device", "sys/devices/0000:01:00.0");
        f.Link("sys/devices/0000:01:00.0/driver", "sys/bus/nvidia");
        f.Write("sys/devices/0000:01:00.0/power/runtime_status", "suspended\n");
        f.Link("sys/class/drm/card1/device", "sys/devices/0000:03:00.0");
        f.Link("sys/devices/0000:03:00.0/driver", "sys/bus/amdgpu");
        f.Write("sys/devices/0000:03:00.0/gpu_busy_percent", "64\n");
        f.Write("sys/devices/0000:03:00.0/mem_info_vram_total", "1000\n");
        f.Write("sys/devices/0000:03:00.0/hwmon/hwmon1/temp1_input", "61000\n");
        Sampler s(f.Roots());
        s.SampleAfter(0);
        QCOMPARE(s.gpus.size(), size_t(2));
        QVERIFY(s.gpus[0].asleep);
        QCOMPARE(s.MainGpu()->v1, 64.0);
        QCOMPARE(s.MainGpu()->celsius, 61.0);
    }
    void samplesThisMachine() {
        Sampler s;
        s.Sample();
        QTest::qWait(300);
        s.Sample();
        QVERIFY(s.Stats().mem.total > 0);
        QVERIFY(!s.cores.empty());
        QVERIFY(s.Find(getpid()) != nullptr);
        QVERIFY(s.Find(-1) == nullptr);
        QCOMPARE(s.cpu.filled, 2);
        QVERIFY(s.HottestCelsius() >= s.CpuCelsius());
    }
};

QTEST_GUILESS_MAIN(TestReaders)
#include "test_readers.moc"
