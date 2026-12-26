// Lighting: RGB zones from MSI Mystic Light and Corsair iCUE, with an effect and color picker.
#include "rgb.h"

#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>

#include "shell.h"
#include "theme.h"
#include "visuals.h"

namespace tw {
namespace {

enum : int { IdList = 10, IdRescan, IdAdmin, IdFolder, IdEffect, IdColor, IdApplySelected, IdApplyAll, IdRestore };
enum Col { CDevice, CZone, CEffect, CColor, CCount };
const ColumnDef kCols[CCount] = {{L"Device", 220, LVCFMT_LEFT},
                                 {L"Zone", 160, LVCFMT_LEFT},
                                 {L"Effect", 160, LVCFMT_LEFT},
                                 {L"Color", 160, LVCFMT_LEFT}};
constexpr UINT WM_RGB_CHANGED = WM_APP + 40;

// Effects offered in the picker, in this order, when at least one zone supports them.
const wchar_t* const kEffectOrder[] = {L"NoAnimation", L"Off",          L"Breathing", L"Flashing",
                                       L"Doubleflashing", L"Rainbow",   L"Meteor",    L"DoubleMeteor",
                                       L"Stack",       L"Lightning",    L"ColorRing", L"Planetary",
                                       L"Energy",      L"Random",       L"CPUTemp"};

std::wstring Hex(COLORREF c) {
    wchar_t b[16];
    swprintf(b, 16, L"#%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
    return b;
}

// A label that wraps onto more lines (the shared one stays on one line with an ellipsis).
HWND CreateWrappingLabel(HWND parent, const wchar_t* text) {
    HWND l = CreateWindowExW(0, WC_STATICW, text, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0, 0, 0, 0, parent, nullptr,
                             g_inst, nullptr);
    SendMessageW(l, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    return l;
}

class LightingPage : public Page {
public:
    const wchar_t* Title() const override { return L"Lighting"; }
    void OnShown() override { RgbStart(hwnd_, WM_RGB_CHANGED); }
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) override;

protected:
    void OnCreate() override;
    void OnLayout(int width, int height) override;

private:
    void Refresh();
    void FillEffects();
    void UpdateButtons();
    void PickColor();
    void Apply(bool all);
    std::wstring SelectedEffect() const;
    LRESULT OnNotify(NMHDR* nm);

    RgbSnapshot snap_;
    std::vector<std::wstring> effects_;  // SDK names behind the picker entries; empty entry = keep current
    COLORREF color_ = RGB(0, 120, 255);
    HWND list_ = nullptr, msi_ = nullptr, corsair_ = nullptr, rescan_ = nullptr, admin_ = nullptr, folder_ = nullptr,
         effectLabel_ = nullptr, effect_ = nullptr, colorBtn_ = nullptr, swatch_ = nullptr, applySel_ = nullptr,
         applyAll_ = nullptr, restore_ = nullptr, message_ = nullptr, note_ = nullptr;
};

void LightingPage::OnCreate() {
    msi_ = CreateLabel(hwnd_, L"MSI: not checked yet.");
    corsair_ = CreateWrappingLabel(hwnd_, L"Corsair: not checked yet.");
    rescan_ = CreateButton(hwnd_, IdRescan, L"Rescan");
    admin_ = CreateButton(hwnd_, IdAdmin, L"Restart as administrator");
    folder_ = CreateButton(hwnd_, IdFolder, L"Open lighting folder");
    list_ = CreateListView(hwnd_, IdList, kCols, CCount);
    effectLabel_ = CreateLabel(hwnd_, L"Effect");
    effect_ = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 0,
                              0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdEffect)), g_inst, nullptr);
    SendMessageW(effect_, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    colorBtn_ = CreateButton(hwnd_, IdColor, L"Color...");
    swatch_ = CreateLabel(hwnd_, L"");
    applySel_ = CreateButton(hwnd_, IdApplySelected, L"Apply to selected");
    applyAll_ = CreateButton(hwnd_, IdApplyAll, L"Apply to all");
    restore_ = CreateButton(hwnd_, IdRestore, L"Restore original");
    message_ = CreateWrappingLabel(hwnd_, L"");
    note_ = CreateWrappingLabel(hwnd_,
                        L"Taskwatch changes lights only through MSI's and Corsair's own SDKs, on this PC. MSI changes "
                        L"stay until you change them again; Corsair colors last while Taskwatch is open, then iCUE "
                        L"takes over again. ASUS Armoury Crate has no SDK Taskwatch can use.");
    FillEffects();
    UpdateButtons();
}

void LightingPage::OnLayout(int w, int h) {
    int bar = S(28), gap = S(8), line = S(22);
    int buttonsW = S(130) + S(190) + S(170) + gap * 2;
    int labelW = std::max(S(100), w - buttonsW - gap);
    MoveWindow(msi_, 0, 0, labelW, line, TRUE);
    MoveWindow(corsair_, 0, line, labelW, line * 2, TRUE);
    int x = w - buttonsW;
    MoveWindow(rescan_, x, 0, S(130), bar, TRUE);
    MoveWindow(admin_, x + S(130) + gap, 0, S(190), bar, TRUE);
    MoveWindow(folder_, x + S(130) + S(190) + gap * 2, 0, S(170), bar, TRUE);

    int bottom = bar + gap + line * 2 + gap + line * 2;
    int top = line * 3 + gap;
    MoveWindow(list_, 0, top, w, std::max(S(80), h - top - bottom - gap), TRUE);
    int y = h - bottom;
    MoveWindow(effectLabel_, 0, y + S(4), S(48), line, TRUE);
    MoveWindow(effect_, S(52), y, S(180), S(300), TRUE);
    x = S(52) + S(180) + gap;
    MoveWindow(colorBtn_, x, y, S(90), bar, TRUE);
    MoveWindow(swatch_, x + S(90) + gap, y, S(90), bar, TRUE);
    x += S(90) + gap + S(90) + gap;
    MoveWindow(applySel_, x, y, S(140), bar, TRUE);
    MoveWindow(applyAll_, x + S(140) + gap, y, S(110), bar, TRUE);
    MoveWindow(restore_, x + S(140) + S(110) + gap * 2, y, S(130), bar, TRUE);
    y += bar + gap;
    MoveWindow(message_, 0, y, w, line * 2, TRUE);
    MoveWindow(note_, 0, y + line * 2 + gap, w, line * 2, TRUE);
}

void LightingPage::Refresh() {
    int sel = SelectedIndex(list_);
    std::wstring selectedKey =
        sel >= 0 && sel < static_cast<int>(snap_.zones.size()) ? snap_.zones[static_cast<size_t>(sel)].key : L"";
    snap_ = RgbCurrent();
    SetWindowTextW(msi_, snap_.msi.status.empty() ? L"MSI: checking..." : snap_.msi.status.c_str());
    SetWindowTextW(corsair_, snap_.corsair.status.empty() ? L"Corsair: checking..." : snap_.corsair.status.c_str());
    std::wstring msg = snap_.busy ? L"Working..." : snap_.message;
    if (!snap_.busy && snap_.scanned && snap_.zones.empty())
        msg = L"No lights Taskwatch can control were found. The lines above say what each vendor needs.";
    SetWindowTextW(message_, msg.c_str());
    SetListCount(list_, static_cast<int>(snap_.zones.size()));
    InvalidateRect(list_, nullptr, FALSE);
    for (size_t i = 0; i < snap_.zones.size(); ++i)
        if (!selectedKey.empty() && snap_.zones[i].key == selectedKey) SelectIndex(list_, static_cast<int>(i));
    FillEffects();
    UpdateButtons();
}

void LightingPage::FillEffects() {
    std::wstring keep = SelectedEffect();
    std::vector<std::wstring> next = {L""};
    for (const wchar_t* e : kEffectOrder)
        for (const RgbZone& z : snap_.zones)
            if (std::find(z.styles.begin(), z.styles.end(), e) != z.styles.end()) {
                next.emplace_back(e);
                break;
            }
    if (next == effects_ && ComboBox_GetCount(effect_) > 0) return;
    effects_ = next;
    ComboBox_ResetContent(effect_);
    for (const std::wstring& e : effects_)
        ComboBox_AddString(effect_, e.empty() ? L"Keep current effect" : RgbEffectName(e).c_str());
    if (keep.empty() && ComboBox_GetCurSel(effect_) < 0) keep = L"NoAnimation";
    auto it = std::find(effects_.begin(), effects_.end(), keep);
    ComboBox_SetCurSel(effect_, it == effects_.end() ? 0 : static_cast<int>(it - effects_.begin()));
}

std::wstring LightingPage::SelectedEffect() const {
    int i = effect_ ? ComboBox_GetCurSel(effect_) : -1;
    return i >= 0 && i < static_cast<int>(effects_.size()) ? effects_[static_cast<size_t>(i)] : L"";
}

void LightingPage::UpdateButtons() {
    bool any = !snap_.zones.empty() && !snap_.busy;
    int sel = SelectedIndex(list_);
    EnableWindow(applySel_, any && sel >= 0 && sel < static_cast<int>(snap_.zones.size()));
    EnableWindow(applyAll_, any);
    EnableWindow(restore_, snap_.canRestore && !snap_.busy);
    EnableWindow(rescan_, !snap_.busy);
    ShowWindow(admin_, snap_.msi.needsAdmin && !IsElevated() ? SW_SHOW : SW_HIDE);
    ShowWindow(folder_, snap_.msi.missingLibrary || snap_.corsair.missingLibrary ? SW_SHOW : SW_HIDE);
    InvalidateRect(swatch_, nullptr, TRUE);
}

void LightingPage::PickColor() {
    static COLORREF custom[16] = {};
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = g_main;
    cc.rgbResult = color_;
    cc.lpCustColors = custom;
    cc.Flags = CC_RGBINIT | CC_FULLOPEN;
    if (!ChooseColorW(&cc)) return;
    color_ = cc.rgbResult;
    UpdateButtons();
}

void LightingPage::Apply(bool all) {
    std::vector<std::wstring> keys;
    if (all) {
        for (const RgbZone& z : snap_.zones) keys.push_back(z.key);
    } else {
        int sel = SelectedIndex(list_);
        if (sel < 0 || sel >= static_cast<int>(snap_.zones.size())) return;
        keys.push_back(snap_.zones[static_cast<size_t>(sel)].key);
    }
    RgbApply(keys, SelectedEffect(), color_);
}

LRESULT LightingPage::OnNotify(NMHDR* nm) {
    if (nm->hwndFrom != list_) return 0;
    if (nm->code == LVN_GETDISPINFOW) {
        LVITEMW& it = reinterpret_cast<NMLVDISPINFOW*>(nm)->item;
        if (!(it.mask & LVIF_TEXT) || it.iItem < 0 || it.iItem >= static_cast<int>(snap_.zones.size())) return 0;
        const RgbZone& z = snap_.zones[static_cast<size_t>(it.iItem)];
        std::wstring s;
        switch (it.iSubItem) {
            case CDevice: s = z.vendor == RgbVendor::Msi ? z.device : L"Corsair " + z.device; break;
            case CZone: s = z.name; break;
            case CEffect: s = RgbEffectName(z.style); break;
            case CColor: s = L"■■■  " + Hex(z.color); break;
        }
        lstrcpynW(it.pszText, s.c_str(), it.cchTextMax);
        return 0;
    }
    if (nm->code == LVN_ITEMCHANGED) UpdateButtons();
    if (nm->code == NM_CUSTOMDRAW) {
        auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(nm);
        if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
        if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
            size_t i = cd->nmcd.dwItemSpec;
            bool swatch = cd->iSubItem == CColor && i < snap_.zones.size();
            cd->clrText = swatch ? snap_.zones[i].color : Pal().text;
            return CDRF_DODEFAULT;
        }
    }
    return 0;
}

LRESULT LightingPage::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_RGB_CHANGED: Refresh(); return 0;
        case WM_COMMAND:
            if (HIWORD(wp) == BN_CLICKED) {
                switch (LOWORD(wp)) {
                    case IdRescan: RgbRescan(); break;
                    case IdAdmin: RestartAsAdministrator(); break;
                    case IdFolder: {
                        std::wstring folder = RgbLibraryFolder();
                        ShellExecuteW(g_main, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                        break;
                    }
                    case IdColor: PickColor(); break;
                    case IdApplySelected: Apply(false); break;
                    case IdApplyAll: Apply(true); break;
                    case IdRestore: RgbRestore(); break;
                }
                return 0;
            }
            break;
        case WM_NOTIFY: return OnNotify(reinterpret_cast<NMHDR*>(lp));
        case WM_CTLCOLORSTATIC:
            if (reinterpret_cast<HWND>(lp) == swatch_) {
                HDC dc = reinterpret_cast<HDC>(wp);
                static HBRUSH brush = nullptr;
                if (brush) DeleteObject(brush);
                brush = CreateSolidBrush(color_);
                SetBkColor(dc, color_);
                return reinterpret_cast<LRESULT>(brush);
            }
            break;
    }
    return Page::HandleMessage(msg, wp, lp);
}

}  // namespace

Page* MakeLightingPage() { return new LightingPage(); }

}  // namespace tw
