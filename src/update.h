#pragma once
#include "common.h"

#include <atomic>
#include <functional>

namespace tw {

// Updates come from the public DolipraneXD/Taskwatch-releases repository on GitHub. This is the only place
// Taskwatch goes online, and only when the user clicks "Check for updates" or turns on the weekly check.
struct UpdateInfo {
    bool ok = false;     // the check itself worked
    std::wstring error;  // why it didn't
    std::wstring latest; // e.g. "1.6.0"
    bool newer = false;  // latest is newer than this build
    std::wstring notes, pageUrl, setupUrl, setupName, sumsUrl;
};

const wchar_t* CurrentVersion();
// Compares "1.6.0"-style versions: negative, zero or positive like strcmp.
int CompareVersions(const std::wstring& a, const std::wstring& b);

// Blocking network calls; run them off the UI thread.
UpdateInfo CheckForUpdate();
// Downloads the installer to a temp folder and checks it against the release's SHA256SUMS.txt.
// `progress` gets 0..1; `cancel` stops it. On success `path` is the verified installer.
bool DownloadUpdate(const UpdateInfo& info, std::wstring& path, std::wstring& error,
                    const std::function<void(double)>& progress, const std::atomic<bool>& cancel);
// Starts the verified installer silently (elevated if needed); it replaces the files and starts Taskwatch again.
// The caller should exit straight after it returns true.
bool LaunchInstaller(const std::wstring& path, std::wstring& error);

// The update window: checks, shows what's new, downloads and installs.
void ShowUpdateWindow(HWND owner);
// Weekly background check when the setting is on; called after each sampler tick.
void MaybeAutoCheckForUpdates();
// Version found by the background check that the user hasn't installed yet, or empty.
const std::wstring& PendingUpdateVersion();

}  // namespace tw
