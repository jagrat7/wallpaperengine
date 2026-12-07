#include "HeadlessOpenGLDriver.h"
#include "WallpaperEngine/Application/WallpaperApplication.h"
#include "WallpaperEngine/Logging/Log.h"
#include "WallpaperEngine/Render/Drivers/Output/HeadlessOutput.h"

#include <EGL/eglext.h>
#include <GL/glew.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <ranges>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

using namespace WallpaperEngine::Render::Drivers;

namespace {
constexpr glm::ivec2 DEFAULT_SIZE = { 1920, 1080 };
constexpr size_t FRAME_HEADER_SIZE = 16;
// how long one pass waits for a slow reader before giving the main loop a turn (signals, API)
constexpr int READER_WAIT_MS = 100;

bool hasExtension (const char* extensions, const char* name) {
    if (extensions == nullptr) {
	return false;
    }

    const std::string list = std::string (" ") + extensions + " ";
    return list.find (std::string (" ") + name + " ") != std::string::npos;
}

/**
 * Picks an EGL display that needs no window system: a GPU through EGL_EXT_platform_device
 * (preferring hardware over Mesa's software device), else Mesa's surfaceless platform, else
 * the default display
 */
EGLDisplay openHeadlessDisplay () {
    const char* clientExtensions = eglQueryString (EGL_NO_DISPLAY, EGL_EXTENSIONS);
    const auto getPlatformDisplay
	= reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC> (eglGetProcAddress ("eglGetPlatformDisplayEXT"));

    const auto tryInitialize = [] (EGLDisplay display) -> bool {
	return display != EGL_NO_DISPLAY && eglInitialize (display, nullptr, nullptr) == EGL_TRUE;
    };

    if (getPlatformDisplay != nullptr && hasExtension (clientExtensions, "EGL_EXT_platform_device")) {
	const auto queryDevices = reinterpret_cast<PFNEGLQUERYDEVICESEXTPROC> (eglGetProcAddress ("eglQueryDevicesEXT"));
	const auto queryDeviceString
	    = reinterpret_cast<PFNEGLQUERYDEVICESTRINGEXTPROC> (eglGetProcAddress ("eglQueryDeviceStringEXT"));
	EGLDeviceEXT devices[16];
	EGLint count = 0;

	if (queryDevices != nullptr && queryDevices (16, devices, &count) == EGL_TRUE) {
	    for (const bool software : { false, true }) {
		for (EGLint i = 0; i < count; i++) {
		    const char* deviceExtensions
			= queryDeviceString != nullptr ? queryDeviceString (devices[i], EGL_EXTENSIONS) : nullptr;

		    if (hasExtension (deviceExtensions, "EGL_MESA_device_software") != software) {
			continue;
		    }

		    if (EGLDisplay display = getPlatformDisplay (EGL_PLATFORM_DEVICE_EXT, devices[i], nullptr);
			tryInitialize (display)) {
			return display;
		    }
		}
	    }
	}
    }

    if (getPlatformDisplay != nullptr && hasExtension (clientExtensions, "EGL_MESA_platform_surfaceless")) {
	if (EGLDisplay display = getPlatformDisplay (EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
	    tryInitialize (display)) {
	    return display;
	}
    }

    if (EGLDisplay display = eglGetDisplay (EGL_DEFAULT_DISPLAY); tryInitialize (display)) {
	return display;
    }

    return EGL_NO_DISPLAY;
}

double secondsSince (const std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double> (std::chrono::steady_clock::now () - start).count ();
}

void writeUint32 (uint8_t* destination, const uint32_t value) {
    destination[0] = value & 0xFF;
    destination[1] = (value >> 8) & 0xFF;
    destination[2] = (value >> 16) & 0xFF;
    destination[3] = (value >> 24) & 0xFF;
}
} // namespace

HeadlessOpenGLDriver::HeadlessOpenGLDriver (ApplicationContext& context, WallpaperApplication& app) :
    VideoDriver (app, m_mouseInput), m_context (context), m_startTime (std::chrono::steady_clock::now ()),
    m_frameDone (m_startTime) {
    const auto& geometry = context.settings.render.window.geometry;
    this->m_size = context.settings.render.mode == ApplicationContext::EXPLICIT_WINDOW && geometry.z > 0
	    && geometry.w > 0
	? glm::ivec2 { geometry.z, geometry.w }
	: DEFAULT_SIZE;

    this->initEGL ();

    glewExperimental = GL_TRUE;
    // a GLX build of GLEW loads its GL entry points and then reports that there is no GLX display
    if (const GLenum result = glewInit (); result != GLEW_OK && result != GLEW_ERROR_NO_GLX_DISPLAY) {
	const char* error = reinterpret_cast<const char*> (glewGetErrorString (result));
	sLog.exception ("Failed to initialize GLEW: ", error != nullptr ? error : "unknown error");
    }

    sLog.out (
	"Rendering off screen at ", this->m_size.x, "x", this->m_size.y, " on ",
	reinterpret_cast<const char*> (glGetString (GL_RENDERER))
    );

    if (const char* step = getenv ("LWE_FIXEDSTEP"); step != nullptr) {
	this->m_fixedStep = std::max (0.0f, strtof (step, nullptr));
	sLog.out ("Advancing the clock by ", this->m_fixedStep, "s per frame");
    }

    if (getenv ("LWE_FRAMETIMING") != nullptr) {
	this->m_timing = true;
	glGenQueries (2, this->m_timerQueries);
    }

    this->m_output = new Output::HeadlessOutput (context, *this, this->m_size);
    this->openFrameStream ();
    if (context.settings.mouse.enabled && this->m_streamFd >= 0) {
	this->m_mouseInput.attach (this->m_streamFd, this->m_size);
    }
}

HeadlessOpenGLDriver::~HeadlessOpenGLDriver () {
    delete this->m_output;

    if (this->m_timing) {
	glDeleteQueries (2, this->m_timerQueries);
    }

    if (this->m_streamFd >= 0) {
	// the last frame drawn is still in the pixel buffer, as it is only collected on the next pass: hand it over
	// before stopping, waiting a moment for the reader like any other frame
	if (!this->m_streamClosed && this->flushFrame (READER_WAIT_MS) && this->collectFrame ()) {
	    this->flushFrame (READER_WAIT_MS);
	}

	close (this->m_streamFd);
    }

    if (this->m_pixelBuffer != 0) {
	glDeleteBuffers (1, &this->m_pixelBuffer);
    }

    if (this->m_display != EGL_NO_DISPLAY) {
	eglMakeCurrent (this->m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);

	if (this->m_surface != EGL_NO_SURFACE) {
	    eglDestroySurface (this->m_display, this->m_surface);
	}

	if (this->m_eglContext != EGL_NO_CONTEXT) {
	    eglDestroyContext (this->m_display, this->m_eglContext);
	}

	eglTerminate (this->m_display);
    }

    eglReleaseThread ();
}

void HeadlessOpenGLDriver::initEGL () {
    this->m_display = openHeadlessDisplay ();

    if (this->m_display == EGL_NO_DISPLAY) {
	sLog.exception ("Cannot find an EGL display to render off screen with");
    }

    if (eglBindAPI (EGL_OPENGL_API) != EGL_TRUE) {
	sLog.exception ("The EGL display cannot create desktop OpenGL contexts");
    }

    // match the window drivers' default framebuffer: 8-bit RGBA with depth and stencil
    const EGLint configAttributes[] = {
	EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
	EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8, EGL_SAMPLES, 0, EGL_NONE,
    };
    EGLConfig config = nullptr;
    EGLint matched = 0;

    if (eglChooseConfig (this->m_display, configAttributes, &config, 1, &matched) != EGL_TRUE || matched == 0) {
	sLog.exception ("The EGL display has no pbuffer configuration for OpenGL");
    }

    const EGLint contextAttributes[] = {
	EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
	EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
#if !NDEBUG
	EGL_CONTEXT_OPENGL_DEBUG, EGL_TRUE,
#endif /* DEBUG */
	EGL_NONE,
    };
    this->m_eglContext = eglCreateContext (this->m_display, config, EGL_NO_CONTEXT, contextAttributes);

    if (this->m_eglContext == EGL_NO_CONTEXT) {
	sLog.exception ("Cannot create an OpenGL 3.3 context off screen, EGL error ", eglGetError ());
    }

    const EGLint surfaceAttributes[] = { EGL_WIDTH, this->m_size.x, EGL_HEIGHT, this->m_size.y, EGL_NONE };
    this->m_surface = eglCreatePbufferSurface (this->m_display, config, surfaceAttributes);

    if (this->m_surface == EGL_NO_SURFACE) {
	sLog.exception (
	    "Cannot create a ", this->m_size.x, "x", this->m_size.y, " off-screen surface, EGL error ", eglGetError ()
	);
    }

    if (eglMakeCurrent (this->m_display, this->m_surface, this->m_surface, this->m_eglContext) != EGL_TRUE) {
	sLog.exception ("Cannot make the off-screen context current, EGL error ", eglGetError ());
    }
}

void HeadlessOpenGLDriver::openFrameStream () {
    const auto& path = this->m_context.settings.render.frameStream;

    // frames nobody reads are not worth reading back: draw them as if there were no stream
    if (path.empty () || path == "/dev/null") {
	return;
    }

    // an inherited descriptor is used as it is: reopening /dev/fd/N fails for sockets, which is
    // what Node and others hand a child for its extra stdio
    if (const std::string text = path.string (); text.starts_with ("/dev/fd/")) {
	const std::string number = text.substr (8);
	char* end = nullptr;
	const long fd = strtol (number.c_str (), &end, 10);

	if (number.empty () || *end != '\0' || fd < 0) {
	    sLog.exception ("Cannot use the frame stream ", path, ": not a file descriptor");
	}

	this->m_streamFd = fcntl (static_cast<int> (fd), F_DUPFD_CLOEXEC, 3);
    } else {
	this->m_streamFd = open (path.c_str (), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    }

    if (this->m_streamFd < 0) {
	sLog.exception ("Cannot open the frame stream ", path, ": ", strerror (errno));
    }

    // non-blocking, so a reader that stops reading never keeps the main loop from signals
    fcntl (this->m_streamFd, F_SETFL, fcntl (this->m_streamFd, F_GETFL) | O_NONBLOCK);

    // a reader that goes away shows up as EPIPE on write, not a signal that kills the engine
    std::signal (SIGPIPE, SIG_IGN);

    const size_t frameSize = FRAME_HEADER_SIZE + static_cast<size_t> (this->m_size.x) * this->m_size.y * 4;
    this->m_frame.resize (frameSize);
    this->m_frameWritten = frameSize;
    glGenBuffers (1, &this->m_pixelBuffer);
    glBindBuffer (GL_PIXEL_PACK_BUFFER, this->m_pixelBuffer);
    glBufferData (GL_PIXEL_PACK_BUFFER, frameSize - FRAME_HEADER_SIZE, nullptr, GL_STREAM_READ);
    glBindBuffer (GL_PIXEL_PACK_BUFFER, 0);
    // a buffer big enough for a whole frame lets it be handed over in one write; best effort,
    // and only one of the two applies (pipe or socket)
    const int bufferSize = static_cast<int> (std::min<size_t> (frameSize, 1 << 20));
    fcntl (this->m_streamFd, F_SETPIPE_SZ, bufferSize);
    setsockopt (this->m_streamFd, SOL_SOCKET, SO_SNDBUF, &bufferSize, sizeof (bufferSize));

    sLog.out ("Streaming frames to ", path);
}

void HeadlessOpenGLDriver::readBackFrame () {
    glBindFramebuffer (GL_READ_FRAMEBUFFER, 0);
    glBindBuffer (GL_PIXEL_PACK_BUFFER, this->m_pixelBuffer);
    glPixelStorei (GL_PACK_ALIGNMENT, 1);
    glReadPixels (0, 0, this->m_size.x, this->m_size.y, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindBuffer (GL_PIXEL_PACK_BUFFER, 0);
    // without a flush the copy may only start once the next frame's commands push it out
    glFlush ();

    this->m_frameReadBack = true;
    this->m_readBackNumber = this->m_frameCounter;
}

bool HeadlessOpenGLDriver::collectFrame () {
    if (!this->m_frameReadBack) {
	return false;
    }

    const int width = this->m_size.x;
    const int height = this->m_size.y;
    const size_t stride = static_cast<size_t> (width) * 4;
    uint8_t* pixels = this->m_frame.data () + FRAME_HEADER_SIZE;

    memcpy (this->m_frame.data (), "LWEF", 4);
    writeUint32 (this->m_frame.data () + 4, width);
    writeUint32 (this->m_frame.data () + 8, height);
    writeUint32 (this->m_frame.data () + 12, this->m_readBackNumber);

    glBindBuffer (GL_PIXEL_PACK_BUFFER, this->m_pixelBuffer);
    const auto* mapped = static_cast<const uint8_t*> (
	glMapBufferRange (GL_PIXEL_PACK_BUFFER, 0, static_cast<GLsizeiptr> (stride * height), GL_MAP_READ_BIT)
    );

    bool read = mapped != nullptr;

    if (read) {
	// OpenGL reads the bottom row first; the stream is top row first
	for (int y = 0; y < height; y++) {
	    memcpy (pixels + y * stride, mapped + (height - y - 1) * stride, stride);
	}

	// GL_FALSE means the buffer's contents were lost while it was mapped, so what was copied can't be trusted
	read = glUnmapBuffer (GL_PIXEL_PACK_BUFFER) == GL_TRUE;
    }

    glBindBuffer (GL_PIXEL_PACK_BUFFER, 0);
    this->m_frameReadBack = false;

    // a frame that couldn't be read is skipped rather than sent with the last frame's pixels under a new number
    if (!read) {
	sLog.error ("Cannot map the frame stream's pixel buffer, GL error ", glGetError ());
	return false;
    }

    this->m_frameWritten = 0;
    return true;
}

bool HeadlessOpenGLDriver::flushFrame (const int timeoutMs) {
    while (this->m_frameWritten < this->m_frame.size ()) {
	const ssize_t written = write (
	    this->m_streamFd, this->m_frame.data () + this->m_frameWritten, this->m_frame.size () - this->m_frameWritten
	);

	if (written > 0) {
	    this->m_frameWritten += written;
	    continue;
	}

	if (written < 0 && errno == EINTR) {
	    continue;
	}

	if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
	    pollfd pending = { .fd = this->m_streamFd, .events = POLLOUT, .revents = 0 };

	    if (poll (&pending, 1, timeoutMs) <= 0) {
		return false;
	    }

	    if ((pending.revents & POLLOUT) != 0) {
		continue;
	    }
	}

	sLog.out ("The frame stream reader went away, stopping");
	this->m_streamClosed = true;
	return false;
    }

    return true;
}

Output::Output& HeadlessOpenGLDriver::getOutput () { return *this->m_output; }

float HeadlessOpenGLDriver::getRenderTime () const {
    if (this->m_fixedStep > 0.0f) {
	return static_cast<float> (this->m_frameCounter) * this->m_fixedStep;
    }

    return static_cast<float> (secondsSince (this->m_startTime));
}

void HeadlessOpenGLDriver::logFrameTiming (
    const double wait, const double draw, const double readback, const double write
) {
    // the query of the frame before last has had a whole frame to finish; reading it never stalls
    const GLuint previous = this->m_timerQueries[(this->m_frameCounter + 1) % 2];
    GLint available = 0;
    GLuint64 gpuNanoseconds = 0;

    if (this->m_frameCounter > 0) {
	glGetQueryObjectiv (previous, GL_QUERY_RESULT_AVAILABLE, &available);

	if (available) {
	    glGetQueryObjectui64v (previous, GL_QUERY_RESULT, &gpuNanoseconds);
	}
    }

    sLog.out (
	"LWE-FRAMETIME frame=", this->m_frameCounter, " wait=", wait * 1000.0, " draw=", draw * 1000.0,
	" readback=", readback * 1000.0, " write=", write * 1000.0,
	" gpu=", available ? static_cast<double> (gpuNanoseconds) / 1e6 : -1.0
    );
}

bool HeadlessOpenGLDriver::closeRequested () { return this->m_streamClosed; }

// the off-screen surface keeps the size it was started with
void HeadlessOpenGLDriver::resizeWindow (glm::ivec2 size) { }

void HeadlessOpenGLDriver::resizeWindow (glm::ivec4 sizeandpos) { }

void HeadlessOpenGLDriver::showWindow () { }

void HeadlessOpenGLDriver::hideWindow () { }

glm::ivec2 HeadlessOpenGLDriver::getFramebufferSize () const { return this->m_size; }

uint32_t HeadlessOpenGLDriver::getFrameCounter () const { return this->m_frameCounter; }

uint32_t HeadlessOpenGLDriver::getPassCounter () const { return this->m_passCounter; }

void HeadlessOpenGLDriver::dispatchEventQueue () {
    this->m_passCounter++;

    // the reader is still busy with the last frame: drawing another would only be thrown away. A fixed clock waits
    // for the reader instead, until a stop is asked for, because the application has already taken this pass's time
    // and skipping the frame would give the next one a zero time step
    if (this->m_streamFd >= 0) {
	bool flushed = this->flushFrame (READER_WAIT_MS);

	while (!flushed && this->m_fixedStep > 0.0f && !this->m_streamClosed && !this->getApp ().stopRequested ()) {
	    flushed = this->flushFrame (READER_WAIT_MS);
	}

	if (!flushed) {
	    return;
	}
    }

    const double minimumTime = 1.0 / static_cast<double> (std::max (1, this->m_context.settings.render.maximumFPS));
    const auto startTime = std::chrono::steady_clock::now ();
    // everything since the last frame was done: the main loop's own work and any wait for the reader
    const double waited = std::chrono::duration<double> (startTime - this->m_frameDone).count ();
    double readback = 0.0;
    double write = 0.0;

    // the frame read back last pass has had the whole pause to reach the pixel buffer, so
    // collecting it now rarely waits on the GPU
    if (this->m_streamFd >= 0 && this->collectFrame ()) {
	readback = secondsSince (startTime);
	this->flushFrame (0);
	write = secondsSince (startTime) - readback;
    }

    // the reader went away while this frame was sent: drawing another is wasted work before the loop stops
    if (this->m_streamClosed) {
	return;
    }

    this->m_mouseInput.readFrame ();
    const auto drawStart = std::chrono::steady_clock::now ();

    if (this->m_timing) {
	glBeginQuery (GL_TIME_ELAPSED, this->m_timerQueries[this->m_frameCounter % 2]);
    }

    glBindFramebuffer (GL_FRAMEBUFFER, 0);
    glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    for (const auto& viewport : this->m_output->getViewports () | std::views::values) {
	this->getApp ().update (viewport);
    }

    if (this->m_timing) {
	glEndQuery (GL_TIME_ELAPSED);
    }

    if (this->m_streamFd >= 0) {
	this->readBackFrame ();
    }

    const double drawn = secondsSince (drawStart);

    if (this->m_streamFd < 0) {
	// nothing presents the frame, so wait for it here to keep the frame pacing honest
	glFinish ();
	readback = secondsSince (drawStart) - drawn;
    }

    if (this->m_timing) {
	this->logFrameTiming (waited, drawn, readback, write);
    }

    this->m_frameCounter++;

    if (const double elapsed = secondsSince (startTime); elapsed < minimumTime) {
	usleep (static_cast<useconds_t> ((minimumTime - elapsed) * 1000000.0));
    }

    this->m_frameDone = std::chrono::steady_clock::now ();
}

void* HeadlessOpenGLDriver::getProcAddress (const char* name) const {
    return reinterpret_cast<void*> (eglGetProcAddress (name));
}
