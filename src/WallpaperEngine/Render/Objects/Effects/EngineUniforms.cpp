#include "EngineUniforms.h"

#include <glm/gtc/matrix_transform.hpp>

namespace WallpaperEngine::Render::Objects::Effects::EngineUniforms {
glm::mat4 textureProjection (const glm::mat4& screenMvp, const glm::vec4& rect, const float z) {
    const glm::vec3 center { (rect.x + rect.z) * 0.5f, (rect.y + rect.w) * 0.5f, z };
    const glm::vec3 halfExtent { (rect.z - rect.x) * 0.5f, (rect.w - rect.y) * 0.5f, 1.0f };
    const glm::mat4 quadToScene = glm::scale (glm::translate (glm::mat4 (1.0f), center), halfExtent);
    const glm::mat4 flip = glm::scale (glm::mat4 (1.0f), { 1.0f, -1.0f, 1.0f });

    return flip * screenMvp * quadToScene;
}

glm::mat4 effectQuadToScene (const glm::vec4& rect) {
    const glm::vec3 center { (rect.x + rect.z) * 0.5f, (rect.y + rect.w) * 0.5f, 0.0f };
    const glm::vec3 halfExtent { (rect.z - rect.x) * 0.5f, (rect.y - rect.w) * 0.5f, 1.0f };

    return glm::scale (glm::translate (glm::mat4 (1.0f), center), halfExtent);
}

glm::vec4 pointerState (const bool down, const bool wasDown) {
    const float held = down ? 1.0f : 0.0f;
    return { held, held, down && !wasDown ? 1.0f : 0.0f, 0.0f };
}
} // namespace WallpaperEngine::Render::Objects::Effects::EngineUniforms
