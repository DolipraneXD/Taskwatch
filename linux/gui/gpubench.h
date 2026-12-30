#pragma once
#include "bench.h"

class QOffscreenSurface;

namespace tw {

// Draws a Mandelbrot zoom at 1920 × 1080 with OpenGL and counts the pictures. The surface must be made on the UI
// thread; the test itself belongs on another one.
BenchResult RunGpuBench(QOffscreenSurface& surface, BenchControl& control, double seconds = 8);

}  // namespace tw
