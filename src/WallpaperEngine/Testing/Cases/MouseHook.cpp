#include <catch2/catch_test_macros.hpp>

#include "WallpaperEngine/Render/Wallpapers/CScene.h"

using WallpaperEngine::Render::Wallpapers::parseClickFrames;

TEST_CASE ("LWE_MOUSE_CLICK reads a frame or a range of frames from 1", "[mouse]") {
    CHECK (parseClickFrames ("12") == glm::ivec2 { 12, 12 });
    CHECK (parseClickFrames ("3-40") == glm::ivec2 { 3, 40 });
    CHECK (parseClickFrames ("1-1") == glm::ivec2 { 1, 1 });
    CHECK (parseClickFrames (nullptr) == glm::ivec2 { 0, 0 });
    CHECK (parseClickFrames ("") == glm::ivec2 { 0, 0 });
    CHECK (parseClickFrames ("0") == glm::ivec2 { 0, 0 });
    CHECK (parseClickFrames ("-4") == glm::ivec2 { 0, 0 });
    CHECK (parseClickFrames ("9-3") == glm::ivec2 { 0, 0 });
    CHECK (parseClickFrames ("3-") == glm::ivec2 { 0, 0 });
    CHECK (parseClickFrames ("3-9x") == glm::ivec2 { 0, 0 });
    CHECK (parseClickFrames ("soon") == glm::ivec2 { 0, 0 });
}

TEST_CASE ("LWE_MOUSE_POS reads x,y in the drivers' y-down convention and clamps to the viewport", "[mouse]") {
    using WallpaperEngine::Render::Wallpapers::parseMousePin;
    // the same value a driver's normalized () gives for a pointer a quarter from the left, near the top
    CHECK (parseMousePin ("0.25,0.1") == glm::dvec2 { 0.25, 0.1 });
    CHECK (parseMousePin ("1.5,-0.5") == glm::dvec2 { 1.0, 0.0 });
    CHECK_FALSE (parseMousePin (nullptr).has_value ());
    CHECK_FALSE (parseMousePin ("").has_value ());
    CHECK_FALSE (parseMousePin ("0.5").has_value ());
    CHECK_FALSE (parseMousePin ("0.5,0.5,0.5").has_value ());
    CHECK_FALSE (parseMousePin ("centre").has_value ());
}
