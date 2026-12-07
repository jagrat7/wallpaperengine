#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "Camera.h"
#include "WallpaperEngine/Logging/Log.h"

using namespace WallpaperEngine;
using namespace WallpaperEngine::Render;

namespace {
// Wallpaper Engine clamps the effective fov to this range before building a projection
// (FUN_140185270); perspectiveoverridefov replaces fov in orthographic scenes
float clampFov (const float degrees) { return std::clamp (degrees, 0.1f, 179.9f); }
} // namespace

glm::vec3 WallpaperEngine::Render::cameraShakeOffset (
    const float time, const float speed, const float amplitude, const float roughness, const bool orthographic,
    const float canvasHeight
) {
    const float exponent = std::pow (roughness, 3.0f);
    const float t = speed * speed * time;
    glm::vec3 v { std::cos (t), std::sin (t * 1.333f), orthographic ? 0.0f : std::sin (t) };
    float scale = amplitude * 0.1f;
    if (orthographic) {
	scale *= canvasHeight * 0.1f;
    }

    if (exponent > 0.001f && exponent != 1.0f) {
	const float length = glm::length (v);
	if (length > 0.0f) {
	    v *= std::pow (length, exponent) / length;
	}
    }

    return v * scale;
}

Camera::Camera (Wallpapers::CScene& scene, const SceneData::Camera& camera) :
    m_width (0), m_height (0), m_camera (camera), m_scene (scene) {
    // get the lookat position
    // TODO: ENSURE THIS IS ONLY USED WHEN NOT DOING AN ORTOGRAPHIC CAMERA AS IT THROWS OFF POINTS
    this->m_lookat = glm::lookAt (this->getEye (), this->getCenter (), this->getUp ());
}

Camera::~Camera () = default;

const glm::vec3& Camera::getCenter () const {
    return this->m_hasScriptedView ? this->m_scriptedCenter : this->m_camera.configuration.center;
}

const glm::vec3& Camera::getEye () const {
    return this->m_hasScriptedView ? this->m_scriptedEye : this->m_camera.configuration.eye;
}

const glm::vec3& Camera::getUp () const { return this->m_camera.configuration.up; }

const glm::vec3& Camera::getShakeOffset () const { return this->m_shakeOffset; }

const glm::mat4& Camera::getProjection () const { return this->m_projection; }

const glm::mat4& Camera::getScreenProjection () const { return this->m_screenProjection; }

const glm::mat4& Camera::getLookAt () const { return this->m_lookat; }

bool Camera::isOrthogonal () const { return this->m_isOrthogonal; }

Wallpapers::CScene& Camera::getScene () const { return this->m_scene; }

float Camera::getWidth () const { return this->m_width; }

float Camera::getHeight () const { return this->m_height; }

float Camera::getFov () const { return clampFov (this->m_camera.projection.fov->value->getFloat ()); }

float Camera::getOverrideFov () const { return clampFov (this->m_camera.projection.overrideFov->value->getFloat ()); }

float Camera::getNearZ () const { return this->m_camera.projection.nearz->value->getFloat (); }

float Camera::getFarZ () const { return this->m_camera.projection.farz->value->getFloat (); }

void Camera::setOrthogonalProjection (const float width, const float height) {
    float zoom = this->m_camera.projection.zoom->value->getFloat ();
    if (zoom <= 0.0f) {
	zoom = 1.0f;
    }

    this->m_width = width / zoom;
    this->m_height = height / zoom;
    this->m_canvasHeight = height;

    const float halfRange = std::max (this->m_camera.projection.farz->value->getFloat (), 1000.0f);

    this->m_projection = glm::ortho<float> (
	-this->m_width / 2.0, this->m_width / 2.0, -this->m_height / 2.0, this->m_height / 2.0, -halfRange, halfRange
    );
    // 2D content uses the same matrix here (ortho scene = screen space already)
    this->m_screenProjection = this->m_projection;
    this->m_isOrthogonal = true;
    this->updateView ();
}
void Camera::setPerspectiveProjection (const float width, const float height) {
    this->m_width = width;
    this->m_height = height;
    this->m_canvasHeight = height;

    const float nearZ = std::max (this->getNearZ (), 0.01f);
    const float farZ = std::max (this->getFarZ (), nearZ + 1.0f);

    this->m_projection = glm::scale (glm::mat4 (1.0f), glm::vec3 (1.0f, -1.0f, 1.0f))
	* glm::perspective (glm::radians (this->getFov ()), width / height, nearZ, farZ);
    const float halfRange = std::max (farZ, 1000.0f);
    this->m_screenProjection
	= glm::ortho<float> (-width / 2.0f, width / 2.0f, -height / 2.0f, height / 2.0f, -halfRange, halfRange);
    this->m_isOrthogonal = false;
    this->updateView ();
}

void Camera::setScriptedView (const glm::vec3& eye, const glm::vec3& center) {
    static const bool s_camProbe = getenv ("LWE_CAMPROBE") != nullptr;
    static int s_camProbeCount = 0;
    if (s_camProbe && s_camProbeCount < 40 && ++s_camProbeCount > 0) {
	sLog.out (
	    "LWE-CAMPROBE eye=(", eye.x, ",", eye.y, ",", eye.z, ") center=(", center.x, ",", center.y, ",",
	    center.z, ")"
	);
    }
    const glm::vec3 d = center - eye;
    if (!std::isfinite (eye.x + eye.y + eye.z + center.x + center.y + center.z)
	|| glm::dot (d, d) < 1e-12f) {
	return;
    }
    this->m_hasScriptedView = true;
    this->m_scriptedEye = eye;
    this->m_scriptedCenter = center;

    this->updateView ();
}

void Camera::update (const float time) {
    const auto& shake = this->m_camera.shake;
    const glm::vec3 offset = shake.enabled->value->getBool ()
	? cameraShakeOffset (
	      time, shake.speed->value->getFloat (), shake.amplitude->value->getFloat (),
	      shake.roughness->value->getFloat (), this->m_isOrthogonal, this->m_canvasHeight
	  )
	: glm::vec3 (0.0f);

    if (offset == this->m_shakeOffset) {
	return;
    }

    this->m_shakeOffset = offset;
    this->updateView ();
}

void Camera::updateView () {
    if (this->m_isOrthogonal) {
	// the authored eye/center is editor-viewport state, runtime-inert; only the shake moves
	// the view, panning it like Wallpaper Engine's eye += offset. Ortho layout space here is
	// y-down (origins are flipped from the scene's y-up), so the pan's y is flipped too
	const glm::vec3& offset = this->m_shakeOffset;
	this->m_lookat = glm::translate (glm::mat4 (1.0f), glm::vec3 (-offset.x, offset.y, -offset.z));
	return;
    }

    // a perspective scene's authored (or scripted) eye/center/up is the runtime view
    this->m_lookat
	= glm::lookAt (this->getEye () + this->m_shakeOffset, this->getCenter () + this->m_shakeOffset, this->getUp ());
}
