#pragma once
#include "common.h"

namespace tw {

// Authenticode check of an executable, done the way Windows itself does it: the file's own signature first,
// then the system catalogs (most Windows binaries are catalog-signed). Revocation and certificate downloads
// are turned off, so a check never touches the network.
enum class TrustState { None, Pending, Microsoft, Signed, Unsigned, Untrusted };

struct TrustInfo {
    TrustState state = TrustState::None;
    std::wstring signer;  // certificate subject, when signed
    std::wstring detail;  // why it isn't trusted, when it isn't
};

// Checks synchronously. Takes from a few milliseconds to a second for a large file on a cold cache.
TrustInfo VerifyFileTrust(const std::wstring& path);

// Cached result for `path`. When `wait` is false and the file hasn't been checked yet, queues it for the
// background checker and returns Pending; a later call returns the result.
TrustInfo FileTrust(const std::wstring& path, bool wait = false);
void TrustShutdown();

// "Microsoft Windows", "Unsigned", "Modified after signing"... with a leading mark for the list.
std::wstring TrustLabel(const TrustInfo& t);
COLORREF TrustColor(TrustState s);
int TrustRank(TrustState s);  // for sorting: untrusted first when descending

}  // namespace tw
