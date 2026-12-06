#include "PuppetModel.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>
#include <glm/gtc/matrix_transform.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/matrix_decompose.hpp>
#include <glm/gtx/euler_angles.hpp>
#undef GLM_ENABLE_EXPERIMENTAL

using namespace WallpaperEngine::Render::Objects;

namespace {

/** Bounded little-endian cursor; all reads are validated against the buffer */
struct Cursor {
    const char* data;
    size_t size;
    size_t off{0};
    bool ok{true};

    bool contains (size_t bytes) const { return ok && off <= size && bytes <= size - off; }

    template <typename T> T read () {
	T value{};
	if (!contains (sizeof (T))) {
	    ok = false;
	    return value;
	}
	std::memcpy (&value, data + off, sizeof (T));
	off += sizeof (T);
	return value;
    }

    std::string readCString () {
	if (!contains (1)) {
	    ok = false;
	    return {};
	}
	const auto* end = static_cast<const char*> (std::memchr (data + off, 0, size - off));
	if (end == nullptr) {
	    ok = false;
	    return {};
	}
	std::string value (data + off, end);
	off = static_cast<size_t> (end - data) + 1;
	return value;
    }

    void skip (size_t bytes) {
	if (!contains (bytes)) {
	    ok = false;
	    return;
	}
	off += bytes;
    }

    size_t blob (size_t multiple = 1) {
	const auto bytes = read<uint32_t> ();
	if (multiple == 0 || bytes % multiple != 0) {
	    ok = false;
	}
	skip (bytes);
	return bytes;
    }
};

struct Section {
    std::string tag;
    unsigned version;
    size_t begin;
    size_t end;
};

struct SkeletonCounts {
    uint32_t controllers{0};
    uint32_t blendRules{0};
};

unsigned tagVersion (const std::string& tag) {
    if (tag.size () != 8 || !std::all_of (tag.begin () + 4, tag.end (), [] (char c) { return c >= '0' && c <= '9'; })) {
	return 0;
    }
    unsigned version = 0;
    for (size_t i = 4; i < 8; ++i) {
	version = version * 10 + static_cast<unsigned> (tag[i] - '0');
    }
    return version;
}

bool finiteMatrix (const glm::mat4& matrix) {
    for (unsigned c = 0; c < 4; ++c) {
	for (unsigned r = 0; r < 4; ++r) {
	    if (!std::isfinite (matrix[c][r]))
		return false;
	}
    }
    return true;
}

/** File matrices use row vectors; memcpy into column-major glm transposes them.
 */
glm::mat4 readFileMatrix (Cursor& cur) {
    glm::mat4 out (1.0f);
    float values[16];
    for (float& value : values)
	value = cur.read<float> ();
    if (cur.ok)
	std::memcpy (&out, values, sizeof (values));
    if (!finiteMatrix (out))
	cur.ok = false;
    return out;
}

bool parseSkeleton (const std::vector<char>& data, const Section& section, PuppetModel& model, SkeletonCounts& counts) {
    if (section.version < 1 || section.version > 4)
	return false;
    Cursor cur{data.data (), section.end, section.begin};
    const auto boneCount = cur.read<uint32_t> ();
    if (!cur.ok || boneCount == 0 || boneCount > 512)
	return false;
    std::vector<PuppetModel::Bone> bones;
    bones.reserve (boneCount);
    std::vector<glm::mat4> bindWorld (boneCount);
    for (uint32_t i = 0; i < boneCount; ++i) {
	cur.readCString ();
	cur.read<uint32_t> ();
	const auto parent = cur.read<int32_t> ();
	const auto matrixBytes = cur.read<uint32_t> ();
	if (!cur.ok || matrixBytes != 64 || parent < -1 || parent >= static_cast<int32_t> (i))
	    return false;
	const glm::mat4 bindLocal = readFileMatrix (cur);
	cur.readCString ();
	if (!cur.ok)
	    return false;
	bindWorld[i] = parent >= 0 ? bindWorld[parent] * bindLocal : bindLocal;
	const auto inverse = glm::inverse (bindWorld[i]);
	if (!finiteMatrix (bindWorld[i]) || !finiteMatrix (inverse))
	    return false;
	PuppetModel::Key bindTransform;
	glm::quat orientation;
	glm::vec3 skew;
	glm::vec4 perspective;
	if (!glm::decompose (bindLocal, bindTransform.scale, orientation, bindTransform.position, skew, perspective)) return false;
	glm::extractEulerAngleZYX (glm::mat4_cast (orientation), bindTransform.rotation.z, bindTransform.rotation.y, bindTransform.rotation.x);
	for (unsigned component = 0; component < 3; ++component) {
	    if (!std::isfinite (bindTransform.position[component]) || !std::isfinite (bindTransform.rotation[component])
		|| !std::isfinite (bindTransform.scale[component])) return false;
	}
	bones.push_back ({.parent = parent, .bindLocal = bindLocal, .bindWorldInverse = inverse, .bindTransform = bindTransform});
    }
    if (section.version >= 2) {
	counts.controllers = cur.read<uint16_t> ();
	if (section.version == 4) {
	    for (uint32_t i = 0; i < counts.controllers && cur.ok; ++i) {
		cur.readCString ();
		cur.read<int32_t> ();
		cur.read<uint32_t> ();
		readFileMatrix (cur);
	    }
	} else if (counts.controllers != 0) {
	    return false;
	}
	if (cur.read<uint8_t> ())
	    cur.skip (64 * static_cast<size_t> (boneCount));
	counts.blendRules = cur.read<uint32_t> ();
	if (section.version == 4 && counts.blendRules != 0)
	    return false;
	if (section.version != 4) {
	    if (!cur.contains (0) || counts.blendRules > (cur.size - cur.off) / 12) return false;
	    cur.skip (12 * static_cast<size_t> (counts.blendRules));
	    cur.read<uint32_t> ();
	} else {
	    const auto ikBases = cur.read<uint16_t> ();
	    if (ikBases != 0) {
		if (!cur.contains (1)) return false;
		model.bones = std::move (bones);
		return true;
	    }
	    const auto ikSets = cur.read<uint16_t> ();
	    if (ikSets != 0) {
		if (!cur.contains (1)) return false;
		model.bones = std::move (bones);
		return true;
	    }
	}
	if (cur.read<uint8_t> ()) cur.skip (76 * static_cast<size_t> (boneCount));
	if (cur.read<uint8_t> ()) cur.skip (4 * static_cast<size_t> (boneCount));
	if (section.version >= 3 && cur.read<uint8_t> ()) cur.skip (4 * static_cast<size_t> (boneCount));
    }
    if (!cur.ok || cur.off != cur.size)
	return false;
    model.bones = std::move (bones);
    return true;
}

bool readSamples (Cursor& cur, uint32_t frameCount, size_t components) {
    const auto bytes = cur.read<uint32_t> ();
    const uint64_t expected = (static_cast<uint64_t> (frameCount) + 1) * components * sizeof (float);
    if (!cur.ok || bytes != expected || !cur.contains (bytes))
	return false;
    for (size_t i = 0; i < bytes / sizeof (float); ++i) {
	if (!std::isfinite (cur.read<float> ()))
	    return false;
    }
    return cur.ok;
}

bool skipTracks (Cursor& cur, uint32_t count, uint32_t frames, size_t components) {
    if (!cur.contains (0) || count > (cur.size - cur.off) / 8)
	return false;
    for (uint32_t i = 0; i < count; ++i) {
	cur.read<uint32_t> ();
	if (!readSamples (cur, frames, components))
	    return false;
    }
    return cur.ok;
}

bool parseAnimationTail (Cursor& cur, unsigned version, uint32_t frames, uint32_t flags, size_t boneCount,
                         uint32_t meshCount, const SkeletonCounts& counts) {
    if (version != 6) {
	const size_t bytes = version == 1 ? 4 : version == 3 ? 9 : version == 5 ? 34 : 0;
	if (bytes == 0 || !cur.contains (bytes))
	    return false;
	for (size_t i = 0; i < bytes; ++i) {
	    if (cur.read<uint8_t> () != 0)
		return false;
	}
	return cur.ok;
    }
    if (!skipTracks (cur, counts.controllers, frames, 9) || !skipTracks (cur, counts.blendRules, frames, 1))
	return false;
    const auto textures = cur.read<uint32_t> ();
    if (!skipTracks (cur, textures, frames, 1))
	return false;
    if (cur.read<uint8_t> () && !skipTracks (cur, boneCount, frames, 1))
	return false;
    if (cur.read<uint8_t> ()) {
	for (uint32_t mesh = 0; mesh < meshCount && cur.ok; ++mesh) {
	    const auto morphFlags = cur.read<uint32_t> ();
	    if (morphFlags & 1) {
		if (!std::isfinite (cur.read<float> ()))
		    return false;
		const auto tracks = cur.read<uint16_t> ();
		for (uint32_t i = 0; i < tracks; ++i) {
		    cur.read<uint16_t> ();
		    if (!readSamples (cur, frames, 1))
			return false;
		}
	    }
	}
    }
    cur.skip (24);
    if (cur.read<uint8_t> () && !skipTracks (cur, boneCount, frames, 1))
	return false;
    if (flags & 1)
	cur.skip (18);
    const auto events = cur.read<uint32_t> ();
    if (!cur.contains (0) || events > (cur.size - cur.off) / 5)
	return false;
    for (uint32_t i = 0; i < events && cur.ok; ++i) {
	if (!std::isfinite (cur.read<float> ()))
	    return false;
	cur.readCString ();
    }
    return cur.ok;
}

bool parseAnimations (const std::vector<char>& data, const Section& section, PuppetModel& model, uint32_t meshCount,
                      const SkeletonCounts& counts) {
    if (section.version != 1 && section.version != 3 && section.version != 5 && section.version != 6)
	return false;
    Cursor cur{data.data (), section.end, section.begin};
    const auto animCount = cur.read<uint32_t> ();
    if (!cur.ok || animCount > (cur.size - cur.off) / 30)
	return false;
    std::vector<PuppetModel::Clip> clips;
    std::unordered_set<uint64_t> clipIds;
    for (uint32_t a = 0; a < animCount; ++a) {
	PuppetModel::Clip clip;
	clip.id = cur.read<uint64_t> ();
	if (!clipIds.insert (clip.id).second)
	    return false;
	clip.name = cur.readCString ();
	const auto mode = cur.readCString ();
	if (mode == "loop")
	    clip.mode = PuppetModel::PlaybackMode::Loop;
	else if (mode == "mirror")
	    clip.mode = PuppetModel::PlaybackMode::Mirror;
	else if (mode == "single")
	    clip.mode = PuppetModel::PlaybackMode::Single;
	else
	    return false;
	clip.fps = cur.read<float> ();
	clip.frameCount = cur.read<uint32_t> ();
	const auto flags = cur.read<uint32_t> ();
	const auto channelCount = cur.read<uint32_t> ();
	if (!cur.ok || !std::isfinite (clip.fps) || clip.fps <= 0 || channelCount != model.bones.size ())
	    return false;
	clip.channels.resize (channelCount);
	clip.channelFlags.reserve (channelCount);
	for (uint32_t c = 0; c < channelCount; ++c) {
	    clip.channelFlags.push_back (cur.read<uint32_t> ());
	    const auto byteSize = cur.read<uint32_t> ();
	    const uint64_t expected = (static_cast<uint64_t> (clip.frameCount) + 1) * 36;
	    if (!cur.ok || byteSize != expected || !cur.contains (byteSize))
		return false;
	    auto& channel = clip.channels[c];
	    channel.reserve (byteSize / 36);
	    for (size_t r = 0; r < byteSize / 36; ++r) {
		PuppetModel::Key key;
		float* vectors[] = {&key.position.x, &key.rotation.x, &key.scale.x};
		for (auto* vector : vectors) {
		    for (unsigned i = 0; i < 3; ++i) {
			vector[i] = cur.read<float> ();
			if (!std::isfinite (vector[i]))
			    return false;
		    }
		}
		channel.push_back (key);
	    }
	}
	if (!parseAnimationTail (cur, section.version, clip.frameCount, flags, model.bones.size (), meshCount, counts))
	    return false;
	clips.push_back (std::move (clip));
    }
    if (!cur.ok || cur.off != cur.size)
	return false;
    model.clips = std::move (clips);
    return true;
}

/** Wrap into [0, period) handling negative phases (rate can be user-driven negative) */
double wrapPhase (double phase, double period) {
    double cycle = std::fmod (phase, period);
    if (cycle < 0.0) {
	cycle += period;
    }
    return cycle;
}

float clipFrame (const PuppetModel::Clip& clip, double phase) {
    const auto frames = static_cast<double> (clip.frameCount);
    if (frames == 0) return 0;
    switch (clip.mode) {
	case PuppetModel::PlaybackMode::Single:
	    return static_cast<float> (std::clamp (phase, 0.0, frames));
	case PuppetModel::PlaybackMode::Mirror:
	    {
		const double cycle = wrapPhase (phase, frames * 2.0);
		return static_cast<float> (cycle <= frames ? cycle : frames * 2.0 - cycle);
	    }
	case PuppetModel::PlaybackMode::Loop:
	default:
	    return static_cast<float> (wrapPhase (phase, frames));
    }
}

PuppetModel::Key sampleChannel (const std::vector<PuppetModel::Key>& channel, float frame) {
    if (channel.empty ()) {
	return {};
    }
    const auto i0 = static_cast<size_t> (frame);
    const size_t i1 = std::min (i0 + 1, channel.size () - 1);
    const float t = frame - static_cast<float> (i0);
    const auto& a = channel[std::min (i0, channel.size () - 1)];
    const auto& b = channel[i1];
    return PuppetModel::Key { .position = glm::mix (a.position, b.position, t),
			      .rotation = glm::mix (a.rotation, b.rotation, t),
			      .scale = glm::mix (a.scale, b.scale, t) };
}

} // namespace

const PuppetModel::Clip* PuppetModel::findClip (uint64_t id) const {
    for (const auto& clip : clips) {
	if (clip.id == id) {
	    return &clip;
	}
    }
    return nullptr;
}

void PuppetModel::evaluateSkinning (
    const std::vector<ActiveLayer>& layers, double time, std::vector<glm::mat4>& out
) const {
    const size_t boneCount = bones.size ();
    out.resize (boneCount);

    std::vector<Key> reference (boneCount);
    std::vector<float> referenceWeight (boneCount, 0.0f);
    std::vector<bool> touched (boneCount, false);
    const auto weightOf = [time] (const ActiveLayer& layer) {
	if (!layer.clip || !std::isfinite (layer.blend) || !std::isfinite (layer.rate) || !std::isfinite (time)
	    || !std::isfinite (time * layer.clip->fps * layer.rate)) return 0.0f;
	return std::clamp (layer.blend, 0.0f, 1.0f);
    };
    const auto enabled = [] (const Clip& clip, size_t bone) {
	return bone < clip.channels.size () && !clip.channels[bone].empty ()
	    && (bone >= clip.channelFlags.size () || !(clip.channelFlags[bone] & 1));
    };
    const auto mixKey = [] (const Key& a, const Key& b, float weight) {
	if (weight == 0) return a;
	if (weight == 1) return b;
	return Key { .position = glm::mix (a.position, b.position, weight),
	    .rotation = glm::mix (a.rotation, b.rotation, weight), .scale = glm::mix (a.scale, b.scale, weight) };
    };
    for (const auto& layer : layers) {
	const float weight = weightOf (layer);
	if (weight == 0) continue;
	for (size_t b = 0; b < boneCount; ++b) {
	    if (!enabled (*layer.clip, b)) continue;
	    if (!touched[b]) {
		reference[b] = layer.clip->channels[b].front ();
		touched[b] = true;
	    }
	    if (layer.additive) referenceWeight[b] = std::max (referenceWeight[b], weight);
	}
    }
    std::vector<Key> accumulated (boneCount);
    for (size_t b = 0; b < boneCount; ++b) accumulated[b] = mixKey (bones[b].bindTransform, reference[b], referenceWeight[b]);
    for (const auto& layer : layers) {
	const float weight = weightOf (layer);
	if (weight == 0) continue;
	const float frame = clipFrame (*layer.clip, time * layer.clip->fps * layer.rate);
	for (size_t b = 0; b < boneCount; ++b) {
	    if (!enabled (*layer.clip, b)) continue;
	    const auto& channel = layer.clip->channels[b];
	    const Key key = sampleChannel (channel, frame);
	    if (layer.additive) {
		const auto& rest = channel.front ();
		accumulated[b].position += (key.position - rest.position) * weight;
		accumulated[b].rotation += (key.rotation - rest.rotation) * weight;
		accumulated[b].scale += (key.scale - rest.scale) * weight;
	    } else {
		accumulated[b] = mixKey (accumulated[b], key, weight);
	    }
	}
    }

    std::vector<glm::mat4> world (boneCount);
    for (size_t b = 0; b < boneCount; b++) {
	glm::mat4 local;
	const auto& base = bones[b].bindTransform;
	const auto& value = accumulated[b];
	if (touched[b] && (value.position != base.position || value.rotation != base.rotation || value.scale != base.scale)) {
	    const auto& key = accumulated[b];
	    local = glm::translate (glm::mat4 (1.0f), key.position);
	    local = glm::rotate (local, key.rotation.z, glm::vec3 (0, 0, 1));
	    local = glm::rotate (local, key.rotation.y, glm::vec3 (0, 1, 0));
	    local = glm::rotate (local, key.rotation.x, glm::vec3 (1, 0, 0));
	    local = glm::scale (local, key.scale);
	} else {
	    local = bones[b].bindLocal;
	}
	world[b] = bones[b].parent >= 0 ? world[bones[b].parent] * local : local;
	out[b] = world[b] * bones[b].bindWorldInverse;
    }
}

void PuppetModel::skinPositions (const std::vector<glm::mat4>& skin, std::vector<glm::vec3>& out) const {
    const size_t count = positions.size ();
    out.resize (count);
    for (size_t i = 0; i < count; i++) {
	const glm::vec4 pos (positions[i], 1.0f);
	const auto& idx = blendIndices[i];
	const auto& weight = blendWeights[i];
	glm::vec4 result (0.0f);
	for (int j = 0; j < 4; j++) {
	    const float w = weight[j];
	    if (w == 0.0f) {
		continue;
	    }
	    const uint32_t bone = idx[j];
	    if (bone < skin.size ()) {
		result += skin[bone] * pos * w;
	    }
	}
	out[i] = glm::vec3 (result);
    }
}

std::optional<PuppetModel> PuppetModel::parse (const std::vector<char>& data, std::string& error) {
    error.clear ();
    const auto fail = [&error] (const char* message) -> std::optional<PuppetModel> {
	error = message;
	return std::nullopt;
    };
    Cursor cur{data.data (), data.size ()};
    const auto magic = cur.readCString ();
    const auto version = tagVersion (magic);
    if (!cur.ok || magic.substr (0, 4) != "MDLV" || version < 13 || version > 23)
	return fail ("unsupported MDLV container");
    const auto headerFormat = cur.read<uint32_t> ();
    const auto skinCount = cur.read<uint32_t> ();
    const auto meshCount = cur.read<uint32_t> ();
    if (!cur.ok || skinCount == 0 || skinCount > 256 || meshCount == 0 || meshCount > 4096)
	return fail ("invalid mesh counts");
    PuppetModel model;
    bool selected = false;
    struct Attribute {
	uint32_t bit;
	size_t bytes;
    };
    constexpr Attribute attributes[] = {
        {1, 12},       {0x10000, 16}, {0x2000000, 12}, {2, 12},        {4, 16},      {0x800000, 16}, {0x1000000, 16},
        {8, 8},        {0x10, 12},    {0x20, 16},      {0x40, 8},      {0x80, 12},   {0x100, 16},    {0x200, 8},
        {0x400, 12},   {0x800, 16},   {0x1000, 8},     {0x2000, 12},   {0x4000, 16}, {0x20000, 8},   {0x40000, 12},
        {0x80000, 16}, {0x100000, 8}, {0x200000, 12},  {0x400000, 16}, {0x8000, 16}};
    for (uint32_t mesh = 0; mesh < meshCount; ++mesh) {
	for (uint32_t skin = 0; skin < skinCount && cur.ok; ++skin)
	    cur.readCString ();
	const auto flags = cur.read<uint32_t> ();
	if (flags & 2)
	    cur.read<uint32_t> ();
	if (version >= 17)
	    cur.skip (24);
	const auto format = version >= 15 ? cur.read<uint32_t> () : headerFormat;
	size_t stride = 0, idxOff = 0, weightOff = 0, uvOff = 0;
	uint32_t knownBits = 0;
	for (const auto& attribute : attributes) {
	    knownBits |= attribute.bit;
	    if (!(format & attribute.bit))
		continue;
	    if (attribute.bit == 0x800000)
		idxOff = stride;
	    if (attribute.bit == 0x1000000)
		weightOff = stride;
	    if (attribute.bit == 8 || attribute.bit == 0x10 || attribute.bit == 0x20)
		uvOff = stride;
	    stride += attribute.bytes;
	}
	const auto uvBits = format & 0x38;
	if (uvBits && (uvBits & (uvBits - 1))) return fail ("ambiguous primary UV layout");
	if (!cur.ok || stride == 0 || (format & ~knownBits) || ((format & 1) != 0) == ((format & 0x10000) != 0))
	    return fail ("unsupported vertex layout");
	const auto vertexBytes = cur.read<uint32_t> ();
	const auto vertexOffset = cur.off;
	cur.skip (vertexBytes);
	const auto indexBytes = cur.read<uint32_t> ();
	const auto indexOffset = cur.off;
	cur.skip (indexBytes);
	if (!cur.ok || vertexBytes == 0 || vertexBytes % stride || indexBytes == 0 || indexBytes % 6)
	    return fail ("invalid mesh framing");
	if (!selected && (format & 0x1800000) == 0x1800000 && (format & 0x38)) {
	    const auto count = vertexBytes / stride;
	    model.positions.reserve (count);
	    model.uvs.reserve (count);
	    model.blendIndices.reserve (count);
	    model.blendWeights.reserve (count);
	    for (size_t i = 0; i < count; ++i) {
		const char* v = data.data () + vertexOffset + i * stride;
		float position[3], weights[4], uv[2];
		uint32_t indices[4];
		std::memcpy (position, v, sizeof (position));
		std::memcpy (indices, v + idxOff, sizeof (indices));
		std::memcpy (weights, v + weightOff, sizeof (weights));
		std::memcpy (uv, v + uvOff, sizeof (uv));
		for (float f : position)
		    if (!std::isfinite (f))
			return fail ("non-finite vertex position");
		for (float f : weights)
		    if (!std::isfinite (f) || f < 0)
			return fail ("invalid vertex weight");
		for (float f : uv)
		    if (!std::isfinite (f))
			return fail ("non-finite vertex UV");
		model.positions.emplace_back (position[0], position[1], position[2]);
		model.blendIndices.emplace_back (indices[0], indices[1], indices[2], indices[3]);
		model.blendWeights.emplace_back (weights[0], weights[1], weights[2], weights[3]);
		model.uvs.emplace_back (uv[0], uv[1]);
	    }
	    model.indices.resize (indexBytes / 2);
	    std::memcpy (model.indices.data (), data.data () + indexOffset, indexBytes);
	    for (auto index : model.indices)
		if (index >= count)
		    return fail ("mesh index out of range");
	    selected = true;
	}
	if (version >= 21) {
	    if (cur.read<uint8_t> ()) {
		cur.read<uint32_t> ();
		cur.blob ();
	    }
	    if (cur.read<uint8_t> ())
		cur.blob (16);
	}
	if (version >= 23 && cur.read<uint32_t> () != 0)
	    return fail ("unsupported mesh part groups");
	if (!cur.ok)
	    return fail ("invalid mesh tail");
    }
    if (!selected)
	return fail ("no supported skinned mesh");
    std::vector<Section> sections;
    while (cur.ok) {
	const auto tag = cur.readCString ();
	if (!cur.ok)
	    return fail ("missing section terminator");
	if (tag.empty ())
	    break;
	const auto sectionVersion = tagVersion (tag);
	const auto end = cur.read<uint32_t> ();
	if (!cur.ok || sectionVersion == 0 || end < cur.off || end > cur.size)
	    return fail ("invalid section framing");
	sections.push_back ({tag.substr (0, 4), sectionVersion, cur.off, end});
	cur.off = end;
    }
    for (size_t i = cur.off; i < cur.size; ++i)
	if (data[i] != 0)
	    return fail ("non-zero trailing data");
    const Section* skeleton = nullptr;
    const Section* animations = nullptr;
    for (const auto& section : sections) {
	if (section.tag == "MDLS") {
	    if (skeleton)
		return fail ("duplicate skeleton section");
	    skeleton = &section;
	}
	if (section.tag == "MDLA") {
	    if (animations)
		return fail ("duplicate animation section");
	    animations = &section;
	}
    }
    SkeletonCounts counts;
    if (skeleton && !parseSkeleton (data, *skeleton, model, counts))
	return fail ("invalid or unsupported skeleton");
    if (skeleton) {
	for (size_t vertex = 0; vertex < model.positions.size (); ++vertex) {
	    for (unsigned component = 0; component < 4; ++component) {
		if (model.blendWeights[vertex][component] > 0 && model.blendIndices[vertex][component] >= model.bones.size ())
		    return fail ("weighted bone index out of range");
	    }
	}
    }
    if (animations && (!skeleton || !parseAnimations (data, *animations, model, meshCount, counts)))
	return fail ("invalid or unsupported animation framing");
    return model;
}
