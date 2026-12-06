#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec2.hpp>

#include "Types.h"

namespace WallpaperEngine::Data::Model {
enum PassCommandType { Command_Copy = 0, Command_Swap = 1 };

/** One combo test from the "conditions" of an effect pass, bind or FBO */
struct EffectCondition {
    enum Comparison { Equal, Greater, GreaterEqual, Less, LessEqual };

    std::string combo;
    int value;
    Comparison comparison;
};

using EffectConditions = std::vector<EffectCondition>;

/**
 * Whether every condition holds for the effect instance's "combos", a missing combo reading as 0. This is
 * Wallpaper Engine's rule (0x1401e2480): every entry of every object in the "conditions" array must match.
 */
inline bool conditionsMet (const EffectConditions& conditions, const ComboMap& combos) {
    for (const auto& condition : conditions) {
	const auto it = combos.find (condition.combo);
	const int combo = it == combos.end () ? 0 : it->second;

	const bool met = [&] {
	    switch (condition.comparison) {
		case EffectCondition::Greater:
		    return combo > condition.value;
		case EffectCondition::GreaterEqual:
		    return combo >= condition.value;
		case EffectCondition::Less:
		    return combo < condition.value;
		case EffectCondition::LessEqual:
		    return combo <= condition.value;
		default:
		    return combo == condition.value;
	    }
	}();

	if (!met) {
	    return false;
	}
    }

    return true;
}

struct FBO {
    std::string name;
    std::string format;
    float scale;
    bool unique;
    /** A fixed size in pixels, instead of the image's size divided by scale */
    std::optional<glm::uvec2> size;
    /** Caps the longer side at this many pixels, keeping the aspect ratio */
    std::optional<uint32_t> fit;
    /** Sampling past the edges wraps around instead of clamping */
    bool repeat;
    /** The FBO only exists when these hold */
    EffectConditions conditions;
};

struct EffectPass {
    /** The material to use for this effect's pass */
    std::optional<MaterialUniquePtr> material;
    /** Texture bindings for this effect's pass */
    TextureMap binds;
    /** The command this material executes (if specified) */
    std::optional<PassCommandType> command;
    /** The source this material renders from (if specified) */
    std::optional<std::string> source;
    /** The target this material renders to (if specified) */
    std::optional<std::string> target;
    /** The pass only runs when these hold */
    EffectConditions conditions;
    /** Binds that only apply when these hold, by texture index */
    std::map<int, EffectConditions> bindConditions;
};

/**
 * A named action scripts can run on the effect. Wallpaper Engine (0x1401e3240) only loads "clear" functions,
 * which clear FBOs to their clear color when a script calls executeMaterialFunction (0x1401ea470)
 */
struct EffectFunction {
    std::string name;
    /** The FBOs this function clears */
    std::vector<std::string> fbos;
};

struct Effect {
    /** Effect's name for the UI */
    std::string name;
    /** Effect's description for the UI */
    std::string description;
    /** Effect's group for the UI */
    std::string group;
    /** Effect's preview project */
    std::string preview;
    /** Effect's dependencies */
    std::vector<std::string> dependencies;
    /** The different passes for this effect */
    std::vector<EffectPassUniquePtr> passes;
    /** The fbos declared by this effect */
    std::vector<FBOUniquePtr> fbos;
    /** The functions scripts can run on this effect */
    std::vector<EffectFunction> functions;
};
} // namespace WallpaperEngine::Data::Model