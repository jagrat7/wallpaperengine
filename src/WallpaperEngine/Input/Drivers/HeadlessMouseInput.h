#pragma once

#include "WallpaperEngine/Input/MouseInput.h"

namespace WallpaperEngine::Input::Drivers {
/**
 * Mouse input for off-screen rendering: there is no pointer, so the wallpaper sees it resting
 * in the middle of the screen with no buttons held
 */
class HeadlessMouseInput final : public MouseInput {
public:
    void update () override { }
    [[nodiscard]] glm::dvec2 position () const override { return { 0.0, 0.0 }; }
    [[nodiscard]] glm::dvec2 normalized () const override { return { 0.5, 0.5 }; }
    [[nodiscard]] bool hasPointer () const override { return false; }
    [[nodiscard]] MouseClickStatus leftClick () const override { return Released; }
    [[nodiscard]] MouseClickStatus rightClick () const override { return Released; }
};
} // namespace WallpaperEngine::Input::Drivers
