#include "rts/platform/window.hpp"

#include <stdexcept>

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

namespace rts::platform {

namespace {
int toIndex(Uint8 sdlButton) {
    switch (sdlButton) {
        case SDL_BUTTON_LEFT: return 0;
        case SDL_BUTTON_MIDDLE: return 1;
        case SDL_BUTTON_RIGHT: return 2;
        default: return -1;
    }
}
}  // namespace

Window::Window(const std::string& title, int width, int height) {
    if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(std::string("SDL_Init failed: ") + SDL_GetError());
    window_ = SDL_CreateWindow(title.c_str(), width, height, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!window_) throw std::runtime_error(std::string("SDL_CreateWindow failed: ") + SDL_GetError());
}

Window::~Window() {
    if (window_) SDL_DestroyWindow(window_);
    SDL_Quit();
}

void Window::pollEvents(InputState& in) {
    in.keyPressed.fill(false);
    in.mousePressed.fill(false);
    in.mouseReleased.fill(false);
    in.mouseDX = in.mouseDY = 0;
    in.wheel = 0;
    in.resized = false;

    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
            case SDL_EVENT_QUIT: in.quitRequested = true; break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: in.resized = true; break;
            case SDL_EVENT_WINDOW_MOUSE_ENTER: in.mouseInWindow = true; break;
            case SDL_EVENT_WINDOW_MOUSE_LEAVE: in.mouseInWindow = false; break;
            case SDL_EVENT_KEY_DOWN:
                if (e.key.scancode < 512) {
                    if (!e.key.repeat) in.keyPressed[e.key.scancode] = true;
                    in.keyDown[e.key.scancode] = true;
                }
                break;
            case SDL_EVENT_KEY_UP:
                if (e.key.scancode < 512) in.keyDown[e.key.scancode] = false;
                break;
            case SDL_EVENT_MOUSE_MOTION:
                in.mouseX = e.motion.x;
                in.mouseY = e.motion.y;
                in.mouseDX += e.motion.xrel;
                in.mouseDY += e.motion.yrel;
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN: {
                int b = toIndex(e.button.button);
                if (b >= 0) {
                    in.mouseDown[static_cast<std::size_t>(b)] = true;
                    in.mousePressed[static_cast<std::size_t>(b)] = true;
                }
                in.mouseX = e.button.x;
                in.mouseY = e.button.y;
                break;
            }
            case SDL_EVENT_MOUSE_BUTTON_UP: {
                int b = toIndex(e.button.button);
                if (b >= 0) {
                    in.mouseDown[static_cast<std::size_t>(b)] = false;
                    in.mouseReleased[static_cast<std::size_t>(b)] = true;
                }
                in.mouseX = e.button.x;
                in.mouseY = e.button.y;
                break;
            }
            case SDL_EVENT_MOUSE_WHEEL: in.wheel += e.wheel.y; break;
            default: break;
        }
    }
}

void Window::setTitle(const std::string& title) { SDL_SetWindowTitle(window_, title.c_str()); }

void Window::pixelSize(int& width, int& height) const { SDL_GetWindowSizeInPixels(window_, &width, &height); }

bool Window::minimized() const { return (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) != 0; }

std::vector<const char*> Window::requiredVulkanExtensions() {
    Uint32 count = 0;
    const char* const* names = SDL_Vulkan_GetInstanceExtensions(&count);
    if (!names) throw std::runtime_error(std::string("SDL_Vulkan_GetInstanceExtensions failed: ") + SDL_GetError());
    return std::vector<const char*>(names, names + count);
}

}  // namespace rts::platform
