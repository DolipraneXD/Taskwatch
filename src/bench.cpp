#include "bench.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <tuple>

#include "hwinfo.h"

namespace tw {
namespace {

constexpr double kCpuSeconds = 6.0;   // per phase (single, then all threads)
constexpr double kGpuWarmup = 1.0, kGpuSeconds = 8.0;
constexpr ULONGLONG kDiskFileBytes = 1024ULL * 1024 * 1024;
constexpr DWORD kDiskBlock = 1024 * 1024, kDiskRandomBlock = 4096;
constexpr double kDiskRandomSeconds = 4.0;

// Results of the CPU kernels land here so the compiler cannot discard the work.
std::atomic<uint64_t> g_sink{0};

double Now() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) / static_cast<double>(freq.QuadPart);
}

ULONGLONG NowFileTime() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ToU64(ft);
}

// One CPU work unit: an integer/floating-point mix that can't be vectorised away or cached.
uint64_t CpuKernel(uint64_t seed) {
    uint64_t x = seed | 1;
    double a = 0.5, b = 0.25;
    for (int i = 0; i < 65536; ++i) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        double t = static_cast<double>(x & 0xffff) * (1.0 / 65536.0);
        a = a * b + t;
        b = b * 0.999 + a * 0.001;
        if (a > 4.0) a -= 3.5;
    }
    return x + static_cast<uint64_t>(a * 1000.0);
}

template <class T>
void Release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

const char kShader[] = R"(
cbuffer Frame : register(b0) { float time; float3 pad; };
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 ps(float4 pos : SV_Position) : SV_Target {
    // A Mandelbrot zoom: long dependent loops keep every shader core busy.
    float2 c = (pos.xy / float2(1920, 1080) - 0.5) * float2(3.2, 1.8) * (0.6 + 0.4 * sin(time)) + float2(-0.745, 0.11);
    float2 z = 0;
    float n = 0;
    [loop] for (int i = 0; i < 512; ++i) {
        z = float2(z.x * z.x - z.y * z.y, 2 * z.x * z.y) + c;
        if (dot(z, z) > 16) break;
        n += 1;
    }
    float v = n / 512;
    return float4(v, v * v, sqrt(v), 1);
}
)";

}  // namespace

const wchar_t* BenchName(BenchKind k) {
    switch (k) {
        case BenchKind::Cpu: return L"CPU";
        case BenchKind::Gpu: return L"GPU";
        case BenchKind::Disk: return L"Disk";
    }
    return L"";
}

DWORD WINAPI BenchThread(void* p) {
    auto* args = static_cast<std::tuple<BenchRunner*, BenchKind, std::wstring, HWND, UINT>*>(p);
    auto [runner, kind, folder, notify, message] = *args;
    delete args;
    runner->Run(kind, folder, notify, message);
    return 0;
}

bool BenchRunner::Start(BenchKind kind, HWND notify, UINT message, const std::wstring& diskFolder) {
    if (running_) return false;
    if (thread_) {
        WaitForSingleObject(thread_, INFINITE);
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    running_ = true;
    cancel_ = false;
    kind_ = kind;
    SetPhase(L"Starting", 0);
    auto* args = new std::tuple<BenchRunner*, BenchKind, std::wstring, HWND, UINT>(this, kind, diskFolder, notify, message);
    thread_ = CreateThread(nullptr, 0, BenchThread, args, 0, nullptr);
    if (!thread_) {
        delete args;
        running_ = false;
        return false;
    }
    return true;
}

BenchRunner::~BenchRunner() {
    cancel_ = true;
    if (thread_) {
        WaitForSingleObject(thread_, INFINITE);
        CloseHandle(thread_);
    }
}

std::wstring BenchRunner::Phase() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return phase_;
}

void BenchRunner::SetPhase(const std::wstring& phase, double progress) {
    std::lock_guard<std::mutex> lock(mutex_);
    phase_ = phase;
    progress_ = std::clamp(progress, 0.0, 1.0);
}

BenchResult BenchRunner::TakeResult() {
    std::lock_guard<std::mutex> lock(mutex_);
    return result_;
}

void BenchRunner::Run(BenchKind kind, std::wstring folder, HWND notify, UINT message) {
    BenchResult r;
    switch (kind) {
        case BenchKind::Cpu: r = RunCpu(); break;
        case BenchKind::Gpu: r = RunGpu(); break;
        case BenchKind::Disk: r = RunDisk(folder); break;
    }
    r.kind = kind;
    r.time = NowFileTime();
    if (cancel_ && r.error.empty()) r.error = L"Stopped";
    {
        std::lock_guard<std::mutex> lock(mutex_);
        result_ = r;
    }
    running_ = false;
    PostMessageW(notify, message, static_cast<WPARAM>(kind), 0);
}

BenchResult BenchRunner::RunCpu() {
    BenchResult r;
    r.target = GetCpuInfo().name;
    // Single thread.
    SetPhase(L"Single-thread", 0);
    uint64_t units = 0;
    double start = Now(), t = start;
    while (!cancel_ && (t = Now()) - start < kCpuSeconds) {
        g_sink.fetch_xor(CpuKernel(units++), std::memory_order_relaxed);
        SetPhase(L"Single-thread", (t - start) / (2 * kCpuSeconds));
    }
    double single = units / std::max(t - start, 1e-6);
    if (cancel_) return r;

    // Every logical processor.
    unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    std::atomic<bool> stop{false};
    std::vector<uint64_t> counts(threads, 0);
    std::vector<std::thread> pool;
    SetPhase(L"Multi-thread (" + std::to_wstring(threads) + L" threads)", 0.5);
    start = Now();
    for (unsigned i = 0; i < threads; ++i)
        pool.emplace_back([&, i] {
            uint64_t local = 0, s = 0;
            while (!stop.load(std::memory_order_relaxed)) s += CpuKernel(i * 1000003ULL + local++);
            counts[i] = local;
            g_sink.fetch_xor(s, std::memory_order_relaxed);
        });
    while (!cancel_ && (t = Now()) - start < kCpuSeconds) {
        Sleep(50);
        SetPhase(L"Multi-thread (" + std::to_wstring(threads) + L" threads)", 0.5 + (t - start) / (2 * kCpuSeconds));
    }
    stop = true;
    for (auto& th : pool) th.join();
    t = Now();
    uint64_t total = 0;
    for (uint64_t c : counts) total += c;
    double multi = total / std::max(t - start, 1e-6);
    if (cancel_) return r;
    r.metrics = {{L"Single-thread", L"pts", std::round(single)},
                 {L"Multi-thread", L"pts", std::round(multi)},
                 {L"Scaling", L"x", std::round(multi / std::max(single, 1.0) * 10) / 10}};
    return r;
}

BenchResult BenchRunner::RunGpu() {
    BenchResult r;
    SetPhase(L"Preparing Direct3D", 0);
    HMODULE compiler = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto compile = compiler ? reinterpret_cast<pD3DCompile>(reinterpret_cast<void*>(GetProcAddress(compiler, "D3DCompile")))
                            : nullptr;
    if (!compile) {
        r.error = L"The Direct3D shader compiler (d3dcompiler_47.dll) isn't available.";
        return r;
    }

    // Use the adapter with the most dedicated memory: the discrete GPU on most PCs.
    IDXGIFactory1* factory = nullptr;
    IDXGIAdapter1* best = nullptr;
    SIZE_T bestMem = 0;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) {
        IDXGIAdapter1* a = nullptr;
        for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 d{};
            a->GetDesc1(&d);
            if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && (!best || d.DedicatedVideoMemory > bestMem)) {
                Release(best);
                best = a;
                bestMem = d.DedicatedVideoMemory;
                r.target = d.Description;
            } else {
                a->Release();
            }
        }
    }
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL want = D3D_FEATURE_LEVEL_11_0, got{};
    HRESULT hr = D3D11CreateDevice(best, best ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &want, 1,
                                   D3D11_SDK_VERSION, &dev, &got, &ctx);
    Release(best);
    Release(factory);
    if (FAILED(hr)) {
        r.error = L"Couldn't create a Direct3D 11 device.";
        FreeLibrary(compiler);
        return r;
    }

    ID3DBlob *vsBlob = nullptr, *psBlob = nullptr, *errors = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11Texture2D* target = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11Buffer* cb = nullptr;
    ID3D11Query* fence = nullptr;
    auto cleanup = [&] {
        Release(fence);
        Release(cb);
        Release(rtv);
        Release(target);
        Release(ps);
        Release(vs);
        Release(errors);
        Release(psBlob);
        Release(vsBlob);
        Release(ctx);
        Release(dev);
        FreeLibrary(compiler);
    };
    bool ok = SUCCEEDED(compile(kShader, sizeof(kShader) - 1, "bench", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vsBlob,
                                &errors)) &&
              SUCCEEDED(compile(kShader, sizeof(kShader) - 1, "bench", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &psBlob,
                                &errors)) &&
              SUCCEEDED(dev->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vs)) &&
              SUCCEEDED(dev->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &ps));
    D3D11_TEXTURE2D_DESC td{};
    td.Width = 1920;
    td.Height = 1080;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 16;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
    ok = ok && SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &target)) &&
         SUCCEEDED(dev->CreateRenderTargetView(target, nullptr, &rtv)) && SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &cb)) &&
         SUCCEEDED(dev->CreateQuery(&qd, &fence));
    if (!ok) {
        r.error = L"Direct3D couldn't set up the benchmark scene.";
        cleanup();
        return r;
    }
    D3D11_VIEWPORT vp{0, 0, 1920, 1080, 0, 1};
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->RSSetViewports(1, &vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs, nullptr, 0);
    ctx->PSSetShader(ps, nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, &cb);

    // Each frame waits for the GPU to finish, so the count is frames the GPU really rendered.
    auto frame = [&](float time) {
        float data[4] = {time, 0, 0, 0};
        ctx->UpdateSubresource(cb, 0, nullptr, data, 0, 0);
        ctx->Draw(3, 0);
        ctx->End(fence);
        while (ctx->GetData(fence, nullptr, 0, 0) == S_FALSE && !cancel_) Sleep(0);
    };
    double start = Now(), t = start;
    int frames = 0;
    while (!cancel_ && (t = Now()) - start < kGpuWarmup) {
        frame(static_cast<float>(t - start));
        SetPhase(L"Warming up", (t - start) / (kGpuWarmup + kGpuSeconds));
    }
    start = Now();
    while (!cancel_ && (t = Now()) - start < kGpuSeconds) {
        frame(static_cast<float>(t - start));
        ++frames;
        SetPhase(L"Rendering 1920 × 1080", (kGpuWarmup + t - start) / (kGpuWarmup + kGpuSeconds));
    }
    double fps = frames / std::max(t - start, 1e-6);
    cleanup();
    if (cancel_) return r;
    r.metrics = {{L"Frame rate", L"fps", std::round(fps * 10) / 10},
                 {L"Score", L"pts", std::round(fps * 100)},
                 {L"Fill rate", L"Mpix/s", std::round(fps * 1920 * 1080 / 1e6)}};
    return r;
}

BenchResult BenchRunner::RunDisk(const std::wstring& folder) {
    BenchResult r;
    r.target = folder;
    ULARGE_INTEGER freeBytes{};
    if (!GetDiskFreeSpaceExW(folder.c_str(), &freeBytes, nullptr, nullptr) ||
        freeBytes.QuadPart < kDiskFileBytes + 512ULL * 1024 * 1024) {
        r.error = L"Not enough free space in that folder (the test needs about 1.5 GB).";
        return r;
    }
    std::wstring path = folder;
    if (!path.empty() && path.back() != L'\\') path += L'\\';
    path += L"Taskwatch-benchmark-" + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    // Unbuffered, write-through I/O measures the drive rather than Windows' cache; the file deletes itself on close.
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH |
                               FILE_FLAG_DELETE_ON_CLOSE,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        r.error = L"Couldn't create the test file: " + ErrorText(GetLastError());
        return r;
    }
    auto* buf = static_cast<BYTE*>(VirtualAlloc(nullptr, kDiskBlock, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    uint64_t x = 0x9E3779B97F4A7C15ULL ^ GetTickCount64();
    for (DWORD i = 0; i < kDiskBlock / 8; ++i) {  // random data, so compressing drives can't cheat
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        reinterpret_cast<uint64_t*>(buf)[i] = x;
    }
    const ULONGLONG blocks = kDiskFileBytes / kDiskBlock;
    DWORD done = 0;
    double write = 0, read = 0, iops = 0;
    bool failed = false;

    double start = Now();
    for (ULONGLONG i = 0; i < blocks && !cancel_; ++i) {
        if (!WriteFile(f, buf, kDiskBlock, &done, nullptr) || done != kDiskBlock) {
            failed = true;
            break;
        }
        SetPhase(L"Sequential write", 0.35 * (i + 1) / blocks);
    }
    write = kDiskFileBytes / std::max(Now() - start, 1e-6);

    if (!failed && !cancel_) {
        LARGE_INTEGER zero{};
        SetFilePointerEx(f, zero, nullptr, FILE_BEGIN);
        start = Now();
        for (ULONGLONG i = 0; i < blocks && !cancel_; ++i) {
            if (!ReadFile(f, buf, kDiskBlock, &done, nullptr) || done != kDiskBlock) {
                failed = true;
                break;
            }
            SetPhase(L"Sequential read", 0.35 + 0.35 * (i + 1) / blocks);
        }
        read = kDiskFileBytes / std::max(Now() - start, 1e-6);
    }

    if (!failed && !cancel_) {
        ULONGLONG ops = 0, slots = kDiskFileBytes / kDiskRandomBlock;
        double t = start = Now();
        while (!cancel_ && (t = Now()) - start < kDiskRandomSeconds) {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            LARGE_INTEGER pos;
            pos.QuadPart = static_cast<LONGLONG>((x % slots) * kDiskRandomBlock);
            SetFilePointerEx(f, pos, nullptr, FILE_BEGIN);
            if (!ReadFile(f, buf, kDiskRandomBlock, &done, nullptr) || done != kDiskRandomBlock) {
                failed = true;
                break;
            }
            ++ops;
            if (ops % 64 == 0) SetPhase(L"Random 4K read", 0.7 + 0.3 * (t - start) / kDiskRandomSeconds);
        }
        iops = ops / std::max(t - start, 1e-6);
    }
    DWORD err = GetLastError();
    VirtualFree(buf, 0, MEM_RELEASE);
    CloseHandle(f);
    if (failed) {
        r.error = L"The drive reported an error: " + ErrorText(err);
        return r;
    }
    if (cancel_) return r;
    r.metrics = {{L"Sequential read", L"MB/s", std::round(read / 1e6)},
                 {L"Sequential write", L"MB/s", std::round(write / 1e6)},
                 {L"Random 4K read", L"IOPS", std::round(iops)},
                 {L"Random 4K throughput", L"MB/s", std::round(iops * kDiskRandomBlock / 1e6 * 10) / 10}};
    return r;
}

namespace {
std::wstring HistoryPath() {
    PWSTR base = nullptr;
    std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &base))) {
        path = std::wstring(base) + L"\\Taskwatch";
        CreateDirectoryW(path.c_str(), nullptr);
        path += L"\\benchmarks.tsv";
    }
    CoTaskMemFree(base);
    return path;
}

std::string ToUtf8(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring FromUtf8(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::wstring Clean(std::wstring s) {
    for (auto& c : s)
        if (c == L'\t' || c == L'\n' || c == L'\r') c = L' ';
    return s;
}
}  // namespace

// One line per run: time, kind, target, then name/unit/value triples, tab separated.
std::vector<BenchResult> LoadBenchHistory() {
    std::vector<BenchResult> out;
    std::ifstream in(std::filesystem::path(HistoryPath()), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        std::vector<std::wstring> f;
        std::stringstream ss(line);
        std::string cell;
        while (std::getline(ss, cell, '\t')) f.push_back(FromUtf8(cell));
        if (f.size() < 3) continue;
        BenchResult r;
        r.time = _wcstoui64(f[0].c_str(), nullptr, 10);
        int k = _wtoi(f[1].c_str());
        if (k < 0 || k > 2) continue;
        r.kind = static_cast<BenchKind>(k);
        r.target = f[2];
        for (size_t i = 3; i + 2 < f.size(); i += 3) r.metrics.push_back({f[i], f[i + 1], _wtof(f[i + 2].c_str())});
        out.push_back(std::move(r));
    }
    return out;
}

void AppendBenchHistory(const BenchResult& r) {
    if (!r.error.empty() || r.metrics.empty()) return;
    std::ofstream o(std::filesystem::path(HistoryPath()), std::ios::binary | std::ios::app);
    std::wstring line = std::to_wstring(r.time) + L"\t" + std::to_wstring(static_cast<int>(r.kind)) + L"\t" + Clean(r.target);
    for (const auto& m : r.metrics) {
        if (m.name.empty()) continue;
        wchar_t v[32];
        swprintf(v, 32, L"%g", m.value);
        line += L"\t" + Clean(m.name) + L"\t" + Clean(m.unit) + L"\t" + v;
    }
    o << ToUtf8(line) << "\n";
}

void ClearBenchHistory() { DeleteFileW(HistoryPath().c_str()); }

}  // namespace tw
