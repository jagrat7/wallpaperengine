#pragma once

#include "WallpaperEngine/Application/ApplicationContext.h"
#include "WallpaperEngine/Application/WallpaperApplication.h"
#include "WallpaperEngine/Input/Drivers/HeadlessMouseInput.h"
#include "WallpaperEngine/Render/Drivers/VideoDriver.h"

#include <EGL/egl.h>
#include <GL/glew.h>
#include <chrono>
#include <cstdint>
#include <vector>

namespace WallpaperEngine::Render::Drivers {
using namespace WallpaperEngine::Application;

/**
 * Renders without a window or a display server: an EGL pbuffer the size of --window stands in
 * for the window's back buffer. Nothing is ever presented, so no frame waits on a compositor.
 *
 * With --frame-stream each rendered frame is also written to a file or pipe as a 16-byte header
 * (the ASCII magic "LWEF", then width, height and frame number as little-endian uint32) and the
 * RGBA pixels, top row first. A frame is read back into a pixel buffer without waiting for the
 * GPU and handed to the reader at the start of the next pass, once the GPU is done with it. A
 * frame is only collected once the one before it is fully written, so a reader that stops
 * reading pauses rendering; a reader that closes the pipe stops the engine.
 *
 * Two environment variables help measure it: LWE_FIXEDSTEP=<seconds> makes the clock advance by
 * exactly that much per frame, so two runs draw the same frames, and LWE_FRAMETIMING prints how
 * long each frame spent waiting for the reader, drawing, on the GPU, reading back and writing
 */
class HeadlessOpenGLDriver final : public VideoDriver {
public:
    HeadlessOpenGLDriver (ApplicationContext& context, WallpaperApplication& app);
    ~HeadlessOpenGLDriver () override;

    [[nodiscard]] Output::Output& getOutput () override;
    [[nodiscard]] float getRenderTime () const override;
    bool closeRequested () override;
    void resizeWindow (glm::ivec2 size) override;
    void resizeWindow (glm::ivec4 sizeandpos) override;
    void showWindow () override;
    void hideWindow () override;
    [[nodiscard]] glm::ivec2 getFramebufferSize () const override;
    [[nodiscard]] uint32_t getFrameCounter () const override;
    [[nodiscard]] uint32_t getPassCounter () const override;
    void dispatchEventQueue () override;
    [[nodiscard]] void* getProcAddress (const char* name) const override;

private:
    void initEGL ();
    void openFrameStream ();
    /** Starts copying the frame just drawn into the pixel buffer; the GPU finishes it later */
    void readBackFrame ();
    /**
     * Moves the frame waiting in the pixel buffer into the stream buffer, header first.
     * @return If there was one
     */
    bool collectFrame ();
    /**
     * Writes what is left of the current frame, waiting up to timeoutMs whenever the reader is
     * behind. @return If the whole frame has been written
     */
    bool flushFrame (int timeoutMs);
    /** Prints one LWE-FRAMETIME line with the GPU time of the frame two frames back, if ready */
    void logFrameTiming (double wait, double draw, double readback, double write);

    ApplicationContext& m_context;
    Input::Drivers::HeadlessMouseInput m_mouseInput;
    Output::Output* m_output = nullptr;
    glm::ivec2 m_size;
    EGLDisplay m_display = EGL_NO_DISPLAY;
    EGLContext m_eglContext = EGL_NO_CONTEXT;
    EGLSurface m_surface = EGL_NO_SURFACE;
    std::chrono::steady_clock::time_point m_startTime;
    std::chrono::steady_clock::time_point m_frameDone;
    uint32_t m_frameCounter = 0;
    uint32_t m_passCounter = 0;
    int m_streamFd = -1;
    bool m_streamClosed = false;
    std::vector<uint8_t> m_frame;
    size_t m_frameWritten = 0;
    GLuint m_pixelBuffer = 0;
    bool m_frameReadBack = false;
    uint32_t m_readBackNumber = 0;
    float m_fixedStep = 0.0f;
    bool m_timing = false;
    GLuint m_timerQueries[2] = { 0, 0 };
};
} // namespace WallpaperEngine::Render::Drivers
