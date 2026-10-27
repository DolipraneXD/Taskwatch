#include "net_etw.h"

#include <evntcons.h>
#include <evntrace.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>

namespace tw {
namespace {

// {7DD42A49-5329-4832-8DFD-43D979153A88} Microsoft-Windows-Kernel-Network
constexpr GUID kKernelNetwork = {0x7dd42a49, 0x5329, 0x4832, {0x8d, 0xfd, 0x43, 0xd9, 0x79, 0x15, 0x3a, 0x88}};
constexpr wchar_t kSessionName[] = L"Taskwatch Network";

std::mutex g_mutex;
std::unordered_map<DWORD, NetBytes> g_totals;
std::atomic<bool> g_running{false};
TRACEHANDLE g_session = 0, g_consumer = INVALID_PROCESSTRACE_HANDLE;
std::thread g_thread;

struct Props {
    EVENT_TRACE_PROPERTIES p;
    wchar_t name[64];
};

void InitProps(Props& props) {
    memset(&props, 0, sizeof(props));
    props.p.Wnode.BufferSize = sizeof(props);
    props.p.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    props.p.Wnode.ClientContext = 1;  // QPC timestamps
    props.p.LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    props.p.BufferSize = 64;          // KB
    props.p.MinimumBuffers = 4;
    props.p.MaximumBuffers = 32;
    props.p.FlushTimer = 1;           // seconds: keeps the numbers live
    props.p.LoggerNameOffset = offsetof(Props, name);
}

bool IsLoopbackV4(const BYTE* addr) { return addr[0] == 127; }

bool IsLoopbackV6(const BYTE* addr) {
    static const BYTE loopback[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    return memcmp(addr, loopback, 16) == 0;
}

// Event IDs: TCP send/receive 10/11 (IPv4) and 26/27 (IPv6); UDP 42/43 (IPv4) and 58/59 (IPv6).
// Every one of them starts with PID (UInt32), size (UInt32), destination address, source address.
void WINAPI OnEvent(PEVENT_RECORD e) {
    if (!IsEqualGUID(e->EventHeader.ProviderId, kKernelNetwork)) return;
    USHORT id = e->EventHeader.EventDescriptor.Id;
    bool v6 = id == 26 || id == 27 || id == 58 || id == 59;
    bool send = id == 10 || id == 26 || id == 42 || id == 58;
    bool recv = id == 11 || id == 27 || id == 43 || id == 59;
    if (!send && !recv) return;
    const auto* data = static_cast<const BYTE*>(e->UserData);
    size_t need = v6 ? 8 + 32 : 8 + 8;
    if (!data || e->UserDataLength < need) return;
    UINT32 pid, size;
    memcpy(&pid, data, 4);
    memcpy(&size, data + 4, 4);
    const BYTE* dst = data + 8;
    const BYTE* src = data + (v6 ? 24 : 12);
    if (v6 ? (IsLoopbackV6(dst) || IsLoopbackV6(src)) : (IsLoopbackV4(dst) || IsLoopbackV4(src))) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    NetBytes& b = g_totals[pid];
    (send ? b.sent : b.received) += size;
}

void StopSession() {
    Props props;
    InitProps(props);
    ControlTraceW(0, kSessionName, &props.p, EVENT_TRACE_CONTROL_STOP);
}

}  // namespace

bool NetTraceStart(std::wstring& error) {
    if (g_running) return true;
    Props props;
    InitProps(props);
    ULONG rc = StartTraceW(&g_session, kSessionName, &props.p);
    if (rc == ERROR_ALREADY_EXISTS) {  // left over from a Taskwatch that didn't exit cleanly
        StopSession();
        InitProps(props);
        rc = StartTraceW(&g_session, kSessionName, &props.p);
    }
    if (rc != ERROR_SUCCESS) {
        error = rc == ERROR_ACCESS_DENIED ? L"Per-app network usage needs Taskwatch to run as administrator."
                                          : L"Windows couldn't start the network trace: " + ErrorText(rc);
        g_session = 0;
        return false;
    }
    rc = EnableTraceEx2(g_session, &kKernelNetwork, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION,
                        ~0ULL, 0, 0, nullptr);
    EVENT_TRACE_LOGFILEW log{};
    log.LoggerName = const_cast<wchar_t*>(kSessionName);
    log.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    log.EventRecordCallback = OnEvent;
    if (rc == ERROR_SUCCESS) g_consumer = OpenTraceW(&log);
    if (rc != ERROR_SUCCESS || g_consumer == INVALID_PROCESSTRACE_HANDLE) {
        error = L"Windows couldn't subscribe to network events: " + ErrorText(rc ? rc : GetLastError());
        StopSession();
        g_session = 0;
        return false;
    }
    g_running = true;
    g_thread = std::thread([] {
        TRACEHANDLE h = g_consumer;
        ProcessTrace(&h, 1, nullptr, nullptr);  // returns once the session stops
        g_running = false;
    });
    return true;
}

void NetTraceStop() {
    if (!g_session && g_consumer == INVALID_PROCESSTRACE_HANDLE) return;
    StopSession();
    if (g_consumer != INVALID_PROCESSTRACE_HANDLE) CloseTrace(g_consumer);
    if (g_thread.joinable()) g_thread.join();
    g_consumer = INVALID_PROCESSTRACE_HANDLE;
    g_session = 0;
    g_running = false;
}

bool NetTraceRunning() { return g_running; }

std::unordered_map<DWORD, NetBytes> NetTraceTotals() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_totals;
}

}  // namespace tw
