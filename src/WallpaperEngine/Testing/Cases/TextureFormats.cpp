#include <catch2/catch_test_macros.hpp>

#include "WallpaperEngine/Render/CTexture.h"

using namespace WallpaperEngine::Render;

// Wallpaper Engine creates a texture in the Direct3D format its file format maps to (0x1400d2970): RG1616F is
// R16G16_FLOAT and R16F is R16_FLOAT. Their pixels are half floats and must reach GL as such
TEST_CASE ("half-float textures upload as half floats", "[textures]") {
    const auto rg = CTexture::pixelUpload (TextureFormat_RG1616f);
    REQUIRE (rg.has_value ());
    CHECK (rg->internalFormat == GL_RG16F);
    CHECK (rg->format == GL_RG);
    CHECK (rg->type == GL_HALF_FLOAT);
    CHECK (rg->bytesPerPixel == 4);

    const auto r = CTexture::pixelUpload (TextureFormat_R16f);
    REQUIRE (r.has_value ());
    CHECK (r->internalFormat == GL_R16F);
    CHECK (r->format == GL_RED);
    CHECK (r->type == GL_HALF_FLOAT);
    CHECK (r->bytesPerPixel == 2);

    // RGBA16161616F and RGB161616F both become R16G16B16A16_FLOAT, four half floats per pixel
    for (const auto format : { TextureFormat_RGBA16161616f, TextureFormat_RGB161616f }) {
	const auto rgba = CTexture::pixelUpload (format);
	REQUIRE (rgba.has_value ());
	CHECK (rgba->internalFormat == GL_RGBA16F);
	CHECK (rgba->format == GL_RGBA);
	CHECK (rgba->type == GL_HALF_FLOAT);
	CHECK (rgba->bytesPerPixel == 8);
    }
}

TEST_CASE ("8-bit textures keep their byte uploads", "[textures]") {
    const auto argb = CTexture::pixelUpload (TextureFormat_ARGB8888);
    REQUIRE (argb.has_value ());
    CHECK ((argb->internalFormat == GL_RGBA8 && argb->format == GL_RGBA && argb->type == GL_UNSIGNED_BYTE));
    CHECK (argb->bytesPerPixel == 4);

    const auto rg = CTexture::pixelUpload (TextureFormat_RG88);
    REQUIRE (rg.has_value ());
    CHECK ((rg->internalFormat == GL_RG8 && rg->format == GL_RG && rg->type == GL_UNSIGNED_BYTE && rg->bytesPerPixel == 2));

    const auto r = CTexture::pixelUpload (TextureFormat_R8);
    REQUIRE (r.has_value ());
    CHECK ((r->internalFormat == GL_R8 && r->format == GL_RED && r->type == GL_UNSIGNED_BYTE && r->bytesPerPixel == 1));

    // block compressed formats go through glCompressedTexImage2D instead
    CHECK_FALSE (CTexture::pixelUpload (TextureFormat_DXT5).has_value ());
}
