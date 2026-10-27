#include "graphs.h"
#include "theme.h"
#include "visuals.h"

#include <commdlg.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <cmath>
#include <cwchar>
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace tw {
namespace {

constexpr size_t kCapacity = 3600;
constexpr size_t kTopCount = 8;

struct TopProc {
    std::wstring name;
    DWORD pid = 0;
    double cpu = 0;
    ULONGLONG memory = 0;
};

struct Frame {
    ULONGLONG time = 0;  // FILETIME, UTC
    double cpu = 0, mem = 0, diskRead = 0, diskWrite = 0, netRecv = 0, netSent = 0;
    std::vector<TopProc> top;
};

std::deque<Frame> g_live;
bool g_recording = true;

std::wstring FormatClock(ULONGLONG ft, bool withDate) {
    FILETIME utc{static_cast<DWORD>(ft), static_cast<DWORD>(ft >> 32)};
    SYSTEMTIME st, local;
    FileTimeToSystemTime(&utc, &st);
    SystemTimeToTzSpecificLocalTime(nullptr, &st, &local);
    wchar_t buf[64];
    if (withDate)
        swprintf(buf, 64, L"%04u-%02u-%02u %02u:%02u:%02u", local.wYear, local.wMonth, local.wDay, local.wHour,
                 local.wMinute, local.wSecond);
    else
        swprintf(buf, 64, L"%02u:%02u:%02u", local.wHour, local.wMinute, local.wSecond);
    return buf;
}

std::string ToUtf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring FromUtf8(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

// CSV: utc_filetime,cpu,mem,disk_read,disk_write,net_recv,net_sent,local_time,top
// top = name|pid|cpu|memory;...  (names have ';' and '|' replaced, which Windows file names rarely contain)
bool SaveCsv(const std::wstring& path, const std::deque<Frame>& frames) {
    std::ofstream out(std::filesystem::path(path), std::ios::binary);
    if (!out) return false;
    out << "utc_filetime,cpu_percent,memory_percent,disk_read_bps,disk_write_bps,net_recv_bps,net_sent_bps,local_time,"
           "top_processes\n";
    for (const Frame& f : frames) {
        out << f.time << ',' << f.cpu << ',' << f.mem << ',' << f.diskRead << ',' << f.diskWrite << ',' << f.netRecv
            << ',' << f.netSent << ',' << ToUtf8(FormatClock(f.time, true)) << ',';
        for (size_t i = 0; i < f.top.size(); ++i) {
            std::wstring name = f.top[i].name;
            for (auto& c : name)
                if (c == L';' || c == L'|' || c == L',') c = L'_';
            out << (i ? ";" : "") << ToUtf8(name) << '|' << f.top[i].pid << '|' << f.top[i].cpu << '|'
                << f.top[i].memory;
        }
        out << '\n';
    }
    return static_cast<bool>(out);
}

bool LoadCsv(const std::wstring& path, std::deque<Frame>& frames) {
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    if (!in) return false;
    std::string line;
    std::getline(in, line);
    if (line.rfind("utc_filetime,", 0) != 0) return false;
    frames.clear();
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> cols;
        std::stringstream ss(line);
        std::string c;
        while (std::getline(ss, c, ',')) cols.push_back(c);
        if (cols.size() < 8) continue;
        Frame f;
        f.time = std::strtoull(cols[0].c_str(), nullptr, 10);
        f.cpu = std::atof(cols[1].c_str());
        f.mem = std::atof(cols[2].c_str());
        f.diskRead = std::atof(cols[3].c_str());
        f.diskWrite = std::atof(cols[4].c_str());
        f.netRecv = std::atof(cols[5].c_str());
        f.netSent = std::atof(cols[6].c_str());
        if (cols.size() > 8) {
            std::stringstream ts(cols[8]);
            std::string item;
            while (std::getline(ts, item, ';')) {
                std::stringstream is(item);
                std::string name, pid, cpu, mem;
                std::getline(is, name, '|');
                std::getline(is, pid, '|');
                std::getline(is, cpu, '|');
                std::getline(is, mem, '|');
                f.top.push_back({FromUtf8(name), static_cast<DWORD>(std::strtoul(pid.c_str(), nullptr, 10)),
                                 std::atof(cpu.c_str()), std::strtoull(mem.c_str(), nullptr, 10)});
            }
        }
        frames.push_back(std::move(f));
    }
    return !frames.empty();
}

enum : int { IdRecord = 10, IdSave, IdOpen, IdClear, IdLive, IdTrack, IdInfo, IdList };

class RecorderPage : public Page {
public:
    const wchar_t* Title() const override { return L"Flight Recorder"; }
    void OnTick() override { Refresh(); }
    void OnShown() override { Refresh(); }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override;
    LRESULT DrawTrack(NMCUSTOMDRAW* cd);

protected:
    void OnCreate() override;
    void OnLayout(int width, int height) override;

private:
    const std::deque<Frame>& Frames() const { return viewingFile_ ? loaded_ : g_live; }
    RECT GraphRect() const;
    void Refresh();
    void ShowCursorDetails();
    void DrawTimeline(HDC dc, const RECT& rc);
    void Save();
    void Open();

    HWND record_ = nullptr, save_ = nullptr, open_ = nullptr, clear_ = nullptr, live_ = nullptr, track_ = nullptr,
         info_ = nullptr, list_ = nullptr;
    std::deque<Frame> loaded_;
    std::wstring loadedName_;
    bool viewingFile_ = false, follow_ = true;
    int cursor_ = -1;
    int width_ = 0, height_ = 0;
};

void RecorderPage::OnCreate() {
    record_ = CreateCheckbox(hwnd_, IdRecord, L"Record continuously (last hour)");
    Button_SetCheck(record_, g_recording ? BST_CHECKED : BST_UNCHECKED);
    save_ = CreateButton(hwnd_, IdSave, L"Save…");
    open_ = CreateButton(hwnd_, IdOpen, L"Open…");
    clear_ = CreateButton(hwnd_, IdClear, L"Clear");
    live_ = CreateButton(hwnd_, IdLive, L"Back to live");
    track_ = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 0, 0,
                             0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdTrack)), g_inst, nullptr);
    info_ = CreateLabel(hwnd_, L"");
    list_ = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER, 0, 0, 0, 0, hwnd_,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdList)), g_inst, nullptr);
    ListView_SetExtendedListViewStyle(list_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SetWindowTheme(list_, L"Explorer", nullptr);
    SendMessageW(list_, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    const ColumnDef cols[] = {{L"Busiest processes at this moment", 280, LVCFMT_LEFT},
                              {L"PID", 70, LVCFMT_RIGHT},
                              {L"CPU", 70, LVCFMT_RIGHT},
                              {L"Memory", 100, LVCFMT_RIGHT}};
    for (int i = 0; i < 4; ++i) {
        LVCOLUMNW c{};
        c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        c.pszText = const_cast<wchar_t*>(cols[i].title);
        c.cx = S(cols[i].width);
        c.fmt = cols[i].fmt;
        ListView_InsertColumn(list_, i, &c);
    }
    ShowWindow(live_, SW_HIDE);
}

void RecorderPage::OnLayout(int w, int h) {
    width_ = w;
    height_ = h;
    int bar = S(28), gap = S(6), bw = S(84);
    MoveWindow(record_, 0, 0, S(260), bar, TRUE);
    int x = w;
    for (HWND b : {clear_, open_, save_}) {
        x -= bw;
        MoveWindow(b, x, 0, bw, bar, TRUE);
        x -= gap;
    }
    MoveWindow(live_, x - S(110), 0, S(110), bar, TRUE);
    RECT g = GraphRect();
    MoveWindow(track_, g.left - S(8), g.bottom + S(4), g.right - g.left + S(16), S(30), TRUE);
    MoveWindow(info_, 0, g.bottom + S(38), w, S(22), TRUE);
    int listTop = g.bottom + S(64);
    MoveWindow(list_, 0, listTop, w, std::max(0, h - listTop), TRUE);
}

RECT RecorderPage::GraphRect() const {
    int top = S(28) + S(30);
    int graphH = std::max(S(120), (height_ - top) / 2 - S(40));
    return {S(8), top, std::max(S(16), width_ - S(8)), top + graphH};
}

void RecorderPage::Refresh() {
    const auto& frames = Frames();
    int n = static_cast<int>(frames.size());
    SendMessageW(track_, TBM_SETRANGEMIN, FALSE, 0);
    SendMessageW(track_, TBM_SETRANGEMAX, TRUE, std::max(0, n - 1));
    if (follow_ && !viewingFile_) cursor_ = n - 1;
    cursor_ = std::clamp(cursor_, n ? 0 : -1, n - 1);
    SendMessageW(track_, TBM_SETPOS, TRUE, std::max(0, cursor_));
    EnableWindow(save_, n > 0);
    EnableWindow(clear_, n > 0 && !viewingFile_);
    ShowWindow(live_, viewingFile_ || !follow_ ? SW_SHOW : SW_HIDE);
    ShowCursorDetails();
    RECT g = GraphRect();
    InflateRect(&g, S(4), S(24));
    InvalidateRect(hwnd_, &g, FALSE);
}

void RecorderPage::ShowCursorDetails() {
    const auto& frames = Frames();
    SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list_);
    if (cursor_ < 0 || cursor_ >= static_cast<int>(frames.size())) {
        SetWindowTextW(info_, viewingFile_ ? L"" : L"Recording starts with the next sample.");
    } else {
        const Frame& f = frames[cursor_];
        wchar_t buf[256];
        swprintf(buf, 256, L"%ls%ls   CPU %.0f%%   Memory %.0f%%   Disk R %ls  W %ls   Network R %ls  S %ls",
                 viewingFile_ ? (loadedName_ + L"  ·  ").c_str() : L"", FormatClock(f.time, true).c_str(), f.cpu,
                 f.mem, FormatBytes(f.diskRead, true).c_str(), FormatBytes(f.diskWrite, true).c_str(),
                 FormatBytes(f.netRecv, true).c_str(), FormatBytes(f.netSent, true).c_str());
        SetWindowTextW(info_, buf);
        for (size_t i = 0; i < f.top.size(); ++i) {
            const TopProc& t = f.top[i];
            LVITEMW it{};
            it.mask = LVIF_TEXT;
            it.iItem = static_cast<int>(i);
            it.pszText = const_cast<wchar_t*>(t.name.c_str());
            ListView_InsertItem(list_, &it);
            std::wstring pid = std::to_wstring(t.pid), mem = FormatBytes(static_cast<double>(t.memory), false);
            swprintf(buf, 64, L"%.1f %%", t.cpu);
            ListView_SetItemText(list_, static_cast<int>(i), 1, pid.data());
            ListView_SetItemText(list_, static_cast<int>(i), 2, buf);
            ListView_SetItemText(list_, static_cast<int>(i), 3, mem.data());
        }
    }
    SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list_, nullptr, FALSE);
}

void RecorderPage::DrawTimeline(HDC dc, const RECT& client) {
    (void)client;
    const auto& frames = Frames();
    RECT g = GraphRect();
    SetBkMode(dc, TRANSPARENT);
    RECT legend{g.left, g.top - S(24), g.right, g.top - S(2)};
    SelectObject(dc, g_font);
    int x = legend.left;
    for (auto [label, color] : {std::pair<const wchar_t*, COLORREF>{L"CPU %", colors::Cpu}, {L"Memory %", colors::Mem}}) {
        RECT sw{x, (legend.top + legend.bottom) / 2 - S(2), x + S(12), (legend.top + legend.bottom) / 2 + S(2)};
        HBRUSH b = CreateSolidBrush(color);
        FillRect(dc, &sw, b);
        DeleteObject(b);
        RECT t{x + S(16), legend.top, legend.right, legend.bottom};
        SetTextColor(dc, colors::Text());
        DrawTextW(dc, label, -1, &t, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        x += S(110);
    }
    HBRUSH plot = CreateSolidBrush(Pal().track);
    FillRect(dc, &g, plot);
    DeleteObject(plot);
    DrawGrid(dc, g, 4, 1);
    int n = static_cast<int>(frames.size());
    if (n >= 2) {
        auto xAt = [&](int i) { return g.left + static_cast<LONG>(static_cast<double>(g.right - g.left) * i / (n - 1)); };
        for (int which = 0; which < 2; ++which) {
            std::vector<POINT> pts;
            pts.reserve(n);
            for (int i = 0; i < n; ++i) {
                double v = which == 0 ? frames[i].cpu : frames[i].mem;
                pts.push_back({xAt(i), g.bottom - static_cast<LONG>(std::clamp(v, 0.0, 100.0) / 100.0 * (g.bottom - g.top))});
            }
            DrawSmoothLine(dc, pts, g.bottom, which == 0 ? colors::Cpu : colors::Mem, which == 0,
                           static_cast<float>(std::max(1, S(2))));
        }
        if (cursor_ >= 0) {
            HPEN pen = CreatePen(PS_SOLID, std::max(1, S(2)), Pal().text);
            HGDIOBJ old = SelectObject(dc, pen);
            MoveToEx(dc, xAt(cursor_), g.top, nullptr);
            LineTo(dc, xAt(cursor_), g.bottom);
            SelectObject(dc, old);
            DeleteObject(pen);
        }
        SelectObject(dc, g_fontSmall);
        SetTextColor(dc, colors::Muted());
        RECT axis{g.left, g.bottom + S(1), g.right, g.bottom + S(4)};
        (void)axis;
        RECT top{g.left, legend.top, g.right, legend.bottom};
        std::wstring span = FormatClock(frames.front().time, false) + L"  →  " + FormatClock(frames.back().time, false) +
                            L"   (" + std::to_wstring(n) + L" samples)";
        DrawTextW(dc, span.c_str(), -1, &top, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    } else {
        RECT msg = g;
        SetTextColor(dc, colors::Muted());
        DrawTextW(dc, viewingFile_ ? L"This recording is empty." : L"Collecting samples…", -1, &msg,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

// The timeline slider drawn flat: a slim track filled up to the cursor and a round thumb.
LRESULT RecorderPage::DrawTrack(NMCUSTOMDRAW* cd) {
    if (cd->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (cd->dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    const Palette& p = Pal();
    if (cd->dwItemSpec == TBCD_CHANNEL) {
        RECT thumb{};
        SendMessageW(track_, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
        int cy = (cd->rc.top + cd->rc.bottom) / 2;
        RECT bar{cd->rc.left, cy - S(2), cd->rc.right, cy + S(2)};
        tw::DrawTrack(cd->hdc, bar, 0, p.fill);
        RECT done{bar.left, bar.top, (thumb.left + thumb.right) / 2, bar.bottom};
        HBRUSH b = CreateSolidBrush(p.accent);
        FillRect(cd->hdc, &done, b);
        DeleteObject(b);
        return CDRF_SKIPDEFAULT;
    }
    if (cd->dwItemSpec == TBCD_THUMB) {
        RECT r = cd->rc;
        int d = S(14), cx = (r.left + r.right) / 2;
        HBRUSH bg = CreateSolidBrush(p.bg);
        FillRect(cd->hdc, &r, bg);
        DeleteObject(bg);
        RECT channel{};
        SendMessageW(track_, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
        int ty = (channel.top + channel.bottom) / 2;
        RECT left{r.left, ty - S(2), cx, ty + S(2)}, right{cx, ty - S(2), r.right, ty + S(2)};
        tw::DrawTrack(cd->hdc, left, 100, p.accent);
        tw::DrawTrack(cd->hdc, right, 0, p.fill);
        HBRUSH fill = CreateSolidBrush(RGB(255, 255, 255));
        HPEN pen = CreatePen(PS_SOLID, 1, p.accent);
        HGDIOBJ ob = SelectObject(cd->hdc, fill), op = SelectObject(cd->hdc, pen);
        Ellipse(cd->hdc, cx - d / 2, ty - d / 2, cx + d / 2, ty + d / 2);
        SelectObject(cd->hdc, ob);
        SelectObject(cd->hdc, op);
        DeleteObject(fill);
        DeleteObject(pen);
        return CDRF_SKIPDEFAULT;
    }
    return CDRF_DODEFAULT;
}

void RecorderPage::Save() {
    const auto& frames = Frames();
    if (frames.empty()) return;
    wchar_t file[MAX_PATH];
    SYSTEMTIME st;
    GetLocalTime(&st);
    swprintf(file, MAX_PATH, L"Taskwatch-recording-%04u%02u%02u-%02u%02u%02u.csv", st.wYear, st.wMonth, st.wDay,
             st.wHour, st.wMinute, st.wSecond);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_main;
    ofn.lpstrFilter = L"Taskwatch recording (*.csv)\0*.csv\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"csv";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) return;
    std::deque<Frame> copy = frames;
    if (!SaveCsv(file, copy)) InfoBox(g_main, std::wstring(L"Couldn't write ") + file, MB_ICONERROR);
}

void RecorderPage::Open() {
    wchar_t file[MAX_PATH] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_main;
    ofn.lpstrFilter = L"Taskwatch recording (*.csv)\0*.csv\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;
    std::deque<Frame> frames;
    if (!LoadCsv(file, frames)) {
        InfoBox(g_main, std::wstring(L"That file isn't a Taskwatch recording: ") + file, MB_ICONERROR);
        return;
    }
    loaded_.swap(frames);
    std::wstring name = file;
    loadedName_ = name.substr(name.find_last_of(L'\\') + 1);
    viewingFile_ = true;
    cursor_ = 0;
    Refresh();
}

LRESULT RecorderPage::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: PaintBuffered(hwnd_, [this](HDC dc, const RECT& rc) { DrawTimeline(dc, rc); }); return 0;
        case WM_NOTIFY:
            if (auto* nm = reinterpret_cast<NMHDR*>(lp); nm->hwndFrom == track_ && nm->code == NM_CUSTOMDRAW)
                return DrawTrack(reinterpret_cast<NMCUSTOMDRAW*>(lp));
            break;
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IdRecord: g_recording = Button_GetCheck(record_) == BST_CHECKED; break;
                case IdSave: Save(); break;
                case IdOpen: Open(); break;
                case IdClear:
                    if (ConfirmBox(g_main, L"Clear the recorded history?", L"Flight Recorder")) {
                        g_live.clear();
                        cursor_ = -1;
                    }
                    break;
                case IdLive:
                    viewingFile_ = false;
                    follow_ = true;
                    break;
            }
            Refresh();
            return 0;
        case WM_HSCROLL:
            if (reinterpret_cast<HWND>(lp) == track_) {
                cursor_ = static_cast<int>(SendMessageW(track_, TBM_GETPOS, 0, 0));
                follow_ = !viewingFile_ && cursor_ >= static_cast<int>(Frames().size()) - 1;
                Refresh();
            }
            return 0;
        case WM_LBUTTONDOWN: {
            RECT g = GraphRect();
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int n = static_cast<int>(Frames().size());
            if (PtInRect(&g, pt) && n > 1) {
                cursor_ = static_cast<int>(std::lround(static_cast<double>(pt.x - g.left) / (g.right - g.left) * (n - 1)));
                follow_ = !viewingFile_ && cursor_ >= n - 1;
                Refresh();
            }
            return 0;
        }
    }
    return Page::HandleMessage(msg, wp, lp);
}

}  // namespace

void RecordFrame() {
    if (!g_recording) return;
    const SystemStats& st = g_sampler.Stats();
    Frame f;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    f.time = ToU64(now);
    f.cpu = st.cpu;
    f.mem = g_sampler.mem.last();
    f.diskRead = st.diskRead;
    f.diskWrite = st.diskWrite;
    f.netRecv = st.netRecv;
    f.netSent = st.netSent;
    std::vector<const ProcInfo*> procs;
    for (const auto& p : g_sampler.Processes()) procs.push_back(&p);
    size_t n = std::min(kTopCount, procs.size());
    std::partial_sort(procs.begin(), procs.begin() + n, procs.end(),
                      [](const ProcInfo* a, const ProcInfo* b) { return a->cpu > b->cpu; });
    for (size_t i = 0; i < n; ++i) f.top.push_back({procs[i]->name, procs[i]->pid, procs[i]->cpu, procs[i]->memory});
    g_live.push_back(std::move(f));
    while (g_live.size() > kCapacity) g_live.pop_front();
}

Page* MakeRecorderPage() { return new RecorderPage(); }

}  // namespace tw
