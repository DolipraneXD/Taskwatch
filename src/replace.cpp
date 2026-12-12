#include "shell.h"

#include <shellapi.h>

#include <cwchar>

namespace tw {

namespace {

// Windows runs the "Debugger" of an Image File Execution Options entry instead of the image itself, so pointing
// taskmgr.exe's entry at Taskwatch makes Ctrl+Shift+Esc (and every other way of opening Task Manager) open it.
constexpr wchar_t kIfeoBase[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\";
constexpr wchar_t kTaskManagerImage[] = L"taskmgr.exe";
// Only taskmgr.exe, or a throwaway name used by Taskwatch's own tests, may be targeted.
constexpr wchar_t kTestImagePrefix[] = L"zz-taskwatch-test";

std::wstring SelfPath() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}

bool AllowedImage(const std::wstring& image) {
    return lstrcmpiW(image.c_str(), kTaskManagerImage) == 0 ||
           (image.size() > wcslen(kTestImagePrefix) &&
            CompareStringOrdinal(image.c_str(), static_cast<int>(wcslen(kTestImagePrefix)), kTestImagePrefix,
                                 static_cast<int>(wcslen(kTestImagePrefix)), TRUE) == CSTR_EQUAL);
}

std::wstring ReadDebugger(const std::wstring& image) {
    wchar_t buf[1024];
    DWORD size = sizeof(buf);
    std::wstring key = kIfeoBase + image;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Debugger", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, buf,
                     &size) != ERROR_SUCCESS)
        return L"";
    return buf;
}

std::wstring DebuggerExe(const std::wstring& debugger) {
    if (!debugger.empty() && debugger.front() == L'"') {
        size_t end = debugger.find(L'"', 1);
        return debugger.substr(1, end == std::wstring::npos ? std::wstring::npos : end - 1);
    }
    return debugger.substr(0, debugger.find(L' '));
}

ReplaceState StateFor(const std::wstring& image, std::wstring* debuggerOut) {
    std::wstring debugger = ReadDebugger(image);
    if (debuggerOut) *debuggerOut = debugger;
    if (debugger.empty()) return ReplaceState::Off;
    std::wstring exe = DebuggerExe(debugger);
    if (lstrcmpiW(exe.c_str(), SelfPath().c_str()) == 0) return ReplaceState::Ours;
    std::wstring file = exe.substr(exe.find_last_of(L'\\') + 1);
    return lstrcmpiW(file.c_str(), L"Taskwatch.exe") == 0 ? ReplaceState::OursMoved : ReplaceState::Other;
}

// Requires administrator rights. Removing only ever deletes a value that points at a Taskwatch.exe.
DWORD WriteReplace(bool enable, const std::wstring& image) {
    if (!AllowedImage(image)) return ERROR_INVALID_PARAMETER;
    std::wstring key = kIfeoBase + image;
    if (enable) {
        HKEY h = nullptr;
        LSTATUS st = RegCreateKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY,
                                     nullptr, &h, nullptr);
        if (st != ERROR_SUCCESS) return static_cast<DWORD>(st);
        std::wstring value = L"\"" + SelfPath() + L"\"";
        st = RegSetValueExW(h, L"Debugger", 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                            static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(h);
        return static_cast<DWORD>(st);
    }
    ReplaceState state = StateFor(image, nullptr);
    if (state == ReplaceState::Off) return ERROR_SUCCESS;
    if (state == ReplaceState::Other) return ERROR_ACCESS_DENIED;
    HKEY h = nullptr;
    LSTATUS st = RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &h);
    if (st != ERROR_SUCCESS) return static_cast<DWORD>(st);
    st = RegDeleteValueW(h, L"Debugger");
    RegCloseKey(h);
    if (image != kTaskManagerImage) RegDeleteKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), KEY_WOW64_64KEY, 0);
    return static_cast<DWORD>(st);
}

// Runs this exe elevated with --replace-taskmgr and waits for its exit code.
DWORD RunElevatedHelper(HWND owner, bool enable) {
    std::wstring self = SelfPath();
    std::wstring args = std::wstring(L"--replace-taskmgr ") + (enable ? L"on" : L"off");
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = self.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) return GetLastError();
    DWORD code = ERROR_TIMEOUT;
    if (sei.hProcess) {
        if (WaitForSingleObject(sei.hProcess, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(sei.hProcess, &code);
        CloseHandle(sei.hProcess);
    }
    return code;
}

}  // namespace

ReplaceState QueryReplaceState(std::wstring* debugger) { return StateFor(kTaskManagerImage, debugger); }

void ToggleReplaceTaskManager(HWND owner) {
    std::wstring current;
    ReplaceState state = QueryReplaceState(&current);
    bool enable = state != ReplaceState::Ours;
    std::wstring self = SelfPath();

    if (enable) {
        std::wstring msg = L"Open Taskwatch instead of Windows Task Manager?\n\nCtrl+Shift+Esc, the taskbar menu and "
                           L"every other way of opening Task Manager will start:\n" +
                           self +
                           L"\n\nIf you later move or delete this file, Task Manager won't open until you turn this "
                           L"off again (Options menu) — so keep Taskwatch in a permanent folder.";
        if (state == ReplaceState::Other)
            msg = L"Another program already replaces Task Manager:\n" + current + L"\n\nReplace it with Taskwatch?\n\n" +
                  msg;
        if (state == ReplaceState::OursMoved)
            msg = L"Task Manager currently points to an old Taskwatch location:\n" + current + L"\n\n" + msg;
        if (!ConfirmBox(owner, msg, L"Replace Task Manager")) return;
    } else if (!ConfirmBox(owner, L"Restore Windows Task Manager for Ctrl+Shift+Esc?", L"Replace Task Manager")) {
        return;
    }

    DWORD err = IsElevated() ? WriteReplace(enable, kTaskManagerImage) : RunElevatedHelper(owner, enable);
    if (err == ERROR_CANCELLED) return;
    if (err != ERROR_SUCCESS) {
        InfoBox(owner, L"Couldn't change the Task Manager setting.\n\n" + ErrorText(err), MB_ICONERROR);
        return;
    }
    ReplaceState now = QueryReplaceState();
    InfoBox(owner, now == ReplaceState::Ours ? L"Done. Ctrl+Shift+Esc now opens Taskwatch."
                                             : L"Done. Ctrl+Shift+Esc opens Windows Task Manager again.");
}

bool RunReplaceHelper(int& exitCode) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool handled = false;
    if (argv && argc >= 3 && lstrcmpiW(argv[1], L"--replace-taskmgr") == 0) {
        handled = true;
        bool on = lstrcmpiW(argv[2], L"on") == 0;
        std::wstring image = kTaskManagerImage;
        if (argc >= 5 && lstrcmpiW(argv[3], L"--image") == 0) image = argv[4];
        exitCode = (on || lstrcmpiW(argv[2], L"off") == 0) ? static_cast<int>(WriteReplace(on, image))
                                                            : static_cast<int>(ERROR_INVALID_PARAMETER);
    } else if (argv && argc >= 2 && lstrcmpiW(argv[1], L"--uninstall-cleanup") == 0) {
        // Run by the uninstaller: give Ctrl+Shift+Esc back to Task Manager, but only when it points at this very
        // exe. A replacement that points at another copy of Taskwatch, or at another program, is left alone.
        handled = true;
        exitCode = StateFor(kTaskManagerImage, nullptr) == ReplaceState::Ours
                       ? static_cast<int>(WriteReplace(false, kTaskManagerImage))
                       : 0;
    }
    if (argv) LocalFree(argv);
    return handled;
}

}  // namespace tw
