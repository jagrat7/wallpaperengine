#include <catch2/catch_test_macros.hpp>

#include "WallpaperEngine/Render/Objects/Effects/EngineUniforms.h"

namespace EngineUniforms = WallpaperEngine::Render::Objects::Effects::EngineUniforms;

TEST_CASE ("only the layer's own material takes the layer alpha as g_UserAlpha", "[uniforms]") {
    // genericimage reads the layer alpha from g_UserAlpha; Opacity's g_UserAlpha is its own Alpha slider
    CHECK (EngineUniforms::userAlphaFromLayer (false));
    CHECK_FALSE (EngineUniforms::userAlphaFromLayer (true));
}
