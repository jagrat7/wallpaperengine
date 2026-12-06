#include "EffectParser.h"
#include "MaterialParser.h"

#include "WallpaperEngine/Data/Model/DynamicValue.h"
#include "WallpaperEngine/Data/Model/Effect.h"
#include "WallpaperEngine/Data/Model/Material.h"
#include "WallpaperEngine/Data/Model/Project.h"
#include "WallpaperEngine/FileSystem/Container.h"

using namespace WallpaperEngine::Data::Parsers;
using namespace WallpaperEngine::Data::Model;

EffectUniquePtr EffectParser::load (const Project& project, const std::string& filename) {
    const auto content = project.assetLocator->readString (filename);
    if (content.empty ()) {
	sLog.exception ("EffectParser: '", filename, "' read EMPTY - missing asset or VFS lookup miss");
    }
    const auto effectJson = WallpaperEngine::Data::JSON::parseLenient (content);

    return parse (effectJson, project);
}

EffectUniquePtr EffectParser::parse (const JSON& it, const Project& project) {
    const auto dependencies = it.optional ("dependencies");
    const auto fbos = it.optional ("fbos");
    const auto functions = it.optional ("functions");

    return std::make_unique<Effect> (Effect {
	.name = it.optional<std::string> ("name", ""),
	.description = it.optional<std::string> ("description", ""),
	.group = it.optional<std::string> ("group", ""),
	.preview = it.optional<std::string> ("preview", ""),
	.dependencies = dependencies.has_value () ? parseDependencies (*dependencies) : std::vector<std::string> {},
	.passes = parseEffectPasses (it.require ("passes", "Effect file must have passes"), project),
	.fbos = fbos.has_value () ? parseFBOs (*fbos) : std::vector<FBOUniquePtr> {},
	.functions = functions.has_value () ? parseFunctions (*functions) : std::vector<EffectFunction> {},
    });
}

std::vector<std::string> EffectParser::parseDependencies (const JSON& it) {
    std::vector<std::string> result = {};

    if (!it.is_array ()) {
	return result;
    }

    for (const auto& cur : it) {
	result.push_back (cur);
    }

    return result;
}

std::vector<EffectPassUniquePtr> EffectParser::parseEffectPasses (const JSON& it, const Project& project) {
    std::vector<EffectPassUniquePtr> result = {};

    if (!it.is_array ()) {
	return result;
    }

    for (const auto& cur : it) {
	const auto binds = cur.optional ("bind");
	const auto commandName = cur.optional<std::string> ("command");
	// Wallpaper Engine only knows "copy" and "swap" (0x1401e3240); anything else is no command
	const auto command = commandName == "copy" ? std::optional (Command_Copy)
	    : commandName == "swap"                 ? std::optional (Command_Swap)
						    : std::optional<PassCommandType> {};
	const auto material = cur.optional ("material");

	// TODO: CAN TARGET BE SET IF MATERIAL IS SET?

	result.push_back (
	    std::make_unique<EffectPass> (EffectPass {
		.material = material.has_value () ? MaterialParser::load (project, *material)
						  : std::optional<MaterialUniquePtr> {},
		.binds = binds.has_value () ? parseBinds (binds.value ()) : std::map<int, std::string> {},
		.command = command,
		.source = command.has_value ()
		    ? cur.require<std::string> ("source", "Effect command must have a source")
		    : cur.optional<std::string> ("source"),
		.target = command.has_value ()
		    ? cur.require<std::string> ("target", "Effect command must have a target")
		    : cur.optional<std::string> ("target"),
		.conditions = parseConditions (cur.optional ("conditions").value_or (JSON {})),
		.bindConditions = binds.has_value () ? parseBindConditions (*binds) : std::map<int, EffectConditions> {},
	    })
	);
    }

    return result;
}

std::map<int, std::string> EffectParser::parseBinds (const JSON& it) {
    std::map<int, std::string> result = {};

    if (!it.is_array ()) {
	return result;
    }

    for (const auto& cur : it) {
	result.emplace (
	    cur.require ("index", "Texture binds must have an index"),
	    cur.require ("name", "Texture bind must name the FBO that should be used")
	);
    }

    return result;
}

std::map<int, EffectConditions> EffectParser::parseBindConditions (const JSON& it) {
    std::map<int, EffectConditions> result = {};

    if (!it.is_array ()) {
	return result;
    }

    for (const auto& cur : it) {
	const auto conditions = cur.optional ("conditions");

	if (conditions.has_value ()) {
	    result.emplace (cur.require ("index", "Texture binds must have an index"), parseConditions (*conditions));
	}
    }

    return result;
}

EffectConditions EffectParser::parseConditions (const JSON& it) {
    EffectConditions result = {};

    // Wallpaper Engine (0x1401e2480) reads an array of objects; each member names a combo and holds either the
    // value it must equal or { "value": n, "op": "gt" | "ge" | "lt" | "le" }, any other op meaning equal
    if (!it.is_array ()) {
	return result;
    }

    for (const auto& object : it) {
	if (!object.is_object ()) {
	    continue;
	}

	for (const auto& [combo, test] : object.items ()) {
	    if (test.is_number ()) {
		result.push_back ({ .combo = combo, .value = test.get<int> (), .comparison = EffectCondition::Equal });
		continue;
	    }

	    // other kinds of values are not tested, so they always hold
	    if (!test.is_object ()) {
		continue;
	    }

	    const auto value = test.find ("value");
	    const auto op = test.find ("op");
	    const std::string comparison = op != test.end () && op->is_string () ? op->get<std::string> () : "";

	    result.push_back ({
		.combo = combo,
		.value = value != test.end () && value->is_number () ? value->get<int> () : 0,
		.comparison = comparison == "gt" ? EffectCondition::Greater
		    : comparison == "ge"         ? EffectCondition::GreaterEqual
		    : comparison == "lt"         ? EffectCondition::Less
		    : comparison == "le"         ? EffectCondition::LessEqual
						 : EffectCondition::Equal,
	    });
	}
    }

    return result;
}

std::vector<EffectFunction> EffectParser::parseFunctions (const JSON& it) {
    std::vector<EffectFunction> result = {};

    if (!it.is_object ()) {
	return result;
    }

    // Wallpaper Engine keeps only "clear" actions that name at least one FBO (0x1401e3240)
    for (const auto& [name, function] : it.items ()) {
	if (!function.is_object () || function.optional<std::string> ("action", "") != "clear") {
	    continue;
	}

	const auto fbos = function.find ("fbos");
	if (fbos == function.end () || !fbos->is_array ()) {
	    continue;
	}

	EffectFunction parsed = { .name = name, .fbos = {} };

	for (const auto& fbo : *fbos) {
	    if (fbo.is_string () && !fbo.get<std::string> ().empty ()) {
		parsed.fbos.push_back (fbo.get<std::string> ());
	    }
	}

	if (!parsed.fbos.empty ()) {
	    result.push_back (std::move (parsed));
	}
    }

    return result;
}

std::vector<FBOUniquePtr> EffectParser::parseFBOs (const JSON& it) {
    std::vector<FBOUniquePtr> result = {};

    if (!it.is_array ()) {
	return result;
    }

    for (const auto& cur : it) {
	const auto width = cur.optional ("width", 0u);
	const auto height = cur.optional ("height", 0u);
	// Wallpaper Engine stores these as 16-bit values and ignores anything above 4096 (0x1401e65d0)
	const auto fit = cur.optional ("fit", 0u);

	result.push_back (
	    std::make_unique<FBO> (FBO {
		.name = cur.require<std::string> ("name", "FBO must have a name"),
		.format = cur.optional<std::string> ("format", "rgba8888"),
		.scale = cur.optional ("scale", 1.0f),
		.unique = cur.optional ("unique", false),
		.size = width > 0 && height > 0 ? std::optional (glm::uvec2 (width, height)) : std::nullopt,
		.fit = fit > 0 && fit <= 4096 ? std::optional (fit) : std::nullopt,
		.repeat = cur.optional<std::string> ("uvs", "") == "repeat",
		.conditions = parseConditions (cur.optional ("conditions").value_or (JSON {})),
	    })
	);
    }

    return result;
}