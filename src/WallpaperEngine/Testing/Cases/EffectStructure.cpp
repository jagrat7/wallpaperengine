#include <catch2/catch_test_macros.hpp>

#include "WallpaperEngine/Data/Model/Effect.h"
#include "WallpaperEngine/Data/Model/Material.h"
#include "WallpaperEngine/Data/Model/Project.h"
#include "WallpaperEngine/Data/Model/Wallpaper.h"
#include "WallpaperEngine/Data/Parsers/EffectParser.h"

using WallpaperEngine::Data::JSON::JSON;
using WallpaperEngine::Data::Model::Command_Copy;
using WallpaperEngine::Data::Model::Command_Swap;
using WallpaperEngine::Data::Model::Project;
using WallpaperEngine::Data::Parsers::EffectParser;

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
