// MSI Mystic Light through MSI's own SDK (MysticLight_SDK_x64.dll). The SDK talks to MSI Center's service,
// which needs MSI Center's "MSI SDK" add-on, and it lists devices only for an elevated caller.

#include "rgb_backend.h"

#include <oleauto.h>

namespace tw::rgbdetail {
namespace {

using MlInit = int (*)();
using MlGetDeviceInfo = int (*)(SAFEARRAY**, SAFEARRAY**);
using MlGetLedInfo = int (*)(BSTR, DWORD, BSTR*, SAFEARRAY**);
using MlGetLedColor = int (*)(BSTR, DWORD, DWORD*, DWORD*, DWORD*);
using MlGetLedStyle = int (*)(BSTR, DWORD, BSTR*);
using MlSetLedColor = int (*)(BSTR, DWORD, DWORD, DWORD, DWORD);
using MlSetLedStyle = int (*)(BSTR, DWORD, BSTR);
using MlGetErrorMessage = int (*)(int, BSTR*);

constexpr wchar_t kLibrary[] = L"MysticLight_SDK_x64.dll";
constexpr int kMaxLedsPerDevice = 64;
// MSI's SDK answers reads from its cache but waits about 8 s and returns this when nothing applies changes.
constexpr int kTimeout = -2;
constexpr wchar_t kTimeoutHelp[] =
    L"MSI didn't apply the change (timed out). Install MSI Center's \"MSI SDK\" add-on, or open MSI Center's "
    L"Mystic Light once so its service runs, then Rescan";

// Owns a BSTR for the length of a call.
class Bstr {
public:
    explicit Bstr(const std::wstring& s) : b_(SysAllocString(s.c_str())) {}
    ~Bstr() { SysFreeString(b_); }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    operator BSTR() const { return b_; }

private:
    BSTR b_;
};

std::wstring TakeBstr(BSTR b) {
    std::wstring s = b ? b : L"";
    SysFreeString(b);
    return s;
}

// The strings of a one-dimensional SAFEARRAY of BSTR; destroys the array.
std::vector<std::wstring> TakeStrings(SAFEARRAY* sa) {
    std::vector<std::wstring> out;
    if (!sa) return out;
    LONG lo = 0, hi = -1;
    BSTR* data = nullptr;
    if (SUCCEEDED(SafeArrayGetLBound(sa, 1, &lo)) && SUCCEEDED(SafeArrayGetUBound(sa, 1, &hi)) &&
        SUCCEEDED(SafeArrayAccessData(sa, reinterpret_cast<void**>(&data)))) {
        for (LONG i = 0; i <= hi - lo; ++i) out.emplace_back(data[i] ? data[i] : L"");
        SafeArrayUnaccessData(sa);
    }
    SafeArrayDestroy(sa);
    return out;
}

std::wstring EnvPath(const wchar_t* name) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH);
    return n && n < MAX_PATH ? buf : L"";
}

std::wstring DeviceName(const std::wstring& type) {
    if (type == L"MSI_MB") return L"MSI motherboard";
    if (type == L"MSI_VGA") return L"MSI graphics card";
    if (type == L"MSI_KEYBOARD") return L"MSI keyboard";
    if (type == L"MSI_MOUSE") return L"MSI mouse";
    return type;
}

class MsiBackend : public Backend {
public:
    std::vector<RgbZone> Scan(RgbVendorState& state) override {
        writesTimedOut_ = false;
        if (!Load(state) || !Initialize(state)) return {};
        SAFEARRAY *types = nullptr, *counts = nullptr;
        int rc = getDeviceInfo_(&types, &counts);
        std::vector<std::wstring> typeList = TakeStrings(types), countList = TakeStrings(counts);
        if (rc != 0) {
            if (!IsElevated()) {
                state.needsAdmin = true;
                state.status = L"MSI: Mystic Light lists its lights only when Taskwatch runs as administrator.";
            } else {
                state.status = L"MSI: Mystic Light didn't list devices (" + Message(rc) + L").";
            }
            return {};
        }
        std::vector<RgbZone> zones;
        for (size_t d = 0; d < typeList.size(); ++d) {
            int leds = d < countList.size() ? _wtoi(countList[d].c_str()) : 0;
            for (int i = 0; i < leds && i < kMaxLedsPerDevice; ++i) zones.push_back(ReadZone(typeList[d], i));
        }
        state.ready = true;
        state.status = L"MSI: Mystic Light ready, " + std::to_wstring(zones.size()) + L" zone(s).";
        return zones;
    }

    bool Set(const RgbZone& zone, const std::wstring& style, COLORREF color, bool setColor,
             std::wstring& error) override {
        std::wstring type;
        DWORD index = 0;
        if (!ParseKey(zone.key, type, index) || !setStyle_) {
            error = L"unknown zone";
            return false;
        }
        if (writesTimedOut_) {  // each further try would wait as long again; the next scan tries afresh
            error = kTimeoutHelp;
            return false;
        }
        Bstr t(type);
        int rc = 0;
        if (!style.empty()) {
            Bstr s(style);
            rc = setStyle_(t, index, s);
        }
        if (rc == 0 && setColor) rc = setColor_(t, index, GetRValue(color), GetGValue(color), GetBValue(color));
        if (rc == kTimeout) {
            writesTimedOut_ = true;
            error = kTimeoutHelp;
        } else if (rc != 0) {
            error = Message(rc);
        }
        return rc == 0;
    }

private:
    bool Load(RgbVendorState& state) {
        if (module_) return true;
        std::vector<std::wstring> candidates;
        for (const wchar_t* var : {L"ProgramW6432", L"ProgramFiles"}) {
            std::wstring pf = EnvPath(var);
            if (pf.empty()) continue;
            // iCUE ships MSI's SDK for its own MSI plugin; MSI Center's add-on provides the service behind it.
            candidates.push_back(pf + L"\\Corsair\\Corsair iCUE5 Software\\plugins\\MSI\\" + kLibrary);
            candidates.push_back(pf + L"\\Corsair\\CORSAIR iCUE 4 Software\\plugins\\MSI\\" + kLibrary);
        }
        candidates.push_back(RgbLibraryFolder() + L"\\" + kLibrary);
        candidates.push_back(ExeFolder() + L"\\" + kLibrary);
        std::wstring why;
        std::wstring path = FindSignedLibrary(candidates, L"Micro-Star", why);
        if (path.empty()) {
            state.missingLibrary = why.empty();
            state.status = why.empty() ? L"MSI: Mystic Light SDK not found. Install MSI Center and its \"MSI SDK\" "
                                         L"add-on, or put MysticLight_SDK_x64.dll in the lighting folder."
                                       : L"MSI: " + why;
            return false;
        }
        HMODULE m = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) {
            state.status = L"MSI: couldn't load the Mystic Light SDK (" + ErrorText(GetLastError()) + L").";
            return false;
        }
        init_ = Proc<MlInit>(m, "MLAPI_Initialize");
        getDeviceInfo_ = Proc<MlGetDeviceInfo>(m, "MLAPI_GetDeviceInfo");
        getLedInfo_ = Proc<MlGetLedInfo>(m, "MLAPI_GetLedInfo");
        getColor_ = Proc<MlGetLedColor>(m, "MLAPI_GetLedColor");
        getStyle_ = Proc<MlGetLedStyle>(m, "MLAPI_GetLedStyle");
        setColor_ = Proc<MlSetLedColor>(m, "MLAPI_SetLedColor");
        setStyle_ = Proc<MlSetLedStyle>(m, "MLAPI_SetLedStyle");
        errorMessage_ = Proc<MlGetErrorMessage>(m, "MLAPI_GetErrorMessage");
        if (!init_ || !getDeviceInfo_ || !getLedInfo_ || !getColor_ || !getStyle_ || !setColor_ || !setStyle_) {
            FreeLibrary(m);
            state.status = L"MSI: this Mystic Light SDK version isn't supported.";
            return false;
        }
        module_ = m;
        return true;
    }

    bool Initialize(RgbVendorState& state) {
        if (initialized_) return true;
        int rc = init_();
        if (rc != 0) {
            state.status = L"MSI: Mystic Light isn't available (" + Message(rc) +
                           L"). Install MSI Center's \"MSI SDK\" add-on.";
            return false;
        }
        initialized_ = true;
        return true;
    }

    RgbZone ReadZone(const std::wstring& type, int index) {
        RgbZone z;
        z.vendor = RgbVendor::Msi;
        z.device = DeviceName(type);
        z.key = L"msi/" + type + L"/" + std::to_wstring(index);
        Bstr t(type);
        BSTR name = nullptr, style = nullptr;
        SAFEARRAY* styles = nullptr;
        if (getLedInfo_(t, index, &name, &styles) == 0) {
            z.name = TakeBstr(name);
            z.styles = TakeStrings(styles);
        } else {
            SysFreeString(name);
            TakeStrings(styles);
        }
        if (z.name.empty()) z.name = L"Zone " + std::to_wstring(index + 1);
        DWORD r = 0, g = 0, b = 0;
        if (getColor_(t, index, &r, &g, &b) == 0) z.color = RGB(r & 0xFF, g & 0xFF, b & 0xFF);
        if (getStyle_(t, index, &style) == 0)
            z.style = TakeBstr(style);
        else
            SysFreeString(style);
        return z;
    }

    static bool ParseKey(const std::wstring& key, std::wstring& type, DWORD& index) {
        size_t a = key.find(L'/'), b = key.rfind(L'/');
        if (a == std::wstring::npos || b <= a) return false;
        type = key.substr(a + 1, b - a - 1);
        index = static_cast<DWORD>(_wtoi(key.c_str() + b + 1));
        return !type.empty();
    }

    std::wstring Message(int rc) const {
        BSTR msg = nullptr;
        if (errorMessage_ && errorMessage_(rc, &msg) == 0 && msg) {
            std::wstring s = TakeBstr(msg);
            while (!s.empty() && (s.back() == L'.' || s.back() == L' ')) s.pop_back();
            return s + L", code " + std::to_wstring(rc);
        }
        return L"code " + std::to_wstring(rc);
    }

    HMODULE module_ = nullptr;
    bool initialized_ = false;
    bool writesTimedOut_ = false;
    MlInit init_ = nullptr;
    MlGetDeviceInfo getDeviceInfo_ = nullptr;
    MlGetLedInfo getLedInfo_ = nullptr;
    MlGetLedColor getColor_ = nullptr;
    MlGetLedStyle getStyle_ = nullptr;
    MlSetLedColor setColor_ = nullptr;
    MlSetLedStyle setStyle_ = nullptr;
    MlGetErrorMessage errorMessage_ = nullptr;
};

}  // namespace

std::unique_ptr<Backend> MakeMsiBackend() { return std::make_unique<MsiBackend>(); }

}  // namespace tw::rgbdetail
