#include "common.h"

#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windowsx.h>

#include <algorithm>

namespace tw {
namespace {

enum Col { CName, CPublisher, CStatus, CLocation, CCommand, CCount };
const ColumnDef kCols[CCount] = {
    {L"Name", 200, LVCFMT_LEFT},     {L"Publisher", 170, LVCFMT_LEFT}, {L"Status", 80, LVCFMT_LEFT},
    {L"Location", 190, LVCFMT_LEFT}, {L"Command", 420, LVCFMT_LEFT},
};
enum : int { IdList = 10, IdToggle, IdOpen, IdRefresh };
enum : UINT { CmdToggle = 100, CmdOpen, CmdProperties, CmdCopy };

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRun32Key[] = L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kApprovedBase[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\";

struct Item {
    std::wstring name, command, target, publisher, location;
    HKEY approvedRoot = HKEY_CURRENT_USER;
    std::wstring approvedKey, approvedValue;
    bool enabled = true;
};

// Startup entries are disabled by Explorer through a 12-byte value whose first byte is odd.
bool ReadEnabled(HKEY root, const std::wstring& key, const std::wstring& value) {
    BYTE data[16]{};
    DWORD size = sizeof(data);
    if (RegGetValueW(root, key.c_str(), value.c_str(), RRF_RT_REG_BINARY, nullptr, data, &size) != ERROR_SUCCESS ||
        size == 0)
        return true;
    return (data[0] & 1) == 0;
}

DWORD WriteEnabled(const Item& item, bool enable) {
    BYTE data[12]{};
    data[0] = enable ? 0x02 : 0x03;
    if (!enable) {
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        memcpy(data + 4, &ft, sizeof(ft));
    }
    HKEY key = nullptr;
    LSTATUS st = RegCreateKeyExW(item.approvedRoot, item.approvedKey.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                                 &key, nullptr);
    if (st != ERROR_SUCCESS) return static_cast<DWORD>(st);
    st = RegSetValueExW(key, item.approvedValue.c_str(), 0, REG_BINARY, data, sizeof(data));
    RegCloseKey(key);
    return static_cast<DWORD>(st);
}

std::wstring Expand(const std::wstring& s) {
    wchar_t buf[2048];
    DWORD n = ExpandEnvironmentStringsW(s.c_str(), buf, 2048);
    return (n && n <= 2048) ? std::wstring(buf) : s;
}

// Extracts the executable from a Run command line such as `"C:\x\app.exe" --min` or `C:\x\app.exe /s`.
std::wstring CommandTarget(const std::wstring& command) {
    std::wstring cmd = Expand(command);
    std::wstring file(cmd);
    PathRemoveArgsW(file.data());
    file.resize(wcslen(file.c_str()));
    PathUnquoteSpacesW(file.data());
    file.resize(wcslen(file.c_str()));
    if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES) return file;
    std::wstring lower = Lower(cmd);
    size_t exe = lower.find(L".exe");
    if (exe != std::wstring::npos) {
        std::wstring guess = cmd.substr(0, exe + 4);
        if (!guess.empty() && guess.front() == L'"') guess.erase(0, 1);
        if (GetFileAttributesW(guess.c_str()) != INVALID_FILE_ATTRIBUTES) return guess;
    }
    return file;
}

std::wstring ResolveShortcut(const std::wstring& lnk) {
    std::wstring result;
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                reinterpret_cast<void**>(&link))))
        return result;
    IPersistFile* file = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file)))) {
        if (SUCCEEDED(file->Load(lnk.c_str(), STGM_READ))) {
            wchar_t path[MAX_PATH]{};
            if (SUCCEEDED(link->GetPath(path, MAX_PATH, nullptr, 0))) result = path;
        }
        file->Release();
    }
    link->Release();
    return result;
}

void AddRunKey(std::vector<Item>& out, HKEY root, const wchar_t* runKey, REGSAM view, const wchar_t* approved,
               const wchar_t* location) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, runKey, 0, KEY_READ | view, &key) != ERROR_SUCCESS) return;
    for (DWORD i = 0;; ++i) {
        wchar_t name[512];
        DWORD nameLen = 512, type = 0, dataLen = 0;
        LSTATUS st = RegEnumValueW(key, i, name, &nameLen, nullptr, &type, nullptr, &dataLen);
        if (st == ERROR_NO_MORE_ITEMS) break;
        if (st != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) continue;
        std::vector<BYTE> data(dataLen + sizeof(wchar_t), 0);
        nameLen = 512;
        if (RegEnumValueW(key, i, name, &nameLen, nullptr, &type, data.data(), &dataLen) != ERROR_SUCCESS) continue;
        Item it;
        it.name = name;
        it.command = reinterpret_cast<wchar_t*>(data.data());
        if (it.command.find_first_not_of(L" \t") == std::wstring::npos) continue;  // empty "(Default)" value
        if (it.name.empty()) it.name = L"(Default)";
        it.target = CommandTarget(it.command);
        it.location = location;
        it.approvedRoot = root;
        it.approvedKey = std::wstring(kApprovedBase) + approved;
        it.approvedValue = name;
        it.enabled = ReadEnabled(root, it.approvedKey, it.approvedValue);
        out.push_back(std::move(it));
    }
    RegCloseKey(key);
}

void AddFolder(std::vector<Item>& out, int csidl, HKEY approvedRoot, const wchar_t* location) {
    wchar_t dir[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, dir))) return;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((std::wstring(dir) + L"\\*").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN)) continue;
        if (lstrcmpiW(fd.cFileName, L"desktop.ini") == 0) continue;
        std::wstring full = std::wstring(dir) + L"\\" + fd.cFileName;
        Item it;
        it.name = fd.cFileName;
        if (it.name.size() > 4 && lstrcmpiW(it.name.c_str() + it.name.size() - 4, L".lnk") == 0) {
            it.name.resize(it.name.size() - 4);
            it.target = ResolveShortcut(full);
        } else {
            it.target = full;
        }
        it.command = it.target.empty() ? full : it.target;
        it.location = location;
        it.approvedRoot = approvedRoot;
        it.approvedKey = std::wstring(kApprovedBase) + L"StartupFolder";
        it.approvedValue = fd.cFileName;
        it.enabled = ReadEnabled(approvedRoot, it.approvedKey, it.approvedValue);
        out.push_back(std::move(it));
    } while (FindNextFileW(find, &fd));
    FindClose(find);
}

class StartupPage : public Page {
public:
    const wchar_t* Title() const override { return L"Startup apps"; }
    void OnShown() override {
        Reload();
        SetFocus(list_);
    }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override;

protected:
    void OnCreate() override;
    void OnLayout(int width, int height) override;

private:
    void Reload();
    void Refresh();
    const Item* Selected() const;
    void Toggle();
    LRESULT OnNotify(NMHDR* nm);
    void ShowMenu(LPARAM lp);

    HWND list_ = nullptr, toggleBtn_ = nullptr, openBtn_ = nullptr, refreshBtn_ = nullptr, info_ = nullptr;
    std::vector<Item> items_;
    int sel_ = -1;
    int sortCol_ = CName;
    bool sortAsc_ = true;
};

void StartupPage::OnCreate() {
    info_ = CreateLabel(hwnd_, L"Programs that start when you sign in. Disabling one keeps it installed.");
    toggleBtn_ = CreateButton(hwnd_, IdToggle, L"Disable");
    openBtn_ = CreateButton(hwnd_, IdOpen, L"Open file location");
    refreshBtn_ = CreateButton(hwnd_, IdRefresh, L"Refresh");
    list_ = CreateListView(hwnd_, IdList, kCols, CCount);
    SetSortArrow(list_, sortCol_, sortAsc_, CCount);
    EnableWindow(toggleBtn_, FALSE);
    EnableWindow(openBtn_, FALSE);
}

void StartupPage::OnLayout(int w, int h) {
    int bar = S(28), gap = S(6);
    int x = w - S(90);
    MoveWindow(refreshBtn_, x, 0, S(90), bar, TRUE);
    x -= gap + S(140);
    MoveWindow(openBtn_, x, 0, S(140), bar, TRUE);
    x -= gap + S(90);
    MoveWindow(toggleBtn_, x, 0, S(90), bar, TRUE);
    MoveWindow(info_, 0, 0, std::max(0, x - gap), bar, TRUE);
    MoveWindow(list_, 0, bar + gap, w, std::max(0, h - bar - gap), TRUE);
}

void StartupPage::Reload() {
    std::wstring selKey = sel_ >= 0 && sel_ < static_cast<int>(items_.size())
                              ? items_[sel_].approvedKey + L"|" + items_[sel_].approvedValue
                              : L"";
    std::vector<Item> items;
    AddRunKey(items, HKEY_CURRENT_USER, kRunKey, 0, L"Run", L"Registry (current user)");
    AddRunKey(items, HKEY_LOCAL_MACHINE, kRunKey, KEY_WOW64_64KEY, L"Run", L"Registry (all users)");
    AddRunKey(items, HKEY_LOCAL_MACHINE, kRun32Key, KEY_WOW64_64KEY, L"Run32", L"Registry (all users, 32-bit)");
    AddFolder(items, CSIDL_STARTUP, HKEY_CURRENT_USER, L"Startup folder (current user)");
    AddFolder(items, CSIDL_COMMON_STARTUP, HKEY_LOCAL_MACHINE, L"Startup folder (all users)");
    for (auto& it : items) it.publisher = it.target.empty() ? L"" : FilePublisher(it.target);
    items_.swap(items);

    std::stable_sort(items_.begin(), items_.end(), [this](const Item& a, const Item& b) {
        int c = 0;
        switch (sortCol_) {
            case CName: c = lstrcmpiW(a.name.c_str(), b.name.c_str()); break;
            case CPublisher: c = lstrcmpiW(a.publisher.c_str(), b.publisher.c_str()); break;
            case CStatus: c = Cmp(a.enabled, b.enabled); break;
            case CLocation: c = lstrcmpiW(a.location.c_str(), b.location.c_str()); break;
            case CCommand: c = lstrcmpiW(a.command.c_str(), b.command.c_str()); break;
        }
        if (c == 0) return lstrcmpiW(a.name.c_str(), b.name.c_str()) < 0;
        return sortAsc_ ? c < 0 : c > 0;
    });
    sel_ = -1;
    for (size_t i = 0; i < items_.size(); ++i)
        if (items_[i].approvedKey + L"|" + items_[i].approvedValue == selKey) sel_ = static_cast<int>(i);
    SetListCount(list_, static_cast<int>(items_.size()));
    SelectIndex(list_, sel_);
    Refresh();
}

const Item* StartupPage::Selected() const {
    return sel_ >= 0 && sel_ < static_cast<int>(items_.size()) ? &items_[sel_] : nullptr;
}

void StartupPage::Refresh() {
    const Item* it = Selected();
    EnableWindow(toggleBtn_, it != nullptr);
    EnableWindow(openBtn_, it && !it->target.empty());
    SetWindowTextW(toggleBtn_, it && !it->enabled ? L"Enable" : L"Disable");
    InvalidateRect(list_, nullptr, FALSE);
}

void StartupPage::Toggle() {
    const Item* it = Selected();
    if (!it) return;
    DWORD err = WriteEnabled(*it, !it->enabled);
    ReportActionError(g_main, err, L"the startup entry \"" + it->name + L"\"");
    Reload();
}

LRESULT StartupPage::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NOTIFY: return OnNotify(reinterpret_cast<NMHDR*>(lp));
        case WM_COMMAND:
            if (LOWORD(wp) == IdToggle) Toggle();
            if (LOWORD(wp) == IdOpen)
                if (const Item* it = Selected()) OpenFileLocation(it->target);
            if (LOWORD(wp) == IdRefresh) Reload();
            return 0;
        case WM_CONTEXTMENU:
            if (reinterpret_cast<HWND>(wp) == list_) ShowMenu(lp);
            return 0;
    }
    return Page::HandleMessage(msg, wp, lp);
}

LRESULT StartupPage::OnNotify(NMHDR* nm) {
    if (nm->hwndFrom != list_) return 0;
    switch (nm->code) {
        case LVN_GETDISPINFOW: {
            LVITEMW& li = reinterpret_cast<NMLVDISPINFOW*>(nm)->item;
            if (!(li.mask & LVIF_TEXT) || li.iItem < 0 || li.iItem >= static_cast<int>(items_.size())) break;
            const Item& it = items_[li.iItem];
            std::wstring text;
            switch (li.iSubItem) {
                case CName: text = it.name; break;
                case CPublisher: text = it.publisher; break;
                case CStatus: text = it.enabled ? L"Enabled" : L"Disabled"; break;
                case CLocation: text = it.location; break;
                case CCommand: text = it.command; break;
            }
            lstrcpynW(li.pszText, text.c_str(), li.cchTextMax);
            break;
        }
        case LVN_COLUMNCLICK: {
            int col = reinterpret_cast<NMLISTVIEW*>(nm)->iSubItem;
            sortAsc_ = col == sortCol_ ? !sortAsc_ : true;
            sortCol_ = col;
            SetSortArrow(list_, sortCol_, sortAsc_, CCount);
            Reload();
            break;
        }
        case LVN_ITEMCHANGED:
            sel_ = SelectedIndex(list_);
            Refresh();
            break;
        case NM_DBLCLK: Toggle(); break;
    }
    return 0;
}

void StartupPage::ShowMenu(LPARAM lp) {
    const Item* it = Selected();
    if (!it) return;
    UINT hasTarget = it->target.empty() ? MF_GRAYED : 0;
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, CmdToggle, it->enabled ? L"Disable" : L"Enable");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | hasTarget, CmdOpen, L"Open file location");
    AppendMenuW(menu, MF_STRING | hasTarget, CmdProperties, L"Properties");
    AppendMenuW(menu, MF_STRING, CmdCopy, L"Copy command");
    POINT pt = ContextMenuPoint(list_, lp);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
    if (cmd == CmdToggle) Toggle();
    if (cmd == CmdOpen) OpenFileLocation(it->target);
    if (cmd == CmdProperties) ShowFileProperties(g_main, it->target);
    if (cmd == CmdCopy) CopyToClipboard(g_main, it->command);
}

}  // namespace

Page* MakeStartupPage() { return new StartupPage(); }

}  // namespace tw
