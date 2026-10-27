#include "trust.h"

// wincrypt.h first: WIN32_LEAN_AND_MEAN leaves it out, and the others need its types.
#include <wincrypt.h>
#include <bcrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <mscat.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>

namespace tw {
namespace {

std::wstring SignerName(HANDLE state, bool& microsoft) {
    microsoft = false;
    CRYPT_PROVIDER_DATA* data = WTHelperProvDataFromStateData(state);
    CRYPT_PROVIDER_SGNR* signer = data ? WTHelperGetProvSignerFromChain(data, 0, FALSE, 0) : nullptr;
    if (!signer) return L"";
    // "Microsoft" means the verified chain ends at one of Microsoft's own code-signing roots, not that the
    // certificate merely has Microsoft in its name. (CERT_CHAIN_POLICY_MICROSOFT_ROOT rejects the 2010 root
    // on current Windows builds, so the roots are matched by SHA-1 thumbprint.)
    static const BYTE kRoots[][20] = {
        {0x3B, 0x1E, 0xFD, 0x3A, 0x66, 0xEA, 0x28, 0xB1, 0x66, 0x97, 0x39, 0x47, 0x03, 0xA7, 0x2C, 0xA3, 0x40, 0xA0, 0x5B, 0xD5},  // 2010
        {0x8F, 0x43, 0x28, 0x8A, 0xD2, 0x72, 0xF3, 0x10, 0x3B, 0x6F, 0xB1, 0x42, 0x84, 0x85, 0xEA, 0x30, 0x14, 0xC0, 0xBC, 0xFE},  // 2011
        {0xCD, 0xD4, 0xEE, 0xAE, 0x60, 0x00, 0xAC, 0x7F, 0x40, 0xC3, 0x80, 0x2C, 0x17, 0x1E, 0x30, 0x14, 0x80, 0x30, 0xC0, 0x72},  // 2001
        {0xA4, 0x34, 0x89, 0x15, 0x9A, 0x52, 0x0F, 0x0D, 0x93, 0xD0, 0x32, 0xCC, 0xAF, 0x37, 0xE7, 0xFE, 0x20, 0xA8, 0xB4, 0x19},  // 1997
    };
    const CERT_CHAIN_CONTEXT* chain = signer->pChainContext;
    if (chain && chain->cChain && chain->rgpChain[0]->cElement) {
        const CERT_SIMPLE_CHAIN* simple = chain->rgpChain[0];
        const CERT_CONTEXT* root = simple->rgpElement[simple->cElement - 1]->pCertContext;
        BYTE thumb[20];
        DWORD size = sizeof(thumb);
        if (CertGetCertificateContextProperty(root, CERT_SHA1_HASH_PROP_ID, thumb, &size) && size == 20)
            for (const auto& r : kRoots)
                if (memcmp(thumb, r, 20) == 0) microsoft = true;
    }
    CRYPT_PROVIDER_CERT* cert = WTHelperGetProvCertFromChain(signer, 0);
    if (!cert || !cert->pCert) return L"";
    wchar_t name[256] = L"";
    CertGetNameStringW(cert->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256);
    return name;
}

std::wstring FailureText(LONG status) {
    switch (status) {
        case TRUST_E_BAD_DIGEST: return L"Modified after signing";
        case CERT_E_EXPIRED: return L"Certificate expired";
        case CERT_E_REVOKED: return L"Certificate revoked";
        case CERT_E_UNTRUSTEDROOT:
        case CERT_E_CHAINING: return L"Untrusted certificate";
        case TRUST_E_EXPLICIT_DISTRUST: return L"Certificate blocked by Windows";
        case CRYPT_E_SECURITY_SETTINGS: return L"Blocked by security settings";
        default: {
            wchar_t buf[48];
            swprintf(buf, 48, L"Invalid signature (0x%08lX)", static_cast<unsigned long>(status));
            return buf;
        }
    }
}

// Runs one WinVerifyTrust pass and fills `out` when it gives a verdict. Returns the raw status.
LONG Verify(WINTRUST_DATA& wd, TrustInfo& out) {
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    wd.cbStruct = sizeof(wd);
    wd.dwUIChoice = WTD_UI_NONE;
    wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwStateAction = WTD_STATEACTION_VERIFY;
    // Offline: no revocation lookups and no fetching of missing certificates.
    wd.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;
    LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &wd);
    if (status == ERROR_SUCCESS) {
        bool microsoft = false;
        out.signer = SignerName(wd.hWVTStateData, microsoft);
        out.state = microsoft ? TrustState::Microsoft : TrustState::Signed;
    }
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &wd);
    return status;
}

// Looks the file's hash up in the system catalogs, SHA-256 first, then SHA-1 for older catalogs.
bool VerifyCatalog(HANDLE file, const std::wstring& path, TrustInfo& out, LONG& status) {
    const wchar_t* algorithms[] = {BCRYPT_SHA256_ALGORITHM, nullptr};
    for (const wchar_t* alg : algorithms) {
        HCATADMIN admin = nullptr;
        GUID driver = DRIVER_ACTION_VERIFY;
        if (!CryptCATAdminAcquireContext2(&admin, &driver, alg, nullptr, 0)) continue;
        BYTE hash[64];
        DWORD size = sizeof(hash);
        SetFilePointer(file, 0, nullptr, FILE_BEGIN);
        bool found = false;
        if (CryptCATAdminCalcHashFromFileHandle2(admin, file, &size, hash, 0)) {
            HCATINFO info = CryptCATAdminEnumCatalogFromHash(admin, hash, size, 0, nullptr);
            if (info) {
                CATALOG_INFO ci{};
                ci.cbStruct = sizeof(ci);
                if (CryptCATCatalogInfoFromContext(info, &ci, 0)) {
                    std::wstring tag;
                    for (DWORD i = 0; i < size; ++i) {
                        wchar_t hex[3];
                        swprintf(hex, 3, L"%02X", hash[i]);
                        tag += hex;
                    }
                    WINTRUST_CATALOG_INFO cat{};
                    cat.cbStruct = sizeof(cat);
                    cat.pcwszCatalogFilePath = ci.wszCatalogFile;
                    cat.pcwszMemberTag = tag.c_str();
                    cat.pcwszMemberFilePath = path.c_str();
                    cat.hMemberFile = file;
                    cat.pbCalculatedFileHash = hash;
                    cat.cbCalculatedFileHash = size;
                    cat.hCatAdmin = admin;
                    WINTRUST_DATA wd{};
                    wd.dwUnionChoice = WTD_CHOICE_CATALOG;
                    wd.pCatalog = &cat;
                    status = Verify(wd, out);
                    found = true;
                }
                CryptCATAdminReleaseCatalogContext(admin, info, 0);
            }
        }
        CryptCATAdminReleaseContext(admin, 0);
        if (found) return true;
    }
    return false;
}

// Background checker: one thread, a queue of paths, results cached for the session.
std::mutex g_lock;
std::condition_variable g_wake;
std::deque<std::wstring> g_queue;
std::set<std::wstring> g_queued;
std::unordered_map<std::wstring, TrustInfo> g_cache;
std::thread g_worker;
bool g_stop = false;

void WorkerLoop() {
    for (;;) {
        std::wstring path;
        {
            std::unique_lock<std::mutex> lock(g_lock);
            g_wake.wait(lock, [] { return g_stop || !g_queue.empty(); });
            if (g_stop) return;
            path = g_queue.front();
            g_queue.pop_front();
        }
        TrustInfo t = VerifyFileTrust(path);
        std::lock_guard<std::mutex> lock(g_lock);
        g_cache[Lower(path)] = t;
        g_queued.erase(Lower(path));
    }
}

}  // namespace

TrustInfo VerifyFileTrust(const std::wstring& path) {
    TrustInfo out;
    if (path.empty()) return out;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        out.state = TrustState::None;
        out.detail = L"File can't be read";
        return out;
    }
    WINTRUST_FILE_INFO fi{};
    fi.cbStruct = sizeof(fi);
    fi.pcwszFilePath = path.c_str();
    fi.hFile = file;
    WINTRUST_DATA wd{};
    wd.dwUnionChoice = WTD_CHOICE_FILE;
    wd.pFile = &fi;
    LONG status = Verify(wd, out);
    bool unsignedFile = status == TRUST_E_NOSIGNATURE || status == TRUST_E_SUBJECT_FORM_UNKNOWN ||
                        status == TRUST_E_PROVIDER_UNKNOWN;
    if (unsignedFile && VerifyCatalog(file, path, out, status)) unsignedFile = false;
    CloseHandle(file);
    if (status == ERROR_SUCCESS) return out;
    if (unsignedFile) {
        out.state = TrustState::Unsigned;
    } else {
        out.state = TrustState::Untrusted;
        out.detail = FailureText(status);
    }
    return out;
}

TrustInfo FileTrust(const std::wstring& path, bool wait) {
    if (path.empty()) return {};
    std::wstring key = Lower(path);
    {
        std::lock_guard<std::mutex> lock(g_lock);
        auto it = g_cache.find(key);
        if (it != g_cache.end()) return it->second;
        if (!wait) {
            if (g_queued.insert(key).second) {
                g_queue.push_back(path);
                if (!g_worker.joinable()) g_worker = std::thread(WorkerLoop);
                g_wake.notify_one();
            }
            TrustInfo pending;
            pending.state = TrustState::Pending;
            return pending;
        }
    }
    TrustInfo t = VerifyFileTrust(path);
    std::lock_guard<std::mutex> lock(g_lock);
    g_cache[key] = t;
    return t;
}

void TrustShutdown() {
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_stop = true;
    }
    g_wake.notify_all();
    if (g_worker.joinable()) g_worker.join();
}

std::wstring TrustLabel(const TrustInfo& t) {
    switch (t.state) {
        case TrustState::None: return t.detail.empty() ? L"-" : t.detail;
        case TrustState::Pending: return L"Checking…";
        case TrustState::Microsoft:
        case TrustState::Signed: return L"✓ " + (t.signer.empty() ? std::wstring(L"Signed") : t.signer);
        case TrustState::Unsigned: return L"⚠ Unsigned";
        case TrustState::Untrusted: return L"✗ " + t.detail;
    }
    return L"";
}

COLORREF TrustColor(TrustState s) {
    switch (s) {
        case TrustState::Microsoft:
        case TrustState::Signed: return RGB(72, 199, 116);
        case TrustState::Unsigned: return RGB(255, 160, 40);
        case TrustState::Untrusted: return RGB(240, 80, 80);
        default: return CLR_INVALID;
    }
}

int TrustRank(TrustState s) {
    switch (s) {
        case TrustState::Untrusted: return 5;
        case TrustState::Unsigned: return 4;
        case TrustState::Signed: return 3;
        case TrustState::Microsoft: return 2;
        case TrustState::Pending: return 1;
        default: return 0;
    }
}

}  // namespace tw
