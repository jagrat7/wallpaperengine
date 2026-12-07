#pragma once

#include "WallpaperEngine/Render/Wallpapers/CScene.h"
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include "WallpaperEngine/Data/Model/Wallpaper.h"

namespace WallpaperEngine::Render::Wallpapers {
class CScene;
}

namespace WallpaperEngine::Render {
using namespace WallpaperEngine::Data::Model;

/**
 * Camera shake as Wallpaper Engine computes it (wallpaper64.exe 2.8.52, FUN_140195650): a
 * deterministic Lissajous pan added to both eye and center, so the view translates without
 * turning. With t = speed² · time and r = roughness³:
 *   v = (cos t, sin 1.333t, sin t)                      (z is 0 in orthographic scenes)
 *   v = v̂ · |v|^r                                      (only when r > 0.001 and r != 1)
 *   offset = v · amplitude · 0.1                         (perspective scenes, world units)
 *   offset = v · amplitude · 0.01 · canvasHeight         (orthographic scenes, canvas pixels)
 */
glm::vec3
cameraShakeOffset (float time, float speed, float amplitude, float roughness, bool orthographic, float canvasHeight);

class Camera {
public:
    Camera (Wallpapers::CScene& scene, const SceneData::Camera& camera);
    ~Camera ();

    void setOrthogonalProjection (const float width, const float height);
    /** Perspective-camera scenes (general.orthogonalprojection == null): fov-driven
     *  projection + the authored eye/center/up view. width/height only set aspect
     *  and the layout dims. */
    void setPerspectiveProjection (const float width, const float height);
    void setScriptedView (const glm::vec3& eye, const glm::vec3& center);
    /** Per frame: applies general.camerashake at the scene time (zero offset while it's off). */
    void update (float time);

    [[nodiscard]] const glm::vec3& getCenter () const;
    [[nodiscard]] const glm::vec3& getEye () const;
    [[nodiscard]] const glm::vec3& getUp () const;
    /** The camera shake added to eye and center this frame; getEye/getCenter leave it out. */
    [[nodiscard]] const glm::vec3& getShakeOffset () const;
    [[nodiscard]] const glm::mat4& getProjection () const;
    [[nodiscard]] const glm::mat4& getScreenProjection () const;
    [[nodiscard]] const glm::mat4& getLookAt () const;
    [[nodiscard]] Wallpapers::CScene& getScene () const;
    [[nodiscard]] bool isOrthogonal () const;
    [[nodiscard]] float getWidth () const;
    [[nodiscard]] float getHeight () const;
    /** The scene fov, clamped to 0.1–179.9 degrees like Wallpaper Engine */
    [[nodiscard]] float getFov () const;
    /** general.perspectiveoverridefov (default 95): the fov of perspective objects in an ortho scene */
    [[nodiscard]] float getOverrideFov () const;
    [[nodiscard]] float getNearZ () const;
    [[nodiscard]] float getFarZ () const;

private:
    void updateView ();

    float m_width;
    float m_height;
    bool m_isOrthogonal = false;
    glm::mat4 m_projection = {};
    bool m_hasScriptedView = false;
    glm::vec3 m_scriptedEye = {};
    glm::vec3 m_scriptedCenter = {};
    glm::mat4 m_screenProjection = glm::mat4 (1.0f);
    glm::mat4 m_lookat = {};
    glm::vec3 m_shakeOffset = {};
    float m_canvasHeight = 0.0f;
    const SceneData::Camera& m_camera;
    Wallpapers::CScene& m_scene;
};
} // namespace WallpaperEngine::Render
