#include <cmath>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <glm/geometric.hpp>

#include "WallpaperEngine/Render/Camera.h"

using Catch::Matchers::WithinAbs;
using WallpaperEngine::Render::cameraShakeOffset;

namespace {
constexpr float kEps = 1e-4f;
}

TEST_CASE ("ortho shake pans by amplitude percent of the canvas height on a 1.333 Lissajous", "[camera]") {
    // Wallpaper Engine's defaults: speed 3, amplitude 0.5, roughness 1, on a 1080-high canvas
    const float time = 0.7f;
    const float t = 9.0f * time;
    const glm::vec3 offset = cameraShakeOffset (time, 3.0f, 0.5f, 1.0f, true, 1080.0f);
    CHECK_THAT (offset.x, WithinAbs (std::cos (t) * 5.4f, kEps));
    CHECK_THAT (offset.y, WithinAbs (std::sin (t * 1.333f) * 5.4f, kEps));
    CHECK (offset.z == 0.0f);
}

TEST_CASE ("perspective shake moves in world units on all three axes", "[camera]") {
    const glm::vec3 offset = cameraShakeOffset (2.0f, 1.0f, 1.0f, 1.0f, false, 1080.0f);
    CHECK_THAT (offset.x, WithinAbs (std::cos (2.0f) * 0.1f, kEps));
    CHECK_THAT (offset.y, WithinAbs (std::sin (2.0f * 1.333f) * 0.1f, kEps));
    CHECK_THAT (offset.z, WithinAbs (std::sin (2.0f) * 0.1f, kEps));
}

TEST_CASE ("roughness raises the offset length to roughness cubed, keeping its direction", "[camera]") {
    const glm::vec3 smooth = cameraShakeOffset (0.4f, 1.0f, 1.0f, 1.0f, false, 0.0f);
    const glm::vec3 rough = cameraShakeOffset (0.4f, 1.0f, 1.0f, 0.5f, false, 0.0f);
    const float length = glm::length (smooth) / 0.1f;
    CHECK_THAT (glm::length (rough), WithinAbs (std::pow (length, 0.125f) * 0.1f, kEps));
    CHECK_THAT (glm::dot (glm::normalize (rough), glm::normalize (smooth)), WithinAbs (1.0f, kEps));

    // roughness 0 is below Wallpaper Engine's 0.001 cutoff and leaves the length alone
    const glm::vec3 none = cameraShakeOffset (0.4f, 1.0f, 1.0f, 0.0f, false, 0.0f);
    CHECK_THAT (glm::length (none - smooth), WithinAbs (0.0f, kEps));
}

TEST_CASE ("zero amplitude holds the camera still; time zero starts at the full x offset", "[camera]") {
    CHECK (cameraShakeOffset (3.0f, 3.0f, 0.0f, 1.0f, true, 1080.0f) == glm::vec3 (0.0f));
    const glm::vec3 start = cameraShakeOffset (0.0f, 3.0f, 0.5f, 1.0f, true, 1080.0f);
    CHECK_THAT (start.x, WithinAbs (5.4f, kEps));
    CHECK_THAT (start.y, WithinAbs (0.0f, kEps));
}
