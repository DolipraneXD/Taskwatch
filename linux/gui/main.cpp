#include "desktop.h"
#include "mainwindow.h"

#include <QApplication>

// The other copy is asked before anything is loaded, so starting twice feels instant.
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Taskwatch"));
    QApplication::setApplicationVersion(QStringLiteral(TW_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("taskwatch"));
    // The style sheet needs a style that lets it draw everything.
    QApplication::setStyle(QStringLiteral("Fusion"));
    QApplication::setWindowIcon(tw::AppIcon());
    QApplication::setQuitOnLastWindowClosed(false);
    if (tw::RaiseOtherInstance()) return 0;
    tw::g_settings.Load();
    tw::RefreshTheme();
    tw::Context context;
    tw::MainWindow window(context);
    // Two copies may have started at the same moment.
    if (!tw::BecomeOnlyInstance(&window)) return 0;
    window.show();
    return QApplication::exec();
}
