#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "WallpaperEngine/Data/Utils/Sha256.h"

namespace WallpaperEngine::Render {

struct TexcacheLevel {
    int width;
    int height;
    size_t offset;
    size_t bytes;
};

struct TexcacheEntry {
    std::vector<TexcacheLevel> levels;
    std::string digest;
};

/** the encoder revision and key version every cache entry must carry */
inline constexpr int TEXCACHE_REVISION = 2;
inline constexpr int TEXCACHE_KEY_VERSION = 2;

/** the name of a source's cache pair: v2- and the sha256 of its format, image type and every stored level */
class TexcacheKey {
public:
    TexcacheKey (uint32_t format, uint32_t fif, uint32_t levelCount);
    void addLevel (uint32_t width, uint32_t height, const void* data, uint64_t length);
    std::string name ();

private:
    WallpaperEngine::Data::Utils::Sha256 m_sha;
};

/** whether the cache folder holds anything: a key hashes every stored level, which is wasted when no entry can match */
bool texcacheHasEntries (const std::filesystem::path& folder);

/** bytes of one compressed 4x4 block for a cache format name, 0 for an unknown name */
size_t texcacheBlockBytes (const std::string& gl);

/** the levels an entry must hold: the source's own chain, one level for BC4 and BC5, else a chain to 1x1 */
std::vector<std::pair<uint32_t, uint32_t>>
texcacheExpectedLevels (const std::string& gl, const std::vector<std::pair<uint32_t, uint32_t>>& sourceLevels);

/** the levels a cache entry describes, or nothing when the meta is not a complete upload of these levels */
std::optional<TexcacheEntry> acceptTexcacheMeta (
    const nlohmann::json& meta, const std::string& gl, const std::vector<std::pair<uint32_t, uint32_t>>& expected,
    uintmax_t blobSize
);

} // namespace WallpaperEngine::Render
