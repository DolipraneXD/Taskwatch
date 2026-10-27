#include "video.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <shlobj.h>

#include <condition_variable>
#include <cwchar>
#include <deque>
#include <mutex>
#include <thread>

namespace tw {
namespace {

// Media Foundation is loaded at run time: Windows "N" editions ship without it, and Taskwatch must still start there.
struct Mf {
    HMODULE plat = nullptr, readwrite = nullptr;
    HRESULT(WINAPI* Startup)(ULONG, DWORD) = nullptr;
    HRESULT(WINAPI* Shutdown)() = nullptr;
    HRESULT(WINAPI* CreateMediaType)(IMFMediaType**) = nullptr;
    HRESULT(WINAPI* CreateAttributes)(IMFAttributes**, UINT32) = nullptr;
    HRESULT(WINAPI* CreateMemoryBuffer)(DWORD, IMFMediaBuffer**) = nullptr;
    HRESULT(WINAPI* CreateSample)(IMFSample**) = nullptr;
    HRESULT(WINAPI* CreateSinkWriterFromURL)(LPCWSTR, IMFByteStream*, IMFAttributes*, IMFSinkWriter**) = nullptr;

    bool Load() {
        if (CreateSinkWriterFromURL) return true;
        plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        readwrite = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!plat || !readwrite) return false;
        auto get = [](HMODULE m, const char* name) { return reinterpret_cast<void*>(GetProcAddress(m, name)); };
        Startup = reinterpret_cast<decltype(Startup)>(get(plat, "MFStartup"));
        Shutdown = reinterpret_cast<decltype(Shutdown)>(get(plat, "MFShutdown"));
        CreateMediaType = reinterpret_cast<decltype(CreateMediaType)>(get(plat, "MFCreateMediaType"));
        CreateAttributes = reinterpret_cast<decltype(CreateAttributes)>(get(plat, "MFCreateAttributes"));
        CreateMemoryBuffer = reinterpret_cast<decltype(CreateMemoryBuffer)>(get(plat, "MFCreateMemoryBuffer"));
        CreateSample = reinterpret_cast<decltype(CreateSample)>(get(plat, "MFCreateSample"));
        CreateSinkWriterFromURL =
            reinterpret_cast<decltype(CreateSinkWriterFromURL)>(get(readwrite, "MFCreateSinkWriterFromURL"));
        return Startup && Shutdown && CreateMediaType && CreateAttributes && CreateMemoryBuffer && CreateSample &&
               CreateSinkWriterFromURL;
    }
} g_mf;

struct Frame {
    std::vector<BYTE> pixels;
    LONGLONG time = 0;  // 100 ns units since the recording started
};

struct Recording {
    HWND window = nullptr;
    UINT width = 0, height = 0;
    std::wstring path;
    IMFSinkWriter* writer = nullptr;
    DWORD stream = 0;
    ULONGLONG startTick = 0;
    LONGLONG lastTime = -1;
    HDC memDc = nullptr;
    HBITMAP dib = nullptr;
    void* bits = nullptr;
    std::thread worker;
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Frame> queue;
    bool stopping = false;
};
Recording* g_rec = nullptr;

// Encodes queued frames; drops the oldest ones if the encoder falls behind so memory stays bounded.
void WorkerLoop(Recording* r) {
    const LONGLONG duration = 10'000'000 / kVideoFps;
    for (;;) {
        Frame f;
        {
            std::unique_lock<std::mutex> lock(r->mutex);
            r->cv.wait(lock, [r] { return r->stopping || !r->queue.empty(); });
            if (r->queue.empty()) return;
            f = std::move(r->queue.front());
            r->queue.pop_front();
        }
        IMFMediaBuffer* buffer = nullptr;
        IMFSample* sample = nullptr;
        DWORD bytes = static_cast<DWORD>(f.pixels.size());
        if (SUCCEEDED(g_mf.CreateMemoryBuffer(bytes, &buffer))) {
            BYTE* dst = nullptr;
            if (SUCCEEDED(buffer->Lock(&dst, nullptr, nullptr))) {
                memcpy(dst, f.pixels.data(), bytes);
                buffer->Unlock();
                buffer->SetCurrentLength(bytes);
                if (SUCCEEDED(g_mf.CreateSample(&sample))) {
                    sample->AddBuffer(buffer);
                    sample->SetSampleTime(f.time);
                    sample->SetSampleDuration(duration);
                    r->writer->WriteSample(r->stream, sample);
                    sample->Release();
                }
            }
            buffer->Release();
        }
    }
}

std::wstring NewVideoPath() {
    PWSTR videos = nullptr;
    std::wstring folder;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, KF_FLAG_CREATE, nullptr, &videos))) folder = videos;
    CoTaskMemFree(videos);
    if (folder.empty()) return L"";
    folder += L"\\Taskwatch";
    CreateDirectoryW(folder.c_str(), nullptr);
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t name[64];
    swprintf(name, 64, L"\\Taskwatch-%04u%02u%02u-%02u%02u%02u.mp4", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
             st.wSecond);
    return folder + name;
}

void Cleanup(Recording* r) {
    if (r->writer) r->writer->Release();
    if (r->dib) DeleteObject(r->dib);
    if (r->memDc) DeleteDC(r->memDc);
    delete r;
    g_mf.Shutdown();
}

}  // namespace

bool StartVideoRecording(HWND window, std::wstring& error) {
    if (g_rec) return true;
    if (!g_mf.Load()) {
        error = L"Recording needs Windows Media Foundation, which isn't installed on this PC (Windows \"N\" editions "
                L"can add it from Optional features: Media Feature Pack).";
        return false;
    }
    if (FAILED(g_mf.Startup(MF_VERSION, MFSTARTUP_LITE))) {
        error = L"Windows Media Foundation couldn't start.";
        return false;
    }
    auto* r = new Recording();
    r->window = window;
    RECT rc;
    GetClientRect(window, &rc);
    // H.264 needs even dimensions; the size is fixed for the whole recording.
    r->width = static_cast<UINT>(rc.right - rc.left) & ~1u;
    r->height = static_cast<UINT>(rc.bottom - rc.top) & ~1u;
    r->path = NewVideoPath();
    if (r->width < 64 || r->height < 64 || r->path.empty()) {
        error = r->path.empty() ? L"Couldn't find the Videos folder." : L"The window is too small to record.";
        Cleanup(r);
        return false;
    }

    IMFAttributes* attrs = nullptr;
    IMFMediaType *out = nullptr, *in = nullptr;
    HRESULT hr = g_mf.CreateAttributes(&attrs, 1);
    if (SUCCEEDED(hr)) attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    if (SUCCEEDED(hr)) hr = g_mf.CreateSinkWriterFromURL(r->path.c_str(), nullptr, attrs, &r->writer);
    if (SUCCEEDED(hr)) hr = g_mf.CreateMediaType(&out);
    if (SUCCEEDED(hr)) {
        out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        out->SetUINT32(MF_MT_AVG_BITRATE, 8'000'000);
        out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(out, MF_MT_FRAME_SIZE, r->width, r->height);
        MFSetAttributeRatio(out, MF_MT_FRAME_RATE, kVideoFps, 1);
        MFSetAttributeRatio(out, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = r->writer->AddStream(out, &r->stream);
    }
    if (SUCCEEDED(hr)) hr = g_mf.CreateMediaType(&in);
    if (SUCCEEDED(hr)) {
        in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        in->SetUINT32(MF_MT_DEFAULT_STRIDE, r->width * 4);  // positive stride: rows are top-down, like our DIB
        MFSetAttributeSize(in, MF_MT_FRAME_SIZE, r->width, r->height);
        MFSetAttributeRatio(in, MF_MT_FRAME_RATE, kVideoFps, 1);
        MFSetAttributeRatio(in, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = r->writer->SetInputMediaType(r->stream, in, nullptr);
    }
    if (SUCCEEDED(hr)) hr = r->writer->BeginWriting();
    if (attrs) attrs->Release();
    if (out) out->Release();
    if (in) in->Release();
    if (FAILED(hr)) {
        error = L"Windows couldn't set up the H.264 video encoder.";
        bool created = r->writer != nullptr;
        std::wstring path = r->path;
        Cleanup(r);
        if (created) DeleteFileW(path.c_str());
        return false;
    }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = static_cast<LONG>(r->width);
    bi.bmiHeader.biHeight = -static_cast<LONG>(r->height);  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    HDC screen = GetDC(nullptr);
    r->memDc = CreateCompatibleDC(screen);
    r->dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &r->bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    SelectObject(r->memDc, r->dib);
    r->startTick = GetTickCount64();
    r->worker = std::thread(WorkerLoop, r);
    g_rec = r;
    VideoCaptureFrame();
    return true;
}

void VideoCaptureFrame() {
    Recording* r = g_rec;
    if (!r) return;
    LONGLONG time = static_cast<LONGLONG>(GetTickCount64() - r->startTick) * 10'000;
    // Snap to the frame grid so timestamps never repeat or go backwards.
    LONGLONG step = 10'000'000 / kVideoFps;
    time = time / step * step;
    if (time <= r->lastTime) return;
    r->lastTime = time;
    RECT all{0, 0, static_cast<LONG>(r->width), static_cast<LONG>(r->height)};
    FillRect(r->memDc, &all, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    PrintWindow(r->window, r->memDc, PW_CLIENTONLY | 2 /* PW_RENDERFULLCONTENT */);
    GdiFlush();
    Frame f;
    f.time = time;
    auto* p = static_cast<BYTE*>(r->bits);
    f.pixels.assign(p, p + static_cast<size_t>(r->width) * r->height * 4);
    {
        std::lock_guard<std::mutex> lock(r->mutex);
        if (r->queue.size() >= 48) r->queue.pop_front();
        r->queue.push_back(std::move(f));
    }
    r->cv.notify_one();
}

std::wstring StopVideoRecording() {
    Recording* r = g_rec;
    if (!r) return L"";
    g_rec = nullptr;
    {
        std::lock_guard<std::mutex> lock(r->mutex);
        r->stopping = true;
    }
    r->cv.notify_one();
    r->worker.join();
    r->writer->Finalize();
    std::wstring path = r->path;
    Cleanup(r);
    return path;
}

bool IsVideoRecording() { return g_rec != nullptr; }

ULONGLONG VideoRecordingMs() { return g_rec ? GetTickCount64() - g_rec->startTick : 0; }

}  // namespace tw
