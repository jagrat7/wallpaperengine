#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <unistd.h>

#include "WallpaperEngine/Assets/AssetLocator.h"
#include "WallpaperEngine/Render/Shaders/Shader.h"
#include "WallpaperEngine/Render/Shaders/ShaderUnit.h"

using namespace WallpaperEngine::Assets;
using namespace WallpaperEngine::FileSystem;
using namespace WallpaperEngine::Render::Shaders;

namespace {
struct ShaderFolder {
    ShaderFolder () :
	root (std::filesystem::temp_directory_path () / ("lwe-compatibility-rewrites-" + std::to_string (::getpid ()))) {
	std::filesystem::remove_all (this->root);
	std::filesystem::create_directories (this->root / "shaders");
    }
    ~ShaderFolder () { std::filesystem::remove_all (this->root); }

    void write (const std::string& name, const std::string& text) const {
	std::ofstream (this->root / "shaders" / name) << text;
    }

    [[nodiscard]] AssetLocator locator () const {
	auto container = std::make_unique<Container> ();
	container->mount (this->root, "/");
	return AssetLocator (std::move (container));
    }

    const std::filesystem::path root;
};

std::string vertexOf (const AssetLocator& locator, const std::string& name) {
    const ComboMap combos;
    const TextureMap textures;
    const ShaderConstantMap constants;
    Shader shader (locator, name, combos, combos, textures, textures, constants, constants);
    return shader.vertex ();
}
} // namespace

// The rewrites of a vertex unit depend on the fragment it is linked to: the same vertex source widens its vec2 varying
// only when the fragment reads it as a vec4, so a kept rewrite must not be handed to a unit with another link.
TEST_CASE ("kept compatibility rewrites follow the linked unit", "[shaders]") {
    const ShaderFolder folder;
    const std::string vertex = "attribute vec3 a_Position;\n"
			       "attribute vec2 a_TexCoord;\n"
			       "varying vec2 v_TexCoord;\n"
			       "void main() {\n"
			       "\tgl_Position = vec4(a_Position, 1.0);\n"
			       "\tv_TexCoord = a_TexCoord;\n"
			       "}\n";
    folder.write ("wide.vert", vertex);
    folder.write ("narrow.vert", vertex);
    folder.write ("wide.frag", "varying vec4 v_TexCoord;\nvoid main() {\n\tgl_FragColor = v_TexCoord;\n}\n");
    folder.write ("narrow.frag", "varying vec2 v_TexCoord;\nvoid main() {\n\tgl_FragColor = vec4(v_TexCoord, 0.0, 1.0);\n}\n");
    const auto locator = folder.locator ();

    ShaderUnit::forgetCompatibilityRewrites ();
    const std::string wide = vertexOf (locator, "wide");
    const std::string narrow = vertexOf (locator, "narrow");

    CHECK (wide.find ("varying vec4 v_TexCoord;") != std::string::npos);
    CHECK (narrow.find ("varying vec2 v_TexCoord;") != std::string::npos);
    CHECK (narrow.find ("varying vec4 v_TexCoord;") == std::string::npos);

    SECTION ("a kept rewrite is the one compiling again gives") {
	const std::string kept = vertexOf (locator, "wide");
	ShaderUnit::forgetCompatibilityRewrites ();

	CHECK (kept == wide);
	CHECK (vertexOf (locator, "wide") == wide);
    }
}
