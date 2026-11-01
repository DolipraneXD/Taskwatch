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

// What an app's exception code means, and what usually helps.
std::wstring ExplainException(unsigned long code) {
    switch (code) {
        case 0xC0000005:
            return L"The app tried to use memory it doesn't own. Usually a bug in the app or in something loaded into "
                   L"it (overlay, mod, plugin, antivirus). Updating the app, or turning off overlays, often fixes it.";
        case 0xC0000409:
            return L"The app found its own memory damaged and stopped itself for safety. Usually an app bug; updating "
                   L"or reinstalling it is the first thing to try.";
        case 0xC0000374:
            return L"The app's memory got corrupted. Usually a bug in the app or a plugin; an unstable RAM overclock "
                   L"(XMP/EXPO) can cause it too.";
        case 0xC00000FD: return L"The app ran out of stack space, almost always a bug in the app (endless recursion).";
        case 0xC000001D:
            return L"The CPU was asked to run an instruction it doesn't support, or the program file is damaged. "
                   L"Reinstall the app; check CPU overclock settings if it keeps happening.";
        case 0xC0000094: return L"The app divided by zero, a bug in the app.";
        case 0xC0000602:
        case 0x40000015: return L"The app hit a serious error and closed itself on purpose. Usually an app bug.";
        case 0xC0000417:
            return L"The app passed invalid data to Windows and was stopped. A bug in the app; updating it may help.";
        case 0xC000041D:
            return L"An error happened inside code Windows called back into (window, input or driver code) and "
                   L"nothing handled it. Usually a bug in the app or in a driver or add-on it loads.";
        case 0x80000003: return L"The app hit a debug check left in its code. A bug in the app.";
        case 0xE0434352:
            return L"A .NET app hit an error it didn't handle. Usually an app bug; repairing the app or its .NET "
                   L"runtime can help.";
        case 0xE06D7363: return L"The app threw an internal C++ error it didn't catch. A bug in the app.";
        case 0xC06D007E: return L"A file the app needs (a DLL) is missing. Reinstalling the app usually fixes it.";
        default: return L"The app hit an error it couldn't recover from and Windows closed it.";
    }
}

// A hint from the file the crash happened in, when that file says more than the code does.
std::wstring ExplainModule(const std::wstring& module) {
    if (module.empty())
        return L" Windows couldn't tell which file was at fault, which is common with games that use anti-cheat.";
    std::wstring m = Lower(module);
    auto starts = [&](const wchar_t* p) { return m.rfind(p, 0) == 0; };
    if (starts(L"amd") || starts(L"atiu") || starts(L"atio") || starts(L"aticfx") || starts(L"nvwgf") ||
        starts(L"nvd3d") || starts(L"nvoglv") || starts(L"nvcuda") || starts(L"igd") || starts(L"igxe"))
        return L" It happened in a graphics driver file (" + module +
               L"), so updating or cleanly reinstalling the GPU driver is the usual fix.";
    if (m == L"ntdll.dll" || m == L"kernelbase.dll" || m == L"kernel32.dll" || m == L"ucrtbase.dll" ||
        m == L"msvcrt.dll" || starts(L"vcruntime") || starts(L"msvcp"))
        return L" " + module + L" is part of Windows; it reports the crash, but the cause is almost always the app.";
    if (m == L"coreclr.dll" || m == L"clr.dll") return L" It happened in the .NET runtime while running the app.";
    return L"";
}

std::wstring ExplainBugCheck(unsigned long code) {
    const wchar_t* what = nullptr;
    switch (code) {
        case 0x1A: what = L"memory management error. Often unstable RAM (XMP/EXPO) or a faulty memory stick"; break;
        case 0x3B: what = L"system service exception. Usually a driver bug; update drivers"; break;
        case 0x50: what = L"page fault in a driver or kernel. Often a driver or RAM problem"; break;
        case 0x7E: what = L"a driver hit an unhandled error. Update drivers, especially recent ones"; break;
        case 0x9F: what = L"a driver didn't handle sleep or wake correctly. Update drivers"; break;
        case 0xA: what = L"a driver touched memory at the wrong time. Usually a driver bug"; break;
        case 0xD1: what = L"a driver touched memory at the wrong time. Usually a network, audio or GPU driver bug"; break;
        case 0xEF: what = L"a process Windows needs died. Can be disk errors or system file damage (run sfc /scannow)"; break;
        case 0x124: what = L"the CPU or memory reported a fatal hardware error. Usually an unstable overclock, undervolt or voltage setting"; break;
        case 0x133: what = L"a driver ran too long without letting Windows work. Often storage, GPU or chipset drivers"; break;
        case 0x139: what = L"Windows found corrupted kernel data. Usually a driver bug or bad RAM"; break;
        case 0x1E: what = L"the kernel hit an unhandled error. Usually a driver or hardware problem"; break;
    }
    wchar_t b[64];
    swprintf(b, 64, L"Windows stopped itself to protect your data (bug check 0x%lX", code);
    return std::wstring(b) + (what ? L": " + std::wstring(what) : L"") +
           L"). Repeated blue screens point to drivers, overclocking or failing hardware.";
}

std::wstring Explain(const SystemEvent& e) {
    switch (e.kind) {
        case EventKind::AppCrash: return ExplainException(e.code) + ExplainModule(e.module);
        case EventKind::AppHang:
            return L"The app stopped responding and was closed, by you or by Windows. Often the app was busy or stuck; "
                   L"frequent hangs can point to a slow or failing disk or a driver problem.";
        case EventKind::BlueScreen: return ExplainBugCheck(e.code);
        case EventKind::Shutdown:
            return L"Windows didn't get to shut down: the power was cut, the power button was held, or the PC froze or "
                   L"restarted on its own. If you didn't do it yourself, repeated cases usually point to the power "
                   L"supply, overheating, or an unstable overclock or undervolt.";
        case EventKind::ServiceCrash:
            return std::wstring(L"A background service stopped unexpectedly") +
                   (e.id == 7031 ? L" and Windows restarts it automatically" : L"") +
                   L". Once in a while is harmless; if it keeps happening, update or reinstall the program it belongs to.";
        case EventKind::DriverReset:
            return L"The graphics driver froze and Windows reset it (the screen goes black or flickers for a moment). "
                   L"Update the GPU driver, and check GPU overclocks and temperatures.";
        case EventKind::Hardware:
            if (Contains(Lower(e.message), L"corrected"))
                return L"The hardware found an error and corrected it itself. Harmless once; frequent ones are an early "
                       L"warning of instability.";
            return L"The CPU or memory reported an error it couldn't correct. Usually an unstable overclock, undervolt "
                   L"(such as Curve Optimizer) or RAM XMP/EXPO setting; at stock settings it can mean failing hardware.";
        case EventKind::Disk:
            if (e.id == 7) return L"The disk reported a bad block. Back up your files and check the drive's health.";
            if (e.id == 51) return L"A read or write to disk failed. Can be a failing drive, a loose cable or a controller problem.";
            return L"A disk operation had to be retried. Can be a slow or failing drive, cable or controller.";
        default: return L"";
    }
}

void Describe(SystemEvent& e, const std::vector<std::wstring>& p) {
    auto at = [&](size_t i) { return i < p.size() ? p[i] : std::wstring(); };
    switch (e.kind) {
        case EventKind::AppCrash: {
            e.source = at(0);
            std::wstring module = at(3), code = ExceptionText(at(6));
            if (lstrcmpiW(module.c_str(), L"unknown") == 0) module.clear();
            e.module = module;
            e.code = wcstoul(at(6).c_str() + (at(6).rfind(L"0x", 0) == 0 ? 2 : 0), nullptr, 16);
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
            e.code = wcstoul(at(0).c_str(), nullptr, 16);
            break;
        case EventKind::Shutdown: {
            e.source = L"Windows";
            unsigned long bugcheck = wcstoul(at(0).c_str(), nullptr, 10);
            if (bugcheck) {
                wchar_t b[96];
                swprintf(b, 96, L"Restarted after a blue screen (bug check 0x%lX)", bugcheck);
                e.kind = EventKind::BlueScreen;
                e.summary = b;
                e.code = bugcheck;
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
    e.meaning = Explain(e);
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
        if (!e.meaning.empty()) r += L"  What it means: " + e.meaning + L"\r\n";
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
