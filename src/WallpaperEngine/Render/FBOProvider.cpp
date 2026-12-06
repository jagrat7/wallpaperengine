#include "FBOProvider.h"

#include "WallpaperEngine/Logging/Log.h"
#include <algorithm>
#include <cmath>
#include <glm/common.hpp>
#include <cstdlib>

using namespace WallpaperEngine::Render;
using namespace WallpaperEngine::Data::Model;

namespace {
uint32_t bytesPerTexel (const TextureFormat format) {
    // what CFBO actually allocates: three-channel formats are stored with an alpha channel
    switch (format) {
	case TextureFormat_RGBA16161616f:
	case TextureFormat_RGB161616f:
	    return 8;
	case TextureFormat_RG1616f:
	    return 4;
	case TextureFormat_RGBa1010102:
	    return 4;
	case TextureFormat_RG88:
	case TextureFormat_RGB565:
	case TextureFormat_R16f:
	    return 2;
	case TextureFormat_R8:
	    return 1;
	default:
	    return 4;
    }
}

void logAllocation (const std::string& name, const TextureFormat format, const float w, const float h) {
    static const bool enabled = getenv ("LWE_FBOALLOC") != nullptr;

    if (!enabled) {
	return;
    }

    static uint64_t runningTotal = 0;
    const auto bytes = static_cast<uint64_t> (w) * static_cast<uint64_t> (h) * bytesPerTexel (format);
    runningTotal += bytes;

    sLog.out (
	"LWE-FBOALLOC ", name, " ", static_cast<int> (w), "x", static_cast<int> (h), " fmt=", static_cast<int> (format),
	" bpt=", bytesPerTexel (format), " bytes=", bytes, " (", bytes / (1024 * 1024),
	" MiB) runningTotal=", runningTotal / (1024 * 1024), " MiB"
    );
}
} // namespace

FBOProvider::FBOProvider (const FBOProvider* parent) : m_parent (parent) { }

TextureFormat FBOProvider::resolveFormat (const std::string& format, const bool hdrBackbuffer) {
    if (format == "rgba_backbuffer") {
	return hdrBackbuffer ? TextureFormat_RGBA16161616f : TextureFormat_ARGB8888;
    }
    if (format == "rgb_backbuffer") {
	return hdrBackbuffer ? TextureFormat_RGB161616f : TextureFormat_RGB888;
    }

    // the remaining entries of Wallpaper Engine's table (rgba16161616, rgb161616, their S variants and
    // rgba8888s) are unsigned or signed normalized formats this renderer has no enum for: they keep the
    // nearest float format so no precision or sign is lost. Block compressed formats can't be drawn to.
    static const std::map<std::string, TextureFormat> formats = {
	{ "rgba8888", TextureFormat_ARGB8888 },
	{ "rgb888", TextureFormat_RGB888 },
	{ "rg88", TextureFormat_RG88 },
	{ "r8", TextureFormat_R8 },
	{ "rgb565", TextureFormat_RGB565 },
	{ "rgba16161616f", TextureFormat_RGBA16161616f },
	{ "rgb161616f", TextureFormat_RGB161616f },
	{ "rg1616f", TextureFormat_RG1616f },
	{ "r16f", TextureFormat_R16f },
	{ "rgba1010102", TextureFormat_RGBa1010102 },
	{ "rgba16161616", TextureFormat_RGBA16161616f },
	{ "rgb161616", TextureFormat_RGB161616f },
	{ "rgba16161616S", TextureFormat_RGBA16161616f },
	{ "rgb161616S", TextureFormat_RGB161616f },
	{ "rgba8888s", TextureFormat_RGBA16161616f },
    };

    // unknown strings, and the block compressed ones, fall back to rgba8888 like Wallpaper Engine's lookup
    const auto it = formats.find (format);
    return it == formats.end () ? TextureFormat_ARGB8888 : it->second;
}

glm::vec2 FBOProvider::resolveSize (const FBO& base, const glm::vec2 layerSize) {
    if (base.size.has_value ()) {
	return glm::vec2 (*base.size);
    }

    glm::vec2 size = layerSize;

    if (base.fit.has_value ()) {
	const auto width = std::trunc (std::max (layerSize.x, 1.0f));
	const auto height = std::trunc (std::max (layerSize.y, 1.0f));
	const auto fit = static_cast<float> (*base.fit);

	if (width < height) {
	    size.y = std::min (fit, height);
	    size.x = std::trunc (width / height * size.y);
	} else {
	    size.x = std::min (fit, width);
	    size.y = std::trunc (height / width * size.x);
	}
    }

    // a thin or empty layer still gets a 1px target, as GL can't attach a zero-sized texture
    return glm::max (size / base.scale, glm::vec2 (1.0f));
}

std::shared_ptr<CFBO>
FBOProvider::create (const FBO& base, uint32_t flags, const glm::vec2 size, const bool hdrBackbuffer) {
    const glm::vec2 fboSize = resolveSize (base, size);
    const TextureFormat format = resolveFormat (base.format, hdrBackbuffer);

    if (base.repeat) {
	flags &= ~(TextureFlags_ClampUVs | TextureFlags_ClampUVsBorder);
    }

    logAllocation (base.name, format, fboSize.x, fboSize.y);

    return this->m_fbos[base.name] = std::make_shared<CFBO> (
	       base.name, format, flags, base.scale, fboSize.x, fboSize.y, fboSize.x, fboSize.y
	   );
}

std::shared_ptr<CFBO> FBOProvider::create (
    const std::string& name, TextureFormat format, uint32_t flags, float scale, glm::vec2 realSize,
    glm::vec2 textureSize
) {
    logAllocation (name, format, realSize.x, realSize.y);

    return this->m_fbos[name]
	= std::make_shared<CFBO> (name, format, flags, scale, realSize.x, realSize.y, textureSize.x, textureSize.y);
}

namespace {
bool fboTraceEnabled () {
    static const bool enabled = getenv ("LWE_FBOTRACE") != nullptr;
    return enabled;
}
} // namespace

std::shared_ptr<CFBO> FBOProvider::alias (const std::string& newName, const std::string& original) {
    if (fboTraceEnabled ()) {
	const auto& target = this->m_fbos[original];
	sLog.out ("LWE-FBOTRACE alias ", newName, " -> ", original, " tex=", target ? target->getTextureID (0) : 0);
    }
    return this->m_fbos[newName] = this->m_fbos[original];
}

std::shared_ptr<CFBO> FBOProvider::alias (const std::string& newName, const std::shared_ptr<CFBO>& original) {
    if (fboTraceEnabled ()) {
	sLog.out (
	    "LWE-FBOTRACE alias ", newName, " -> ", original ? original->getName () : "<null>",
	    " tex=", original ? original->getTextureID (0) : 0
	);
    }
    return this->m_fbos[newName] = original;
}

std::shared_ptr<CFBO> FBOProvider::find (const std::string& name) const {
    if (const auto it = this->m_fbos.find (name); it != this->m_fbos.end ()) {
	return it->second;
    }

    if (this->m_parent == nullptr) {
	return nullptr;
    }

    return this->m_parent->find (name);
}