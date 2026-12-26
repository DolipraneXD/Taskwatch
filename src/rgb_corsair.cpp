// Corsair lights through Corsair's iCUE SDK v4 (iCUESDK.x64_2019.dll), which talks to the running iCUE app.
// Colors set this way sit on top of iCUE's own lighting and last while the connection is open; iCUE puts its
// own lighting back when Taskwatch disconnects or closes. iCUE must be running with Settings > SDK turned on.
#include <algorithm>
#include <atomic>
#include <map>
#include <optional>
#include <string>

#include "rgb_backend.h"

namespace tw::rgbdetail {
namespace {

// The subset of the iCUE SDK v4 C API that Taskwatch uses, declared from Corsair's published documentation.
constexpr int kStringSizeM = 128;
constexpr int kDeviceCountMax = 64;
constexpr int kLedCountMax = 512;
constexpr int kSuccess = 0;
constexpr int kStateConnected = 6;
constexpr int kStateRefused = 4;  // the SDK is turned off in iCUE's settings
constexpr int kAllDeviceTypes = static_cast<int>(0xFFFFFFFF);
constexpr DWORD kConnectWaitMs = 5000;

struct CVersion {
    int major, minor, patch;
};
struct CSessionDetails {
    CVersion client, server, host;
};
struct CSessionStateChanged {
    int state;
    CSessionDetails details;
};
struct CDeviceInfo {
    int type;
    char id[kStringSizeM];
    char serial[kStringSizeM];
    char model[kStringSizeM];
    int ledCount;
    int channelCount;
};
struct CLedPosition {
    unsigned id;
    double cx, cy;
};
struct CDeviceFilter {
    int deviceTypeMask;
};
struct CLedColor {
    unsigned id;
    unsigned char r, g, b, a;
};

using StateHandler = void (*)(void*, const CSessionStateChanged*);
using FnConnect = int (*)(StateHandler, void*);
using FnDisconnect = int (*)();
using FnGetSessionDetails = int (*)(CSessionDetails*);
using FnGetDevices = int (*)(const CDeviceFilter*, int, CDeviceInfo*, int*);
using FnGetLedPositions = int (*)(const char*, int, CLedPosition*, int*);
using FnGetLedColors = int (*)(const char*, int, CLedColor*);
using FnSetLedColors = int (*)(const char*, int, const CLedColor*);

constexpr wchar_t kLibrary[] = L"iCUESDK.x64_2019.dll";

std::wstring Widen(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring w(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    return w;
}

std::string Narrow(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "";
    std::string s(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    return s;
}

class CorsairBackend : public Backend {
public:
    ~CorsairBackend() override { Release(); }

    std::vector<RgbZone> Scan(RgbVendorState& state) override {
        if (!Load(state) || !Connect(state)) return {};
        std::vector<CDeviceInfo> list(kDeviceCountMax);
        int count = 0;
        CDeviceFilter filter{kAllDeviceTypes};
        if (getDevices_(&filter, kDeviceCountMax, list.data(), &count) != kSuccess) {
            state.status = L"Corsair: iCUE didn't list devices.";
            return {};
        }
        leds_.clear();
        std::vector<RgbZone> zones;
        std::wstring withoutLights;
        for (int i = 0; i < count && i < kDeviceCountMax; ++i) {
            const CDeviceInfo& d = list[static_cast<size_t>(i)];
            if (auto z = ReadDevice(d)) {
                zones.push_back(*z);
            } else {
                if (!withoutLights.empty()) withoutLights += L", ";
                withoutLights += Widen(d.model);
            }
        }
        state.ready = true;
        state.status = L"Corsair: connected to iCUE " + host_ + L", " + std::to_wstring(zones.size()) + L" device(s) with lights.";
        if (!withoutLights.empty()) state.status += L" No lights other apps may control on: " + withoutLights + L".";
        return zones;
    }

    bool Set(const RgbZone& zone, const std::wstring& style, COLORREF color, bool setColor,
             std::wstring& error) override {
        auto it = leds_.find(zone.key);
        if (!connected_ || it == leds_.end()) {
            error = L"not connected to iCUE";
            return false;
        }
        if (!setColor && style != L"Off") return true;  // iCUE's SDK has no effects, only colors
        COLORREF c = style == L"Off" ? RGB(0, 0, 0) : color;
        std::vector<CLedColor> colors;
        colors.reserve(it->second.size());
        for (unsigned id : it->second)
            colors.push_back({id, GetRValue(c), GetGValue(c), GetBValue(c), 255});
        std::string id = Narrow(zone.key.substr(zone.key.find(L'/') + 1));
        if (setColors_(id.c_str(), static_cast<int>(colors.size()), colors.data()) != kSuccess) {
            error = L"iCUE refused the colors";
            return false;
        }
        return true;
    }

    void Release() override {
        if (connected_ && disconnect_) disconnect_();
        connected_ = false;
        leds_.clear();
    }

private:
    static void OnState(void* context, const CSessionStateChanged* e) {
        if (context && e) static_cast<CorsairBackend*>(context)->state_.store(e->state);
    }

    bool Load(RgbVendorState& state) {
        if (module_) return true;
        std::vector<std::wstring> candidates = {RgbLibraryFolder() + L"\\" + kLibrary, ExeFolder() + L"\\" + kLibrary};
        std::wstring why;
        std::wstring path = FindSignedLibrary(candidates, L"Corsair", why);
        if (path.empty()) {
            state.missingLibrary = why.empty();
            state.status = why.empty() ? L"Corsair: needs Corsair's iCUE SDK library (iCUESDK.x64_2019.dll, from "
                                         L"Corsair's cue-sdk on GitHub) in the lighting folder."
                                       : L"Corsair: " + why;
            return false;
        }
        HMODULE m = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) {
            state.status = L"Corsair: couldn't load the iCUE SDK (" + ErrorText(GetLastError()) + L").";
            return false;
        }
        connect_ = Proc<FnConnect>(m, "CorsairConnect");
        disconnect_ = Proc<FnDisconnect>(m, "CorsairDisconnect");
        details_ = Proc<FnGetSessionDetails>(m, "CorsairGetSessionDetails");
        getDevices_ = Proc<FnGetDevices>(m, "CorsairGetDevices");
        positions_ = Proc<FnGetLedPositions>(m, "CorsairGetLedPositions");
        getColors_ = Proc<FnGetLedColors>(m, "CorsairGetLedColors");
        setColors_ = Proc<FnSetLedColors>(m, "CorsairSetLedColors");
        if (!connect_ || !disconnect_ || !details_ || !getDevices_ || !positions_ || !getColors_ || !setColors_) {
            FreeLibrary(m);
            state.status = L"Corsair: this iCUE SDK version isn't supported (Taskwatch needs SDK 4).";
            return false;
        }
        module_ = m;
        return true;
    }

    bool Connect(RgbVendorState& state) {
        if (connected_ && state_.load() == kStateConnected) return true;
        Release();  // a dropped session (iCUE closed or restarted) is opened again
        state_.store(0);
        if (connect_(OnState, this) != kSuccess) {
            state.status = L"Corsair: couldn't start the iCUE connection.";
            return false;
        }
        connected_ = true;  // from here on Disconnect must be called, whatever the outcome
        ULONGLONG until = GetTickCount64() + kConnectWaitMs;
        while (state_.load() != kStateConnected && state_.load() != kStateRefused && GetTickCount64() < until) Sleep(50);
        int s = state_.load();
        if (s != kStateConnected) {
            Release();
            state.status = s == kStateRefused ? L"Corsair: iCUE refused the connection. Turn on iCUE > Settings > SDK > iCUE SDK."
                                              : L"Corsair: iCUE isn't answering. Open iCUE and turn on Settings > SDK > iCUE SDK.";
            return false;
        }
        CSessionDetails d{};
        host_ = details_(&d) == kSuccess ? std::to_wstring(d.host.major) + L"." + std::to_wstring(d.host.minor) : L"";
        return true;
    }

    // One zone per device that has lights the SDK may set; nothing for devices without.
    std::optional<RgbZone> ReadDevice(const CDeviceInfo& d) {
        std::vector<CLedPosition> pos(kLedCountMax);
        int n = 0;
        if (positions_(d.id, kLedCountMax, pos.data(), &n) != kSuccess || n <= 0) return std::nullopt;
        n = std::min(n, kLedCountMax);
        std::vector<unsigned> ids;
        std::vector<CLedColor> colors;
        for (int i = 0; i < n; ++i) {
            ids.push_back(pos[static_cast<size_t>(i)].id);
            colors.push_back({pos[static_cast<size_t>(i)].id, 0, 0, 0, 0});
        }
        RgbZone z;
        z.vendor = RgbVendor::Corsair;
        z.device = Widen(d.model);
        z.name = L"All " + std::to_wstring(n) + L" lights";
        z.key = L"corsair/" + Widen(d.id);
        z.style = L"NoAnimation";
        z.styles = {L"NoAnimation", L"Off"};
        if (getColors_(d.id, n, colors.data()) == kSuccess) z.color = RGB(colors[0].r, colors[0].g, colors[0].b);
        leds_[z.key] = std::move(ids);
        return z;
    }

    HMODULE module_ = nullptr;
    bool connected_ = false;
    std::atomic<int> state_{0};
    std::wstring host_;
    std::map<std::wstring, std::vector<unsigned>> leds_;  // zone key -> LED ids
    FnConnect connect_ = nullptr;
    FnDisconnect disconnect_ = nullptr;
    FnGetSessionDetails details_ = nullptr;
    FnGetDevices getDevices_ = nullptr;
    FnGetLedPositions positions_ = nullptr;
    FnGetLedColors getColors_ = nullptr;
    FnSetLedColors setColors_ = nullptr;
};

}  // namespace

std::unique_ptr<Backend> MakeCorsairBackend() { return std::make_unique<CorsairBackend>(); }

}  // namespace tw::rgbdetail
