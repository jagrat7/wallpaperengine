#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

#include "WallpaperEngine/Assets/AssetLocator.h"
#include "WallpaperEngine/Render/Objects/CText.h"

using WallpaperEngine::Render::Objects::CText;

namespace {
void write (const std::filesystem::path& path, const std::string& text) {
    std::filesystem::create_directories (path.parent_path ());
    std::ofstream (path, std::ios::binary) << text;
}
} // namespace

TEST_CASE ("text objects naming the same font share one read of it", "[text]") {
    const auto base = std::filesystem::temp_directory_path () / ("lwe-shared-fonts-" + std::to_string (::getpid ()));
    std::filesystem::remove_all (base);
    write (base / "wallpaper" / "fonts" / "a.ttf", "first font bytes");
    write (base / "wallpaper" / "fonts" / "b.ttf", "second");
    std::filesystem::create_directories (base / "assets");
    const auto locator = WallpaperEngine::Assets::setupWebAssetLocator ((base / "wallpaper").string (), base / "assets");

    auto first = CText::readFont (*locator, "fonts/a.ttf");
    const auto second = CText::readFont (*locator, "fonts/a.ttf");
    auto other = CText::readFont (*locator, "fonts/b.ttf");

    REQUIRE (first == second);
    REQUIRE (std::string (first->begin (), first->end ()) == "first font bytes");
    REQUIRE (std::string (other->begin (), other->end ()) == "second");

    SECTION ("a font nobody holds any more is read again") {
	write (base / "wallpaper" / "fonts" / "b.ttf", "changed");
	const std::weak_ptr<const std::vector<uint8_t>> watch = other;
	other.reset ();
	REQUIRE (watch.expired ());
	const auto again = CText::readFont (*locator, "fonts/b.ttf");
	REQUIRE (std::string (again->begin (), again->end ()) == "changed");
    }

    first.reset ();
    std::filesystem::remove_all (base);
}
