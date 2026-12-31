// SPDX-License-Identifier: GPL-2.0-only
// Dear ImGui driver: the only debug-ui TU including ImGui/SDL backend headers.
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>

#include <core/log.hpp>
#include <cstdio>
#include <debugui/debug_ui.hpp>
#include <format>
#include <string>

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
        window_ = &window;
        window.setNativeEventHandler([](const void* nativeEvent) {
            ImGui_ImplSDL3_ProcessEvent(static_cast<const SDL_Event*>(nativeEvent));
        });
        ready_ = true;
        return true;
    }

    void shutdown() override {
        if (!ready_) return;
        if (window_) window_->setNativeEventHandler(nullptr);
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

    void drawArchiveBrowser(const DebugFrameInfo& info) {
        const ArchiveBrowserModel* model = info.archive;
        settings_.openArchiveRequested = false;
        settings_.extractEntryRequested = false;
        settings_.archiveSelected = model ? model->selected : -1;

        ImGui::SeparatorText("Archive browser");
        ImGui::InputText("archive path", pathBuf_, sizeof(pathBuf_));
        if (ImGui::Button("Open")) {
            settings_.archivePath = pathBuf_;
            settings_.openArchiveRequested = true;
        }
        ImGui::SameLine();
        const char* presets[] = {"CARS/911GT2/GEOMETRY.BIN", "GLOBAL/GLOBALA.BUN",
                                 "SOUND/SPEECH/copspeech.big", "GLOBAL/gameplay.bin"};
        for (const char* preset : presets) {
            ImGui::SameLine();
            if (ImGui::SmallButton(preset)) {
                std::snprintf(pathBuf_, sizeof(pathBuf_), "%s", preset);
                settings_.archivePath = preset;
                settings_.openArchiveRequested = true;
            }
        }
        if (!model || model->path.empty()) {
            ImGui::TextDisabled("no archive open (path is relative to game/)");
            return;
        }
        ImGui::Text("%s  |  %s  |  %zu entries", model->path.c_str(), model->format.c_str(),
                    model->entries.size());
        if (!model->status.empty()) ImGui::TextDisabled("%s", model->status.c_str());

        if (ImGui::BeginChild("archiveEntries", ImVec2(0, 190), true)) {
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(model->entries.size()));
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const ArchiveEntryView& e = model->entries[static_cast<size_t>(i)];
                    std::string label = std::format("#{} {} ({})", i, e.name, e.size);
                    bool selected = (i == model->selected);
                    if (ImGui::Selectable(label.c_str(), selected)) settings_.archiveSelected = i;
                }
            }
            clipper.End();
        }
        ImGui::EndChild();

        if (model->selected >= 0 && static_cast<size_t>(model->selected) < model->entries.size()) {
            const ArchiveEntryView& e = model->entries[static_cast<size_t>(model->selected)];
            ImGui::Text("selected #%d: type %06x, %llu bytes", model->selected,
                        e.typeId & 0x7fffffffu, static_cast<unsigned long long>(e.size));
            if (ImGui::Button("Extract entry to build/extracted/"))
                settings_.extractEntryRequested = true;
        }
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
        ImGui::Checkbox("wireframe", &settings_.wireframe);
        ImGui::TextDisabled("Esc closes the window");
        if (info.viewerActive) {
            ImGui::SeparatorText("Viewer");
            ImGui::Text("car: %s  parts: %llu", info.viewerCar.c_str(),
                        static_cast<unsigned long long>(info.viewerParts));
            ImGui::Text("verts: %llu  tris: %llu",
                        static_cast<unsigned long long>(info.viewerVerts),
                        static_cast<unsigned long long>(info.viewerTris));
            ImGui::Text("camera yaw %.2f pitch %.2f dist %.2f", info.camYaw, info.camPitch,
                        info.camDist);
            ImGui::TextDisabled("drag mouse: orbit, wheel: zoom, R: reset");
            float tint[3] = {settings_.tint.r, settings_.tint.g, settings_.tint.b};
            if (ImGui::ColorEdit3("paint tint", tint))
                settings_.tint = {tint[0], tint[1], tint[2], 1.0f};
        }
        if (info.driveActive) {
            ImGui::SeparatorText("Drive");
            ImGui::Text("speed: %.0f km/h", info.driveSpeedKmh);
            ImGui::TextDisabled("WASD drive, Space handbrake, R respawn");
        }
        drawArchiveBrowser(info);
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
    platform::IWindow* window_ = nullptr;
    char pathBuf_[256] = "CARS/911GT2/GEOMETRY.BIN";
};

}  // namespace

std::unique_ptr<DebugUI> createImguiDebugUI() { return std::make_unique<ImguiDebugUI>(); }

}  // namespace nfsmw::debugui
