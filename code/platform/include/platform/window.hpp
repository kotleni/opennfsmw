// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>

namespace nfsmw::platform {

enum class Key {
    Escape,
    Enter,
    Space,
    W,
    A,
    S,
    D,
    R,
    Left,
    Right,
    Up,
    Down,
    F1,
    Backspace,
    Minus,
    Digit0,
    Digit1,
    Digit2,
    Digit3,
    Digit4,
    Digit5,
    Digit6,
    Digit7,
    Digit8,
    Digit9,
    KeyB,
    KeyC,
    KeyE,
    KeyF,
    KeyG,
    KeyH,
    KeyI,
    KeyJ,
    KeyK,
    KeyL,
    KeyM,
    KeyN,
    KeyO,
    KeyP,
    KeyQ,
    KeyT,
    KeyU,
    KeyV,
    KeyX,
    KeyY,
    KeyZ
};

struct MouseState {
    float x = 0, y = 0;    // absolute position
    float dx = 0, dy = 0;  // movement since last pollEvents()
    float wheel = 0;       // wheel delta since last pollEvents()
    bool left = false, right = false, middle = false;
};

struct WindowDesc {
    std::string_view title = "OpenNFSMW";
    int width = 1280;
    int height = 720;
    bool resizable = true;
    bool opengl = true;  // create a GL context (debug UI needs one for now)
    int glMajor = 3;
    int glMinor = 3;
    bool vsync = true;
};

// Opaque native handles for driver code (e.g. ImGui backends). Game code
// must not depend on these; only same-level drivers interpret them.
struct NativeHandles {
    void* window = nullptr;
    void* glContext = nullptr;
};

// Receives every native event (SDL_Event* on the SDL platform) during
// pollEvents. Same-level drivers (e.g. ImGui backends) register here;
// game code should use the key/mouse state accessors instead.
using NativeEventHandler = std::function<void(const void* nativeEvent)>;

class IWindow {
   public:
    virtual ~IWindow() = default;
    virtual bool init(const WindowDesc& desc) = 0;
    virtual void shutdown() = 0;
    virtual bool shouldClose() const = 0;
    virtual void pollEvents() = 0;  // drains the OS queue, refreshes key state
    virtual void setNativeEventHandler(NativeEventHandler handler) = 0;
    virtual bool isKeyDown(Key key) const = 0;
    virtual MouseState mouseState() const = 0;
    virtual int width() const = 0;  // drawable pixels
    virtual int height() const = 0;
    virtual void swapBuffers() = 0;
    virtual NativeHandles nativeHandles() const = 0;
};

std::unique_ptr<IWindow> createSdlWindow();

}  // namespace nfsmw::platform
