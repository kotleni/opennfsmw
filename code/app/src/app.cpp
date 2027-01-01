// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/app.hpp>
#include <app/light_materials.hpp>
#include <app/drive.hpp>
#include <app/frontend.hpp>
#include <app/race.hpp>
#include <app/screenshot.hpp>
#include <app/viewer.hpp>
#include <assets/geometry.hpp>
#include <assets/scenery.hpp>
#include <assets/texture.hpp>
#include <assets/texture_info.hpp>
#include <assets/track_height.hpp>
#include <assets/vpak.hpp>
#include <audio/audio_engine.hpp>
#include <chrono>
#include <core/log.hpp>
#include <debugui/debug_ui.hpp>
#include <filesystem>
#include <format>
#include <fs/archive.hpp>
#include <fstream>
#include <game/game.hpp>
#include <game/vehicle.hpp>
#include <platform/window.hpp>
#include <render/renderer.hpp>

namespace nfsmw::app {
namespace {

constexpr double kFixedStep = 1.0 / 60.0;

int runSmokeTest(const AppConfig& config, const std::string& gameDir) {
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
    audio->setLoopPitch(audio::LoopVoice::Engine, 1.0f);  // loop API must no-op safely headless
    audio->setLoopVolume(audio::LoopVoice::Engine, 0.5f);
    audio->startLoop(audio::LoopVoice::Engine);
    audio->stopLoop(audio::LoopVoice::Engine);

    game::Game game;
    bool gameReady = game.init(gameDir);

    core::logInfo(std::format("smoke: renderer={} frames={} clears={}", renderer->stats().name,
                              renderer->stats().frames, renderer->stats().clears));
    core::logInfo(std::format("smoke: audio ready={} plays={}", audioReady, audio->playCount()));
    core::logInfo(std::format("smoke: game ready={} dir={} payloadFiles={}", gameReady, gameDir,
                              game.stats().payloadFiles));

    bool archivesOk = true;
    if (gameReady) {
        const char* presets[] = {"CARS/911GT2/GEOMETRY.BIN", "GLOBAL/GLOBALA.BUN",
                                 "SOUND/SPEECH/copspeech.big", "GLOBAL/gameplay.bin",
                                 "GLOBAL/gameplay.lzc"};
        for (const char* path : presets) {
            if (!game.fileSystem().exists(path)) {
                core::logWarn(std::format("smoke: archive missing, skipped: {}", path));
                continue;
            }
            auto archive = fs::openArchive(game.fileSystem(), path);
            if (!archive || archive->entries().empty()) {
                core::logError(std::format("smoke: archive open failed: {}", path));
                archivesOk = false;
                continue;
            }
            auto first = archive->read(0);
            bool readOk = first && first->size() == archive->entries()[0].size;
            core::logInfo(std::format("smoke: archive {} format={} entries={} firstReadOk={}", path,
                                      archive->format(), archive->entries().size(), readOk));
            if (!readOk) archivesOk = false;
        }
    }

    bool carOk = true;
    if (gameReady) {
        std::string geoPath = std::format("CARS/{}/GEOMETRY.BIN", config.car);
        auto geoArchive = fs::openArchive(game.fileSystem(), geoPath);
        auto model = geoArchive ? assets::parseCarGeometry(*geoArchive, config.car) : std::nullopt;
        if (!model) {
            core::logError(std::format("smoke: car geometry parse failed: {}", geoPath));
            carOk = false;
        } else {
            core::logInfo(std::format("smoke: car={} parts={} verts={} tris={} skipped={}",
                                      config.car, model->parts.size(), model->totalVertices,
                                      model->totalIndices / 3, model->skippedParts));
        }
        std::string texPath = std::format("CARS/{}/TEXTURES.BIN", config.car);
        if (auto texArchive = fs::openArchive(game.fileSystem(), texPath); texArchive) {
            assets::TextureSetInfo info = assets::parseTextureInfo(*texArchive);
            core::logInfo(std::format("smoke: car textures names={} jdlzStreams={}",
                                      info.names.size(), info.jdlzDecompressedSizes.size()));
            auto decoded = assets::parseTextures(*texArchive);
            core::logInfo(std::format("smoke: car textures decoded={}", decoded.size()));
            if (decoded.empty()) carOk = false;
        }
        if (auto attr = game.fileSystem().read("GLOBAL/attributes.bin"); attr) {
            auto tuning = assets::loadCarTuning(*attr, "911gt2");
            if (!tuning || !tuning->found) {
                core::logError("smoke: 911gt2 tuning not found in attributes.bin");
                carOk = false;
            } else {
                float peak = 0.0f;
                for (float t : tuning->torqueCurve) peak = std::max(peak, t);
                core::logInfo(std::format(
                    "smoke: tuning 911gt2 mass={:.0f} peakTorque={:.0f} "
                    "wheelBase={:.3f} gears={}",
                    tuning->massKg, peak, tuning->wheelBase, tuning->gearRatios.size()));
            }
        }
        if (config.track) {
            auto trackArchive = fs::openArchive(game.fileSystem(), "TRACKS/STREAML2RA.BUN");
            auto trackModel = trackArchive ? assets::parseGeometry(*trackArchive, "L2RA")
                                           : std::optional<assets::GeometryModel>{};
            if (!trackModel) {
                core::logError("smoke: track geometry parse failed");
                carOk = false;
            } else {
                auto instances = assets::parseSceneryInstances(*trackArchive);
                auto worldParts = assets::buildWorldParts(*trackModel, instances);
                assets::HeightGrid grid = assets::buildHeightGrid(worldParts);
                float cx = (trackModel->boundsMin.x + trackModel->boundsMax.x) * 0.5f;
                float cy = (trackModel->boundsMin.y + trackModel->boundsMax.y) * 0.5f;
                auto h = assets::sampleHeight(grid, cx, cy);
                core::logInfo(
                    std::format("smoke: track parts={} instances={} placedParts={} "
                                "heightGridTris={} centerHeight={}",
                                trackModel->parts.size(), instances.size(), worldParts.size(),
                                grid.tris.size(), h ? std::to_string(*h) : std::string("none")));
                if (!h || worldParts.empty()) carOk = false;
            }
        }
    }

    {
        game::ArcadeVehicle sim;
        sim.reset({0.0f, 0.0f, 0.0f}, 0.0f);
        game::VehicleInput in;
        in.throttle = 1.0f;
        auto ground0 = [](float, float, float) {
            return std::optional<game::WheelGround>{
                game::WheelGround{0.0f, core::Vec3{0, 0, 1}, 1.0f, 1.0f, 1.0f}};
        };
        for (int i = 0; i < 180; ++i) sim.update(1.0f / 60.0f, in, ground0);
        float kmh = sim.speedKmh();
        core::logInfo(std::format("smoke: drive sim speed3s={:.1f}km/h pos=({:.1f},{:.1f})", kmh,
                                  sim.state().position.x, sim.state().position.y));
        if (!(kmh > 10.0f) || !std::isfinite(kmh)) carOk = false;
    }

    audio->shutdown();
    renderer->shutdown();
    if (!gameReady) return 2;
    if (!archivesOk) return 4;
    return carOk ? 0 : 5;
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

    std::unique_ptr<fs::IArchive> archive;
    debugui::ArchiveBrowserModel browserModel;

    CarViewer viewer;
    bool viewerActive = false;
    DriveController drive;
    bool driveActive = false;
    RaceController race;
    bool raceActive = false;
    bool launchDrive = false;
    std::string frontendCar;
    if (config.frontend) {
        FrontendRunner runner;
        if (!runner.init(game.fileSystem(), *renderer)) return 5;
        runner.setStartScreen(config.startScreen);
        runner.setForceNameEntry(config.forceNameEntry);
        // Menu music: MW_Music.mus is a 510MB SCHl stream and the MUS codec
        // is not implemented yet, so the music voice starts silent.
        if (auto musicSize = game.fileSystem().fileSize("SOUND/PFDATA/MW_Music.mus"))
            core::logInfo(
                std::format("audio: menu music {} ({} bytes); MUS streaming pending, silent",
                            "SOUND/PFDATA/MW_Music.mus", *musicSize));
        audio->startLoop(audio::LoopVoice::Music);
        if (runner.run(*window, config.maxFrames, config.screenshot) ==
            FrontendRunner::Result::Exit) {
            debugUi->shutdown();
            audio->shutdown();
            renderer->shutdown();
            window->shutdown();
            return 0;
        }
        launchDrive = true;
        frontendCar = runner.selectedCar();
        audio->stopLoop(audio::LoopVoice::Music);
    }
    if (config.race) {
        raceActive =
            race.init(game.fileSystem(), *renderer, frontendCar.empty() ? config.car : frontendCar,
                      config.texture, config.damage, config.raceLaps, config.raceTraffic);
        if (!raceActive) return 5;
    } else if (config.drive || launchDrive) {
        drive.setAudioEngine(audio.get());
        driveActive =
            drive.init(game.fileSystem(), *renderer, frontendCar.empty() ? config.car : frontendCar,
                       config.texture, config.damage);
        if (!driveActive) return 5;
    } else if (config.track) {
        viewer.setCameraOverride(config.camDist, config.hasCamTarget, config.camTargetX,
                                 config.camTargetY, config.camPitch);
        viewerActive = viewer.initTrack(game.fileSystem(), *renderer);
        if (!viewerActive) return 5;
    } else if (config.viewer) {
        viewer.setCameraOverride(config.camDist, config.hasCamTarget, config.camTargetX,
                                 config.camTargetY, config.camPitch);
        viewerActive =
            viewer.init(game.fileSystem(), *renderer, config.car, config.texture, config.damage);
        if (!viewerActive) return 5;
    }
    std::optional<render::FrameCapture> pendingCapture;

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
            if (raceActive)
                race.step(*window, kFixedStep);
            else if (driveActive)
                drive.step(*window, kFixedStep);
            else
                game.update(kFixedStep);
            accumulator -= kFixedStep;
        }
        if (driveActive) drive.setInterpolation(static_cast<float>(accumulator / kFixedStep));
        if (raceActive) race.setInterpolation(static_cast<float>(accumulator / kFixedStep));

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
        info.archive = &browserModel;
        if (raceActive) {
            race.updateCamera(static_cast<float>(dt));
            info.driveActive = true;
            info.driveSpeedKmh = race.speedKmh();
            info.driveGear = race.gear();
            info.driveRpm = race.rpm();
            info.drivePosition = race.position();
            core::Vec2 vel = race.velocity();
            info.driveVelocity = {vel.x, vel.y, race.verticalVelocity()};
            float yawDeg = std::fmod(race.yaw() * 57.29577951308232f, 360.0f);
            if (yawDeg < 0.0f) yawDeg += 360.0f;
            info.driveYawDeg = yawDeg;
        }
        if (driveActive) {
            drive.updateCamera(static_cast<float>(dt));
            info.driveActive = true;
            info.driveSpeedKmh = drive.speedKmh();
            info.driveGear = drive.gear();
            info.driveRpm = drive.rpm();
            info.drivePosition = drive.position();
            core::Vec2 vel = drive.velocity();
            info.driveVelocity = {vel.x, vel.y, drive.verticalVelocity()};
            float yawDeg = std::fmod(drive.yaw() * 57.29577951308232f, 360.0f);
            if (yawDeg < 0.0f) yawDeg += 360.0f;
            info.driveYawDeg = yawDeg;
        }
        if (viewerActive) {
            viewer.update(*window);
            info.viewerActive = true;
            info.viewerCar = viewer.carName();
            info.viewerParts = viewer.partCount();
            info.viewerVerts = viewer.vertexCount();
            info.viewerTris = viewer.triangleCount();
            info.camYaw = viewer.yaw();
            info.camPitch = viewer.pitch();
            info.camDist = viewer.dist();
        }

        renderer->beginFrame();
        debugUi->beginFrame();
        debugui::DebugSettings settings = debugUi->draw(info);

        if (settings.openArchiveRequested) {
            archive = fs::openArchive(game.fileSystem(), settings.archivePath);
            browserModel = {};
            browserModel.path = settings.archivePath;
            if (archive) {
                browserModel.format = archive->format();
                browserModel.entries.reserve(archive->entries().size());
                for (const auto& e : archive->entries())
                    browserModel.entries.push_back({e.name, e.size, e.typeId});
                browserModel.status =
                    std::format("opened: {} entries", browserModel.entries.size());
                core::logInfo(std::format("archive opened: {} ({}, {} entries)", browserModel.path,
                                          browserModel.format, browserModel.entries.size()));
            } else {
                browserModel.status = "open failed (check path relative to game/)";
                core::logError(std::format("archive open failed: {}", browserModel.path));
            }
        }
        if (settings.archiveSelected >= 0 &&
            static_cast<size_t>(settings.archiveSelected) < browserModel.entries.size())
            browserModel.selected = settings.archiveSelected;
        if (settings.extractEntryRequested && archive && browserModel.selected >= 0) {
            size_t idx = static_cast<size_t>(browserModel.selected);
            auto data = archive->read(idx);
            std::filesystem::path out = std::filesystem::path("build/extracted") /
                                        std::filesystem::path(browserModel.path).filename() /
                                        browserModel.entries[idx].name;
            std::error_code ec;
            std::filesystem::create_directories(out.parent_path(), ec);
            std::ofstream f(out, std::ios::binary);
            bool ok = data && f &&
                      (f.write(reinterpret_cast<const char*>(data->data()),
                               static_cast<std::streamsize>(data->size())),
                       f.good());
            browserModel.status =
                ok ? std::format("extracted {} bytes -> {}", data->size(), out.string())
                   : "extract failed";
            core::logInfo(browserModel.status);
        }
        renderer->clear(settings.clearColor);
        if (raceActive || driveActive) {
            core::Vec3 sun = defaultSunDir();
            renderer->setLightRig(gameplayLightRig(sun));
            {
                auto atmo = sharedAtmosphere(game.fileSystem(), sun);
                atmo.roadDampness = roadWetFromEnv();
                renderer->setAtmosphere(atmo);
            }
        } else if (viewerActive) {
            renderer->setLightRig(frontendLightRig());
            renderer->setAtmosphere(sharedAtmosphere(game.fileSystem(), defaultSunDir()));
        }
        {
            auto vt = sharedVisualTreatment(game.fileSystem());
            float speedBlur = 0.0f;
            if (raceActive)
                speedBlur = std::clamp(race.speedKmh() / 240.0f, 0.0f, 1.0f) * 0.7f;
            else if (driveActive)
                speedBlur = std::clamp(drive.speedKmh() / 240.0f, 0.0f, 1.0f) * 0.7f;
            const char* postEnv = std::getenv("NFSMW_POST");
            if (postEnv && std::atoi(postEnv) == 0)
                renderer->setPostParams(1.0f, 0.0f, core::Vec3{1, 1, 1}, 0.0f, 0.0f, nullptr,
                                        nullptr, false);
            else
                renderer->setPostParams(vt.desaturation, vt.colourIntensity,
                                        core::Vec3{vt.tint[0], vt.tint[1], vt.tint[2]},
                                        vt.blackIntensity, speedBlur, vt.splineX[0].data(),
                                        vt.splineY[0].data(), vt.splineFound);
        }
        if (raceActive) {
            renderer->setWireframe(settings.wireframe);
            float aspect = lastHeight > 0 ? static_cast<float>(lastWidth) / lastHeight : 1.0f;
            race.draw(*renderer, aspect,
                      core::Vec3{settings.tint.r, settings.tint.g, settings.tint.b});
        } else if (driveActive) {
            renderer->setWireframe(settings.wireframe);
            float aspect = lastHeight > 0 ? static_cast<float>(lastWidth) / lastHeight : 1.0f;
            drive.draw(*renderer, aspect,
                       core::Vec3{settings.tint.r, settings.tint.g, settings.tint.b});
        } else if (viewerActive) {
            renderer->setWireframe(settings.wireframe);
            if (config.track)
                renderer->setTint(core::Vec3{1.0f, 1.0f, 1.0f});
            else
                renderer->setTint(core::Vec3{settings.tint.r, settings.tint.g, settings.tint.b});
            float aspect = lastHeight > 0 ? static_cast<float>(lastWidth) / lastHeight : 1.0f;
            viewer.draw(*renderer, aspect);
        }
        debugUi->render();
        if (!config.screenshot.empty() && !pendingCapture && config.maxFrames > 0 &&
            frameIndex + 1 >= static_cast<std::uint64_t>(config.maxFrames))
            pendingCapture = renderer->captureFrame();
        renderer->endFrame();
        window->swapBuffers();

        ++frameIndex;
        if (config.maxFrames > 0 && frameIndex >= static_cast<std::uint64_t>(config.maxFrames))
            break;
    }

    core::logInfo(std::format("exit: frames={} simTicks={}", frameIndex, game.stats().ticks));
    int result = 0;
    if (!config.screenshot.empty()) {
        if (!pendingCapture) pendingCapture = renderer->captureFrame();
        if (pendingCapture && writePngFile(config.screenshot, *pendingCapture)) {
            core::logInfo(std::format("screenshot: {} ({}x{})", config.screenshot,
                                      pendingCapture->width, pendingCapture->height));
        } else {
            core::logError(
                std::format("screenshot failed: {} (GL renderer required)", config.screenshot));
            result = 3;
        }
    }
    debugUi->shutdown();
    audio->shutdown();
    renderer->shutdown();
    window->shutdown();
    return result;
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
    if (config.smokeTest) return runSmokeTest(config, gameDir);
    return runInteractive(config, gameDir);
}

}  // namespace nfsmw::app
