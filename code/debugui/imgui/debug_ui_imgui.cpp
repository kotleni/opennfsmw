// SPDX-License-Identifier: GPL-2.0-only
// Dear ImGui driver: the only debug-ui TU including ImGui/SDL backend headers.
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>

#include <core/log.hpp>
#include <debugui/debug_ui.hpp>

namespace nfsmw::debugui {
namespace {

class ImguiDebugUI final : public DebugUI {
   public:
    bool init(platform::IWindow& window) override {
        auto [sdlWindow, glContext] = window.nativeHandles();
        if (!sdlWindow || !glContext) {
            core::logError("debugui: window has no GL context");
            return false;
        }
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        ImGui::StyleColorsDark();
        if (!ImGui_ImplSDL3_InitForOpenGL(static_cast<SDL_Window*>(sdlWindow),
                                          static_cast<SDL_GLContext>(glContext))) {
            core::logError("debugui: ImGui_ImplSDL3_InitForOpenGL failed");
            return false;
        }
        if (!ImGui_ImplOpenGL3_Init("#version 330")) {
            core::logError("debugui: ImGui_ImplOpenGL3_Init failed");
            return false;
        }
        ready_ = true;
        return true;
    }

    void shutdown() override {
        if (!ready_) return;
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        ready_ = false;
    }

    ~ImguiDebugUI() override { shutdown(); }

    void beginFrame() override {
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
    }

    DebugSettings draw(const DebugFrameInfo& info) override {
        ImGui::Begin("OpenNFSMW - Debug");
        ImGui::Text("renderer: %s (frames: %llu)", info.rendererName.c_str(),
                    static_cast<unsigned long long>(info.frames));
        ImGui::Text("fps: %.1f  frame: %.2f ms", info.fps, info.frameMs);
        ImGui::Text("audio: %s (volume %.2f, plays %llu)",
                    info.audioReady ? "ready" : "silent (no device)", info.audioVolume,
                    static_cast<unsigned long long>(info.audioPlays));
        ImGui::Text("game dir: %s", info.gameDir.c_str());
        ImGui::Text("payload files: %llu   sim ticks: %llu",
                    static_cast<unsigned long long>(info.payloadFiles),
                    static_cast<unsigned long long>(info.simTicks));
        float c[4] = {settings_.clearColor.r, settings_.clearColor.g, settings_.clearColor.b,
                      settings_.clearColor.a};
        if (ImGui::ColorEdit4("clear color", c)) {
            settings_.clearColor = {c[0], c[1], c[2], c[3]};
        }
        ImGui::Checkbox("show imgui demo", &settings_.showDemo);
        ImGui::TextDisabled("Esc closes the window");
        ImGui::End();
        if (settings_.showDemo) ImGui::ShowDemoWindow(&settings_.showDemo);
        return settings_;
    }

    void render() override {
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    }

   private:
    DebugSettings settings_;
    bool ready_ = false;
};

}  // namespace

std::unique_ptr<DebugUI> createImguiDebugUI() { return std::make_unique<ImguiDebugUI>(); }

}  // namespace nfsmw::debugui
