#pragma once

// Minimal HUD drawing on top of the renderer's overlay rectangles: a built-in 5x7 pixel font
// and simple panels and buttons. Good enough for a prototype until RmlUi comes in.

#include <cstdint>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "rts/render/renderer.hpp"

namespace rts::game {

class Hud {
public:
    explicit Hud(std::vector<render::OverlayRect>& out) : out_(out) {}

    void rect(glm::vec2 lo, glm::vec2 hi, glm::vec4 color) { out_.push_back({lo, hi, color}); }
    void frame(glm::vec2 lo, glm::vec2 hi, glm::vec4 color, float t = 1.0f);

    // Draws text with its top-left corner at `pos`. `scale` = screen pixels per font pixel.
    // Lower-case letters are drawn as capitals. Returns the width drawn.
    float text(glm::vec2 pos, std::string_view s, float scale, glm::vec4 color);
    static float textWidth(std::string_view s, float scale) { return static_cast<float>(s.size()) * 6.0f * scale; }
    static float textHeight(float scale) { return 7.0f * scale; }

    // A button: returns true when `mouse` is inside it. Draws hover and disabled states.
    bool button(glm::vec2 lo, glm::vec2 size, std::string_view label, std::string_view sub, glm::vec2 mouse, bool enabled);

private:
    std::vector<render::OverlayRect>& out_;
};

}  // namespace rts::game
