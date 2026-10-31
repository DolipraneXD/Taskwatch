#include "events.h"

#include <winevt.h>

#include <algorithm>
#include <cwchar>
#include <map>

namespace tw {
namespace {

struct Source {
    const wchar_t* log;
    const wchar_t* provider;
    std::vector<DWORD> ids;  // empty: any event at warning level or worse
    EventKind kind;          // Kernel-Power 41 is decided per event (blue screen or not)
};

const Source kSources[] = {
    {L"Application", L"Application Error", {1000}, EventKind::AppCrash},
    {L"Application", L"Application Hang", {1002}, EventKind::AppHang},
    {L"System", L"Microsoft-Windows-WER-SystemErrorReporting", {1001}, EventKind::BlueScreen},
    {L"System", L"Microsoft-Windows-Kernel-Power", {41}, EventKind::Shutdown},
    {L"System", L"Service Control Manager", {7031, 7034}, EventKind::ServiceCrash},
    {L"System", L"Display", {4101}, EventKind::DriverReset},
    {L"System", L"Microsoft-Windows-WHEA-Logger", {}, EventKind::Hardware},
    {L"System", L"disk", {7, 51, 153}, EventKind::Disk},
};

struct KindDef {
    const wchar_t* one;
    const wchar_t* many;
    COLORREF color;
};
const KindDef kKinds[] = {
    {L"App crash", L"App crashes", RGB(255, 128, 32)},
    {L"App hang", L"App hangs", RGB(236, 196, 64)},
    {L"Blue screen", L"Blue screens", RGB(240, 80, 80)},
    {L"Unexpected shutdown", L"Unexpected shutdowns", RGB(240, 80, 80)},
    {L"Service crash", L"Service crashes", RGB(236, 196, 64)},
    {L"Display driver reset", L"Display driver resets", RGB(255, 128, 32)},
    {L"Hardware error", L"Hardware errors", RGB(240, 80, 80)},
    {L"Disk error", L"Disk errors", RGB(240, 80, 80)},
};
static_assert(std::size(kKinds) == static_cast<size_t>(EventKind::Count));

std::wstring VariantText(const EVT_VARIANT& v) {
    if (v.Type & EVT_VARIANT_TYPE_ARRAY) return L"";
    wchar_t b[64];
    switch (v.Type & EVT_VARIANT_TYPE_MASK) {
        case EvtVarTypeString: return v.StringVal ? v.StringVal : L"";
        case EvtVarTypeAnsiString: {
            if (!v.AnsiStringVal) return L"";
            std::string a = v.AnsiStringVal;
            return std::wstring(a.begin(), a.end());
        }
        case EvtVarTypeByte: return std::to_wstring(v.ByteVal);
        case EvtVarTypeSByte: return std::to_wstring(v.SByteVal);
        case EvtVarTypeInt16: return std::to_wstring(v.Int16Val);
        case EvtVarTypeUInt16: return std::to_wstring(v.UInt16Val);
        case EvtVarTypeInt32: return std::to_wstring(v.Int32Val);
        case EvtVarTypeUInt32: return std::to_wstring(v.UInt32Val);
        case EvtVarTypeInt64: return std::to_wstring(v.Int64Val);
        case EvtVarTypeUInt64: return std::to_wstring(v.UInt64Val);
        case EvtVarTypeHexInt32: swprintf(b, 64, L"0x%08lX", static_cast<unsigned long>(v.UInt32Val)); return b;
        case EvtVarTypeHexInt64: swprintf(b, 64, L"0x%016llX", static_cast<unsigned long long>(v.UInt64Val)); return b;
        case EvtVarTypeBoolean: return v.BooleanVal ? L"true" : L"false";
        default: return L"";
    }
}

// Windows' own text for the event, from the provider's message table.
std::wstring Message(EVT_HANDLE ev, const std::wstring& provider) {
    static std::map<std::wstring, EVT_HANDLE> publishers;
    auto it = publishers.find(provider);
    if (it == publishers.end())
        it = publishers.emplace(provider, EvtOpenPublisherMetadata(nullptr, provider.c_str(), nullptr, 0, 0)).first;
    if (!it->second) return L"";
    DWORD used = 0;
    EvtFormatMessage(it->second, ev, 0, 0, nullptr, EvtFormatMessageEvent, 0, nullptr, &used);
    if (!used) return L"";
    std::wstring s(used, L'\0');
    if (!EvtFormatMessage(it->second, ev, 0, 0, nullptr, EvtFormatMessageEvent, used, s.data(), &used)) return L"";
    s.resize(wcslen(s.c_str()));
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    return s;
}

std::wstring ExceptionText(std::wstring code) {
    if (code.rfind(L"0x", 0) == 0 || code.rfind(L"0X", 0) == 0) code = code.substr(2);
    unsigned long v = wcstoul(code.c_str(), nullptr, 16);
    const wchar_t* name = nullptr;
    switch (v) {
        case 0xC0000005: name = L"access violation"; break;
        case 0xC0000409: name = L"stack buffer overrun"; break;
        case 0xC0000374: name = L"heap corruption"; break;
        case 0xC00000FD: name = L"stack overflow"; break;
        case 0xC000001D: name = L"illegal instruction"; break;
        case 0xC0000094: name = L"divide by zero"; break;
        case 0xC0000602: name = L"fail fast"; break;
        case 0xC0000417: name = L"invalid parameter"; break;
        case 0xC000041D: name = L"unhandled exception in a callback"; break;
        case 0x80000003: name = L"breakpoint"; break;
        case 0x40000015: name = L"fatal app exit"; break;
        case 0xE0434352: name = L".NET exception"; break;
        case 0xE06D7363: name = L"C++ exception"; break;
        case 0xC06D007E: name = L"missing DLL"; break;
    }
    wchar_t b[64];
    swprintf(b, 64, L"0x%08lX", v);
    return name ? std::wstring(b) + L" " + name : std::wstring(b);
}

std::wstring FirstLine(const std::wstring& s) {
    size_t n = s.find_first_of(L"\r\n");
    return n == std::wstring::npos ? s : s.substr(0, n);
}

// The text after "label: " on its own line of the message, if present.
std::wstring Field(const std::wstring& msg, const wchar_t* label) {
    size_t at = msg.find(label);
    if (at == std::wstring::npos) return L"";
    at += wcslen(label);
    size_t end = msg.find_first_of(L"\r\n", at);
    std::wstring v = msg.substr(at, end == std::wstring::npos ? std::wstring::npos : end - at);
    while (!v.empty() && iswspace(v.front())) v.erase(v.begin());
    return v;
}

void Describe(SystemEvent& e, const std::vector<std::wstring>& p) {
    auto at = [&](size_t i) { return i < p.size() ? p[i] : std::wstring(); };
    switch (e.kind) {
        case EventKind::AppCrash: {
            e.source = at(0);
            std::wstring module = at(3), code = ExceptionText(at(6));
            if (lstrcmpiW(module.c_str(), L"unknown") == 0) module.clear();
            e.summary = (module.empty() || lstrcmpiW(module.c_str(), at(0).c_str()) == 0)
                            ? L"Crashed, " + code
                            : L"Crashed in " + module + L", " + code;
            break;
        }
        case EventKind::AppHang:
            e.source = at(0);
            e.summary = L"Stopped responding and was closed";
            break;
        case EventKind::BlueScreen:
            e.source = L"Windows";
            e.summary = L"Blue screen, bug check " + FirstLine(at(0)).substr(0, FirstLine(at(0)).find(L' '));
            break;
        case EventKind::Shutdown: {
            e.source = L"Windows";
            unsigned long bugcheck = wcstoul(at(0).c_str(), nullptr, 10);
            if (bugcheck) {
                wchar_t b[96];
                swprintf(b, 96, L"Restarted after a blue screen (bug check 0x%lX)", bugcheck);
                e.kind = EventKind::BlueScreen;
                e.summary = b;
            } else {
                e.summary = L"Restarted without shutting down cleanly: power loss, a hard reset or a freeze";
            }
            break;
        }
        case EventKind::ServiceCrash:
            e.source = at(0);
            e.summary = e.id == 7031 ? L"Stopped unexpectedly (" + at(1) + L" time(s)); Windows restarts it"
                                     : L"Stopped unexpectedly (" + at(1) + L" time(s))";
            break;
        case EventKind::DriverReset:
            e.source = at(0).empty() ? L"Display driver" : at(0);
            e.summary = L"Display driver stopped responding and recovered";
            break;
        case EventKind::Hardware: {
            std::wstring component = Field(e.message, L"Reported by component:");
            std::wstring origin = Field(e.message, L"Error Source:");
            e.source = component.empty() ? L"Hardware" : component;
            e.summary = FirstLine(e.message);
            if (!origin.empty()) e.summary += L" (" + origin + L")";
            break;
        }
        case EventKind::Disk:
            e.source = at(0).empty() ? L"Disk" : at(0);
            e.summary = FirstLine(e.message);
            break;
        default: break;
    }
    if (e.summary.empty()) e.summary = FirstLine(e.message);
}

}  // namespace

const wchar_t* EventKindName(EventKind k, bool plural) {
    const KindDef& d = kKinds[static_cast<size_t>(k)];
    return plural ? d.many : d.one;
}

COLORREF EventKindColor(EventKind k) { return kKinds[static_cast<size_t>(k)].color; }

std::vector<SystemEvent> ReadSystemEvents(int days, std::wstring& error) {
    constexpr size_t kMax = 5000;
    std::vector<SystemEvent> out;
    EVT_HANDLE sysCtx = EvtCreateRenderContext(0, nullptr, EvtRenderContextSystem);
    EVT_HANDLE userCtx = EvtCreateRenderContext(0, nullptr, EvtRenderContextUser);
    std::vector<BYTE> buf(64 * 1024);
    for (const Source& src : kSources) {
        std::wstring q = L"*[System[Provider[@Name='" + std::wstring(src.provider) + L"']";
        if (!src.ids.empty()) {
            q += L" and (";
            for (size_t i = 0; i < src.ids.size(); ++i) q += (i ? L" or EventID=" : L"EventID=") + std::to_wstring(src.ids[i]);
            q += L")";
        } else {
            q += L" and (Level=1 or Level=2 or Level=3)";
        }
        if (days > 0) q += L" and TimeCreated[timediff(@SystemTime) <= " + std::to_wstring(days * 86400000ULL) + L"]";
        q += L"]]";
        EVT_HANDLE results = EvtQuery(nullptr, src.log, q.c_str(), EvtQueryChannelPath | EvtQueryReverseDirection);
        if (!results) {
            DWORD err = GetLastError();
            if (err != ERROR_EVT_CHANNEL_NOT_FOUND && error.empty())
                error = L"Couldn't read the " + std::wstring(src.log) + L" log: " + ErrorText(err);
            continue;
        }
        EVT_HANDLE batch[64];
        DWORD got = 0;
        while (out.size() < kMax && EvtNext(results, 64, batch, INFINITE, 0, &got)) {
            for (DWORD i = 0; i < got; ++i) {
                SystemEvent e;
                e.kind = src.kind;
                DWORD used = 0, count = 0;
                if (EvtRender(sysCtx, batch[i], EvtRenderEventValues, static_cast<DWORD>(buf.size()), buf.data(), &used, &count)) {
                    auto* v = reinterpret_cast<EVT_VARIANT*>(buf.data());
                    e.provider = v[EvtSystemProviderName].StringVal ? v[EvtSystemProviderName].StringVal : src.provider;
                    e.id = v[EvtSystemEventID].UInt16Val;
                    e.time = v[EvtSystemTimeCreated].FileTimeVal;
                }
                std::vector<std::wstring> props;
                if (EvtRender(userCtx, batch[i], EvtRenderEventValues, static_cast<DWORD>(buf.size()), buf.data(), &used, &count)) {
                    auto* v = reinterpret_cast<EVT_VARIANT*>(buf.data());
                    for (DWORD k = 0; k < count; ++k) props.push_back(VariantText(v[k]));
                }
                e.message = Message(batch[i], e.provider);
                Describe(e, props);
                out.push_back(std::move(e));
                EvtClose(batch[i]);
            }
        }
        EvtClose(results);
    }
    if (sysCtx) EvtClose(sysCtx);
    if (userCtx) EvtClose(userCtx);
    std::sort(out.begin(), out.end(), [](const SystemEvent& a, const SystemEvent& b) { return a.time > b.time; });
    return out;
}

std::wstring EventLocalTime(ULONGLONG ft) {
    FILETIME utc{static_cast<DWORD>(ft), static_cast<DWORD>(ft >> 32)};
    SYSTEMTIME st, local;
    FileTimeToSystemTime(&utc, &st);
    SystemTimeToTzSpecificLocalTime(nullptr, &st, &local);
    wchar_t date[64], time[64];
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &local, nullptr, time, 64);
    return std::wstring(date) + L" " + time;
}

std::wstring FormatEventReport(const std::vector<SystemEvent>& events, const std::wstring& range) {
    auto reg = [](const wchar_t* name) {
        wchar_t b[256] = L"";
        DWORD size = sizeof(b);
        RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", name, RRF_RT_REG_SZ,
                     nullptr, b, &size);
        return std::wstring(b);
    };
    std::wstring product = reg(L"ProductName"), build = reg(L"CurrentBuild");
    // ProductName still says Windows 10 on Windows 11; the build number tells them apart.
    if (_wtoi(build.c_str()) >= 22000 && product.rfind(L"Windows 10", 0) == 0) product.replace(8, 2, L"11");
    wchar_t pc[MAX_COMPUTERNAME_LENGTH + 1] = L"";
    DWORD pcLen = MAX_COMPUTERNAME_LENGTH + 1;
    GetComputerNameW(pc, &pcLen);
    FILETIME now;
    GetSystemTimeAsFileTime(&now);

    std::wstring r = L"Taskwatch crash and event report\r\n================================\r\n";
    r += L"Created:  " + EventLocalTime(ToU64(now)) + L"\r\n";
    r += L"PC:       " + std::wstring(pc) + L"\r\n";
    r += L"Windows:  " + product + L" " + reg(L"DisplayVersion") + L" (build " + build + L")\r\n";
    r += L"Range:    " + range + L"\r\n\r\n";

    r += L"Summary\r\n-------\r\n";
    size_t counts[static_cast<size_t>(EventKind::Count)] = {};
    for (const auto& e : events) ++counts[static_cast<size_t>(e.kind)];
    for (size_t k = 0; k < std::size(counts); ++k) {
        wchar_t line[128];
        swprintf(line, 128, L"%6zu  %ls\r\n", counts[k], EventKindName(static_cast<EventKind>(k), true));
        r += line;
    }

    std::map<std::wstring, std::pair<size_t, ULONGLONG>> apps;  // lower name -> count, latest
    std::map<std::wstring, std::wstring> display;
    for (const auto& e : events) {
        if (e.kind != EventKind::AppCrash && e.kind != EventKind::AppHang) continue;
        std::wstring key = Lower(e.source);
        auto& a = apps[key];
        ++a.first;
        a.second = std::max(a.second, e.time);
        display.emplace(key, e.source);
    }
    if (!apps.empty()) {
        std::vector<std::pair<std::wstring, std::pair<size_t, ULONGLONG>>> top(apps.begin(), apps.end());
        std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.second.first > b.second.first; });
        r += L"\r\nApps that crashed or hung most\r\n------------------------------\r\n";
        for (size_t i = 0; i < std::min<size_t>(10, top.size()); ++i) {
            wchar_t line[512];
            swprintf(line, 512, L"%6zu  %-40ls last %ls\r\n", top[i].second.first, display[top[i].first].c_str(),
                     EventLocalTime(top[i].second.second).c_str());
            r += line;
        }
    }

    r += L"\r\nEvents (newest first)\r\n---------------------\r\n";
    if (events.empty()) r += L"None in this range.\r\n";
    for (const auto& e : events) {
        r += L"\r\n" + EventLocalTime(e.time) + L"  " + EventKindName(e.kind) + L"  " + e.source + L"\r\n";
        r += L"  " + e.summary + L"\r\n";
        r += L"  Source: " + e.provider + L", event " + std::to_wstring(e.id) + L"\r\n";
        if (!e.message.empty()) {
            std::wstring m = e.message;
            for (size_t at = 0; (at = m.find(L"\n", at)) != std::wstring::npos; at += 5) m.replace(at, 1, L"\n    ");
            r += L"    " + m + L"\r\n";
        }
    }
    return r;
}

}  // namespace tw
