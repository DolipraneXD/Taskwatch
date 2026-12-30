#include "mainwindow.h"

#include <QApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace tw;

// Opens every page on this machine's real data in both themes. Set TW_SHOTS to a folder to keep the pictures.
class TestPages : public QObject {
    Q_OBJECT
    QTemporaryDir home_;
private slots:
    void initTestCase() {
        // Keeps the user's own settings and skins out of the test.
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, home_.path());
        QApplication::setQuitOnLastWindowClosed(false);
        QApplication::setStyle(QStringLiteral("Fusion"));
    }
    void everyPageDraws_data() {
        QTest::addColumn<int>("theme");
        QTest::newRow("dark") << int(ThemeDark);
        QTest::newRow("light") << int(ThemeLight);
    }
    void everyPageDraws() {
        QFETCH(int, theme);
        g_settings = {};
        g_settings.theme = theme;
        g_settings.tempAlerts = g_settings.batteryLowAlert = g_settings.trayIcon = false;
        RefreshTheme();
        Context context;
        MainWindow window(context);
        window.resize(1280, 820);
        window.show();
        for (int i = 0; i < 6; ++i) {
            QTest::qWait(250);
            window.Tick();
        }
        const QString shots = qEnvironmentVariable("TW_SHOTS");
        for (int i = 0; i < window.PageCount(); ++i) {
            window.ShowPage(i);
            // Lists that load on another thread need a moment.
            QTest::qWait(400);
            const QImage image = window.grab().toImage();
            QVERIFY(!image.isNull());
            if (!shots.isEmpty())
                QVERIFY(image.save(QStringLiteral("%1/%2-%3.png").arg(shots, QTest::currentDataTag()).arg(i, 2, 10, QLatin1Char('0'))));
        }
    }
};

QTEST_MAIN(TestPages)
#include "test_pages.moc"
