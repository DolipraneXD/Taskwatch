#pragma once
#include "chrome.h"
#include "page.h"

#include <QMainWindow>
#include <QStackedWidget>
#include <QTimer>

class QAction;
class QMenu;
class QSystemTrayIcon;

namespace tw {

// The window: sidebar, page title, the current page and the status line. It also drives the sampling timer.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(Context& context, QWidget* parent = nullptr);
    // Opens a page by its place in the sidebar.
    void ShowPage(int index);
    int PageCount() const { return static_cast<int>(pages_.size()); }
    Page* PageAt(int index) const { return pages_.at(static_cast<size_t>(index)); }
    // Takes one sample and refreshes what is visible.
    void Tick();
    // A click on the tray icon: hides the window, or brings it back. Sampling and alerts go on while it is hidden.
    void ToggleVisible();

public slots:
    // Shows the window and asks the desktop to bring it to the front.
    Q_SCRIPTABLE void Raise();

protected:
    void paintEvent(QPaintEvent*) override;
    void closeEvent(QCloseEvent* e) override;
    void changeEvent(QEvent* e) override;

private:
    // Creates every page and its entry in the sidebar.
    void AddPages();
    // Refreshes the line at the bottom.
    void UpdateStatus();
    // Opens the settings at the mouse pointer.
    void ShowSettingsMenu();
    // Opens the themes and skins at the mouse pointer.
    void ShowThemeMenu();
    // Repaints everything in the chosen theme.
    void ApplyTheme();
    // Sets up the keys that work everywhere.
    void AddShortcuts();
    // Changes how often samples are taken.
    void SetInterval(int ms);
    // Fills the submenu with the update speeds.
    void AddSpeeds(QMenu& menu);
    // Lets the user start a program.
    void RunNewTask();
    // Adds or removes the tray icon to match the settings.
    void UpdateTray();

    Context& context_;
    Sampler& sampler_;
    Sidebar* sidebar_ = nullptr;
    StatusStrip* status_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    std::vector<Page*> pages_;
    QTimer timer_;
    QSystemTrayIcon* tray_ = nullptr;
    int current_ = 0;
    quint64 samples_ = 0;
};

}  // namespace tw
