#pragma once
#include "common.h"

namespace tw {

// Records the Taskwatch window to an H.264 MP4 in the Videos folder with Windows Media Foundation.
// Frames are captured on the UI thread (VideoCaptureFrame, from a timer) and encoded on a worker thread.
bool StartVideoRecording(HWND window, std::wstring& error);
// Finishes the file and returns its path (empty if nothing was recording).
std::wstring StopVideoRecording();
bool IsVideoRecording();
ULONGLONG VideoRecordingMs();
void VideoCaptureFrame();
constexpr UINT kVideoFps = 24;

}  // namespace tw
