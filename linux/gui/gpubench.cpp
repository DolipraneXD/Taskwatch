#include "gpubench.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>

namespace tw {
namespace {

constexpr int kWidth = 1920, kHeight = 1080;

const char kVertex[] = R"(#version 330 core
void main() {
    vec2 uv = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
})";
// The same picture as in the Windows app: long dependent loops keep every shader core busy.
const char kFragment[] = R"(#version 330 core
uniform float time;
out vec4 color;
void main() {
    vec2 c = (gl_FragCoord.xy / vec2(1920.0, 1080.0) - 0.5) * vec2(3.2, 1.8) * (0.6 + 0.4 * sin(time)) + vec2(-0.745, 0.11);
    vec2 z = vec2(0.0);
    float n = 0.0;
    for (int i = 0; i < 512; ++i) {
        z = vec2(z.x * z.x - z.y * z.y, 2.0 * z.x * z.y) + c;
        if (dot(z, z) > 16.0) break;
        n += 1.0;
    }
    float v = n / 512.0;
    color = vec4(v, v * v, sqrt(v), 1.0);
})";

// Pictures per second. The context is current, and stays so.
double DrawFrames(QOpenGLFunctions& gl, QOpenGLShaderProgram& program, BenchControl& control, double seconds) {
    QElapsedTimer clock;
    clock.start();
    int frames = 0;
    while (!control.cancel && static_cast<double>(clock.elapsed()) < seconds * 1000) {
        program.setUniformValue("time", static_cast<float>(frames) * 0.02F);
        gl.glDrawArrays(GL_TRIANGLES, 0, 3);
        // Waits for the card, so queued work isn't counted as done.
        gl.glFinish();
        ++frames;
        control.progress = static_cast<double>(clock.elapsed()) / (seconds * 1000);
    }
    return frames * 1000.0 / static_cast<double>(std::max<qint64>(1, clock.elapsed()));
}

}  // namespace

// Any missing step, from the context to the shaders, ends in the same message for the user.
BenchResult RunGpuBench(QOffscreenSurface& surface, BenchControl& control, double seconds) {
    BenchResult r;
    r.kind = BenchKind::Gpu;
    r.timeMs = QDateTime::currentMSecsSinceEpoch();
    r.error = QStringLiteral("The GPU test needs OpenGL 3.3, which isn't available here.");
    QOpenGLContext context;
    context.setFormat(surface.requestedFormat());
    if (!surface.isValid() || !context.create() || !context.makeCurrent(&surface)) return r;
    {
        // These own GPU memory, so they must go before the context does.
        QOpenGLShaderProgram program;
        QOpenGLVertexArrayObject vertices;
        const bool ready = program.addShaderFromSourceCode(QOpenGLShader::Vertex, kVertex) &&
                           program.addShaderFromSourceCode(QOpenGLShader::Fragment, kFragment) && program.link() && vertices.create();
        if (ready) {
            QOpenGLFunctions& gl = *context.functions();
            QOpenGLFramebufferObject target(kWidth, kHeight);
            target.bind();
            vertices.bind();
            program.bind();
            gl.glViewport(0, 0, kWidth, kHeight);
            r.target = QString::fromLatin1(reinterpret_cast<const char*>(gl.glGetString(GL_RENDERER)));
            r.metrics.push_back({QStringLiteral("Fractal at 1080p"), QStringLiteral("frames/s"), DrawFrames(gl, program, control, seconds)});
            r.error = control.cancel ? QStringLiteral("Stopped.") : QString();
        }
    }
    context.doneCurrent();
    return r;
}

}  // namespace tw
