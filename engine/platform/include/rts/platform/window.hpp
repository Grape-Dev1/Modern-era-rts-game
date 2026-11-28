#pragma once

// SDL3 window and input. The only place that talks to SDL directly.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct SDL_Window;

namespace rts::platform {

enum class MouseButton : std::uint8_t { Left = 0, Middle = 1, Right = 2 };

struct InputState {
    // Keyboard, indexed by SDL scancode.
    std::array<bool, 512> keyDown{};
    std::array<bool, 512> keyPressed{};   // went down this frame

    float mouseX = 0, mouseY = 0;         // pixels
    float mouseDX = 0, mouseDY = 0;       // movement this frame
    float wheel = 0;                      // scroll this frame
    std::array<bool, 3> mouseDown{};
    std::array<bool, 3> mousePressed{};
    std::array<bool, 3> mouseReleased{};

    bool quitRequested = false;
    bool resized = false;
    bool mouseInWindow = true;

    bool down(int scancode) const { return scancode >= 0 && scancode < 512 && keyDown[static_cast<std::size_t>(scancode)]; }
    bool pressed(int scancode) const { return scancode >= 0 && scancode < 512 && keyPressed[static_cast<std::size_t>(scancode)]; }
    bool down(MouseButton b) const { return mouseDown[static_cast<std::size_t>(b)]; }
    bool pressed(MouseButton b) const { return mousePressed[static_cast<std::size_t>(b)]; }
    bool released(MouseButton b) const { return mouseReleased[static_cast<std::size_t>(b)]; }
};

class Window {
public:
    Window(const std::string& title, int width, int height);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    // Processes pending OS events into `input`. Per-frame fields are reset first.
    void pollEvents(InputState& input);

    void setTitle(const std::string& title);
    void pixelSize(int& width, int& height) const;
    bool minimized() const;

    SDL_Window* handle() const { return window_; }

    // Vulkan instance extensions SDL needs for presenting to this window.
    static std::vector<const char*> requiredVulkanExtensions();

private:
    SDL_Window* window_ = nullptr;
};

}  // namespace rts::platform
