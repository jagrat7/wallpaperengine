#pragma once

#include <glm/vec2.hpp>

#include "CFBO.h"
#include "WallpaperEngine/Data/Model/Effect.h"

namespace WallpaperEngine::Render {
using namespace WallpaperEngine::Data::Model;

class FBOProvider {
public:
    explicit FBOProvider (const FBOProvider* parent);

    std::shared_ptr<CFBO> create (const FBO& base, uint32_t flags, glm::vec2 size, bool hdrBackbuffer);
    std::shared_ptr<CFBO> create (
	const std::string& name, TextureFormat format, uint32_t flags, float scale, glm::vec2 realSize,
	glm::vec2 textureSize
    );
    std::shared_ptr<CFBO> alias (const std::string& newName, const std::string& original);
    std::shared_ptr<CFBO> alias (const std::string& newName, const std::shared_ptr<CFBO>& original);
    [[nodiscard]] std::shared_ptr<CFBO> find (const std::string& name) const;

    /**
     * The texture format of an effect FBO's "format" string, as Wallpaper Engine maps it (0x1401e1470).
     * "rgba_backbuffer" and "rgb_backbuffer" follow the scene's backbuffer, which is half-float under HDR.
     */
    [[nodiscard]] static TextureFormat resolveFormat (const std::string& format, bool hdrBackbuffer);
    /**
     * The pixel size of an effect FBO on a layer of the given size. "fit" caps the longer side and scales the
     * other one by the same factor, truncating, but never enlarges (0x1401e65d0); "scale" then divides it.
     */
    [[nodiscard]] static glm::vec2 resolveSize (const FBO& base, glm::vec2 layerSize);

private:
    const FBOProvider* m_parent;
    std::map<std::string, std::shared_ptr<CFBO>> m_fbos = {};
};
}
