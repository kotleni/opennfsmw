// SPDX-License-Identifier: GPL-2.0-only
#include <SDL3/SDL.h>

#include <array>
#include <core/log.hpp>
#include <format>
#include <platform/window.hpp>

namespace nfsmw::platform {
namespace {

SDL_Scancode toScancode(Key key) {
    switch (key) {
        case Key::Escape:
            return SDL_SCANCODE_ESCAPE;
        case Key::Enter:
            return SDL_SCANCODE_RETURN;
        case Key::Space:
            return SDL_SCANCODE_SPACE;
        case Key::W:
            return SDL_SCANCODE_W;
        case Key::A:
            return SDL_SCANCODE_A;
        case Key::S:
            return SDL_SCANCODE_S;
        case Key::D:
            return SDL_SCANCODE_D;
        case Key::R:
            return SDL_SCANCODE_R;
        case Key::Left:
            return SDL_SCANCODE_LEFT;
        case Key::Right:
            return SDL_SCANCODE_RIGHT;
        case Key::Up:
            return SDL_SCANCODE_UP;
        case Key::Down:
            return SDL_SCANCODE_DOWN;
        case Key::F1:
            return SDL_SCANCODE_F1;
        case Key::Backspace:
            return SDL_SCANCODE_BACKSPACE;
        case Key::Minus:
            return SDL_SCANCODE_MINUS;
        case Key::Digit0:
            return SDL_SCANCODE_0;
        case Key::Digit1:
            return SDL_SCANCODE_1;
        case Key::Digit2:
            return SDL_SCANCODE_2;
        case Key::Digit3:
            return SDL_SCANCODE_3;
        case Key::Digit4:
            return SDL_SCANCODE_4;
        case Key::Digit5:
            return SDL_SCANCODE_5;
        case Key::Digit6:
            return SDL_SCANCODE_6;
        case Key::Digit7:
            return SDL_SCANCODE_7;
        case Key::Digit8:
            return SDL_SCANCODE_8;
        case Key::Digit9:
            return SDL_SCANCODE_9;
        case Key::KeyB:
            return SDL_SCANCODE_B;
        case Key::KeyC:
            return SDL_SCANCODE_C;
        case Key::KeyE:
            return SDL_SCANCODE_E;
        case Key::KeyF:
            return SDL_SCANCODE_F;
        case Key::KeyG:
            return SDL_SCANCODE_G;
        case Key::KeyH:
            return SDL_SCANCODE_H;
        case Key::KeyI:
            return SDL_SCANCODE_I;
        case Key::KeyJ:
            return SDL_SCANCODE_J;
        case Key::KeyK:
            return SDL_SCANCODE_K;
        case Key::KeyL:
            return SDL_SCANCODE_L;
        case Key::KeyM:
            return SDL_SCANCODE_M;
        case Key::KeyN:
            return SDL_SCANCODE_N;
        case Key::KeyO:
            return SDL_SCANCODE_O;
        case Key::KeyP:
            return SDL_SCANCODE_P;
        case Key::KeyQ:
            return SDL_SCANCODE_Q;
        case Key::KeyT:
            return SDL_SCANCODE_T;
        case Key::KeyU:
            return SDL_SCANCODE_U;
        case Key::KeyV:
            return SDL_SCANCODE_V;
        case Key::KeyX:
            return SDL_SCANCODE_X;
        case Key::KeyY:
            return SDL_SCANCODE_Y;
        case Key::KeyZ:
            return SDL_SCANCODE_Z;
    }
    return SDL_SCANCODE_UNKNOWN;
}

class SdlWindow final : public IWindow {
   public:
    bool init(const WindowDesc& desc) override {
        if (!SDL_Init(SDL_INIT_VIDEO)) {  // SDL3 returns bool
            core::logError(std::format("SDL_Init failed: {}", SDL_GetError()));
            return false;
        }
        initialized_ = true;

        SDL_WindowFlags flags = desc.resizable ? SDL_WINDOW_RESIZABLE : 0;
        if (desc.opengl) {
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, desc.glMajor);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, desc.glMinor);
            SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
            SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
            flags |= SDL_WINDOW_OPENGL;
        }

        window_ = SDL_CreateWindow(desc.title.data(), desc.width, desc.height, flags);
        if (!window_) {
            core::logError(std::format("SDL_CreateWindow failed: {}", SDL_GetError()));
            shutdown();
            return false;
        }
        if (desc.opengl) {
            glContext_ = SDL_GL_CreateContext(window_);
            if (!glContext_) {
                core::logError(std::format("SDL_GL_CreateContext failed: {}", SDL_GetError()));
                shutdown();
                return false;
            }
            SDL_GL_MakeCurrent(window_, glContext_);
            SDL_GL_SetSwapInterval(desc.vsync ? 1 : 0);
        }
        core::logInfo(std::format("window {}x{} (driver: {})", width(), height(),
                                  SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?"));
        return true;
    }

    void shutdown() override {
        if (glContext_) {
            SDL_GL_DestroyContext(glContext_);
            glContext_ = nullptr;
        }
        if (window_) {
            SDL_DestroyWindow(window_);
            window_ = nullptr;
        }
        if (initialized_) {
            SDL_Quit();
            initialized_ = false;
        }
    }

    ~SdlWindow() override { shutdown(); }

    bool shouldClose() const override { return quit_; }

    void setNativeEventHandler(NativeEventHandler handler) override {
        handler_ = std::move(handler);
    }

    void pollEvents() override {
        mouse_.dx = 0;
        mouse_.dy = 0;
        mouse_.wheel = 0;
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
                case SDL_EVENT_QUIT:
                    quit_ = true;
                    break;
                case SDL_EVENT_KEY_DOWN:
                    if (event.key.scancode >= 0 && event.key.scancode < SDL_SCANCODE_COUNT)
                        keys_[static_cast<size_t>(event.key.scancode)] = true;
                    break;
                case SDL_EVENT_KEY_UP:
                    if (event.key.scancode >= 0 && event.key.scancode < SDL_SCANCODE_COUNT)
                        keys_[static_cast<size_t>(event.key.scancode)] = false;
                    break;
                case SDL_EVENT_MOUSE_MOTION:
                    mouse_.x = event.motion.x;
                    mouse_.y = event.motion.y;
                    mouse_.dx += event.motion.xrel;
                    mouse_.dy += event.motion.yrel;
                    break;
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                case SDL_EVENT_MOUSE_BUTTON_UP: {
                    bool down = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
                    if (event.button.button == SDL_BUTTON_LEFT) mouse_.left = down;
                    if (event.button.button == SDL_BUTTON_RIGHT) mouse_.right = down;
                    if (event.button.button == SDL_BUTTON_MIDDLE) mouse_.middle = down;
                    break;
                }
                case SDL_EVENT_MOUSE_WHEEL:
                    mouse_.wheel += event.wheel.y;
                    break;
                default:
                    break;
            }
            if (handler_) handler_(&event);
        }
    }

    bool isKeyDown(Key key) const override {
        SDL_Scancode sc = toScancode(key);
        return sc >= 0 && sc < SDL_SCANCODE_COUNT && keys_[static_cast<size_t>(sc)];
    }

    MouseState mouseState() const override { return mouse_; }

    int width() const override {
        int w = 0;
        if (window_) SDL_GetWindowSizeInPixels(window_, &w, nullptr);
        return w;
    }

    int height() const override {
        int h = 0;
        if (window_) SDL_GetWindowSizeInPixels(window_, nullptr, &h);
        return h;
    }

    void swapBuffers() override {
        if (window_ && glContext_) SDL_GL_SwapWindow(window_);
    }

    NativeHandles nativeHandles() const override { return {window_, glContext_}; }

   private:
    SDL_Window* window_ = nullptr;
    SDL_GLContext glContext_ = nullptr;
    bool initialized_ = false;
    bool quit_ = false;
    std::array<bool, SDL_SCANCODE_COUNT> keys_{};
    MouseState mouse_;
    NativeEventHandler handler_;
};

}  // namespace

std::unique_ptr<IWindow> createSdlWindow() { return std::make_unique<SdlWindow>(); }

}  // namespace nfsmw::platform
