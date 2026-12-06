#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "WallpaperEngine/Data/Utils/Sha256.h"
#include "WallpaperEngine/Render/TexcacheMeta.h"

using WallpaperEngine::Data::Utils::Sha256;
using WallpaperEngine::Data::Utils::sha256_hex;
using WallpaperEngine::Render::acceptTexcacheMeta;
using WallpaperEngine::Render::texcacheBlockBytes;
using WallpaperEngine::Render::texcacheExpectedLevels;
using WallpaperEngine::Render::texcacheHasEntries;
using WallpaperEngine::Render::TexcacheKey;
using Levels = std::vector<std::pair<uint32_t, uint32_t>>;

namespace {
const std::string DIGEST (64, 'a');
constexpr uint32_t UNKNOWN = 0xFFFFFFFF;

nlohmann::json entry (const std::string& gl, const Levels& levels) {
    nlohmann::json mips = nlohmann::json::array ();
    for (const auto& [w, h] : levels) {
	mips.push_back ({ w, h, static_cast<uint64_t> ((w + 3) / 4) * ((h + 3) / 4) * texcacheBlockBytes (gl) });
    }
    return { { "gl", gl }, { "mips", mips }, { "enc", 2 }, { "key", 2 }, { "bc_sha256", DIGEST } };
}

uintmax_t total (const nlohmann::json& meta) {
    uintmax_t sum = 0;
    for (const auto& m : meta["mips"]) {
	sum += m[2].get<uintmax_t> ();
    }
    return sum;
}

std::string
key (uint32_t format, uint32_t fif, const std::vector<std::tuple<uint32_t, uint32_t, std::string>>& levels) {
    TexcacheKey k (format, fif, static_cast<uint32_t> (levels.size ()));
    for (const auto& [w, h, bytes] : levels) {
	k.addLevel (w, h, bytes.data (), bytes.size ());
    }
    return k.name ();
}

std::string range (int n) {
    std::string s;
    for (int i = 0; i < n; i++) {
	s.push_back (static_cast<char> (i));
    }
    return s;
}
} // namespace

TEST_CASE ("Streaming sha256 matches the one-shot digest across chunk sizes", "[texcache]") {
    CHECK (sha256_hex ("abc", 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    std::string mib (1 << 20, '\0');
    for (size_t i = 0; i < mib.size (); i++) {
	mib[i] = static_cast<char> (i & 255);
    }
    const std::string want = "fbbab289f7f94b25736c58be46a994c441fd02552cc6022352e3d86d2fab7c83";
    CHECK (sha256_hex (mib.data (), mib.size ()) == want);
    for (const size_t chunk : { size_t (1), size_t (55), size_t (64), size_t (1000) }) {
	Sha256 sha;
	for (size_t off = 0; off < mib.size (); off += chunk) {
	    sha.update (mib.data () + off, std::min (chunk, mib.size () - off));
	}
	CHECK (sha.hexdigest () == want);
    }
}

TEST_CASE ("Texcache keys match the producer's golden vectors", "[texcache]") {
    CHECK (
	key (0, UNKNOWN, { { 2, 1, "\x01\x02\x03\x04\x05\x06\x07\x08" } })
	== "v2-f5a3090517709de97c15f942eb1061cd24ff99c8995036755221aa4e1c4dfab1"
    );
    CHECK (
	key (8, UNKNOWN, { { 4, 4, range (32) }, { 2, 2, std::string (8, '\0') } })
	== "v2-df6780f11c876cda1c83c85e56138d547e1cdbda5957853b7825656a17c5299c"
    );
    CHECK (
	key (8, UNKNOWN, { { 4, 4, range (32) }, { 2, 2, std::string ("\x01") + std::string (7, '\0') } })
	== "v2-078496c5122a7a9f6bc484bdbb6032731870661f2e77678ae0587ac70f57d597"
    );
    CHECK (
	key (9, UNKNOWN, { { 4, 8, range (32) } })
	== "v2-9a012fe0fb8b1ff5564a005a2431899e4f758757a8dac618802713b80fac376e"
    );
    CHECK (
	key (0, 13, { { 1, 1, "PNGDATA" } }) == "v2-a5e45355527c03cc0130991f50af34abedb05d82a278d4ad32d22ad541983122"
    );
}

TEST_CASE ("Texcache expected levels keep supplied chains and grow a single BC7 level to 1x1", "[texcache]") {
    CHECK (texcacheExpectedLevels ("BC7", { { 5, 3 } }) == Levels { { 5, 3 }, { 2, 1 }, { 1, 1 } });
    CHECK (texcacheExpectedLevels ("BC5", { { 5, 3 } }) == Levels { { 5, 3 } });
    CHECK (texcacheExpectedLevels ("BC4", { { 5, 3 } }) == Levels { { 5, 3 } });
    CHECK (texcacheExpectedLevels ("BC7", { { 820, 532 }, { 410, 266 } }) == Levels { { 820, 532 }, { 410, 266 } });
}

TEST_CASE ("Texcache meta accepts an entry with the expected levels and gives each level its offset", "[texcache]") {
    const Levels levels { { 820, 532 }, { 410, 266 }, { 205, 133 } };
    for (const std::string gl : { "BC4", "BC5", "BC7" }) {
	const auto meta = entry (gl, levels);
	const auto accepted = acceptTexcacheMeta (meta, gl, levels, total (meta));
	REQUIRE (accepted.has_value ());
	REQUIRE (accepted->levels.size () == 3);
	CHECK (accepted->levels[1].width == 410);
	CHECK (accepted->levels[1].offset == accepted->levels[0].bytes);
	CHECK (accepted->digest == DIGEST);
    }
    const auto bc4 = entry ("BC4", { { 5, 5 } });
    CHECK (bc4["mips"][0][2] == 32);
}

TEST_CASE ("Texcache meta refuses a missing, stale or unknown revision or key version", "[texcache]") {
    const Levels levels { { 64, 32 } };
    const auto meta = entry ("BC7", levels);
    const auto size = total (meta);
    for (const char* field : { "enc", "key" }) {
	auto missing = meta;
	missing.erase (field);
	CHECK_FALSE (acceptTexcacheMeta (missing, "BC7", levels, size).has_value ());
	for (const nlohmann::json bad :
	     { nlohmann::json (1), nlohmann::json (3), nlohmann::json (true), nlohmann::json ("2") }) {
	    auto wrong = meta;
	    wrong[field] = bad;
	    CHECK_FALSE (acceptTexcacheMeta (wrong, "BC7", levels, size).has_value ());
	}
    }
    auto undigested = meta;
    undigested.erase ("bc_sha256");
    CHECK_FALSE (acceptTexcacheMeta (undigested, "BC7", levels, size).has_value ());
    auto badDigest = meta;
    badDigest["bc_sha256"] = "XYZ";
    CHECK_FALSE (acceptTexcacheMeta (badDigest, "BC7", levels, size).has_value ());
}

TEST_CASE ("Texcache meta refuses an entry that does not match the expected levels or the blob", "[texcache]") {
    const Levels levels { { 64, 32 }, { 32, 16 }, { 16, 8 } };
    const auto meta = entry ("BC7", levels);
    const auto size = total (meta);
    CHECK_FALSE (acceptTexcacheMeta (meta, "BC5", levels, size).has_value ());
    CHECK_FALSE (acceptTexcacheMeta (meta, "BC7", { { 32, 64 }, { 16, 32 }, { 8, 16 } }, size).has_value ());
    CHECK_FALSE (acceptTexcacheMeta (meta, "BC7", { { 64, 32 }, { 32, 16 } }, size).has_value ());
    CHECK_FALSE (acceptTexcacheMeta (meta, "BC7", levels, size + 1).has_value ());
    CHECK_FALSE (acceptTexcacheMeta (meta, "BC7", levels, size - 1).has_value ());

    auto prefix = entry ("BC7", { { 64, 32 }, { 32, 16 } });
    CHECK_FALSE (acceptTexcacheMeta (prefix, "BC7", levels, total (prefix)).has_value ());

    auto shortLevel = meta;
    shortLevel["mips"][0][2] = 0;
    CHECK_FALSE (acceptTexcacheMeta (shortLevel, "BC7", levels, size).has_value ());

    auto huge = meta;
    huge["mips"][0][0] = 4294967297ULL;
    CHECK_FALSE (acceptTexcacheMeta (huge, "BC7", levels, size).has_value ());

    auto negative = meta;
    negative["mips"][0][2] = -1;
    CHECK_FALSE (acceptTexcacheMeta (negative, "BC7", levels, size).has_value ());
}

TEST_CASE ("Texcache meta refuses malformed fields without throwing", "[texcache]") {
    const Levels levels { { 16, 16 } };
    const auto meta = entry ("BC7", levels);
    const auto size = total (meta);
    auto numericGl = meta;
    numericGl["gl"] = 7;
    CHECK_FALSE (acceptTexcacheMeta (numericGl, "BC7", levels, size).has_value ());
    auto noMips = meta;
    noMips.erase ("mips");
    CHECK_FALSE (acceptTexcacheMeta (noMips, "BC7", levels, size).has_value ());
    auto stringLevel = meta;
    stringLevel["mips"][0] = "16x16";
    CHECK_FALSE (acceptTexcacheMeta (stringLevel, "BC7", levels, size).has_value ());
    CHECK_FALSE (acceptTexcacheMeta (nlohmann::json::array (), "BC7", levels, size).has_value ());
    CHECK_FALSE (acceptTexcacheMeta (meta, "BC7", {}, size).has_value ());
}

TEST_CASE ("Texcache lookups are skipped while the cache folder holds nothing", "[texcache]") {
    const auto folder = std::filesystem::temp_directory_path () / ("lwe-texcache-" + std::to_string (::getpid ()));
    std::filesystem::remove_all (folder);

    CHECK_FALSE (texcacheHasEntries (folder));

    std::filesystem::create_directories (folder);
    CHECK_FALSE (texcacheHasEntries (folder));

    std::ofstream (folder / ("v2-" + DIGEST + ".meta")) << "{}";
    CHECK (texcacheHasEntries (folder));

    std::filesystem::remove_all (folder);
}
