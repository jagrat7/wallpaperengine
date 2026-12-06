#include "HeadlessOutput.h"
#include "GLFWOutputViewport.h"

#include <ranges>

using namespace WallpaperEngine::Render::Drivers::Output;

HeadlessOutput::HeadlessOutput (ApplicationContext& context, VideoDriver& driver, const glm::ivec2 size) :
    Output (context, driver) {
    this->m_fullWidth = size.x;
    this->m_fullHeight = size.y;
    // the viewport only records the area to draw in; making it current and swapping are no-ops
    this->m_viewports["default"] = new GLFWOutputViewport { { 0, 0, size.x, size.y }, "default" };
}

HeadlessOutput::~HeadlessOutput () {
    for (const auto& viewport : this->m_viewports | std::views::values) {
	delete viewport;
    }
}

void HeadlessOutput::reset () { }

// the pbuffer is read like a window's back buffer, bottom row first
bool HeadlessOutput::renderVFlip () const { return true; }

bool HeadlessOutput::renderMultiple () const { return false; }

bool HeadlessOutput::haveImageBuffer () const { return false; }

void* HeadlessOutput::getImageBuffer () const { return nullptr; }

uint32_t HeadlessOutput::getImageBufferSize () const { return 0; }

void HeadlessOutput::updateRender () const { }
