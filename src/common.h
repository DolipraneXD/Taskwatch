#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>

#include <string>
#include <vector>

namespace tw {

extern HINSTANCE g_inst;
extern HWND g_main;
extern HFONT g_font, g_fontBold, g_fontSmall;
extern double g_scale;

inline int S(int px) { return static_cast<int>(px * g_scale + 0.5); }
inline ULONGLONG ToU64(const FILETIME& ft) {
    return (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}
template <class T>
int Cmp(const T& a, const T& b) {
    return (a > b) - (a < b);
}

std::wstring FormatBytes(double bytes, bool perSecond);
std::wstring FormatDuration(ULONGLONG ms);
std::wstring ErrorText(DWORD err);
std::wstring Lower(std::wstring s);
bool Contains(const std::wstring& haystackLower, const std::wstring& needleLower);
bool IsElevated();
bool ConfirmBox(HWND owner, const std::wstring& text, const wchar_t* title);
void InfoBox(HWND owner, const std::wstring& text, UINT icon = MB_ICONINFORMATION);
void ReportActionError(HWND owner, DWORD err, const std::wstring& subject);
void CopyToClipboard(HWND owner, const std::wstring& text);
void OpenFileLocation(const std::wstring& path);
void ShowFileProperties(HWND owner, const std::wstring& path);
std::wstring FilePublisher(const std::wstring& path);

struct ColumnDef {
    const wchar_t* title;
    int width;
    int fmt;
};
HWND CreateListView(HWND parent, int id, const ColumnDef* cols, int count);
HWND CreateButton(HWND parent, int id, const wchar_t* text);
HWND CreateCheckbox(HWND parent, int id, const wchar_t* text);
HWND CreateLabel(HWND parent, const wchar_t* text);
HWND CreateFilterBox(HWND parent, int id, const wchar_t* cue);
void SetSortArrow(HWND lv, int col, bool asc, int count);
void SetListCount(HWND lv, int count);
void SelectIndex(HWND lv, int index);
int SelectedIndex(HWND lv);
POINT ContextMenuPoint(HWND lv, LPARAM lp);
std::wstring WindowText(HWND h);
// Shows `wnd` and runs a modal loop (owner disabled, Tab/Esc handled) until it is destroyed.
void RunModal(HWND wnd, HWND owner);
// A file in %LOCALAPPDATA%\Taskwatch, creating the folder if needed.
std::wstring AppDataFile(const wchar_t* name);

struct Settings {
    UINT intervalMs = 1000;
    bool alwaysOnTop = false;
    bool perCore = false;
    bool treeView = false;
    int defaultPage = 0;
    int theme = 2;  // ThemeChoice; dark by default, like TMOG
    bool trayIcon = true;
    bool hideWhenMinimized = false;
    bool popout = false;
    int popoutX = -1, popoutY = -1;
    int popoutOpacity = 100;
    bool tempAlerts = true;
    std::wstring skin;  // skin file name without extension; empty for the built-in look
    bool batteryLowAlert = true, batteryFullAlert = false;
    int batteryLowPercent = 20, batteryFullPercent = 80;
    bool autoUpdateCheck = false;   // weekly update check; off unless the user turns it on
    DWORD lastUpdateCheckDay = 0;   // days since 1601-01-01 (UTC) of the last weekly check
    RECT window{};                  // main window position when it last closed (workspace coordinates); empty if never
    bool windowMaximized = false;
    // Whole-PC power estimate: GPU board power (0: from the card's name), rest of the PC, power supply efficiency.
    int gpuBoardW = 0, restOfPcW = 40, psuEfficiency = 88;
    void Load();
    void Save() const;
};
extern Settings g_settings;
void ApplySettings();

class Page {
public:
    virtual ~Page() = default;
    virtual const wchar_t* Title() const = 0;
    void Create(HWND parent);
    HWND Hwnd() const { return hwnd_; }
    virtual void OnTick() {}
    virtual void OnShown() {}
    virtual void FocusFilter() {}
    virtual void OnSettingsChanged() {}
    // False for pages that draw their own panels; otherwise the main window frames the page in one panel.
    virtual bool Framed() const { return true; }
    virtual LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

protected:
    virtual void OnCreate() = 0;
    virtual void OnLayout(int width, int height) = 0;
    HWND hwnd_ = nullptr;

private:
    friend LRESULT CALLBACK PageProc(HWND, UINT, WPARAM, LPARAM);
};

Page* MakeProcessesPage();
Page* MakeSummaryPage();
Page* MakePerformancePage();
Page* MakeSystemInfoPage();
Page* MakeAppHistoryPage();
Page* MakeStartupPage();
Page* MakeUsersPage();
Page* MakeServicesPage();
Page* MakePowerPage();
Page* MakeTempsPage();

// Shows a tray notification for any sensor at or above its warning limit (at most every 10 minutes per sensor).
void CheckTemperatureAlerts();
Page* MakeRecorderPage();
Page* MakeConnectionsPage();
Page* MakeBenchPage();
Page* MakeSensorsPage();
Page* MakeAlertsPage();
Page* MakeEventsPage();
Page* MakeBatteryPage();
Page* MakeLightingPage();

// Folds the latest sample into the Sensors page's min/max/average; called after every sampler tick.
void UpdateSensorStats();

// Captures one Flight Recorder sample; called after every sampler tick.
void RecordFrame();

}  // namespace tw
