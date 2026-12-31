// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/app.hpp>
#include <audio/audio_engine.hpp>
#include <chrono>
#include <core/log.hpp>
#include <debugui/debug_ui.hpp>
#include <format>
#include <game/game.hpp>
#include <platform/window.hpp>
#include <render/renderer.hpp>

namespace nfsmw::app {
namespace {

constexpr double kFixedStep = 1.0 / 60.0;

int runSmokeTest(const std::string& gameDir) {
    auto renderer = render::createRenderer(render::RenderAPI::Null);
    render::RendererDesc desc;
    desc.api = render::RenderAPI::Null;
    if (!renderer->init(desc)) {
        core::logError("smoke: null renderer init failed");
        return 1;
    }
    renderer->beginFrame();
    renderer->clear(core::Color{0, 0, 0, 1});
    renderer->endFrame();

    auto audio = audio::createMiniaudioEngine();
    audio::AudioDesc audioDesc;
    bool audioReady = audio->init(audioDesc);  // silent is acceptable headless
    audio->play(audio::SoundEvent::UiClick);

    game::Game game;
    bool gameReady = game.init(gameDir);

    core::logInfo(std::format("smoke: renderer={} frames={} clears={}", renderer->stats().name,
                              renderer->stats().frames, renderer->stats().clears));
    core::logInfo(std::format("smoke: audio ready={} plays={}", audioReady, audio->playCount()));
    core::logInfo(std::format("smoke: game ready={} dir={} payloadFiles={}", gameReady, gameDir,
                              game.stats().payloadFiles));

    audio->shutdown();
    renderer->shutdown();
    return gameReady ? 0 : 2;
}

int runInteractive(const AppConfig& config, const std::string& gameDir) {
    auto window = platform::createSdlWindow();
    platform::WindowDesc windowDesc;
    windowDesc.title = "OpenNFSMW";
    if (!window->init(windowDesc)) return 1;

    auto renderer = render::createRenderer(config.renderer);
    render::RendererDesc rendererDesc;
    rendererDesc.api = config.renderer;
    rendererDesc.width = window->width();
    rendererDesc.height = window->height();
    if (!renderer->init(rendererDesc)) {
        core::logError("renderer init failed");
        return 1;
    }

    auto audio = audio::createMiniaudioEngine();
    audio->init(audio::AudioDesc{});  // non-fatal if no device

    game::Game game;
    if (!game.init(gameDir)) return 2;

    auto debugUi = debugui::createImguiDebugUI();
    if (!debugUi->init(*window)) return 1;

    int lastWidth = window->width();
    int lastHeight = window->height();
    float fps = 0.0f;
    double accumulator = 0.0;
    auto previous = std::chrono::steady_clock::now();
    std::uint64_t frameIndex = 0;

    while (!window->shouldClose()) {
        window->pollEvents();
        if (window->isKeyDown(platform::Key::Escape)) break;

        auto now = std::chrono::steady_clock::now();
        double dt = std::min(std::chrono::duration<double>(now - previous).count(), 0.25);
        previous = now;
        if (dt > 0.0) fps = fps * 0.95f + static_cast<float>(1.0 / dt) * 0.05f;

        accumulator += dt;
        while (accumulator >= kFixedStep) {
            game.update(kFixedStep);
            accumulator -= kFixedStep;
        }

        if (window->width() != lastWidth || window->height() != lastHeight) {
            lastWidth = window->width();
            lastHeight = window->height();
            renderer->resize(lastWidth, lastHeight);
        }

        debugui::DebugFrameInfo info;
        info.fps = fps;
        info.frameMs = dt * 1000.0;
        info.rendererName = renderer->stats().name;
        info.frames = renderer->stats().frames;
        info.audioReady = audio->isReady();
        info.audioVolume = audio->masterVolume();
        info.audioPlays = audio->playCount();
        info.gameDir = gameDir;
        info.payloadFiles = game.stats().payloadFiles;
        info.simTicks = game.stats().ticks;

        renderer->beginFrame();
        debugUi->beginFrame();
        debugui::DebugSettings settings = debugUi->draw(info);
        renderer->clear(settings.clearColor);
        debugUi->render();
        renderer->endFrame();
        window->swapBuffers();

        ++frameIndex;
        if (config.maxFrames > 0 && frameIndex >= static_cast<std::uint64_t>(config.maxFrames))
            break;
    }

    core::logInfo(std::format("exit: frames={} simTicks={}", frameIndex, game.stats().ticks));
    debugUi->shutdown();
    audio->shutdown();
    renderer->shutdown();
    window->shutdown();
    return 0;
}

}  // namespace

int App::run(const AppConfig& config, const std::string& argv0) {
    std::string gameDir = findGameDir(config, argv0);
    if (gameDir.empty()) {
        core::logError(
            "no game directory found; extract the ISO (tools/extract_iso.py) "
            "or pass --game-dir PATH");
        return 2;
    }
    if (config.smokeTest) return runSmokeTest(gameDir);
    return runInteractive(config, gameDir);
}

}  // namespace nfsmw::app
