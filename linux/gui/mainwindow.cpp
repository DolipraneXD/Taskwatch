#include "mainwindow.h"

#include "desktop.h"
#include "format.h"
#include "widgets.h"

#include <QApplication>
#include <QCloseEvent>
#include <QCursor>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QShortcut>
#include <QSystemTrayIcon>
#include <QUrl>
#include <QVBoxLayout>

#include <unistd.h>

namespace tw {
namespace {

constexpr int kHeader = 48;

// A checkable menu entry for a yes/no setting.
void AddToggle(QMenu& menu, const QString& text, bool& value, const std::function<void()>& changed = {}) {
    QAction* a = menu.addAction(text);
    a->setCheckable(true);
    a->setChecked(value);
    QObject::connect(a, &QAction::toggled, &menu, [&value, changed](bool on) {
        value = on;
        g_settings.Save();
        if (changed) changed();
    });
}

}  // namespace

MainWindow::MainWindow(Context& context, QWidget* parent)
    : QMainWindow(parent), context_(context), sampler_(context.sampler) {
    setWindowTitle(QStringLiteral("Taskwatch"));
    setMinimumSize(900, 620);
    auto* centre = new QWidget(this);
    // The window itself paints the header and the card behind the page.
    centre->setAttribute(Qt::WA_NoSystemBackground);
    sidebar_ = new Sidebar(centre);
    status_ = new StatusStrip(centre);
    stack_ = new QStackedWidget(centre);
    auto* right = new QVBoxLayout;
    right->setContentsMargins(16, kHeader, 16, 0);
    right->setSpacing(14);
    right->addWidget(stack_, 1);
    auto* row = new QHBoxLayout(centre);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    auto* column = new QVBoxLayout;
    column->setSpacing(6);
    column->addLayout(right, 1);
    column->addWidget(status_);
    row->addWidget(sidebar_);
    row->addLayout(column, 1);
    setCentralWidget(centre);

    AddPages();
    AddShortcuts();
    UpdateTray();
    connect(sidebar_, &Sidebar::PageChosen, this, &MainWindow::ShowPage);
    connect(sidebar_, &Sidebar::SettingsClicked, this, &MainWindow::ShowSettingsMenu);
    connect(sidebar_, &Sidebar::ThemeClicked, this, &MainWindow::ShowThemeMenu);
    connect(&timer_, &QTimer::timeout, this, &MainWindow::Tick);
    if (g_settings.intervalMs > 0) timer_.start(g_settings.intervalMs);
    if (!restoreGeometry(g_settings.geometry)) resize(1280, 820);
    Tick();
    ShowPage(std::clamp(g_settings.defaultPage, 0, PageCount() - 1));
}

// The order here is the order in the sidebar. PCs without a battery don't get the Battery page.
void MainWindow::AddPages() {
    struct Entry {
        Page* page;
        Glyph glyph;
        bool divider;
    };
    std::vector<Entry> entries{{MakeSummaryPage(context_), Glyph::Home, false},
                               {MakePerformancePage(context_), Glyph::Chart, false},
                               {MakeProcessesPage(context_), Glyph::List, false},
                               {MakeSystemInfoPage(context_), Glyph::Info, false},
                               {MakeStartupPage(context_), Glyph::Play, false},
                               {MakeUsersPage(context_), Glyph::People, false},
                               {MakeServicesPage(context_), Glyph::Gear, false},
                               {MakePowerPage(context_), Glyph::Bolt, true},
                               {MakeTempsPage(context_), Glyph::Thermometer, false},
                               {MakeSensorsPage(context_), Glyph::Pulse, false},
                               {MakeBenchmarksPage(context_), Glyph::Stopwatch, false},
                               {MakeRecorderPage(context_), Glyph::Record, false},
                               {MakeConnectionsPage(context_), Glyph::Globe, false},
                               {MakeAlertsPage(context_), Glyph::Bell, false},
                               {MakeEventsPage(context_), Glyph::Warning, false}};
    if (ReadBatteryInfo(sampler_.Root())) entries.push_back({MakeBatteryPage(context_), Glyph::Battery, false});
    std::vector<NavItem> items;
    for (const Entry& e : entries) {
        auto* holder = new QWidget;
        auto* layout = new QVBoxLayout(holder);
        const int inset = e.page->Framed() ? 10 : 0;
        layout->setContentsMargins(inset, inset, inset, inset);
        layout->addWidget(e.page);
        stack_->addWidget(holder);
        pages_.push_back(e.page);
        items.push_back({e.page->Title(), e.glyph, e.divider});
    }
    sidebar_->SetItems(items);
}

// The page refreshes itself at once instead of waiting for the next sample.
void MainWindow::ShowPage(int index) {
    current_ = index;
    stack_->setCurrentIndex(index);
    sidebar_->SetCurrent(index);
    PageAt(index)->OnShown();
    update();
}

// Samples even when the window is hidden, because alerts and records depend on it. Only drawing is skipped.
void MainWindow::Tick() {
    for (const AlertEvent& e : context_.Tick()) Notify(e.title, e.text);
    ++samples_;
    if (tray_) tray_->setToolTip(QStringLiteral("CPU %1 % · Memory %2 %").arg(Num(sampler_.Stats().cpu), Num(sampler_.Stats().mem.percent())));
    if (isVisible() && !isMinimized()) PageAt(current_)->OnTick();
    UpdateStatus();
}

// The line at the bottom of the window.
void MainWindow::UpdateStatus() {
    const SystemStats& st = sampler_.Stats();
    QStringList parts{timer_.isActive() || samples_ < 2 ? QStringLiteral("Sampling healthy") : QStringLiteral("Sampling paused"),
                      QStringLiteral("%1 processes").arg(st.processes), QStringLiteral("Sample %1").arg(samples_),
                      geteuid() == 0 ? QStringLiteral("Root") : QStringLiteral("Standard user")};
    if (sampler_.battery.present) parts << QStringLiteral("Battery %1 %").arg(sampler_.battery.percent);
    parts << QStringLiteral("No network access");
    status_->Set(parts, FormatDuration(st.uptimeMs));
}

// The header and the frame around the page; everything else draws itself.
void MainWindow::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Pal().surface);
    const QRect area(stack_->mapTo(this, QPoint(0, 0)), stack_->size());
    DrawText(p, {area.left() + 2.0, 0, area.width() - 2.0, kHeader}, PageAt(current_)->Title(), Pal().text,
             Qt::AlignLeft | Qt::AlignVCenter, Face::Title);
    if (PageAt(current_)->Framed()) DrawRoundedPanel(p, area);
}

// Applies and remembers a change from the theme menu.
void MainWindow::ApplyTheme() {
    RefreshTheme();
    g_settings.Save();
    update();
}

// These work on every page.
void MainWindow::AddShortcuts() {
    const auto add = [this](const QKeySequence& keys, const std::function<void()>& run) { connect(new QShortcut(keys, this), &QShortcut::activated, this, run); };
    add(QKeySequence::Find, [this] { PageAt(current_)->FocusFilter(); });
    add(QKeySequence(Qt::CTRL | Qt::Key_N), [this] { RunNewTask(); });
    add(QKeySequence::Quit, [this] { close(); });
}

// 0 pauses the sampling.
void MainWindow::SetInterval(int ms) {
    g_settings.intervalMs = ms;
    g_settings.Save();
    if (ms > 0) {
        timer_.start(ms);
    } else {
        timer_.stop();
    }
    UpdateStatus();
}

// The speeds of the Windows version.
void MainWindow::AddSpeeds(QMenu& menu) {
    const std::pair<QString, int> speeds[] = {{QStringLiteral("Fast (4 per second)"), 250}, {QStringLiteral("High (2 per second)"), 500},
                                              {QStringLiteral("Normal (1 per second)"), 1000}, {QStringLiteral("Slow (every 2 seconds)"), 2000},
                                              {QStringLiteral("Paused"), 0}};
    for (const auto& [text, ms] : speeds) {
        QAction* a = menu.addAction(text, this, [this, ms = ms] { SetInterval(ms); });
        a->setCheckable(true);
        a->setChecked(g_settings.intervalMs == ms);
    }
}

// Built anew each time, so the marks always match the settings.
void MainWindow::ShowSettingsMenu() {
    QMenu menu(this);
    menu.addAction(QStringLiteral("Run new task…"), QKeySequence(Qt::CTRL | Qt::Key_N), this, &MainWindow::RunNewTask);
    menu.addSeparator();
    AddSpeeds(*menu.addMenu(QStringLiteral("Update speed")));
    QAction* first = menu.addAction(QStringLiteral("Open Taskwatch on this page"), this, [this] {
        g_settings.defaultPage = current_;
        g_settings.Save();
    });
    first->setCheckable(true);
    first->setChecked(g_settings.defaultPage == current_);
    menu.addSeparator();
    AddToggle(menu, QStringLiteral("Tray icon"), g_settings.trayIcon, [this] { UpdateTray(); });
    AddToggle(menu, QStringLiteral("Hide when minimized"), g_settings.hideWhenMinimized);
    AddToggle(menu, QStringLiteral("Warn when hardware runs hot"), g_settings.tempAlerts);
    menu.addSeparator();
    menu.addAction(QStringLiteral("Taskwatch " TW_VERSION))->setEnabled(false);
    menu.addAction(QStringLiteral("Exit"), QKeySequence(QKeySequence::Quit), this, &MainWindow::close);
    menu.exec(QCursor::pos());
}

// Asks for a command line and starts it.
void MainWindow::RunNewTask() {
    bool ok = false;
    const QString line = QInputDialog::getText(this, QStringLiteral("Run new task"), QStringLiteral("Program and its options:"), QLineEdit::Normal, {}, &ok);
    if (ok && !line.trimmed().isEmpty() && !RunCommand(line)) ShowError(this, QStringLiteral("Couldn't start that program. Check the spelling."));
}

// Safe to call at any time; it does nothing when the icon is already as it should be.
void MainWindow::UpdateTray() {
    if (!g_settings.trayIcon) {
        delete tray_;
        tray_ = nullptr;
        return;
    }
    if (tray_) return;
    tray_ = new QSystemTrayIcon(AppIcon(), this);
    auto* menu = new QMenu(this);
    menu->addAction(QStringLiteral("Show or hide Taskwatch"), this, &MainWindow::ToggleVisible);
    menu->addAction(QStringLiteral("Exit"), this, &MainWindow::close);
    tray_->setContextMenu(menu);
    connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason why) {
        if (why == QSystemTrayIcon::Trigger) ToggleVisible();
    });
    tray_->show();
}

// Many Linux desktops have no minimize button, so this is how the window gets out of the way.
void MainWindow::ToggleVisible() {
    if (isVisible() && !isMinimized()) {
        hide();
    } else {
        Raise();
    }
}

// Undoes minimizing as well. Some desktops only mark the window instead of bringing it forward.
void MainWindow::Raise() {
    setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    raise();
    activateWindow();
}

// Hides the window instead of minimizing it, when the user chose that.
void MainWindow::changeEvent(QEvent* e) {
    QMainWindow::changeEvent(e);
    // Without a tray there would be no way to get the window back.
    const bool canHide = tray_ && g_settings.hideWhenMinimized && QSystemTrayIcon::isSystemTrayAvailable();
    if (e->type() == QEvent::WindowStateChange && isMinimized() && canHide) QTimer::singleShot(0, this, &QWidget::hide);
}

// Built-in themes, then the user's skins.
void MainWindow::ShowThemeMenu() {
    QMenu menu(this);
    const auto choice = [&](const QString& text, bool checked, const std::function<void()>& apply) {
        QAction* a = menu.addAction(text, this, [this, apply] {
            apply();
            ApplyTheme();
        });
        a->setCheckable(true);
        a->setChecked(checked);
    };
    const std::pair<QString, int> themes[] = {
        {QStringLiteral("Dark"), ThemeDark}, {QStringLiteral("Light"), ThemeLight}, {QStringLiteral("Same as system"), ThemeSystem}};
    for (const auto& [text, value] : themes)
        choice(text, g_settings.skin.isEmpty() && g_settings.theme == value, [value = value] {
            g_settings.theme = value;
            g_settings.skin.clear();
        });
    menu.addSeparator();
    for (const Skin& s : LoadSkins()) choice(s.name, g_settings.skin == s.id, [id = s.id] { g_settings.skin = id; });
    menu.addSeparator();
    menu.addAction(QStringLiteral("Open skins folder"), this, [] { QDesktopServices::openUrl(QUrl::fromLocalFile(SkinsFolder())); });
    menu.exec(QCursor::pos());
}

// Remembers the window's size and place.
void MainWindow::closeEvent(QCloseEvent* e) {
    g_settings.geometry = saveGeometry();
    g_settings.Save();
    QMainWindow::closeEvent(e);
    // Closing a dialog while the window is in the tray must not end the program, so only this does.
    QApplication::quit();
}

}  // namespace tw
