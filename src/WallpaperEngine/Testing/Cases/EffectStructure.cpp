#include <catch2/catch_test_macros.hpp>

#include "WallpaperEngine/Data/Model/Effect.h"
#include "WallpaperEngine/Data/Model/Material.h"
#include "WallpaperEngine/Data/Model/Project.h"
#include "WallpaperEngine/Data/Model/Wallpaper.h"
#include "WallpaperEngine/Data/Parsers/EffectParser.h"
#include "WallpaperEngine/Render/FBOProvider.h"

using WallpaperEngine::Data::JSON::JSON;
using WallpaperEngine::Data::Model::Command_Copy;
using WallpaperEngine::Data::Model::Command_Swap;
using WallpaperEngine::Data::Model::Project;
using WallpaperEngine::Data::Parsers::EffectParser;
using WallpaperEngine::Render::FBOProvider;
using namespace WallpaperEngine::Data::Assets;

namespace {
const Project& emptyProject () {
    static const Project project {};
    return project;
}
} // namespace

TEST_CASE ("Effect command passes keep copy and swap apart") {
    const JSON effect = {
	{ "passes",
	  {
	      { { "command", "copy" }, { "source", "_rt_A" }, { "target", "_rt_B" } },
	      { { "command", "swap" }, { "source", "_rt_A" }, { "target", "_rt_B" } },
	  } },
    };

    const auto parsed = EffectParser::parse (effect, emptyProject ());

    REQUIRE (parsed->passes.size () == 2);
    CHECK (parsed->passes[0]->command == Command_Copy);
    CHECK (parsed->passes[1]->command == Command_Swap);
    CHECK (parsed->passes[1]->source == "_rt_A");
    CHECK (parsed->passes[1]->target == "_rt_B");
}

TEST_CASE ("Effect passes with an unknown command have no command") {
    const JSON effect = {
	{ "passes", { { { "command", "blit" }, { "source", "_rt_A" }, { "target", "_rt_B" } } } },
    };

    const auto parsed = EffectParser::parse (effect, emptyProject ());

    REQUIRE (parsed->passes.size () == 1);
    CHECK_FALSE (parsed->passes[0]->command.has_value ());
}

TEST_CASE ("Effect FBO formats map to the texture format Wallpaper Engine picks") {
    CHECK (FBOProvider::resolveFormat ("rgba8888", false) == TextureFormat_ARGB8888);
    CHECK (FBOProvider::resolveFormat ("r8", false) == TextureFormat_R8);
    CHECK (FBOProvider::resolveFormat ("rg88", false) == TextureFormat_RG88);
    CHECK (FBOProvider::resolveFormat ("r16f", false) == TextureFormat_R16f);
    CHECK (FBOProvider::resolveFormat ("rg1616f", false) == TextureFormat_RG1616f);
    CHECK (FBOProvider::resolveFormat ("rgba16161616f", false) == TextureFormat_RGBA16161616f);
    CHECK (FBOProvider::resolveFormat ("rgba1010102", false) == TextureFormat_RGBa1010102);
    CHECK (FBOProvider::resolveFormat ("not-a-format", true) == TextureFormat_ARGB8888);
    CHECK (FBOProvider::resolveFormat ("dxt5", false) == TextureFormat_ARGB8888);
}

TEST_CASE ("Backbuffer FBO formats follow the scene's HDR backbuffer") {
    CHECK (FBOProvider::resolveFormat ("rgba_backbuffer", false) == TextureFormat_ARGB8888);
    CHECK (FBOProvider::resolveFormat ("rgba_backbuffer", true) == TextureFormat_RGBA16161616f);
    CHECK (FBOProvider::resolveFormat ("rgb_backbuffer", false) == TextureFormat_RGB888);
    CHECK (FBOProvider::resolveFormat ("rgb_backbuffer", true) == TextureFormat_RGB161616f);
}
