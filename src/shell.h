#pragma once
#include "common.h"

namespace tw {

// Implemented in main.cpp.
void ShowMainWindow();
void TogglePopout();
void ExitApp();
void RestartAsAdministrator();  // asks for elevation, then closes this instance

// Icons drawn at runtime.
HICON MakeAppIcon(int size);
HICON MakeMeterIcon(int size, double cpuPercent, double memPercent);

// Notification-area icon (tray.cpp).
void TraySync();  // adds or removes the icon to match g_settings.trayIcon
void TrayUpdate();
void TrayRemove();
// Shows a warning balloon from the tray icon; flashes the taskbar button instead when the icon is off.
// Clicking the balloon opens Taskwatch, then runs `onClick` when one is given.
void TrayNotify(const std::wstring& title, const std::wstring& text, void (*onClick)() = nullptr);
bool TrayHandleMessage(UINT msg, WPARAM wp, LPARAM lp);  // true when msg belonged to the tray

// Always-on-top mini window (popout.cpp).
void PopoutSync();  // shows or hides it to match g_settings.popout
void PopoutTick();
void PopoutRetheme();

// Replacing Windows Task Manager (replace.cpp).
enum class ReplaceState { Off, Ours, OursMoved, Other };
ReplaceState QueryReplaceState(std::wstring* debugger = nullptr);
void ToggleReplaceTaskManager(HWND owner);
// Handles `--replace-taskmgr on|off` (the elevated helper) and `--uninstall-cleanup` (run by the uninstaller).
// Returns true if the command line was one of them.
bool RunReplaceHelper(int& exitCode);

}  // namespace tw
