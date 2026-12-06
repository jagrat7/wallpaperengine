#pragma once

#include <cstdint>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <optional>
#include <string>
#include <vector>

namespace WallpaperEngine::Render::Objects {

class PuppetModel {
public:
    struct Key {
	glm::vec3 position { 0.0f };
	glm::vec3 rotation { 0.0f };
	glm::vec3 scale { 1.0f };
    };

    struct Bone {
	int parent { -1 };
	glm::mat4 bindLocal { 1.0f };
	glm::mat4 bindWorldInverse { 1.0f };
	Key bindTransform;
    };

    enum class PlaybackMode { Loop, Mirror, Single };

    struct Clip {
	/** Referenced by the scene object's animationlayers[].animation */
	uint64_t id { 0 };
	std::string name;
	PlaybackMode mode { PlaybackMode::Loop };
	float fps { 30.0f };
	uint32_t frameCount { 0 };
	/** [bone][record]; record count = frameCount+1, record 0 = first authored sample */
	std::vector<std::vector<Key>> channels;
	std::vector<uint32_t> channelFlags;
    };

    struct ActiveLayer {
	const Clip* clip { nullptr };
	float rate { 1.0f };
	float blend { 1.0f };
	bool additive { true };
    };

    // mesh (bind pose, image-local coordinates)
    std::vector<glm::vec3> positions;
    std::vector<glm::vec2> uvs;
    std::vector<uint16_t> indices;
    std::vector<glm::uvec4> blendIndices;
    std::vector<glm::vec4> blendWeights;

    std::vector<Bone> bones;
    std::vector<Clip> clips;

    [[nodiscard]] const Clip* findClip (uint64_t id) const;
    [[nodiscard]] bool hasAnimation () const { return !bones.empty () && !clips.empty (); }

    void evaluateSkinning (const std::vector<ActiveLayer>& layers, double time, std::vector<glm::mat4>& out) const;

    void skinPositions (const std::vector<glm::mat4>& skin, std::vector<glm::vec3>& out) const;

    /** Parses supported skinned MDLV containers; malformed or unsupported records return nullopt. */
    static std::optional<PuppetModel> parse (const std::vector<char>& data, std::string& error);
};

} // namespace WallpaperEngine::Render::Objects
