// Lighting worker: owns the vendor backends, runs every SDK call on one thread, keeps the snapshot the page shows
// and remembers each zone's first-seen effect and color so "Restore original" can put them back.

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>

#include "rgb_backend.h"

#include <objbase.h>
#include "trust.h"

namespace tw {
namespace rgbdetail {

std::wstring FindSignedLibrary(const std::vector<std::wstring>& candidates, const wchar_t* signer, std::wstring& why) {
    why.clear();
    for (const std::wstring& path : candidates) {
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        TrustInfo t = VerifyFileTrust(path);
        bool signedOk = t.state == TrustState::Signed || t.state == TrustState::Microsoft;
        if (signedOk && Contains(Lower(t.signer), Lower(signer))) return path;  // signers vary in case
        if (why.empty())
            why = path + L" isn't signed by " + signer + L" (" + (t.signer.empty() ? TrustLabel(t) : t.signer) +
                  L"), so Taskwatch won't load it.";
    }
    return L"";
}

std::wstring ExeFolder() {
    wchar_t self[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring path(self, n);
    size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? L"." : path.substr(0, slash);
}

bool StyleUsesColor(const std::wstring& style) {
    static const wchar_t* const kColorStyles[] = {L"NoAnimation", L"Breathing", L"Flashing", L"Doubleflashing",
                                                  L"Meteor",      L"DoubleMeteor", L"Stack", L"Lightning"};
    return std::any_of(std::begin(kColorStyles), std::end(kColorStyles), [&](const wchar_t* s) { return style == s; });
}

}  // namespace rgbdetail

namespace {

using rgbdetail::Backend;

struct Original {
    std::wstring style;
    COLORREF color;
};

std::mutex g_mutex;  // guards everything below that the UI thread can reach
std::condition_variable g_wake;
std::deque<std::function<void()>> g_jobs;
std::thread g_thread;
bool g_stop = false;
RgbSnapshot g_snapshot;
HWND g_notify = nullptr;
UINT g_notifyMsg = 0;

// Worker thread only.
std::unique_ptr<Backend> g_msi, g_corsair;
std::map<std::wstring, Original> g_originals;

void Notify() {
    HWND h;
    UINT m;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        h = g_notify;
        m = g_notifyMsg;
    }
    if (h) PostMessageW(h, m, 0, 0);
}

Backend* BackendFor(const RgbZone& z) { return z.vendor == RgbVendor::Msi ? g_msi.get() : g_corsair.get(); }

void DoScan() {
    RgbVendorState msi, corsair;
    std::vector<RgbZone> zones = g_msi->Scan(msi);
    std::vector<RgbZone> more = g_corsair->Scan(corsair);
    zones.insert(zones.end(), more.begin(), more.end());
    for (const RgbZone& z : zones) g_originals.try_emplace(z.key, Original{z.style, z.color});
    std::lock_guard<std::mutex> lock(g_mutex);
    g_snapshot.zones = std::move(zones);
    g_snapshot.msi = std::move(msi);
    g_snapshot.corsair = std::move(corsair);
    g_snapshot.scanned = true;
    g_snapshot.canRestore = !g_originals.empty();
}

std::vector<RgbZone> ZonesWithKeys(const std::vector<std::wstring>& keys) {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::vector<RgbZone> out;
    for (const RgbZone& z : g_snapshot.zones)
        if (std::find(keys.begin(), keys.end(), z.key) != keys.end()) out.push_back(z);
    return out;
}

void SetMessage(std::wstring text) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_snapshot.message = std::move(text);
}

std::wstring Summary(int done, int failed, int skipped, const std::wstring& firstError, const wchar_t* verb) {
    std::wstring s = std::wstring(verb) + L" " + std::to_wstring(done) + (done == 1 ? L" zone." : L" zones.");
    if (skipped) s += L" " + std::to_wstring(skipped) + L" skipped (effect not supported there).";
    if (failed) s += L" " + std::to_wstring(failed) + L" failed: " + firstError + L".";
    return s;
}

void DoApply(const std::vector<std::wstring>& keys, const std::wstring& style, COLORREF color) {
    int done = 0, failed = 0, skipped = 0;
    std::wstring firstError;
    for (const RgbZone& z : ZonesWithKeys(keys)) {
        if (!style.empty() && std::find(z.styles.begin(), z.styles.end(), style) == z.styles.end()) {
            ++skipped;
            continue;
        }
        const std::wstring& effective = style.empty() ? z.style : style;
        std::wstring error;
        if (BackendFor(z)->Set(z, style, color, rgbdetail::StyleUsesColor(effective), error)) {
            ++done;
        } else {
            if (firstError.empty()) firstError = z.name + L": " + error;
            ++failed;
        }
    }
    SetMessage(Summary(done, failed, skipped, firstError, L"Set"));
    DoScan();
}

void DoRestore() {
    int done = 0, failed = 0;
    std::wstring firstError;
    std::vector<RgbZone> zones;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        zones = g_snapshot.zones;
    }
    for (const RgbZone& z : zones) {
        auto it = g_originals.find(z.key);
        if (it == g_originals.end() || z.vendor != RgbVendor::Msi) continue;
        std::wstring error;
        // Color first, then the effect, so effects that ignore the color still end up exactly as they were.
        bool ok = BackendFor(z)->Set(z, L"", it->second.color, true, error) &&
                  BackendFor(z)->Set(z, it->second.style, 0, false, error);
        if (ok) {
            ++done;
        } else {
            if (firstError.empty()) firstError = z.name + L": " + error;
            ++failed;
        }
    }
    // Corsair keeps no state of its own once released: iCUE puts its lighting back.
    g_corsair->Release();
    SetMessage(Summary(done, failed, 0, firstError, L"Restored") + L" Corsair lights are back under iCUE.");
    DoScan();
}

void Worker() {
    HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    g_msi = rgbdetail::MakeMsiBackend();
    g_corsair = rgbdetail::MakeCorsairBackend();
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            g_wake.wait(lock, [] { return g_stop || !g_jobs.empty(); });
            if (g_stop) break;
            job = std::move(g_jobs.front());
            g_jobs.pop_front();
        }
        job();
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_snapshot.busy = !g_jobs.empty();
        }
        Notify();
    }
    g_corsair->Release();  // iCUE takes its lighting back
    g_corsair.reset();
    g_msi.reset();
    if (SUCCEEDED(co)) CoUninitialize();
}

void Post(std::function<void()> job) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_stop) return;
        if (!g_thread.joinable()) g_thread = std::thread(Worker);
        g_jobs.push_back(std::move(job));
        g_snapshot.busy = true;
    }
    g_wake.notify_one();
    Notify();
}

}  // namespace

void RgbStart(HWND notify, UINT msg) {
    bool first;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_notify = notify;
        g_notifyMsg = msg;
        first = !g_thread.joinable();
    }
    if (first) Post(DoScan);
}

void RgbRescan() { Post(DoScan); }

void RgbApply(const std::vector<std::wstring>& keys, const std::wstring& style, COLORREF color) {
    Post([keys, style, color] { DoApply(keys, style, color); });
}

void RgbRestore() { Post(DoRestore); }

RgbSnapshot RgbCurrent() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_snapshot;
}

void RgbShutdown() {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_stop = true;
        g_notify = nullptr;
    }
    g_wake.notify_one();
    if (g_thread.joinable()) g_thread.join();
}

std::wstring RgbLibraryFolder() {
    std::wstring file = AppDataFile(L"lighting");
    CreateDirectoryW(file.c_str(), nullptr);
    return file;
}

std::wstring RgbEffectName(const std::wstring& style) {
    static const std::pair<const wchar_t*, const wchar_t*> kNames[] = {
        {L"NoAnimation", L"Steady"},         {L"Doubleflashing", L"Double flashing"},
        {L"DoubleMeteor", L"Double meteor"}, {L"ColorRing", L"Color ring"},
        {L"CPUTemp", L"CPU temperature"},    {L"RainbowFlashing", L"Rainbow flashing"},
        {L"RainbowDoubleflashing", L"Rainbow double flashing"}};
    for (const auto& [sdk, friendly] : kNames)
        if (style == sdk) return friendly;
    return style;
}

}  // namespace tw
