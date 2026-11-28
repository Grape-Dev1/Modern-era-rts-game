#pragma once

// RTS camera: orbits a ground point. Tilts from an angled side view to (nearly)
// straight down, and keeps a minimum height so the player never gets a close-up.

#include <glm/glm.hpp>

namespace rts::render {

struct CameraLimits {
    float minHeight = 45.0f;    // metres above the ground at the focus point
    float maxHeight = 750.0f;
    float minPitchDeg = 35.0f;  // angled side view
    float maxPitchDeg = 89.0f;  // top-down (90 would make the up vector degenerate)
    float fovYDeg = 45.0f;
};

struct Ray {
    glm::vec3 origin;
    glm::vec3 dir;  // normalised
};

class RtsCamera {
public:
    explicit RtsCamera(CameraLimits limits = {}) : limits_(limits) { clamp(); }

    // World is Y-up; the simulation's (x, y) maps to world (x, z).
    glm::vec2 focus{512.0f, 512.0f};
    float focusHeight = 0.0f;  // terrain height under the focus
    float yawDeg = 45.0f;
    float pitchDeg = 55.0f;
    float height = 260.0f;     // camera height above focusHeight

    void pan(glm::vec2 screenDelta);  // in metres, relative to the view direction
    void zoom(float steps);           // positive = closer
    void rotate(float degrees) { yawDeg += degrees; }
    void tilt(float degrees) { pitchDeg += degrees; clamp(); }
    void clamp();
    void clampFocus(glm::vec2 mapSize);

    glm::vec3 eye() const;
    glm::vec3 target() const { return {focus.x, focusHeight, focus.y}; }
    glm::mat4 view() const;
    glm::mat4 projection(float aspect) const;
    glm::mat4 viewProj(float aspect) const { return projection(aspect) * view(); }

    // Ray through a pixel (0,0 = top left).
    Ray screenRay(glm::vec2 pixel, glm::vec2 viewport) const;
    // World position to pixel; false if behind the camera.
    bool worldToScreen(glm::vec3 world, glm::vec2 viewport, glm::vec2& outPixel) const;

    const CameraLimits& limits() const { return limits_; }

private:
    CameraLimits limits_;
};

}  // namespace rts::render
