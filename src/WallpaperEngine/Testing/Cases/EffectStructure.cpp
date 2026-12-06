#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "WallpaperEngine/Data/Model/Effect.h"
#include "WallpaperEngine/Data/Model/Material.h"
#include "WallpaperEngine/Data/Model/Project.h"
#include "WallpaperEngine/Data/Model/UserSetting.h"
#include "WallpaperEngine/Data/Model/Wallpaper.h"
#include "WallpaperEngine/Data/Parsers/EffectParser.h"
#include "WallpaperEngine/Data/Parsers/ShaderConstantParser.h"
#include "WallpaperEngine/Render/FBOProvider.h"

using WallpaperEngine::Data::JSON::JSON;
using WallpaperEngine::Data::Model::AnimationMode;
using WallpaperEngine::Data::Model::Command_Copy;
using WallpaperEngine::Data::Model::Command_Swap;
using WallpaperEngine::Data::Model::ComboMap;
using WallpaperEngine::Data::Model::conditionsMet;
using WallpaperEngine::Data::Model::EffectCondition;
using WallpaperEngine::Data::Model::Project;
using WallpaperEngine::Data::Parsers::EffectParser;
using WallpaperEngine::Data::Parsers::ShaderConstantParser;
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

TEST_CASE ("Effect FBO fit caps the longer side and keeps the aspect ratio") {
    const JSON effect = {
	{ "passes", JSON::array () },
	{ "fbos",
	  {
	      { { "name", "_rt_Fit" }, { "fit", 512 }, { "format", "rgba8888" } },
	      { { "name", "_rt_TooLarge" }, { "fit", 8192 } },
	  } },
    };

    const auto parsed = EffectParser::parse (effect, emptyProject ());

    REQUIRE (parsed->fbos.size () == 2);
    REQUIRE (parsed->fbos[0]->fit == 512u);
    CHECK_FALSE (parsed->fbos[1]->fit.has_value ());

    const auto& fit = *parsed->fbos[0];
    CHECK (FBOProvider::resolveSize (fit, { 1920.0f, 1080.0f }) == glm::vec2 (512.0f, 288.0f));
    CHECK (FBOProvider::resolveSize (fit, { 1080.0f, 1920.0f }) == glm::vec2 (288.0f, 512.0f));
    CHECK (FBOProvider::resolveSize (fit, { 1000.0f, 333.0f }) == glm::vec2 (512.0f, 170.0f));
    // smaller layers are not enlarged
    CHECK (FBOProvider::resolveSize (fit, { 300.0f, 200.0f }) == glm::vec2 (300.0f, 200.0f));
    CHECK (FBOProvider::resolveSize (*parsed->fbos[1], { 1920.0f, 1080.0f }) == glm::vec2 (1920.0f, 1080.0f));
    // thin and empty layers still get a drawable target instead of a zero or NaN size
    CHECK (FBOProvider::resolveSize (fit, { 1920.0f, 2.0f }) == glm::vec2 (512.0f, 1.0f));
    CHECK (FBOProvider::resolveSize (fit, { 0.0f, 0.0f }) == glm::vec2 (1.0f, 1.0f));
    CHECK (FBOProvider::resolveSize (*parsed->fbos[1], { 0.0f, 0.0f }) == glm::vec2 (1.0f, 1.0f));
}

TEST_CASE ("Effect FBO scale divides the layer size and fixed sizes win") {
    const JSON effect = {
	{ "passes", JSON::array () },
	{ "fbos",
	  {
	      { { "name", "_rt_Half" }, { "scale", 2 } },
	      { { "name", "_rt_Fixed" }, { "width", 256 }, { "height", 128 }, { "scale", 2 } },
	  } },
    };

    const auto parsed = EffectParser::parse (effect, emptyProject ());

    REQUIRE (parsed->fbos.size () == 2);
    CHECK (FBOProvider::resolveSize (*parsed->fbos[0], { 1920.0f, 1080.0f }) == glm::vec2 (960.0f, 540.0f));
    CHECK (FBOProvider::resolveSize (*parsed->fbos[1], { 1920.0f, 1080.0f }) == glm::vec2 (256.0f, 128.0f));
}

TEST_CASE ("Effect conditions on passes, binds and FBOs are parsed") {
    const JSON effect = {
	{ "passes",
	  {
	      { { "command", "copy" },
		{ "source", "_rt_A" },
		{ "target", "_rt_B" },
		{ "conditions", { { { "LIGHTING", 1 } } } },
		{ "bind",
		  {
		      { { "name", "previous" }, { "index", 0 } },
		      { { "name", "_rt_A" }, { "index", 2 }, { "conditions", { { { "RENDERING", 3 } } } } },
		  } } },
	  } },
	{ "fbos",
	  {
	      { { "name", "_rt_A" },
		{ "conditions", { { { "QUALITY", { { "value", 2 }, { "op", "ge" } } } }, { { "LIGHTING", 1 } } } } },
	  } },
    };

    const auto parsed = EffectParser::parse (effect, emptyProject ());

    REQUIRE (parsed->passes.size () == 1);
    const auto& pass = *parsed->passes[0];
    REQUIRE (pass.conditions.size () == 1);
    CHECK (pass.conditions[0].combo == "LIGHTING");
    CHECK (pass.conditions[0].value == 1);
    CHECK (pass.conditions[0].comparison == EffectCondition::Equal);
    CHECK (pass.binds.size () == 2);
    REQUIRE (pass.bindConditions.size () == 1);
    CHECK (pass.bindConditions.at (2).at (0).combo == "RENDERING");

    REQUIRE (parsed->fbos.size () == 1);
    const auto& fbo = *parsed->fbos[0];
    REQUIRE (fbo.conditions.size () == 2);
    CHECK (fbo.conditions[0].combo == "QUALITY");
    CHECK (fbo.conditions[0].value == 2);
    CHECK (fbo.conditions[0].comparison == EffectCondition::GreaterEqual);
}

TEST_CASE ("Effect conditions hold only when every combo test passes") {
    const std::vector<EffectCondition> lighting = { { .combo = "LIGHTING", .value = 1, .comparison = EffectCondition::Equal } };

    CHECK (conditionsMet ({}, {}));
    CHECK (conditionsMet (lighting, ComboMap { { "LIGHTING", 1 } }));
    CHECK_FALSE (conditionsMet (lighting, ComboMap { { "LIGHTING", 0 } }));
    // a combo the instance doesn't set reads as 0
    CHECK_FALSE (conditionsMet (lighting, ComboMap {}));
    CHECK (conditionsMet ({ { .combo = "RENDERING", .value = 0, .comparison = EffectCondition::Equal } }, {}));

    const std::vector<EffectCondition> both = {
	{ .combo = "LIGHTING", .value = 1, .comparison = EffectCondition::Equal },
	{ .combo = "RENDERING", .value = 2, .comparison = EffectCondition::Greater },
    };
    CHECK (conditionsMet (both, ComboMap { { "LIGHTING", 1 }, { "RENDERING", 3 } }));
    CHECK_FALSE (conditionsMet (both, ComboMap { { "LIGHTING", 1 }, { "RENDERING", 2 } }));
}

TEST_CASE ("Effect condition operators compare the combo against the value") {
    const auto test = [] (const EffectCondition::Comparison comparison, const int combo) {
	return conditionsMet ({ { .combo = "Q", .value = 2, .comparison = comparison } }, ComboMap { { "Q", combo } });
    };

    CHECK (test (EffectCondition::Greater, 3));
    CHECK_FALSE (test (EffectCondition::Greater, 2));
    CHECK (test (EffectCondition::GreaterEqual, 2));
    CHECK_FALSE (test (EffectCondition::GreaterEqual, 1));
    CHECK (test (EffectCondition::Less, 1));
    CHECK_FALSE (test (EffectCondition::Less, 2));
    CHECK (test (EffectCondition::LessEqual, 2));
    CHECK_FALSE (test (EffectCondition::LessEqual, 3));
}

TEST_CASE ("Effect property keyframes keep their timeline") {
    // Blend Gradient's test scene: multiply goes 1 -> 0 over 30 frames at 15 fps, mirrored
    const auto keyframe = [] (const int frame, const int value) {
	return JSON {
	    { "frame", frame },
	    { "value", value },
	    { "back", { { "enabled", true }, { "x", -1 }, { "y", 0 } } },
	    { "front", { { "enabled", true }, { "x", 1 }, { "y", 0 } } },
	};
    };
    const JSON constants = {
	{ "multiply",
	  { { "value", 1 },
	    { "animation",
	      { { "c0", { keyframe (0, 1), keyframe (30, 0) } },
		{ "options", { { "fps", 15 }, { "length", 30 }, { "mode", "mirror" } } } } } } },
    };

    const auto parsed = ShaderConstantParser::parse (constants, emptyProject ());

    REQUIRE (parsed.contains ("multiply"));
    const auto& animation = parsed.at ("multiply")->value->getAnimation ();
    REQUIRE (animation.has_value ());
    CHECK (animation->mode == AnimationMode::Mirror);
    CHECK (animation->durationSeconds () == Catch::Approx (2.0));
    CHECK (animation->evaluate (0.0).x == Catch::Approx (1.0f));
    CHECK (animation->evaluate (1.0).x == Catch::Approx (0.5f).margin (0.01));
    CHECK (animation->evaluate (2.0).x == Catch::Approx (0.0f).margin (0.001));
}

TEST_CASE ("Effect functions keep the FBOs their clear action names") {
    const JSON effect = {
	{ "passes", JSON::array () },
	{ "functions",
	  {
	      { "clearVelocity", { { "action", "clear" }, { "fbos", { "_rt_SmokeVelocity1", "_rt_SmokeVelocity2" } } } },
	      { "clearDye", { { "action", "clear" }, { "fbos", { "_rt_SmokeDye1", "_rt_SmokeDye2" } } } },
	      { "unknown", { { "action", "reset" }, { "fbos", { "_rt_SmokeDye1" } } } },
	      { "empty", { { "action", "clear" }, { "fbos", JSON::array () } } },
	  } },
    };

    const auto parsed = EffectParser::parse (effect, emptyProject ());

    REQUIRE (parsed->functions.size () == 2);
    CHECK (parsed->functions[0].name == "clearDye");
    CHECK (parsed->functions[0].fbos == std::vector<std::string> { "_rt_SmokeDye1", "_rt_SmokeDye2" });
    CHECK (parsed->functions[1].name == "clearVelocity");
    CHECK (parsed->functions[1].fbos == std::vector<std::string> { "_rt_SmokeVelocity1", "_rt_SmokeVelocity2" });
}
