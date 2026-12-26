#pragma once
// Internal to the lighting module: one backend per vendor SDK, used only from the lighting worker thread.
#include <memory>

#include "rgb.h"

namespace tw::rgbdetail {

class Backend {
public:
    virtual ~Backend() = default;
    // Loads or connects to the SDK when needed and lists the zones; `state` says how that went.
    virtual std::vector<RgbZone> Scan(RgbVendorState& state) = 0;
    // Sets the effect (unless `style` is empty), then the color (when `setColor`). False with `error` on failure.
    virtual bool Set(const RgbZone& zone, const std::wstring& style, COLORREF color, bool setColor,
                     std::wstring& error) = 0;
    // Gives the lights back to the vendor's app.
    virtual void Release() {}
};

std::unique_ptr<Backend> MakeMsiBackend();
std::unique_ptr<Backend> MakeCorsairBackend();

// First candidate that exists and carries a valid signature whose signer contains `signer`. Returns an empty
// path when none does; `why` then explains a candidate that exists but failed the check (empty when none exists).
std::wstring FindSignedLibrary(const std::vector<std::wstring>& candidates, const wchar_t* signer, std::wstring& why);
// GetProcAddress cast to the function type `F`.
template <class F>
F Proc(HMODULE module, const char* name) {
    return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(module, name)));
}

// Folder of Taskwatch.exe.
std::wstring ExeFolder();
// Effects whose look depends on the zone's color (the others ignore it).
bool StyleUsesColor(const std::wstring& style);

}  // namespace tw::rgbdetail
