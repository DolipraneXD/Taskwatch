#include "update.h"

#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <cwchar>
#include <memory>

#include "version.h"

namespace tw {
namespace {

// The release page, not GitHub's API: the API allows only 60 anonymous requests an hour per network, shared with
// every other program on it. ".../releases/latest" just redirects to ".../releases/tag/v1.6.0".
constexpr wchar_t kLatestPage[] = L"https://github.com/DolipraneXD/Taskwatch-releases/releases/latest";
constexpr wchar_t kTagPrefix[] = L"https://github.com/DolipraneXD/Taskwatch-releases/releases/tag/";
// Downloads are only taken from this repository's release files (GitHub then redirects to its file host).
constexpr wchar_t kDownloadPrefix[] = L"https://github.com/DolipraneXD/Taskwatch-releases/releases/download/";
constexpr ULONGLONG kMaxTextBytes = 2ULL * 1024 * 1024;
constexpr ULONGLONG kMaxSetupBytes = 200ULL * 1024 * 1024;

struct InternetHandle {
    HINTERNET h = nullptr;
    explicit InternetHandle(HINTERNET handle) : h(handle) {}
    ~InternetHandle() {
        if (h) WinHttpCloseHandle(h);
    }
    InternetHandle(const InternetHandle&) = delete;
    InternetHandle& operator=(const InternetHandle&) = delete;
};

std::wstring Widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string Narrow(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

// GET over HTTPS only. Each chunk goes to `sink`, which returns false to stop. Fills `error` and `status` on
// failure. With `location`, a redirect isn't followed: its target is returned there instead.
bool HttpsGet(const std::wstring& url, ULONGLONG limit, const std::function<bool(const char*, DWORD)>& sink,
              const std::function<void(ULONGLONG, ULONGLONG)>& progress, std::wstring& error, DWORD* statusOut = nullptr,
              std::wstring* location = nullptr) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = L"", path[2048] = L"";
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) {
        error = L"Refused a non-HTTPS address.";
        return false;
    }
    std::wstring agent = std::wstring(L"Taskwatch/") + CurrentVersion();
    InternetHandle session(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                       WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h) {
        error = L"Couldn't start a connection: " + ErrorText(GetLastError());
        return false;
    }
    WinHttpSetTimeouts(session.h, 10000, 10000, 15000, 30000);
    InternetHandle connect(WinHttpConnect(session.h, host, uc.nPort, 0));
    InternetHandle request(connect.h ? WinHttpOpenRequest(connect.h, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                                         WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                     : nullptr);
    if (!request.h) {
        error = L"Couldn't reach " + std::wstring(host) + L": " + ErrorText(GetLastError());
        return false;
    }
    if (location) {
        DWORD off = WINHTTP_DISABLE_REDIRECTS;
        WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
    }
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        error = L"Couldn't reach " + std::wstring(host) + L". Check the internet connection. (" +
                ErrorText(GetLastError()) + L")";
        return false;
    }
    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &size, WINHTTP_NO_HEADER_INDEX);
    if (statusOut) *statusOut = status;
    if (location && status >= 300 && status < 400) {
        wchar_t target[2048] = L"";
        DWORD targetSize = sizeof(target);
        if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, target, &targetSize,
                                WINHTTP_NO_HEADER_INDEX))
            *location = target;
        return !location->empty();
    }
    if (status != 200) {
        if (status == 403 || status == 429)
            error = L"GitHub is limiting requests from this network right now. Try again in an hour.";
        else if (status >= 500)
            error = L"GitHub is having trouble right now (HTTP " + std::to_wstring(status) + L"). Try again later.";
        else
            error = L"GitHub answered with HTTP status " + std::to_wstring(status) + L".";
        return false;
    }
    wchar_t lenText[32] = L"";
    DWORD lenSize = sizeof(lenText);
    ULONGLONG total = 0;
    if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lenText, &lenSize,
                            WINHTTP_NO_HEADER_INDEX))
        total = _wcstoui64(lenText, nullptr, 10);
    if (total > limit) {
        error = L"The download is larger than expected; stopped.";
        return false;
    }
    std::vector<char> buf(64 * 1024);
    ULONGLONG got = 0;
    for (;;) {
        DWORD read = 0;
        if (!WinHttpReadData(request.h, buf.data(), static_cast<DWORD>(buf.size()), &read)) {
            error = L"The download was interrupted: " + ErrorText(GetLastError());
            return false;
        }
        if (read == 0) break;
        got += read;
        if (got > limit) {
            error = L"The download is larger than expected; stopped.";
            return false;
        }
        if (!sink(buf.data(), read)) {
            if (error.empty()) error = L"Cancelled.";
            return false;
        }
        if (progress) progress(got, total);
    }
    return true;
}

bool HttpsGetText(const std::wstring& url, std::string& out, std::wstring& error, DWORD* status = nullptr) {
    out.clear();
    return HttpsGet(
        url, kMaxTextBytes,
        [&](const char* d, DWORD n) {
            out.append(d, n);
            return true;
        },
        nullptr, error, status);
}

std::vector<int> VersionParts(std::wstring v) {
    if (!v.empty() && (v[0] == L'v' || v[0] == L'V')) v.erase(0, 1);
    std::vector<int> parts;
    for (size_t i = 0; i < v.size();) {
        parts.push_back(_wtoi(v.c_str() + i));
        size_t dot = v.find(L'.', i);
        if (dot == std::wstring::npos) break;
        i = dot + 1;
    }
    while (parts.size() < 3) parts.push_back(0);
    return parts;
}

std::wstring Sha256Hex(HANDLE file, std::wstring& error) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::wstring hex;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0 ||
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) != 0) {
        error = L"Couldn't compute the file's checksum.";
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
        return hex;
    }
    SetFilePointer(file, 0, nullptr, FILE_BEGIN);
    std::vector<BYTE> buf(256 * 1024);
    DWORD read = 0;
    while (ReadFile(file, buf.data(), static_cast<DWORD>(buf.size()), &read, nullptr) && read)
        BCryptHashData(hash, buf.data(), read, 0);
    BYTE digest[32];
    if (BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0)
        for (BYTE b : digest) {
            wchar_t h[3];
            swprintf(h, 3, L"%02x", b);
            hex += h;
        }
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    return hex;
}

// Kept open (no write or delete sharing) from the checksum check until the installer has started, so nothing
// can swap the verified file in between.
HANDLE g_verifiedFile = INVALID_HANDLE_VALUE;

}  // namespace

const wchar_t* CurrentVersion() {
    static const std::wstring v = Widen(TW_VERSION_STRING);
    return v.c_str();
}

int CompareVersions(const std::wstring& a, const std::wstring& b) {
    std::vector<int> x = VersionParts(a), y = VersionParts(b);
    for (size_t i = 0; i < 3; ++i)
        if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

UpdateInfo CheckForUpdate() {
    UpdateInfo info;
    std::wstring target;
    if (!HttpsGet(kLatestPage, 0, [](const char*, DWORD) { return true; }, nullptr, info.error, nullptr, &target)) {
        if (info.error.empty()) info.error = L"GitHub didn't say which version is the latest.";
        return info;
    }
    // ".../releases/tag/v1.6.0"; without any release GitHub points at ".../releases" instead.
    if (target.rfind(kTagPrefix, 0) != 0) {
        info.error = L"No release has been published yet.";
        return info;
    }
    std::wstring tag = target.substr(wcslen(kTagPrefix));
    tag = tag.substr(0, tag.find_first_of(L"/?#"));
    info.latest = !tag.empty() && (tag[0] == L'v' || tag[0] == L'V') ? tag.substr(1) : tag;
    if (info.latest.empty() || info.latest.find_first_not_of(L"0123456789.") != std::wstring::npos) {
        info.error = L"The latest release has an unexpected name: " + tag;
        return info;
    }
    info.pageUrl = target;
    info.setupName = L"TaskwatchSetup-" + info.latest + L".exe";
    info.setupUrl = kDownloadPrefix + tag + L"/" + info.setupName;
    info.sumsUrl = kDownloadPrefix + tag + L"/SHA256SUMS.txt";
    info.newer = CompareVersions(info.latest, CurrentVersion()) > 0;
    // Release notes are an optional file of the release; a release without one just shows none.
    std::string notes;
    std::wstring ignored;
    if (HttpsGetText(kDownloadPrefix + tag + L"/RELEASE_NOTES.md", notes, ignored)) info.notes = Widen(notes);
    info.ok = true;
    return info;
}

bool DownloadUpdate(const UpdateInfo& info, std::wstring& path, std::wstring& error,
                    const std::function<void(double)>& progress, const std::atomic<bool>& cancel) {
    std::string sums;
    DWORD status = 0;
    if (!HttpsGetText(info.sumsUrl, sums, error, &status)) {
        if (status == 404) error = L"Version " + info.latest + L" is out, but its checksum file is missing.";
        return false;
    }
    // "<hex>  TaskwatchSetup-x.y.z.exe" lines, as sha256sum writes them.
    std::wstring expected;
    std::string name = Narrow(info.setupName);
    for (size_t at = 0; at < sums.size();) {
        size_t end = sums.find('\n', at);
        std::string line = sums.substr(at, end == std::string::npos ? std::string::npos : end - at);
        at = end == std::string::npos ? sums.size() : end + 1;
        if (line.size() > 66 && line.find(name) != std::string::npos) expected = Lower(Widen(line.substr(0, 64)));
    }
    if (expected.size() != 64) {
        error = L"The release's checksum file doesn't list " + info.setupName + L".";
        return false;
    }

    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    std::wstring dir = std::wstring(temp) + L"Taskwatch-update";
    CreateDirectoryW(dir.c_str(), nullptr);
    path = dir + L"\\" + info.setupName;
    if (g_verifiedFile != INVALID_HANDLE_VALUE) {
        CloseHandle(g_verifiedFile);
        g_verifiedFile = INVALID_HANDLE_VALUE;
    }
    HANDLE out = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        error = L"Couldn't save the download: " + ErrorText(GetLastError());
        return false;
    }
    DWORD setupStatus = 0;
    bool ok = HttpsGet(
        info.setupUrl, kMaxSetupBytes,
        [&](const char* d, DWORD n) {
            DWORD written = 0;
            return !cancel.load() && WriteFile(out, d, n, &written, nullptr) && written == n;
        },
        [&](ULONGLONG got, ULONGLONG total) {
            if (total) progress(static_cast<double>(got) / static_cast<double>(total));
        },
        error, &setupStatus);
    if (setupStatus == 404) error = L"Version " + info.latest + L" is out, but its installer is missing.";
    std::wstring hex = ok ? Sha256Hex(out, error) : L"";
    CloseHandle(out);
    if (!ok || hex.empty()) {
        DeleteFileW(path.c_str());
        return false;
    }
    if (hex != expected) {
        DeleteFileW(path.c_str());
        error = L"The downloaded installer doesn't match the published checksum, so it wasn't run.";
        return false;
    }
    g_verifiedFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    // Re-check what is now locked, in case the file changed between the two opens.
    std::wstring again = g_verifiedFile == INVALID_HANDLE_VALUE ? L"" : Sha256Hex(g_verifiedFile, error);
    if (again != expected) {
        error = L"The installer changed after it was checked, so it wasn't run.";
        return false;
    }
    return true;
}

bool LaunchInstaller(const std::wstring& path, std::wstring& error) {
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOASYNC;
    sei.hwnd = g_main;
    // Already elevated: start it directly. Otherwise Windows asks for permission once.
    sei.lpVerb = IsElevated() ? L"open" : L"runas";
    sei.lpFile = path.c_str();
    sei.lpParameters = L"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /RELAUNCH";
    sei.nShow = SW_SHOWNORMAL;
    bool ok = ShellExecuteExW(&sei) != 0;
    DWORD err = ok ? 0 : GetLastError();
    if (g_verifiedFile != INVALID_HANDLE_VALUE) {
        CloseHandle(g_verifiedFile);
        g_verifiedFile = INVALID_HANDLE_VALUE;
    }
    if (!ok)
        error = err == ERROR_CANCELLED ? L"The update was cancelled at the Windows permission prompt."
                                       : L"Couldn't start the installer: " + ErrorText(err);
    return ok;
}

}  // namespace tw
