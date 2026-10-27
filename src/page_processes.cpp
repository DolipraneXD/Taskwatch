#include "sampler.h"

#include "theme.h"
#include "trust.h"
#include "visuals.h"

#include <windowsx.h>

#include <cwchar>
#include <functional>

namespace tw {
namespace {

enum Col { CName, CPid, CUser, CTrust, CCpu, CGpu, CMemory, CIo, CDown, CUp, CThreads, CHandles, CPriority, CPath, CCount };
const ColumnDef kCols[CCount] = {
    {L"Name", 220, LVCFMT_LEFT},     {L"PID", 64, LVCFMT_RIGHT},      {L"User", 110, LVCFMT_LEFT},
    {L"Signed by", 170, LVCFMT_LEFT},
    {L"CPU", 64, LVCFMT_RIGHT},      {L"GPU", 64, LVCFMT_RIGHT},      {L"Memory", 90, LVCFMT_RIGHT},
    {L"Disk/IO", 90, LVCFMT_RIGHT},  {L"Download", 90, LVCFMT_RIGHT}, {L"Upload", 90, LVCFMT_RIGHT},
    {L"Threads", 64, LVCFMT_RIGHT},  {L"Handles", 70, LVCFMT_RIGHT},  {L"Priority", 120, LVCFMT_LEFT},
    {L"Path", 360, LVCFMT_LEFT},
};

enum : int { IdList = 10, IdFilter, IdEnd, IdTree, IdDetails };
enum : UINT {
    CmdEnd = 100,
    CmdEndTree,
    CmdEfficiency,
    CmdOpenLocation,
    CmdProperties,
    CmdCopy,
    CmdDetails,
    CmdPriorityBase = 200
};

struct PriorityDef {
    DWORD cls;
    const wchar_t* name;
};
const PriorityDef kPriorities[] = {
    {REALTIME_PRIORITY_CLASS, L"Realtime"},         {HIGH_PRIORITY_CLASS, L"High"},
    {ABOVE_NORMAL_PRIORITY_CLASS, L"Above normal"}, {NORMAL_PRIORITY_CLASS, L"Normal"},
    {BELOW_NORMAL_PRIORITY_CLASS, L"Below normal"}, {IDLE_PRIORITY_CLASS, L"Low"},
};

std::wstring PriorityText(const ProcInfo& p) {
    std::wstring s;
    for (const auto& d : kPriorities)
        if (d.cls == p.priority) s = d.name;
    if (p.efficiency) s += L" (Efficiency)";
    return s;
}

std::wstring Describe(const ProcInfo& p) { return L"\"" + p.name + L"\" (PID " + std::to_wstring(p.pid) + L")"; }

struct Row {
    ProcInfo p;
    int depth = 0;
};

class ProcessesPage : public Page {
public:
    const wchar_t* Title() const override { return L"Processes"; }
    void OnTick() override { Rebuild(); }
    void OnShown() override {
        Rebuild();
        SetFocus(list_);
    }
    void FocusFilter() override {
        SetFocus(filter_);
        Edit_SetSel(filter_, 0, -1);
    }
    void OnSettingsChanged() override {
        Button_SetCheck(tree_, g_settings.treeView ? BST_CHECKED : BST_UNCHECKED);
        Rebuild();
    }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override;

protected:
    void OnCreate() override;
    void OnLayout(int width, int height) override;

private:
    bool Less(const ProcInfo& a, const ProcInfo& b) const;
    void Rebuild();
    LRESULT OnNotify(NMHDR* nm);
    void ShowMenu(LPARAM lp);
    void Execute(UINT cmd);
    const Row* Selected() const;
    // By value: the timer replaces rows_ while confirmation dialogs are open.
    void EndOne(ProcInfo p);
    void EndTree(ProcInfo root);

    void ShowDetails();

    HWND list_ = nullptr, filter_ = nullptr, endBtn_ = nullptr, tree_ = nullptr, detailsBtn_ = nullptr;
    std::vector<Row> rows_;
    DWORD selPid_ = 0;
    bool updating_ = false;
    int sortCol_ = CCpu;
    bool sortAsc_ = false;
};

void ProcessesPage::OnCreate() {
    filter_ = CreateFilterBox(hwnd_, IdFilter, L"Filter by name, PID or user  (Ctrl+F)");
    tree_ = CreateCheckbox(hwnd_, IdTree, L"Process tree");
    detailsBtn_ = CreateButton(hwnd_, IdDetails, L"Details");
    endBtn_ = CreateButton(hwnd_, IdEnd, L"End task");
    list_ = CreateListView(hwnd_, IdList, kCols, CCount);
    ListView_SetImageList(list_, ProcessImageList(), LVSIL_SMALL);
    Button_SetCheck(tree_, g_settings.treeView ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(endBtn_, FALSE);
    EnableWindow(detailsBtn_, FALSE);
    SetSortArrow(list_, sortCol_, sortAsc_, CCount);
}

void ProcessesPage::OnLayout(int w, int h) {
    int bar = S(28), gap = S(6);
    MoveWindow(filter_, 0, 0, std::min(S(320), w / 2), bar, TRUE);
    MoveWindow(tree_, std::min(S(320), w / 2) + S(12), 0, S(120), bar, TRUE);
    MoveWindow(detailsBtn_, w - S(110) - gap - S(90), 0, S(90), bar, TRUE);
    MoveWindow(endBtn_, w - S(110), 0, S(110), bar, TRUE);
    MoveWindow(list_, 0, bar + gap, w, std::max(0, h - bar - gap), TRUE);
}

bool ProcessesPage::Less(const ProcInfo& a, const ProcInfo& b) const {
    int c = 0;
    switch (sortCol_) {
        case CName: c = lstrcmpiW(a.name.c_str(), b.name.c_str()); break;
        case CPid: c = Cmp(a.pid, b.pid); break;
        case CUser: c = lstrcmpiW(a.user.c_str(), b.user.c_str()); break;
        case CTrust: {
            TrustInfo ta = FileTrust(a.path), tb = FileTrust(b.path);
            c = Cmp(TrustRank(ta.state), TrustRank(tb.state));
            if (c == 0) c = -lstrcmpiW(ta.signer.c_str(), tb.signer.c_str());
            break;
        }
        case CCpu: c = Cmp(a.cpu, b.cpu); break;
        case CGpu: c = Cmp(a.gpu, b.gpu); break;
        case CMemory: c = Cmp(a.memory, b.memory); break;
        case CIo: c = Cmp(a.io, b.io); break;
        case CDown: c = Cmp(a.netRecv, b.netRecv); break;
        case CUp: c = Cmp(a.netSent, b.netSent); break;
        case CThreads: c = Cmp(a.threads, b.threads); break;
        case CHandles: c = Cmp(a.handles, b.handles); break;
        case CPriority: c = Cmp(a.priority, b.priority); break;
        case CPath: c = lstrcmpiW(a.path.c_str(), b.path.c_str()); break;
    }
    if (c == 0) return lstrcmpiW(a.name.c_str(), b.name.c_str()) < 0;
    return sortAsc_ ? c < 0 : c > 0;
}

void ProcessesPage::Rebuild() {
    const auto& all = g_sampler.Processes();
    std::wstring filter = Lower(WindowText(filter_));
    auto less = [this](const ProcInfo* a, const ProcInfo* b) { return Less(*a, *b); };
    rows_.clear();

    if (!filter.empty() || !g_settings.treeView) {
        std::vector<const ProcInfo*> v;
        for (const auto& p : all)
            // The signature label counts too, so "unsigned" or a publisher name finds those processes.
            if (filter.empty() || Contains(Lower(p.name), filter) || Contains(std::to_wstring(p.pid), filter) ||
                Contains(Lower(p.user), filter) || Contains(Lower(TrustLabel(FileTrust(p.path))), filter))
                v.push_back(&p);
        std::stable_sort(v.begin(), v.end(), less);
        for (const ProcInfo* p : v) rows_.push_back({*p, 0});
    } else {
        // A parent only counts if it started before the child; otherwise the PID was reused.
        std::unordered_map<DWORD, const ProcInfo*> byPid;
        for (const auto& p : all) byPid[p.pid] = &p;
        std::unordered_map<DWORD, std::vector<const ProcInfo*>> kids;
        std::vector<const ProcInfo*> roots;
        for (const auto& p : all) {
            auto it = byPid.find(p.ppid);
            if (p.ppid != p.pid && it != byPid.end() && it->second->created <= p.created)
                kids[p.ppid].push_back(&p);
            else
                roots.push_back(&p);
        }
        std::stable_sort(roots.begin(), roots.end(), less);
        std::function<void(const ProcInfo*, int)> walk = [&](const ProcInfo* p, int depth) {
            rows_.push_back({*p, depth});
            auto it = kids.find(p->pid);
            if (it == kids.end() || depth > 40) return;
            std::stable_sort(it->second.begin(), it->second.end(), less);
            for (const ProcInfo* k : it->second) walk(k, depth + 1);
        };
        for (const ProcInfo* r : roots) walk(r, 0);
    }

    updating_ = true;
    SetListCount(list_, static_cast<int>(rows_.size()));
    int sel = -1;
    for (size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i].p.pid == selPid_) sel = static_cast<int>(i);
    SelectIndex(list_, sel);
    if (sel < 0) selPid_ = 0;
    updating_ = false;
    EnableWindow(endBtn_, selPid_ != 0);
    EnableWindow(detailsBtn_, selPid_ != 0);
}

void ProcessesPage::ShowDetails() {
    if (const Row* r = Selected()) ShowProcessDetails(g_main, ProcInfo(r->p));
}

const Row* ProcessesPage::Selected() const {
    for (const auto& r : rows_)
        if (r.p.pid == selPid_) return &r;
    return nullptr;
}

LRESULT ProcessesPage::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NOTIFY: return OnNotify(reinterpret_cast<NMHDR*>(lp));
        case WM_COMMAND:
            if (LOWORD(wp) == IdEnd && HIWORD(wp) == BN_CLICKED) {
                if (const Row* r = Selected()) EndOne(r->p);
            } else if (LOWORD(wp) == IdDetails && HIWORD(wp) == BN_CLICKED) {
                ShowDetails();
            } else if (LOWORD(wp) == IdTree && HIWORD(wp) == BN_CLICKED) {
                g_settings.treeView = Button_GetCheck(tree_) == BST_CHECKED;
                ApplySettings();
            } else if (LOWORD(wp) == IdFilter && HIWORD(wp) == EN_CHANGE) {
                Rebuild();
            }
            return 0;
        case WM_CONTEXTMENU:
            if (reinterpret_cast<HWND>(wp) == list_) ShowMenu(lp);
            return 0;
    }
    return Page::HandleMessage(msg, wp, lp);
}

LRESULT ProcessesPage::OnNotify(NMHDR* nm) {
    if (nm->hwndFrom != list_) return 0;
    switch (nm->code) {
        case LVN_GETDISPINFOW: {
            LVITEMW& it = reinterpret_cast<NMLVDISPINFOW*>(nm)->item;
            if (it.iItem < 0 || it.iItem >= static_cast<int>(rows_.size())) break;
            const Row& r = rows_[it.iItem];
            const ProcInfo& p = r.p;
            if ((it.mask & LVIF_IMAGE) && it.iSubItem == CName) it.iImage = ProcessIconIndex(p.path);
            if (!(it.mask & LVIF_TEXT)) break;
            wchar_t buf[64];
            std::wstring s;
            switch (it.iSubItem) {
                case CName: s = std::wstring(static_cast<size_t>(r.depth) * 4, L' ') + p.name; break;
                case CPid: s = std::to_wstring(p.pid); break;
                case CUser: s = p.user; break;
                case CTrust: s = TrustLabel(FileTrust(p.path)); break;
                case CCpu:
                    if (p.accessible) {
                        swprintf(buf, 64, L"%.1f %%", p.cpu);
                        s = buf;
                    } else {
                        s = L"-";
                    }
                    break;
                case CGpu:
                    swprintf(buf, 64, L"%.1f %%", p.gpu);
                    s = buf;
                    break;
                case CMemory: s = p.memory ? FormatBytes(static_cast<double>(p.memory), false) : L"-"; break;
                case CIo: s = p.accessible ? FormatBytes(p.io, true) : L"-"; break;
                case CDown: s = g_sampler.HasProcessNetwork() ? FormatBytes(p.netRecv, true) : L"-"; break;
                case CUp: s = g_sampler.HasProcessNetwork() ? FormatBytes(p.netSent, true) : L"-"; break;
                case CThreads: s = std::to_wstring(p.threads); break;
                case CHandles: s = p.handles ? std::to_wstring(p.handles) : L"-"; break;
                case CPriority: s = PriorityText(p); break;
                case CPath: s = p.path; break;
            }
            lstrcpynW(it.pszText, s.c_str(), it.cchTextMax);
            break;
        }
        case LVN_COLUMNCLICK: {
            int col = reinterpret_cast<NMLISTVIEW*>(nm)->iSubItem;
            if (col == sortCol_) {
                sortAsc_ = !sortAsc_;
            } else {
                sortCol_ = col;
                sortAsc_ = (col == CName || col == CPid || col == CUser || col == CPath);
            }
            SetSortArrow(list_, sortCol_, sortAsc_, CCount);
            Rebuild();
            break;
        }
        case LVN_ITEMCHANGED:
            if (!updating_) {
                int sel = SelectedIndex(list_);
                selPid_ = (sel >= 0 && sel < static_cast<int>(rows_.size())) ? rows_[sel].p.pid : 0;
                EnableWindow(endBtn_, selPid_ != 0);
                EnableWindow(detailsBtn_, selPid_ != 0);
            }
            break;
        case NM_DBLCLK:
        case NM_RETURN: ShowDetails(); break;
        case NM_CUSTOMDRAW: {
            // Colours the "Signed by" cell: green when verified, amber when unsigned, red when it doesn't check out.
            auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(nm);
            switch (cd->nmcd.dwDrawStage) {
                case CDDS_PREPAINT: return CDRF_NOTIFYITEMDRAW;
                case CDDS_ITEMPREPAINT: return CDRF_NOTIFYSUBITEMDRAW;
                case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
                    size_t i = cd->nmcd.dwItemSpec;
                    COLORREF c = CLR_INVALID;
                    if (cd->iSubItem == CTrust && i < rows_.size()) c = TrustColor(FileTrust(rows_[i].p.path).state);
                    cd->clrText = c != CLR_INVALID ? c : Pal().text;
                    return CDRF_DODEFAULT;
                }
            }
            break;
        }
        case LVN_KEYDOWN:
            if (reinterpret_cast<NMLVKEYDOWN*>(nm)->wVKey == VK_DELETE)
                if (const Row* r = Selected()) EndOne(r->p);
            break;
        case LVN_ODFINDITEMW: {
            auto* fi = reinterpret_cast<NMLVFINDITEMW*>(nm);
            if (!(fi->lvfi.flags & (LVFI_STRING | LVFI_PARTIAL)) || !fi->lvfi.psz || rows_.empty()) return -1;
            int n = static_cast<int>(rows_.size());
            int len = static_cast<int>(wcslen(fi->lvfi.psz));
            for (int k = 0; k < n; ++k) {
                int i = (fi->iStart + k) % n;
                const std::wstring& name = rows_[i].p.name;
                if (static_cast<int>(name.size()) >= len &&
                    CompareStringOrdinal(name.c_str(), len, fi->lvfi.psz, len, TRUE) == CSTR_EQUAL)
                    return i;
            }
            return -1;
        }
    }
    return 0;
}

void ProcessesPage::ShowMenu(LPARAM lp) {
    const Row* r = Selected();
    if (!r) return;
    const ProcInfo& p = r->p;
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, CmdDetails, L"Details\tEnter");
    SetMenuDefaultItem(menu, CmdDetails, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CmdEnd, L"End task\tDel");
    AppendMenuW(menu, MF_STRING, CmdEndTree, L"End process tree");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    HMENU pri = CreatePopupMenu();
    for (size_t i = 0; i < std::size(kPriorities); ++i)
        AppendMenuW(pri, MF_STRING | (kPriorities[i].cls == p.priority ? MF_CHECKED : 0),
                    CmdPriorityBase + static_cast<UINT>(i), kPriorities[i].name);
    AppendMenuW(menu, MF_POPUP | (p.accessible ? 0 : MF_GRAYED), reinterpret_cast<UINT_PTR>(pri), L"Set priority");
    AppendMenuW(menu, MF_STRING | (p.efficiency ? MF_CHECKED : 0) | (p.accessible ? 0 : MF_GRAYED), CmdEfficiency,
                L"Efficiency mode");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    UINT hasPath = p.path.empty() ? MF_GRAYED : 0;
    AppendMenuW(menu, MF_STRING | hasPath, CmdOpenLocation, L"Open file location");
    AppendMenuW(menu, MF_STRING | hasPath, CmdProperties, L"Properties");
    AppendMenuW(menu, MF_STRING, CmdCopy, L"Copy details");
    POINT pt = ContextMenuPoint(list_, lp);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
    if (cmd) Execute(cmd);
}

void ProcessesPage::Execute(UINT cmd) {
    const Row* r = Selected();
    if (!r) return;
    const ProcInfo p = r->p;
    if (cmd == CmdDetails) {
        ShowProcessDetails(g_main, p);
        return;
    }
    if (cmd == CmdEnd) {
        EndOne(p);
    } else if (cmd == CmdEndTree) {
        EndTree(p);
    } else if (cmd >= CmdPriorityBase && cmd < CmdPriorityBase + std::size(kPriorities)) {
        const PriorityDef& d = kPriorities[cmd - CmdPriorityBase];
        if (d.cls == REALTIME_PRIORITY_CLASS &&
            !ConfirmBox(g_main,
                        L"Realtime priority can make the whole system unresponsive. Set " + Describe(p) +
                            L" to Realtime anyway?",
                        L"Set priority"))
            return;
        ReportActionError(g_main, SetPriorityPid(p.pid, p.created, d.cls), Describe(p));
    } else if (cmd == CmdEfficiency) {
        bool enable = !p.efficiency;
        if (enable && !ConfirmBox(g_main,
                                  L"Efficiency mode lowers the priority of " + Describe(p) +
                                      L" and asks Windows to run it at lower power. Some programs may become slow or "
                                      L"unstable. Turn it on?",
                                  L"Efficiency mode"))
            return;
        DWORD err = SetEfficiencyPid(p.pid, p.created, enable);
        if (err == ERROR_NOT_SUPPORTED)
            InfoBox(g_main, L"This version of Windows doesn't support Efficiency mode.");
        else
            ReportActionError(g_main, err, Describe(p));
    } else if (cmd == CmdOpenLocation) {
        OpenFileLocation(p.path);
    } else if (cmd == CmdProperties) {
        ShowFileProperties(g_main, p.path);
    } else if (cmd == CmdCopy) {
        wchar_t buf[128];
        swprintf(buf, 128, L"\t%.1f%%\t", p.cpu);
        CopyToClipboard(g_main, p.name + L"\tPID " + std::to_wstring(p.pid) + L"\t" + p.user + buf +
                                    FormatBytes(static_cast<double>(p.memory), false) + L"\t" + p.path);
    }
    g_sampler.Sample();
    Rebuild();
}

void ProcessesPage::EndOne(ProcInfo p) {
    if (IsCriticalProcess(p.pid, p.name)) {
        InfoBox(g_main, Describe(p) + L" is critical to Windows or to Taskwatch itself and can't be ended here.");
        return;
    }
    if (!ConfirmBox(g_main, L"End " + Describe(p) + L"?\n\nAny unsaved data in this program will be lost.",
                    L"End task"))
        return;
    ReportActionError(g_main, TerminatePid(p.pid, p.created), Describe(p));
    g_sampler.Sample();
    Rebuild();
}

void ProcessesPage::EndTree(ProcInfo root) {
    if (IsCriticalProcess(root.pid, root.name)) {
        InfoBox(g_main, Describe(root) + L" is critical to Windows or to Taskwatch itself and can't be ended here.");
        return;
    }
    const auto& all = g_sampler.Processes();
    std::vector<ProcInfo> tree{root};
    for (size_t i = 0; i < tree.size(); ++i)
        for (const auto& p : all)
            if (p.ppid == tree[i].pid && p.pid != tree[i].pid && p.created >= tree[i].created &&
                std::none_of(tree.begin(), tree.end(), [&](const ProcInfo& t) { return t.pid == p.pid; }))
                tree.push_back(p);

    std::vector<ProcInfo> targets;
    size_t skipped = 0;
    for (const auto& p : tree) {
        if (IsCriticalProcess(p.pid, p.name))
            ++skipped;
        else
            targets.push_back(p);
    }
    std::wstring msg = L"End " + Describe(root) + L" and its " + std::to_wstring(targets.size() - 1) +
                       L" child process(es)?\n\nAny unsaved data in these programs will be lost.";
    if (skipped) msg += L"\n\n" + std::to_wstring(skipped) + L" critical process(es) in the tree will be left running.";
    if (!ConfirmBox(g_main, msg, L"End process tree")) return;

    size_t failed = 0;
    DWORD lastErr = ERROR_SUCCESS;
    for (auto it = targets.rbegin(); it != targets.rend(); ++it) {
        DWORD err = TerminatePid(it->pid, it->created);
        if (err != ERROR_SUCCESS && err != ERROR_NOT_FOUND && err != ERROR_INVALID_PARAMETER) {
            ++failed;
            lastErr = err;
        }
    }
    if (failed)
        InfoBox(g_main,
                std::to_wstring(failed) + L" process(es) in the tree couldn't be ended.\n\n" + ErrorText(lastErr),
                MB_ICONERROR);
    g_sampler.Sample();
    Rebuild();
}

}  // namespace

Page* MakeProcessesPage() { return new ProcessesPage(); }

}  // namespace tw
