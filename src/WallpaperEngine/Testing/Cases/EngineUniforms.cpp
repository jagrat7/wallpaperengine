#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "WallpaperEngine/Render/Objects/Effects/EngineUniforms.h"

namespace EngineUniforms = WallpaperEngine::Render::Objects::Effects::EngineUniforms;
using Catch::Matchers::WithinAbs;

namespace {
constexpr float kEps = 1e-4f;
constexpr float kSceneW = 1920.0f;
constexpr float kSceneH = 1080.0f;

// the 2D layer projection CImage draws with (Camera's screen projection) and a layer rectangle in
// CImage's scene space: y grows down the screen, w is the image's top edge and y its bottom edge
glm::mat4 screenProjection () { return glm::ortho (-kSceneW / 2, kSceneW / 2, -kSceneH / 2, kSceneH / 2, -1.0f, 1.0f); }

glm::vec4 layerRect (const glm::vec2 centerFromTopLeft, const glm::vec2 size) {
    const glm::vec2 c = centerFromTopLeft - glm::vec2 (kSceneW, kSceneH) / 2.0f;
    return { c.x - size.x / 2, c.y + size.y / 2, c.x + size.x / 2, c.y - size.y / 2 };
}

// CImage's rotation about the layer centre
glm::mat4 rotated (const glm::mat4& mvp, const glm::vec4& rect, const float angle) {
    const glm::vec3 center { (rect.x + rect.z) / 2, (rect.y + rect.w) / 2, 0.0f };
    glm::mat4 rot = glm::translate (glm::mat4 (1.0f), center);
    rot = glm::rotate (rot, -angle, { 0.0f, 0.0f, 1.0f });
    return mvp * glm::translate (rot, -center);
}

// Cursor Ripple's and X-Ray's vertex shaders: pointer (y down) -> layer texture coordinate.
// mul(v, M) is M * v once translated to GLSL, and the matrix reaches GL as stored
glm::vec2 pointerToLayerUv (const glm::mat4& inverse, const glm::vec2 pointer) {
    const glm::vec4 p { pointer.x * 2 - 1, (1 - pointer.y) * 2 - 1, 0.0f, 1.0f };
    const glm::vec4 q = inverse * p;
    const glm::vec2 uv = glm::vec2 (q.x, q.y) / q.w * 0.5f + 0.5f;
    return { uv.x, 1.0f - uv.y };
}

// where a layer texture coordinate lands on screen, y down, through the matrix the layer is drawn with
glm::vec2 layerUvOnScreen (const glm::mat4& mvp, const glm::vec4& rect, const glm::vec2 uv) {
    const glm::vec4 scene { rect.x + uv.x * (rect.z - rect.x), rect.w + uv.y * (rect.y - rect.w), 0.0f, 1.0f };
    const glm::vec4 clip = mvp * scene;
    // the scene framebuffer keeps the top row first, so GL clip y = -1 is the top of the screen
    return { clip.x / clip.w * 0.5f + 0.5f, clip.y / clip.w * 0.5f + 0.5f };
}
} // namespace

TEST_CASE ("only the layer's own material takes the layer alpha as g_UserAlpha", "[uniforms]") {
    // genericimage reads the layer alpha from g_UserAlpha; Opacity's g_UserAlpha is its own Alpha slider
    CHECK (EngineUniforms::userAlphaFromLayer (false));
    CHECK_FALSE (EngineUniforms::userAlphaFromLayer (true));
}

TEST_CASE ("a full-screen layer's effect texture projection is identity", "[uniforms]") {
    const glm::mat4 m = EngineUniforms::textureProjection (screenProjection (), layerRect ({ kSceneW / 2, kSceneH / 2 }, { kSceneW, kSceneH }));

    for (int c = 0; c < 4; c++) {
	for (int r = 0; r < 2; r++) {
	    CHECK_THAT (m[c][r], WithinAbs (c == r ? 1.0f : 0.0f, kEps));
	}
    }
}

TEST_CASE ("the effect quad's corners land on the layer's corners in Wallpaper Engine clip space", "[uniforms]") {
    // a 400x200 layer whose centre sits 300 px from the left and 250 px from the top
    const glm::vec4 rect = layerRect ({ 300, 250 }, { 400, 200 });
    const glm::mat4 m = EngineUniforms::textureProjection (screenProjection (), rect);

    // quad (-1, +1) is the image's top-left: 100 px from the left, 150 px from the top; clip +y is up
    const glm::vec4 topLeft = m * glm::vec4 (-1, 1, 0, 1);
    CHECK_THAT (topLeft.x, WithinAbs (100 / kSceneW * 2 - 1, kEps));
    CHECK_THAT (topLeft.y, WithinAbs (1 - 150 / kSceneH * 2, kEps));

    const glm::vec4 bottomRight = m * glm::vec4 (1, -1, 0, 1);
    CHECK_THAT (bottomRight.x, WithinAbs (500 / kSceneW * 2 - 1, kEps));
    CHECK_THAT (bottomRight.y, WithinAbs (1 - 350 / kSceneH * 2, kEps));
}

TEST_CASE ("the inverse puts the pointer on the texel under it on a scaled, offset, rotated layer", "[uniforms]") {
    const glm::vec4 rect = layerRect ({ 1200, 400 }, { 600, 300 });
    const glm::mat4 mvp = rotated (screenProjection (), rect, 0.5f);
    const glm::mat4 inverse = *EngineUniforms::planeInverse (EngineUniforms::textureProjection (mvp, rect));

    for (const glm::vec2 uv : { glm::vec2 (0.1f, 0.1f), glm::vec2 (0.9f, 0.2f), glm::vec2 (0.5f, 0.5f), glm::vec2 (0.25f, 0.8f) }) {
	const glm::vec2 pointer = layerUvOnScreen (mvp, rect, uv);
	const glm::vec2 back = pointerToLayerUv (inverse, pointer);
	CHECK_THAT (back.x, WithinAbs (uv.x, kEps));
	CHECK_THAT (back.y, WithinAbs (uv.y, kEps));
    }

    // and the identity it replaces got this wrong: it read the pointer as the layer's own uv
    const glm::vec2 pointer = layerUvOnScreen (mvp, rect, { 0.1f, 0.1f });
    const glm::vec2 viaIdentity = pointerToLayerUv (glm::mat4 (1.0f), pointer);
    CHECK_FALSE (std::abs (viaIdentity.x - 0.1f) < 0.05f);
}

TEST_CASE ("the pointer inverse lands on a perspective layer's own plane", "[uniforms]") {
    // CImage's perspective view: a 60 degree camera looking down -z, the layer pushed back to z = -3000
    const float eyeZ = (kSceneH * 0.5f) / std::tan (glm::radians (30.0f));
    const glm::mat4 mvp = glm::perspective (glm::radians (60.0f), kSceneW / kSceneH, 1.0f, eyeZ + 10.0f * kSceneH)
	* glm::lookAt (glm::vec3 (0.0f, 0.0f, eyeZ), glm::vec3 (0.0f), glm::vec3 (0.0f, 1.0f, 0.0f));
    const glm::vec4 rect = layerRect ({ 1200, 400 }, { 1920, 1080 });
    const glm::mat4 projection = EngineUniforms::textureProjection (mvp, rect, -3000.0f);
    const auto inverse = EngineUniforms::planeInverse (projection);
    REQUIRE (inverse.has_value ());

    for (const glm::vec2 quad : { glm::vec2 (-0.8f, 0.6f), glm::vec2 (0.8f, -0.6f), glm::vec2 (0.0f, 0.0f) }) {
	const glm::vec4 clip = projection * glm::vec4 (quad, 0.0f, 1.0f);
	const glm::vec4 q = *inverse * glm::vec4 (clip.x / clip.w, clip.y / clip.w, 0.0f, 1.0f);
	CHECK_THAT (q.x / q.w, WithinAbs (quad.x, kEps));
	CHECK_THAT (q.y / q.w, WithinAbs (quad.y, kEps));

	// a full inverse unprojects onto a plane facing the screen and misses the layer
	const glm::vec4 full = glm::inverse (projection) * glm::vec4 (clip.x / clip.w, clip.y / clip.w, 0.0f, 1.0f);
	CHECK_FALSE ((std::abs (full.x / full.w - quad.x) < 0.01f && quad.x != 0.0f));
    }
}

TEST_CASE ("the pointer inverse refuses a layer collapsed to a line", "[uniforms]") {
    const glm::vec4 flat = layerRect ({ 960, 540 }, { 600, 0 });
    CHECK_FALSE (EngineUniforms::planeInverse (EngineUniforms::textureProjection (screenProjection (), flat)).has_value ());
}

TEST_CASE ("g_PointerState marks the frame the button goes down and holds while it stays down", "[uniforms]") {
    CHECK (EngineUniforms::pointerState (false, false) == glm::vec4 (0, 0, 0, 0));
    CHECK (EngineUniforms::pointerState (true, false) == glm::vec4 (1, 1, 1, 0));
    CHECK (EngineUniforms::pointerState (true, true) == glm::vec4 (1, 1, 0, 0));
    CHECK (EngineUniforms::pointerState (false, true) == glm::vec4 (0, 0, 0, 0));
}

TEST_CASE ("an empty texture slot reads as 2x2, so a mask's uv scale stays 1 instead of 0 / 0", "[uniforms]") {
    const glm::vec4 r = EngineUniforms::EMPTY_TEXTURE_RESOLUTION;
    CHECK (r == glm::vec4 (2, 2, 2, 2));
    // the masked-effect vertex shaders scale uv by g_Texture<n>Resolution.zw / .xy
    CHECK (r.z / r.x == 1.0f);
    CHECK (r.w / r.y == 1.0f);
}

TEST_CASE ("an intermediate pass's effect matrices put each texel where the last pass draws it", "[uniforms]") {
    const glm::vec4 rect = layerRect ({ 1200, 400 }, { 600, 300 });
    const glm::mat4 mvp = rotated (screenProjection (), rect, 0.5f);
    const glm::mat4 quadToScene = EngineUniforms::effectQuadToScene (rect);
    // the first pass draws image-local vertices, 0..size, through CImage's copy projection
    const glm::mat4 copyProjection = glm::ortho (0.0f, 600.0f, 0.0f, 300.0f);

    for (const glm::vec2 uv : { glm::vec2 (0.0f, 0.0f), glm::vec2 (1.0f, 1.0f), glm::vec2 (0.9f, 0.2f), glm::vec2 (0.25f, 0.8f) }) {
	// the last pass draws texcoord (u, v) at this scene position
	const glm::vec4 scene { rect.x + uv.x * (rect.z - rect.x), rect.w + uv.y * (rect.y - rect.w), 0.0f, 1.0f };
	// an intermediate pass's quad holds texcoord (u, v) at (2u - 1, 2v - 1)
	const glm::vec4 quad { uv.x * 2 - 1, uv.y * 2 - 1, 0.0f, 1.0f };
	const glm::vec4 local { uv.x * 600.0f, uv.y * 300.0f, 0.0f, 1.0f };

	const glm::vec4 world = quadToScene * quad;
	CHECK_THAT (world.x, WithinAbs (scene.x, 1e-2f));
	CHECK_THAT (world.y, WithinAbs (scene.y, 1e-2f));

	const glm::vec4 expected = mvp * scene;
	for (const glm::vec4 clip : { mvp * quadToScene * quad, mvp * quadToScene * copyProjection * local }) {
	    CHECK_THAT (clip.x / clip.w, WithinAbs (expected.x / expected.w, kEps));
	    CHECK_THAT (clip.y / clip.w, WithinAbs (expected.y / expected.w, kEps));
	}
    }
}

TEST_CASE ("an intermediate pass's effect model-view-projection is the texture projection", "[uniforms]") {
    // Wallpaper Engine gives a pass that draws to an effect FBO the same matrix for both (0x1401e8030); ours
    // differ only by the y flips of our quad and our scene framebuffer
    const glm::vec4 rect = layerRect ({ 300, 250 }, { 400, 200 });
    const glm::mat4 mvp = rotated (screenProjection (), rect, -0.3f);
    const glm::mat4 flip = glm::scale (glm::mat4 (1.0f), { 1.0f, -1.0f, 1.0f });
    const glm::mat4 effectMvp = flip * mvp * EngineUniforms::effectQuadToScene (rect) * flip;
    const glm::mat4 textureProjection = EngineUniforms::textureProjection (mvp, rect);

    for (int c = 0; c < 4; c++) {
	for (int r = 0; r < 4; r++) {
	    CHECK_THAT (effectMvp[c][r], WithinAbs (textureProjection[c][r], kEps));
	}
    }
}

TEST_CASE ("g_Texture<n>Texel is one texel's uv size and the texture size", "[uniforms]") {
    const glm::vec4 texel = EngineUniforms::texel ({ 1024.0f, 512.0f, 1000.0f, 500.0f });
    CHECK (texel == glm::vec4 (1.0f / 1024.0f, 1.0f / 512.0f, 1024.0f, 512.0f));

    // an empty slot is a 2x2 texture
    CHECK (EngineUniforms::texel (EngineUniforms::EMPTY_TEXTURE_RESOLUTION) == glm::vec4 (0.5f, 0.5f, 2.0f, 2.0f));
}
