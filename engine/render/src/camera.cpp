#include "rts/render/camera.hpp"

#include <algorithm>
#include <cmath>

#include <glm/gtc/matrix_transform.hpp>

namespace rts::render {

void RtsCamera::clamp() {
    pitchDeg = std::clamp(pitchDeg, limits_.minPitchDeg, limits_.maxPitchDeg);
    height = std::clamp(height, limits_.minHeight, limits_.maxHeight);
}

void RtsCamera::clampFocus(glm::vec2 mapSize) {
    focus = glm::clamp(focus, glm::vec2(0.0f), mapSize);
}

void RtsCamera::pan(glm::vec2 d) {
    float yaw = glm::radians(yawDeg);
    glm::vec2 forward{std::sin(yaw), std::cos(yaw)};   // ground direction the camera looks along
    glm::vec2 right{-forward.y, forward.x};
    focus += right * d.x + forward * d.y;
}

void RtsCamera::zoom(float steps) {
    height *= std::pow(0.87f, steps);
    clamp();
}

glm::vec3 RtsCamera::eye() const {
    float yaw = glm::radians(yawDeg);
    float pitch = glm::radians(pitchDeg);
    float back = height / std::tan(pitch);  // horizontal distance behind the focus
    return {focus.x - std::sin(yaw) * back, focusHeight + height, focus.y - std::cos(yaw) * back};
}

glm::mat4 RtsCamera::view() const { return glm::lookAt(eye(), target(), glm::vec3(0, 1, 0)); }

glm::mat4 RtsCamera::projection(float aspect) const {
    float dist = height / std::sin(glm::radians(pitchDeg));
    glm::mat4 p = glm::perspective(glm::radians(limits_.fovYDeg), aspect, std::max(1.0f, dist * 0.05f), dist * 8.0f + 2000.0f);
    p[1][1] *= -1.0f;  // Vulkan clip space has +y down
    return p;
}

Ray RtsCamera::screenRay(glm::vec2 pixel, glm::vec2 viewport) const {
    glm::vec2 ndc{pixel.x / viewport.x * 2.0f - 1.0f, pixel.y / viewport.y * 2.0f - 1.0f};
    glm::mat4 inv = glm::inverse(viewProj(viewport.x / viewport.y));
    glm::vec4 nearP = inv * glm::vec4(ndc, 0.0f, 1.0f);
    glm::vec4 farP = inv * glm::vec4(ndc, 1.0f, 1.0f);
    glm::vec3 a = glm::vec3(nearP) / nearP.w;
    glm::vec3 b = glm::vec3(farP) / farP.w;
    return {a, glm::normalize(b - a)};
}

bool RtsCamera::worldToScreen(glm::vec3 world, glm::vec2 viewport, glm::vec2& out) const {
    glm::vec4 clip = viewProj(viewport.x / viewport.y) * glm::vec4(world, 1.0f);
    if (clip.w <= 0.0f) return false;
    glm::vec2 ndc = glm::vec2(clip) / clip.w;
    out = {(ndc.x * 0.5f + 0.5f) * viewport.x, (ndc.y * 0.5f + 0.5f) * viewport.y};
    return true;
}

}  // namespace rts::render
