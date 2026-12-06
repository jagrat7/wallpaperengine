#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "WallpaperEngine/Assets/AssetLocator.h"
#include "WallpaperEngine/Render/Shaders/GLSLContext.h"
#include "WallpaperEngine/Render/Shaders/Shader.h"
#include "nlohmann/json.hpp"

using namespace WallpaperEngine::Assets;
using namespace WallpaperEngine::FileSystem;
using namespace WallpaperEngine::Render::Shaders;

namespace {
// every value the annotation lets a combo take: its options, the blend modes, or off/on
std::set<int> comboValues (const nlohmann::json& annotation) {
    std::set<int> values;

    if (const auto options = annotation.find ("options"); options != annotation.end () && options->is_object ()) {
	for (const auto& value : *options) {
	    if (value.is_number ()) {
		values.insert (value.get<int> ());
	    }
	}
    } else if (annotation.value ("type", "") == "imageblending") {
	for (int mode = 0; mode <= 32; mode++) {
	    values.insert (mode);
	}
    } else if (annotation.value ("type", "") == "audioprocessingoptions") {
	values = { 0, 1, 2 };
    } else {
	values = { 0, 1 };
    }

    if (const auto def = annotation.find ("default"); def != annotation.end () && def->is_number ()) {
	values.insert (def->get<int> ());
    }

    return values;
}

// the [COMBO] lines and the sampler combos a shader source declares, with the values each can take
void collectCombos (const std::string& source, std::map<std::string, std::set<int>>& combos) {
    std::istringstream lines (source);
    std::string line;

    while (std::getline (lines, line)) {
	const auto comment = line.find ("// ");
	const auto brace = line.find ('{', comment == std::string::npos ? 0 : comment);

	if (comment == std::string::npos || brace == std::string::npos) {
	    continue;
	}

	const bool isCombo = line.find ("[COMBO]") != std::string::npos;
	const bool isSampler = line.find ("uniform sampler") != std::string::npos;

	if (!isCombo && !isSampler) {
	    continue;
	}

	const auto annotation = nlohmann::json::parse (line.substr (brace), nullptr, false);

	if (annotation.is_discarded () || !annotation.contains ("combo") || !annotation["combo"].is_string ()) {
	    continue;
	}

	const auto values = isCombo ? comboValues (annotation) : std::set<int> { 0, 1 };
	combos[annotation["combo"].get<std::string> ()].insert (values.begin (), values.end ());
    }
}
} // namespace

// Translates every shader of every built-in effect with each value each of its combos allows, one combo at a time
// over the material's own combos, checks the translated pair parses as GLSL 3.30 again, and lists the variants that
// fail. Needs the Wallpaper Engine assets:
//   LWE_SWEEP_ASSETS=<assets> tests "[.shadersweep]"
TEST_CASE ("every built-in effect shader variant translates", "[.shadersweep]") {
    const char* assetsEnv = getenv ("LWE_SWEEP_ASSETS");

    if (assetsEnv == nullptr) {
	SKIP ("LWE_SWEEP_ASSETS is not set");
    }

    const std::filesystem::path assets = assetsEnv;
    auto container = std::make_unique<Container> ();
    std::vector<std::filesystem::path> effects;

    for (const auto& entry : std::filesystem::directory_iterator (assets / "effects")) {
	if (entry.is_directory () && entry.path ().filename () != "_empty") {
	    effects.push_back (entry.path ());
	}
    }

    std::ranges::sort (effects);
    container->mount (assets, "/");

    for (const auto& effect : effects) {
	container->mount (effect, "/");
    }

    const AssetLocator locator (std::move (container));
    std::vector<std::string> failures;
    int translated = 0;

    for (const auto& effect : effects) {
	std::vector<std::filesystem::path> materials;

	for (const auto& entry : std::filesystem::recursive_directory_iterator (effect / "materials")) {
	    if (entry.path ().extension () == ".json") {
		materials.push_back (entry.path ());
	    }
	}

	std::ranges::sort (materials);

	for (const auto& material : materials) {
	    const auto json = nlohmann::json::parse (std::ifstream (material), nullptr, false);

	    if (json.is_discarded () || !json.contains ("passes")) {
		continue;
	    }

	    for (const auto& pass : json["passes"]) {
		const std::string shaderName = pass.value ("shader", "");
		ComboMap base;

		if (const auto combos = pass.find ("combos"); combos != pass.end () && combos->is_object ()) {
		    for (const auto& [name, value] : combos->items ()) {
			if (value.is_number ()) {
			    base[name] = value.get<int> ();
			}
		    }
		}

		std::map<std::string, std::set<int>> combos;
		collectCombos (locator.vertexShader (shaderName), combos);
		collectCombos (locator.fragmentShader (shaderName), combos);

		std::vector<std::pair<std::string, ComboMap>> variants { { "material combos", base } };
		// an HDR scene defines HDR for every shader
		ComboMap hdr = base;
		hdr["HDR"] = 1;
		variants.emplace_back ("HDR", hdr);

		for (const auto& [name, values] : combos) {
		    for (const int value : values) {
			ComboMap variant = base;
			variant[name] = value;
			variants.emplace_back (name + "=" + std::to_string (value), variant);
		    }
		}

		for (const auto& [label, variant] : variants) {
		    const ComboMap overrideCombos;
		    const TextureMap textures;
		    const ShaderConstantMap constants;

		    try {
			Shader shader (
			    locator, shaderName, variant, overrideCombos, textures, textures, constants, constants
			);
			const auto translation = GLSLContext::get ().toGlsl (shader.vertex (), shader.fragment ());
			// what the driver compiles must itself be valid GLSL 3.30
			(void)GLSLContext::get ().toGlsl (translation.vertex, translation.fragment);
			translated++;
		    } catch (const std::exception& error) {
			std::string message = error.what ();
			message = message.substr (0, message.find ('\n', message.find ("ERROR")));
			failures.push_back (
			    effect.filename ().string () + " " + shaderName + " " + label + ": " + message
			);
		    }
		}
	    }
	}
    }

    std::cout << "shader sweep: " << translated << " variants translated, " << failures.size () << " failed\n";

    for (const auto& failure : failures) {
	std::cout << "  " << failure << "\n";
    }

    CHECK (failures.empty ());
}
