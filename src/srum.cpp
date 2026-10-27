#include "srum.h"

#include <cwchar>
#include <map>

namespace tw {
namespace {

// ESENT is loaded at runtime; these mirror the documented esent.h declarations.
using JET_INSTANCE = ULONG_PTR;
using JET_SESID = ULONG_PTR;
using JET_TABLEID = ULONG_PTR;
using JET_DBID = ULONG;
using JET_COLUMNID = ULONG;
using JET_ERR = long;

struct JetColumnDef {
    ULONG cbStruct;
    JET_COLUMNID columnid;
    ULONG coltyp;
    USHORT wCountry, langid, cp, wCollate;
    ULONG cbMax;
    ULONG grbit;
};

constexpr ULONG kParamSystemPath = 0, kParamTempPath = 1, kParamLogFilePath = 2, kParamBaseName = 3;
constexpr ULONG kParamRecovery = 34, kParamDatabasePageSize = 64, kParamNoInformationEvent = 98;
constexpr ULONG kParamCreatePathIfNotExist = 100, kParamAlternateDbRecoveryPath = 113;
constexpr ULONG kBitDbReadOnly = 0x1, kBitTableReadOnly = 0x4;
constexpr long kMoveFirst = static_cast<long>(0x80000000), kMoveNext = 1;
constexpr JET_ERR kErrDirtyShutdown = -550;
constexpr JET_ERR kWrnColumnNull = 1004;

struct Jet {
    HMODULE dll = nullptr;
    JET_ERR(WINAPI* CreateInstanceW)(JET_INSTANCE*, const wchar_t*) = nullptr;
    JET_ERR(WINAPI* SetSystemParameterW)(JET_INSTANCE*, JET_SESID, ULONG, ULONG_PTR, const wchar_t*) = nullptr;
    JET_ERR(WINAPI* Init)(JET_INSTANCE*) = nullptr;
    JET_ERR(WINAPI* BeginSessionW)(JET_INSTANCE, JET_SESID*, const wchar_t*, const wchar_t*) = nullptr;
    JET_ERR(WINAPI* AttachDatabaseW)(JET_SESID, const wchar_t*, ULONG) = nullptr;
    JET_ERR(WINAPI* OpenDatabaseW)(JET_SESID, const wchar_t*, const wchar_t*, JET_DBID*, ULONG) = nullptr;
    JET_ERR(WINAPI* OpenTableW)(JET_SESID, JET_DBID, const wchar_t*, const void*, ULONG, ULONG, JET_TABLEID*) = nullptr;
    JET_ERR(WINAPI* GetTableColumnInfoW)(JET_SESID, JET_TABLEID, const wchar_t*, void*, ULONG, ULONG) = nullptr;
    JET_ERR(WINAPI* Move)(JET_SESID, JET_TABLEID, long, ULONG) = nullptr;
    JET_ERR(WINAPI* RetrieveColumn)(JET_SESID, JET_TABLEID, JET_COLUMNID, void*, ULONG, ULONG*, ULONG, void*) = nullptr;
    JET_ERR(WINAPI* CloseTable)(JET_SESID, JET_TABLEID) = nullptr;
    JET_ERR(WINAPI* CloseDatabase)(JET_SESID, JET_DBID, ULONG) = nullptr;
    JET_ERR(WINAPI* DetachDatabaseW)(JET_SESID, const wchar_t*) = nullptr;
    JET_ERR(WINAPI* EndSession)(JET_SESID, ULONG) = nullptr;
    JET_ERR(WINAPI* Term)(JET_INSTANCE) = nullptr;

    template <class F>
    bool Load(F& fn, const char* name) {
        fn = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
        return fn != nullptr;
    }
    bool Load() {
        dll = LoadLibraryExW(L"esent.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) return false;
        return Load(CreateInstanceW, "JetCreateInstanceW") && Load(SetSystemParameterW, "JetSetSystemParameterW") &&
               Load(Init, "JetInit") && Load(BeginSessionW, "JetBeginSessionW") &&
               Load(AttachDatabaseW, "JetAttachDatabaseW") && Load(OpenDatabaseW, "JetOpenDatabaseW") &&
               Load(OpenTableW, "JetOpenTableW") && Load(GetTableColumnInfoW, "JetGetTableColumnInfoW") &&
               Load(Move, "JetMove") && Load(RetrieveColumn, "JetRetrieveColumn") &&
               Load(CloseTable, "JetCloseTable") && Load(CloseDatabase, "JetCloseDatabase") &&
               Load(DetachDatabaseW, "JetDetachDatabaseW") && Load(EndSession, "JetEndSession") &&
               Load(Term, "JetTerm");
    }
};

DWORD RunHidden(const std::wstring& cmdLine, DWORD timeoutMs) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = cmdLine;
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return static_cast<DWORD>(-1);
    DWORD code = static_cast<DWORD>(-2);
    if (WaitForSingleObject(pi.hProcess, timeoutMs) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

std::wstring SystemDir() {
    wchar_t buf[MAX_PATH];
    GetSystemDirectoryW(buf, MAX_PATH);
    return buf;
}

// Locked by the Diagnostic Policy Service, so the live file is copied from a volume shadow copy.
bool ShadowCopy(const std::wstring& src, const std::wstring& dst) {
    if (CopyFileW(src.c_str(), dst.c_str(), FALSE)) return true;
    std::wstring cmd = L"\"" + SystemDir() + L"\\esentutl.exe\" /y \"" + src + L"\" /vss /d \"" + dst + L"\" /o";
    return RunHidden(cmd, 120000) == 0 && GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES;
}

void RemoveTree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            std::wstring full = dir + L"\\" + name;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                RemoveTree(full);
            else
                DeleteFileW(full.c_str());
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    RemoveDirectoryW(dir.c_str());
}

class Reader {
public:
    explicit Reader(Jet& jet) : jet_(jet) {}
    ~Reader() { Close(); }

    JET_ERR Open(const std::wstring& dir, const std::wstring& db, ULONG pageSize, bool recover) {
        jet_.SetSystemParameterW(nullptr, 0, kParamDatabasePageSize, pageSize, nullptr);
        JET_ERR e = jet_.CreateInstanceW(&inst_, L"TaskwatchSrum");
        if (e < 0) return e;
        haveInst_ = true;
        std::wstring slash = dir + L"\\";
        jet_.SetSystemParameterW(&inst_, 0, kParamSystemPath, 0, slash.c_str());
        jet_.SetSystemParameterW(&inst_, 0, kParamTempPath, 0, slash.c_str());
        jet_.SetSystemParameterW(&inst_, 0, kParamLogFilePath, 0, slash.c_str());
        jet_.SetSystemParameterW(&inst_, 0, kParamBaseName, 0, L"SRU");
        jet_.SetSystemParameterW(&inst_, 0, kParamNoInformationEvent, 1, nullptr);
        jet_.SetSystemParameterW(&inst_, 0, kParamCreatePathIfNotExist, 1, nullptr);
        jet_.SetSystemParameterW(&inst_, 0, kParamRecovery, 0, recover ? L"On" : L"Off");
        // Replay copied logs against the copy, never against the original path recorded in them.
        if (recover) jet_.SetSystemParameterW(&inst_, 0, kParamAlternateDbRecoveryPath, 0, slash.c_str());
        if ((e = jet_.Init(&inst_)) < 0) return e;
        if ((e = jet_.BeginSessionW(inst_, &ses_, nullptr, nullptr)) < 0) return e;
        haveSes_ = true;
        if ((e = jet_.AttachDatabaseW(ses_, db.c_str(), kBitDbReadOnly)) < 0) return e;
        attached_ = db;
        if ((e = jet_.OpenDatabaseW(ses_, db.c_str(), nullptr, &dbid_, kBitDbReadOnly)) < 0) return e;
        haveDb_ = true;
        return 0;
    }

    void Close() {
        if (haveDb_) jet_.CloseDatabase(ses_, dbid_, 0);
        if (!attached_.empty()) jet_.DetachDatabaseW(ses_, attached_.c_str());
        if (haveSes_) jet_.EndSession(ses_, 0);
        if (haveInst_) jet_.Term(inst_);
        haveDb_ = haveSes_ = haveInst_ = false;
        attached_.clear();
    }

    // Calls fn(row) for every row; row(column) returns the raw bytes of that column.
    template <class Fn>
    bool ForEach(const wchar_t* table, const std::vector<const wchar_t*>& columns, Fn fn) {
        JET_TABLEID t = 0;
        if (jet_.OpenTableW(ses_, dbid_, table, nullptr, 0, kBitTableReadOnly, &t) < 0) return false;
        std::vector<JET_COLUMNID> ids;
        for (const wchar_t* c : columns) {
            JetColumnDef def{};
            def.cbStruct = sizeof(def);
            ids.push_back(jet_.GetTableColumnInfoW(ses_, t, c, &def, sizeof(def), 0) >= 0 ? def.columnid : 0);
        }
        std::vector<std::vector<BYTE>> values(columns.size());
        for (JET_ERR e = jet_.Move(ses_, t, kMoveFirst, 0); e >= 0; e = jet_.Move(ses_, t, kMoveNext, 0)) {
            for (size_t i = 0; i < ids.size(); ++i) {
                constexpr ULONG kMax = 2048;
                values[i].assign(kMax, 0);
                ULONG got = 0;
                JET_ERR r = ids[i] ? jet_.RetrieveColumn(ses_, t, ids[i], values[i].data(), kMax, &got, 0, nullptr) : -1;
                values[i].resize(r < 0 || r == kWrnColumnNull ? 0 : std::min<ULONG>(got, kMax));
            }
            fn(values);
        }
        jet_.CloseTable(ses_, t);
        return true;
    }

private:
    Jet& jet_;
    JET_INSTANCE inst_ = 0;
    JET_SESID ses_ = 0;
    JET_DBID dbid_ = 0;
    bool haveInst_ = false, haveSes_ = false, haveDb_ = false;
    std::wstring attached_;
};

ULONGLONG AsU64(const std::vector<BYTE>& v) {
    ULONGLONG x = 0;
    memcpy(&x, v.data(), std::min<size_t>(v.size(), 8));
    return x;
}

double AsDouble(const std::vector<BYTE>& v) {
    double d = 0;
    if (v.size() >= 8) memcpy(&d, v.data(), 8);
    return d;
}

double NowOle() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return static_cast<double>(ToU64(ft)) / 864000000000.0 - 109205.0;
}

std::wstring AppNameFromId(const std::wstring& id) {
    size_t slash = id.find_last_of(L'\\');
    std::wstring name = slash == std::wstring::npos ? id : id.substr(slash + 1);
    return name.empty() ? id : name;
}

}  // namespace

std::wstring FormatOleDate(double ole) {
    if (ole <= 0) return L"";
    ULONGLONG ft = static_cast<ULONGLONG>((ole + 109205.0) * 864000000000.0);
    FILETIME utc{static_cast<DWORD>(ft), static_cast<DWORD>(ft >> 32)};
    SYSTEMTIME st, local;
    FileTimeToSystemTime(&utc, &st);
    SystemTimeToTzSpecificLocalTime(nullptr, &st, &local);
    wchar_t date[64], time[64];
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr, time, 64);
    return std::wstring(date) + L" " + time;
}

SrumResult ReadSrum(int days) {
    SrumResult result;
    if (!IsElevated()) {
        result.error =
            L"App history comes from Windows' resource usage database, which only administrators can read. Use File > "
            L"Restart as administrator.";
        return result;
    }
    Jet jet;
    if (!jet.Load()) {
        result.error = L"This version of Windows doesn't provide the database engine needed to read app history.";
        return result;
    }

    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring dir = std::wstring(tmp) + L"Taskwatch-srum-" + std::to_wstring(GetCurrentProcessId());
    RemoveTree(dir);
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring srcDir = SystemDir() + L"\\sru";
    std::wstring db = dir + L"\\SRUDB.dat";

    if (!ShadowCopy(srcDir + L"\\SRUDB.dat", db)) {
        result.error = L"Couldn't make a shadow copy of the app history database (" + srcDir + L"\\SRUDB.dat).";
        RemoveTree(dir);
        return result;
    }
    // Logs are copied after the database so they are never older than it, which recovery requires.
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((srcDir + L"\\SRU*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name = fd.cFileName;
            std::wstring lower = Lower(name);
            if (lower.size() > 4 && (lower.substr(lower.size() - 4) == L".log" || lower.substr(lower.size() - 4) == L".chk"))
                ShadowCopy(srcDir + L"\\" + name, dir + L"\\" + name);
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }

    ULONG pageSize = 4096;
    HANDLE h = CreateFileW(db.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        BYTE header[256]{};
        DWORD got = 0;
        if (ReadFile(h, header, sizeof(header), &got, nullptr) && got >= 240) {
            ULONG ps = *reinterpret_cast<ULONG*>(header + 236);
            if (ps == 4096 || ps == 8192 || ps == 16384 || ps == 32768) pageSize = ps;
        }
        CloseHandle(h);
    }

    {
        Reader reader(jet);
        JET_ERR e = reader.Open(dir, db, pageSize, true);
        if (e < 0) {
            reader.Close();
            e = reader.Open(dir, db, pageSize, false);
        }
        if (e < 0) {
            result.error = e == kErrDirtyShutdown
                               ? L"The app history database copy was mid-update and couldn't be recovered. Try Refresh."
                               : L"Couldn't open the app history database (database error " + std::to_wstring(e) + L").";
        } else {
            std::map<long, std::wstring> ids;
            reader.ForEach(L"SruDbIdMapTable", {L"IdType", L"IdIndex", L"IdBlob"}, [&](auto& row) {
                if (row[0].empty() || row[1].size() < 4 || row[0][0] == 3) return;  // 3 = user SID
                std::wstring s(reinterpret_cast<const wchar_t*>(row[2].data()), row[2].size() / sizeof(wchar_t));
                while (!s.empty() && s.back() == L'\0') s.pop_back();
                ids[static_cast<long>(AsU64(row[1]))] = s;
            });

            double cutoff = NowOle() - days;
            std::map<long, AppUsage> apps;
            result.oldest = 1e9;
            auto touch = [&](long appId, double ts) -> AppUsage& {
                AppUsage& a = apps[appId];
                a.lastUsed = std::max(a.lastUsed, ts);
                result.oldest = std::min(result.oldest, ts);
                result.newest = std::max(result.newest, ts);
                return a;
            };
            reader.ForEach(L"{D10CA2FE-6FCF-4F6D-848E-B2E99266FA89}",
                           {L"AppId", L"TimeStamp", L"ForegroundCycleTime", L"BackgroundCycleTime",
                            L"ForegroundBytesRead", L"ForegroundBytesWritten", L"BackgroundBytesRead",
                            L"BackgroundBytesWritten"},
                           [&](auto& row) {
                               double ts = AsDouble(row[1]);
                               if (row[0].size() < 4 || ts < cutoff) return;
                               AppUsage& a = touch(static_cast<long>(AsU64(row[0])), ts);
                               a.cycles += AsU64(row[2]) + AsU64(row[3]);
                               a.bytesRead += AsU64(row[4]) + AsU64(row[6]);
                               a.bytesWritten += AsU64(row[5]) + AsU64(row[7]);
                           });
            reader.ForEach(L"{973F5D5C-1D90-4944-BE8E-24B94231A174}", {L"AppId", L"TimeStamp", L"BytesSent", L"BytesRecvd"},
                           [&](auto& row) {
                               double ts = AsDouble(row[1]);
                               if (row[0].size() < 4 || ts < cutoff) return;
                               AppUsage& a = touch(static_cast<long>(AsU64(row[0])), ts);
                               a.netSent += AsU64(row[2]);
                               a.netReceived += AsU64(row[3]);
                           });
            // Windows records one program under several identities (per version, and separately for network
            // usage), so entries are merged by program name; the identity with the most CPU is shown.
            std::map<std::wstring, AppUsage> merged;
            std::map<std::wstring, ULONGLONG> bestCycles;
            for (auto& [id, a] : apps) {
                auto it = ids.find(id);
                a.id = it != ids.end() ? it->second : L"App " + std::to_wstring(id);
                a.name = AppNameFromId(a.id);
                std::wstring key = Lower(a.name);
                auto m = merged.find(key);
                if (m == merged.end()) {
                    bestCycles[key] = a.cycles;
                    merged.emplace(key, a);
                    continue;
                }
                AppUsage& t = m->second;
                if (a.cycles > bestCycles[key]) {
                    bestCycles[key] = a.cycles;
                    t.id = a.id;
                    t.name = a.name;
                }
                t.cycles += a.cycles;
                t.bytesRead += a.bytesRead;
                t.bytesWritten += a.bytesWritten;
                t.netSent += a.netSent;
                t.netReceived += a.netReceived;
                t.lastUsed = std::max(t.lastUsed, a.lastUsed);
            }
            for (auto& [key, a] : merged) result.apps.push_back(std::move(a));
            if (result.apps.empty()) result.oldest = 0;
        }
    }
    RemoveTree(dir);
    return result;
}

}  // namespace tw
