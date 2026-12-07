#include "EngineUniforms.h"

#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>

namespace WallpaperEngine::Render::Objects::Effects::EngineUniforms {
glm::mat4 textureProjection (const glm::mat4& screenMvp, const glm::vec4& rect, const float z) {
    const glm::vec3 center { (rect.x + rect.z) * 0.5f, (rect.y + rect.w) * 0.5f, z };
    const glm::vec3 halfExtent { (rect.z - rect.x) * 0.5f, (rect.w - rect.y) * 0.5f, 1.0f };
    const glm::mat4 quadToScene = glm::scale (glm::translate (glm::mat4 (1.0f), center), halfExtent);
    const glm::mat4 flip = glm::scale (glm::mat4 (1.0f), { 1.0f, -1.0f, 1.0f });

    return flip * screenMvp * quadToScene;
}

std::optional<glm::mat4> planeInverse (const glm::mat4& quadToClip) {
    // the quad's x, y and w; its z is 0 on the plane, so the matrix's z column never contributes
    constexpr int axes[3] = { 0, 1, 3 };
    glm::mat3 plane;

    for (int c = 0; c < 3; c++) {
	for (int r = 0; r < 3; r++) {
	    plane[c][r] = quadToClip[axes[c]][axes[r]];
	}
    }

    const float determinant = glm::determinant (plane);

    if (!std::isfinite (determinant) || determinant == 0.0f) {
	return std::nullopt;
    }

    const glm::mat3 inverse = glm::inverse (plane);
    glm::mat4 result (0.0f);

    for (int c = 0; c < 3; c++) {
	for (int r = 0; r < 3; r++) {
	    if (!std::isfinite (inverse[c][r])) {
		return std::nullopt;
	    }

	    result[axes[c]][axes[r]] = inverse[c][r];
	}
    }

    result[2][2] = 1.0f;
    return result;
}

glm::mat4 effectQuadToScene (const glm::vec4& rect, const float z) {
    const glm::vec3 center { (rect.x + rect.z) * 0.5f, (rect.y + rect.w) * 0.5f, z };
    const glm::vec3 halfExtent { (rect.z - rect.x) * 0.5f, (rect.y - rect.w) * 0.5f, 1.0f };

    return glm::scale (glm::translate (glm::mat4 (1.0f), center), halfExtent);
}

glm::vec4 pointerState (const bool down, const bool wasDown) {
    const float held = down ? 1.0f : 0.0f;
    return { held, held, down && !wasDown ? 1.0f : 0.0f, 0.0f };
}
} // namespace WallpaperEngine::Render::Objects::Effects::EngineUniforms
