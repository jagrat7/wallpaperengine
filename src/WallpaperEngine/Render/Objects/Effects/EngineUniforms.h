#pragma once

// Values Wallpaper Engine 2.8.52 feeds effect shaders, worked out from its uniform switch
// (0x1400d8250). Pure, so it is tested without a GL context
namespace WallpaperEngine::Render::Objects::Effects::EngineUniforms {

/**
 * Wallpaper Engine never sets g_UserAlpha itself: the layer's alpha reaches its own material through
 * g_Alpha and g_Color4, and an effect's g_UserAlpha is that effect's "alpha" material value. Our
 * genericimage shaders read the layer alpha from g_UserAlpha, so only the layer's own material
 * passes take it
 */
[[nodiscard]] constexpr bool userAlphaFromLayer (const bool effectPass) { return !effectPass; }
} // namespace WallpaperEngine::Render::Objects::Effects::EngineUniforms
