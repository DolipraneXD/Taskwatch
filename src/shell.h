#pragma once
#include "common.h"

namespace tw {

// Implemented in main.cpp.
void ShowMainWindow();
void TogglePopout();
void ExitApp();

// Icons drawn at runtime.
HICON MakeAppIcon(int size);
HICON MakeMeterIcon(int size, double cpuPercent, double memPercent);

// Notification-area icon (tray.cpp).
void TraySync();  // adds or removes the icon to match g_settings.trayIcon
void TrayUpdate();
void TrayRemove();
// Shows a warning balloon from the tray icon; flashes the taskbar button instead when the icon is off.
void TrayNotify(const std::wstring& title, const std::wstring& text);
bool TrayHandleMessage(UINT msg, WPARAM wp, LPARAM lp);  // true when msg belonged to the tray

// Always-on-top mini window (popout.cpp).
void PopoutSync();  // shows or hides it to match g_settings.popout
void PopoutTick();
void PopoutRetheme();

// Replacing Windows Task Manager (replace.cpp).
enum class ReplaceState { Off, Ours, OursMoved, Other };
ReplaceState QueryReplaceState(std::wstring* debugger = nullptr);
void ToggleReplaceTaskManager(HWND owner);
// Handles `--replace-taskmgr on|off`, used by the elevated helper. Returns true if the command line was one.
bool RunReplaceHelper(int& exitCode);

}  // namespace tw
