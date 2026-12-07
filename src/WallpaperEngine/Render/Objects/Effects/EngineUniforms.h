#pragma once

#include <glm/mat4x4.hpp>
#include <optional>
#include <glm/vec4.hpp>

// Values Wallpaper Engine 2.8.52 feeds effect shaders, worked out from its uniform switch
// (0x1400d8250) and its per-pass matrix builder (0x1401e8030). Pure, so it is tested without a
// GL context
namespace WallpaperEngine::Render::Objects::Effects::EngineUniforms {

/**
 * g_EffectTextureProjectionMatrix: maps the layer's effect quad, [-1,1] with +y at the image's
 * top row, to clip space with +y at the top of the screen, the D3D convention Wallpaper Engine's
 * shaders are written for. Wallpaper Engine builds it as the layer's model-view-projection times
 * scale(width / 2, height / 2). Our scene framebuffer stores the screen's top row first (GL clip
 * y = -1 at the top), so clip y is flipped to Wallpaper Engine's convention
 *
 * @param screenMvp The matrix the layer's final pass draws its scene-space rectangle with
 * @param rect The layer's scene-space rectangle as CImage keeps it: x = left, z = right,
 *             w = the edge showing the image's top row, y = the edge showing its bottom row
 * @param z The depth the quad is drawn at: the layer's origin z for a perspective layer, else 0
 */
[[nodiscard]] glm::mat4 textureProjection (const glm::mat4& screenMvp, const glm::vec4& rect, float z = 0.0f);

/**
 * The inverse effect shaders use to take a screen position (clip x and y, z = 0, w = 1) back onto the layer's quad.
 * Only the quad's plane (quad z = 0) is inverted, as a 2D homography: a full 4x4 inverse would unproject onto a
 * plane parallel to the screen, which for a perspective layer is not the layer's plane. For a layer drawn without
 * perspective the two agree
 *
 * @return Nothing when the layer has collapsed to a line or a point, or the result isn't finite
 */
[[nodiscard]] std::optional<glm::mat4> planeInverse (const glm::mat4& quadToClip);

/**
 * Maps the [-1,1] quad an intermediate effect pass draws to the layer's scene-space rectangle, so each texel lands
 * where the last pass draws it. For a pass that draws to an effect FBO, Wallpaper Engine sets g_EffectModelMatrix and
 * g_EffectModelViewProjectionMatrix to scale(width / 2, height / 2) times the layer's model and model-view-projection
 * (0x1401e8030, uniforms 0x13 and 0x14); the pass that draws the layer gets them unscaled. Our quad's y = -1 holds
 * texture row 0, which the last pass draws at rect.w
 *
 * @param rect The layer's scene-space rectangle as CImage keeps it (see textureProjection)
 */
[[nodiscard]] glm::mat4 effectQuadToScene (const glm::vec4& rect, float z = 0.0f);

/**
 * Wallpaper Engine never sets g_UserAlpha itself: the layer's alpha reaches its own material through
 * g_Alpha and g_Color4, and an effect's g_UserAlpha is that effect's "alpha" material value. Our
 * genericimage shaders read the layer alpha from g_UserAlpha, so only the layer's own material
 * passes take it
 */
// g_Texture0Resolution to g_Texture9Resolution are the slots Wallpaper Engine fills (uniforms 0x3e to 0x47)
inline constexpr int RESOLUTION_SLOTS = 10;

/**
 * g_Texture<n>Resolution for a slot with nothing bound: Wallpaper Engine reports it as a 2x2 texture
 * (0x1400d8250, cases 0x3e to 0x47, null branch). Zero would make a shader's uv scale divide by zero
 */
inline const glm::vec4 EMPTY_TEXTURE_RESOLUTION { 2.0f, 2.0f, 2.0f, 2.0f };

/**
 * g_Texture<n>Texel: one texel's size in uv and the texture's size, (1 / width, 1 / height, width, height), from the
 * texture size g_Texture<n>Resolution reports first; an empty slot reports (0.5, 0.5, 2, 2) (0x1400d8250, cases 0x48
 * to 0x51)
 *
 * @param resolution The slot's g_Texture<n>Resolution
 */
[[nodiscard]] constexpr glm::vec4 texel (const glm::vec4& resolution) {
    return { 1.0f / resolution.x, 1.0f / resolution.y, resolution.x, resolution.y };
}

/**
 * g_PointerState: x and y hold 1 while the left button is down, z is 1 only on the frame it went
 * down and w stays 0 (0x1400d8250, case 0x6a, from the button bits at +0xa4)
 *
 * @param down Whether the left button is held this frame
 * @param wasDown Whether it was held on the frame before
 */
[[nodiscard]] glm::vec4 pointerState (bool down, bool wasDown);

[[nodiscard]] constexpr bool userAlphaFromLayer (const bool effectPass) { return !effectPass; }
} // namespace WallpaperEngine::Render::Objects::Effects::EngineUniforms
