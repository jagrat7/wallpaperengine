#include "TexcacheMeta.h"

#include <algorithm>

namespace WallpaperEngine::Render {

namespace {
    constexpr int64_t MAX_DIMENSION = 16384;
    constexpr size_t MAX_LEVELS = 16;
    constexpr char KEY_DOMAIN[] = "lwe-texcache-key";

    std::optional<int64_t> integerField (const nlohmann::json& value) {
	if (value.is_number_unsigned ()) {
	    const auto v = value.get<uint64_t> ();
	    if (v > static_cast<uint64_t> (INT64_MAX)) {
		return std::nullopt;
	    }
	    return static_cast<int64_t> (v);
	}
	if (value.is_number_integer ()) {
	    return value.get<int64_t> ();
	}
	return std::nullopt;
    }

    bool isHexDigest (const std::string& s) {
	return s.size () == 64 && std::all_of (s.begin (), s.end (), [] (char c) {
		   return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
	       });
    }

    void putLittle (WallpaperEngine::Data::Utils::Sha256& sha, uint64_t value, int bytes) {
	uint8_t out[8];
	for (int i = 0; i < bytes; i++) {
	    out[i] = static_cast<uint8_t> (value >> (8 * i));
	}
	sha.update (out, bytes);
    }

    bool fieldEquals (const nlohmann::json& meta, const char* name, int64_t want) {
	const auto it = meta.find (name);
	if (it == meta.end ()) {
	    return false;
	}
	const auto v = integerField (*it);
	return v.has_value () && *v == want;
    }
} // namespace

TexcacheKey::TexcacheKey (const uint32_t format, const uint32_t fif, const uint32_t levelCount) {
    m_sha.update (KEY_DOMAIN, sizeof (KEY_DOMAIN));
    putLittle (m_sha, TEXCACHE_KEY_VERSION, 4);
    putLittle (m_sha, format, 4);
    putLittle (m_sha, fif, 4);
    putLittle (m_sha, 1, 4);
    putLittle (m_sha, levelCount, 4);
}

void TexcacheKey::addLevel (const uint32_t width, const uint32_t height, const void* data, const uint64_t length) {
    putLittle (m_sha, width, 4);
    putLittle (m_sha, height, 4);
    putLittle (m_sha, length, 8);
    m_sha.update (data, length);
}

std::string TexcacheKey::name () { return "v2-" + m_sha.hexdigest (); }

bool texcacheHasEntries (const std::filesystem::path& folder) {
    std::error_code ec;
    const bool empty = std::filesystem::is_empty (folder, ec);
    return !ec && !empty;
}

size_t texcacheBlockBytes (const std::string& gl) {
    if (gl == "BC4") {
	return 8;
    }
    if (gl == "BC5" || gl == "BC7") {
	return 16;
    }
    return 0;
}

std::vector<std::pair<uint32_t, uint32_t>>
texcacheExpectedLevels (const std::string& gl, const std::vector<std::pair<uint32_t, uint32_t>>& sourceLevels) {
    if (sourceLevels.size () != 1 || gl != "BC7") {
	return sourceLevels;
    }
    std::vector<std::pair<uint32_t, uint32_t>> chain { sourceLevels.front () };
    while (chain.back ().first > 1 || chain.back ().second > 1) {
	chain.emplace_back (std::max (1u, chain.back ().first / 2), std::max (1u, chain.back ().second / 2));
    }
    return chain;
}

std::optional<TexcacheEntry> acceptTexcacheMeta (
    const nlohmann::json& meta, const std::string& gl, const std::vector<std::pair<uint32_t, uint32_t>>& expected,
    const uintmax_t blobSize
) {
    const size_t blockBytes = texcacheBlockBytes (gl);
    if (blockBytes == 0 || !meta.is_object () || expected.empty () || expected.size () > MAX_LEVELS) {
	return std::nullopt;
    }
    const auto glIt = meta.find ("gl");
    if (glIt == meta.end () || !glIt->is_string () || glIt->get<std::string> () != gl) {
	return std::nullopt;
    }
    if (!fieldEquals (meta, "enc", TEXCACHE_REVISION) || !fieldEquals (meta, "key", TEXCACHE_KEY_VERSION)) {
	return std::nullopt;
    }
    const auto digestIt = meta.find ("bc_sha256");
    if (digestIt == meta.end () || !digestIt->is_string () || !isHexDigest (digestIt->get<std::string> ())) {
	return std::nullopt;
    }

    const auto mipsIt = meta.find ("mips");
    if (mipsIt == meta.end () || !mipsIt->is_array () || mipsIt->size () != expected.size ()) {
	return std::nullopt;
    }

    TexcacheEntry entry;
    entry.digest = digestIt->get<std::string> ();
    uintmax_t offset = 0;
    for (size_t i = 0; i < expected.size (); i++) {
	const auto& m = (*mipsIt)[i];
	if (!m.is_array () || m.size () < 3) {
	    return std::nullopt;
	}
	const auto w = integerField (m[0]);
	const auto h = integerField (m[1]);
	const auto bytes = integerField (m[2]);
	if (!w || !h || !bytes || *w != expected[i].first || *h != expected[i].second || *w < 1 || *h < 1
	    || *w > MAX_DIMENSION || *h > MAX_DIMENSION) {
	    return std::nullopt;
	}
	const auto blocks = static_cast<uintmax_t> ((*w + 3) / 4) * static_cast<uintmax_t> ((*h + 3) / 4);
	if (static_cast<uintmax_t> (*bytes) != blocks * blockBytes || offset + blocks * blockBytes > blobSize) {
	    return std::nullopt;
	}
	entry.levels.push_back (
	    { static_cast<int> (*w), static_cast<int> (*h), static_cast<size_t> (offset), static_cast<size_t> (*bytes) }
	);
	offset += blocks * blockBytes;
    }
    if (offset != blobSize) {
	return std::nullopt;
    }
    return entry;
}

} // namespace WallpaperEngine::Render
