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
