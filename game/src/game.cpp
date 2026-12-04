#include "game.hpp"

#include <SDL3/SDL_scancode.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

#include "rts/assets/model.hpp"
#include "rts/core/log.hpp"
#include "rts/sim/scenario.hpp"

namespace rts::game {

namespace {

constexpr float kTickSeconds = 1.0f / static_cast<float>(sim::World::kTicksPerSecond);

glm::vec3 unitSize(std::uint16_t kind) {
    // Slightly larger than life so units read well from the RTS camera height.
    switch (kind) {
        case sim::kInfantry: return {1.4f, 2.0f, 1.4f};
        case sim::kIfv: return {3.4f, 2.6f, 7.0f};
        default: return {3.8f, 2.4f, 8.0f};
    }
}

glm::vec4 unitColor(sim::TeamId team, std::uint16_t kind) {
    // Team 0: olive/blue-grey. Team 1: desert tan/red. Shade by vehicle type.
    static const glm::vec3 teams[2][3] = {
        {{0.32f, 0.42f, 0.62f}, {0.26f, 0.36f, 0.55f}, {0.22f, 0.30f, 0.48f}},
        {{0.70f, 0.33f, 0.26f}, {0.62f, 0.28f, 0.22f}, {0.55f, 0.24f, 0.20f}},
    };
    return glm::vec4(teams[team % 2][std::min<std::uint16_t>(kind, 2)], 1.0f);
}

// Team colours for "team_paint" model materials (player slots 1 and 2 from the art style guide).
glm::vec4 teamColor(sim::TeamId team) {
    static const glm::vec3 colors[2] = {{0.16f, 0.36f, 0.90f}, {0.85f, 0.16f, 0.12f}};
    return glm::vec4(colors[team % 2], 1.0f);
}

// Models are authored at real size; infantry is drawn larger so soldiers stay readable from the
// RTS camera (the style guide allows 10-30 percent exaggeration for readability).
float modelScale(std::uint16_t kind) { return kind == sim::kInfantry ? 1.3f : 1.0f; }

const char* modelFile(std::uint16_t kind) {
    switch (kind) {
        case sim::kInfantry: return "models/varkov/rifleman.glb";
        case sim::kIfv: return "models/varkov/ifv.glb";
        default: return "models/varkov/mbt_heavy.glb";
    }
}

}  // namespace

Game::Game(const GameOptions& options) : options_(options), window_("Modern Era RTS", 1600, 900) {
    sim::WorldConfig config;
    sim::ScenarioDesc scenario{options.unitsPerTeam, options.seed + 1};
    if (!options.replayPath.empty()) {
        playback_ = sim::Replay::load(options.replayPath);
        if (!playback_) throw std::runtime_error("cannot read replay " + options.replayPath);
        config = playback_->world;
        scenario = playback_->scenario;
        RTS_INFO("playing replay {} ({} ticks)", options.replayPath, playback_->checksums.size());
    } else {
        config.seed = options.seed;
        config.map.seed = options.seed;
    }
    world_ = std::make_unique<sim::World>(config);
    sim::spawnScenario(*world_, scenario);
    if (playback_) {
        for (const auto& c : playback_->commands) world_->schedule(c);
    } else {
        recorder_ = std::make_unique<sim::ReplayRecorder>(config, scenario);
        if (options.demoOrders) demo_ = std::make_unique<sim::ScriptedOrders>(options.seed + 2);
    }

    render::RendererOptions ro;
    ro.vsync = options.vsync;
    ro.validation = options.validation;
    ro.shaderDir = options.shaderDir;
    renderer_ = std::make_unique<render::Renderer>(window_, ro);

    const sim::Map& map = world_->map();
    terrain_.width = map.width();
    terrain_.height = map.height();
    terrain_.cellSize = map.cellSize().toFloat();
    terrain_.seaLevel = map.desc().seaLevel.toFloat();
    terrain_.heights.reserve(map.vertexHeights().size());
    for (Fixed h : map.vertexHeights()) terrain_.heights.push_back(h.toFloat());
    renderer_->setTerrain(terrain_);
    showModels_ = options.useModels;
    if (options.useModels) loadUnitModels();

    // Start looking at the player's army.
    camera_.focus = {map.worldWidth().toFloat() * 0.25f, map.worldHeight().toFloat() * 0.25f};
}

Game::~Game() {
    if (renderer_) renderer_->waitIdle();
    if (recorder_ && !options_.recordPath.empty()) {
        if (recorder_->replay().save(options_.recordPath))
            RTS_INFO("replay saved to {} ({} ticks)", options_.recordPath, recorder_->replay().checksums.size());
    }
}

void Game::loadUnitModels() {
    std::string dir = options_.assetDir;
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') dir += '/';
    for (std::uint16_t kind = 0; kind < kUnitKinds; ++kind) {
        std::string path = dir + modelFile(kind);
        assets::LoadResult r = assets::loadGltf(path);
        if (!r.model) {
            RTS_WARN("no model for unit kind {}, drawing boxes ({})", kind, r.error);
            continue;
        }
        unitModels_[kind] = renderer_->addModel(*r.model);
        RTS_INFO("loaded {} ({} triangles)", path, r.model->triangleCount());
    }
}

float Game::terrainHeight(float x, float z) const {
    float fx = std::clamp(x / terrain_.cellSize, 0.0f, static_cast<float>(terrain_.width) - 0.001f);
    float fz = std::clamp(z / terrain_.cellSize, 0.0f, static_cast<float>(terrain_.height) - 0.001f);
    auto ix = static_cast<std::int32_t>(fx), iz = static_cast<std::int32_t>(fz);
    float tx = fx - static_cast<float>(ix), tz = fz - static_cast<float>(iz);
    std::int32_t vw = terrain_.width + 1;
    auto h = [&](std::int32_t a, std::int32_t b) { return terrain_.heights[static_cast<std::size_t>(b * vw + a)]; };
    float h0 = h(ix, iz) + (h(ix + 1, iz) - h(ix, iz)) * tx;
    float h1 = h(ix, iz + 1) + (h(ix + 1, iz + 1) - h(ix, iz + 1)) * tx;
    return std::max(h0 + (h1 - h0) * tz, terrain_.seaLevel);
}

std::optional<glm::vec3> Game::pickGround(glm::vec2 pixel) const {
    render::Ray ray = camera_.screenRay(pixel, renderer_->viewportSize());
    auto above = [&](glm::vec3 p) { return p.y > terrainHeight(p.x, p.z); };
    glm::vec3 prev = ray.origin;
    if (!above(prev)) return std::nullopt;
    for (float t = 2.0f; t < 6000.0f; t += 2.0f) {
        glm::vec3 p = ray.origin + ray.dir * t;
        if (!above(p)) {
            glm::vec3 a = prev, b = p;
            for (int i = 0; i < 12; ++i) {
                glm::vec3 m = (a + b) * 0.5f;
                (above(m) ? a : b) = m;
            }
            glm::vec3 hit = (a + b) * 0.5f;
            glm::vec2 size{static_cast<float>(terrain_.width) * terrain_.cellSize, static_cast<float>(terrain_.height) * terrain_.cellSize};
            if (hit.x < 0 || hit.z < 0 || hit.x > size.x || hit.z > size.y) return std::nullopt;
            return hit;
        }
        prev = p;
    }
    return std::nullopt;
}

void Game::submit(sim::Command c) {
    if (recorder_) recorder_->recordCommand(c);
    world_->schedule(std::move(c));
}

void Game::issueMove() {
    if (selection_.empty() || playback_) return;
    auto hit = pickGround({input_.mouseX, input_.mouseY});
    if (!hit) return;
    sim::Command c;
    c.tick = world_->tick() + kInputDelayTicks;
    c.player = kLocalPlayer;
    c.type = sim::CommandType::Move;
    c.target = {Fixed::fromDouble(hit->x), Fixed::fromDouble(hit->z)};  // client to sim boundary: quantise once here
    c.units = selection_;
    submit(std::move(c));
    moveMarker_ = hit;
    moveMarkerTime_ = 1.0f;
}

void Game::issueStop() {
    if (selection_.empty() || playback_) return;
    sim::Command c;
    c.tick = world_->tick() + kInputDelayTicks;
    c.player = kLocalPlayer;
    c.type = sim::CommandType::Stop;
    c.units = selection_;
    submit(std::move(c));
}

void Game::handleSelection() {
    using platform::MouseButton;
    if (input_.pressed(MouseButton::Left)) {
        dragging_ = true;
        dragStart_ = {input_.mouseX, input_.mouseY};
    }
    if (!(dragging_ && input_.released(MouseButton::Left))) return;
    dragging_ = false;

    bool additive = input_.down(SDL_SCANCODE_LSHIFT) || input_.down(SDL_SCANCODE_RSHIFT);
    if (!additive) {
        selection_.clear();
        selectedSet_.clear();
    }
    glm::vec2 end{input_.mouseX, input_.mouseY};
    glm::vec2 lo = glm::min(dragStart_, end), hi = glm::max(dragStart_, end);
    bool click = glm::length(end - dragStart_) < 5.0f;
    glm::vec2 vp = renderer_->viewportSize();

    auto& reg = world_->registry();
    auto view = reg.view<const sim::Transform, const sim::Owner>();
    std::uint32_t best = 0;
    float bestDist = 14.0f;
    bool found = false;
    for (auto e : view) {
        if (view.get<const sim::Owner>(e).team != kLocalPlayer) continue;
        const auto& tr = view.get<const sim::Transform>(e);
        float x = tr.pos.x.toFloat(), z = tr.pos.y.toFloat();
        glm::vec2 s;
        if (!camera_.worldToScreen({x, terrainHeight(x, z) + 1.0f, z}, vp, s)) continue;
        std::uint32_t id = sim::World::idOf(e);
        if (click) {
            float d = glm::length(s - end);
            if (d < bestDist) {
                bestDist = d;
                best = id;
                found = true;
            }
        } else if (s.x >= lo.x && s.x <= hi.x && s.y >= lo.y && s.y <= hi.y && selectedSet_.insert(id).second) {
            selection_.push_back(id);
        }
    }
    if (click && found && selectedSet_.insert(best).second) selection_.push_back(best);
}

void Game::handleInput(float dt) {
    using platform::MouseButton;
    if (input_.pressed(SDL_SCANCODE_ESCAPE)) {
        selection_.clear();
        selectedSet_.clear();
    }
    if (input_.pressed(SDL_SCANCODE_P) || input_.pressed(SDL_SCANCODE_PAUSE)) paused_ = !paused_;
    if (input_.pressed(SDL_SCANCODE_F12)) renderer_->requestScreenshot("screenshot.ppm");
    if (input_.pressed(SDL_SCANCODE_M)) showModels_ = !showModels_;  // compare models with M1 boxes
    if (input_.pressed(SDL_SCANCODE_S) && !input_.down(SDL_SCANCODE_LCTRL)) issueStop();

    // Pan speed grows with height so it feels the same at every zoom level.
    float speed = camera_.height * 1.2f * dt;
    glm::vec2 pan{0.0f};
    if (input_.down(SDL_SCANCODE_A) || input_.down(SDL_SCANCODE_LEFT)) pan.x -= 1;
    if (input_.down(SDL_SCANCODE_D) || input_.down(SDL_SCANCODE_RIGHT)) pan.x += 1;
    if (input_.down(SDL_SCANCODE_W) || input_.down(SDL_SCANCODE_UP)) pan.y += 1;
    if (input_.down(SDL_SCANCODE_X) || input_.down(SDL_SCANCODE_DOWN)) pan.y -= 1;
    glm::vec2 vp = renderer_->viewportSize();
    if (input_.mouseInWindow && options_.frames == 0) {
        const float edge = 6.0f;
        if (input_.mouseX <= edge) pan.x -= 1;
        if (input_.mouseX >= vp.x - edge) pan.x += 1;
        if (input_.mouseY <= edge) pan.y += 1;
        if (input_.mouseY >= vp.y - edge) pan.y -= 1;
    }
    if (pan != glm::vec2(0.0f)) camera_.pan(glm::normalize(pan) * speed);

    if (input_.down(SDL_SCANCODE_Q)) camera_.rotate(-90.0f * dt);
    if (input_.down(SDL_SCANCODE_E)) camera_.rotate(90.0f * dt);
    if (input_.down(SDL_SCANCODE_R)) camera_.tilt(40.0f * dt);
    if (input_.down(SDL_SCANCODE_F)) camera_.tilt(-40.0f * dt);
    if (input_.down(MouseButton::Middle)) {
        camera_.rotate(input_.mouseDX * 0.3f);
        camera_.tilt(-input_.mouseDY * 0.2f);
    }
    if (input_.wheel != 0.0f) camera_.zoom(input_.wheel);

    const sim::Map& map = world_->map();
    camera_.clampFocus({map.worldWidth().toFloat(), map.worldHeight().toFloat()});
    // Ease the focus height so the camera glides over hills.
    float groundH = terrainHeight(camera_.focus.x, camera_.focus.y);
    camera_.focusHeight += (groundH - camera_.focusHeight) * std::min(1.0f, dt * 6.0f);

    handleSelection();
    if (input_.pressed(MouseButton::Right)) issueMove();
}

void Game::buildFrame(float alpha) {
    instances_.clear();
    overlay_.clear();
    for (auto& v : modelInstances_) v.clear();
    modelDraws_.clear();
    auto& reg = world_->registry();
    const sim::Map& map = world_->map();
    const sim::FogOfWar& fog = world_->fog();
    auto view = reg.view<const sim::Transform, const sim::Owner, const sim::UnitKind>();
    for (auto e : view) {
        const auto& tr = view.get<const sim::Transform>(e);
        sim::TeamId team = view.get<const sim::Owner>(e).team;
        if (team != kLocalPlayer && !fog.visible(kLocalPlayer, map.cellOf(tr.pos))) continue;
        float x = tr.prevPos.x.toFloat() + (tr.pos.x.toFloat() - tr.prevPos.x.toFloat()) * alpha;
        float z = tr.prevPos.y.toFloat() + (tr.pos.y.toFloat() - tr.prevPos.y.toFloat()) * alpha;
        float yaw = std::atan2(tr.facing.x.toFloat(), tr.facing.y.toFloat());
        std::uint16_t kind = view.get<const sim::UnitKind>(e).id;
        float sel = selectedSet_.count(sim::World::idOf(e)) ? 1.0f : 0.0f;
        glm::vec4 posYaw(x, terrainHeight(x, z), z, yaw);
        if (showModels_ && kind < kUnitKinds && unitModels_[kind]) {
            float s = modelScale(kind);
            modelInstances_[kind].push_back({posYaw, glm::vec4(s, s, s, sel), teamColor(team)});
        } else {
            instances_.push_back({posYaw, glm::vec4(unitSize(kind), sel), unitColor(team, kind)});
        }
    }

    for (std::size_t kind = 0; kind < kUnitKinds; ++kind) {
        if (unitModels_[kind] && !modelInstances_[kind].empty()) modelDraws_.push_back({*unitModels_[kind], modelInstances_[kind]});
    }

    if (dragging_) {
        glm::vec2 a = dragStart_, b{input_.mouseX, input_.mouseY};
        glm::vec2 lo = glm::min(a, b), hi = glm::max(a, b);
        glm::vec4 fill{0.4f, 1.0f, 0.4f, 0.12f}, line{0.5f, 1.0f, 0.5f, 0.9f};
        overlay_.push_back({lo, hi, fill});
        overlay_.push_back({lo, {hi.x, lo.y + 1}, line});
        overlay_.push_back({{lo.x, hi.y - 1}, hi, line});
        overlay_.push_back({lo, {lo.x + 1, hi.y}, line});
        overlay_.push_back({{hi.x - 1, lo.y}, hi, line});
    }
    if (moveMarker_ && moveMarkerTime_ > 0) {
        glm::vec2 s;
        if (camera_.worldToScreen(*moveMarker_, renderer_->viewportSize(), s)) {
            float r = 4.0f + 10.0f * moveMarkerTime_;
            glm::vec4 c{0.4f, 1.0f, 0.4f, moveMarkerTime_};
            overlay_.push_back({s - glm::vec2(r, 1), s + glm::vec2(r, 1), c});
            overlay_.push_back({s - glm::vec2(1, r), s + glm::vec2(1, r), c});
        }
    }
}

void Game::updateTitle(float dt) {
    ++framesThisSecond_;
    titleTimer_ += dt;
    if (titleTimer_ < 0.5f) return;
    fps_ = static_cast<float>(framesThisSecond_) / titleTimer_;
    framesThisSecond_ = 0;
    titleTimer_ = 0;
    char buf[256];
    std::snprintf(buf, sizeof(buf), "Modern Era RTS | %.0f fps | tick %u%s | %zu selected | checksum %016llx%s", fps_, world_->tick(),
                  paused_ ? " (paused)" : "", selection_.size(), static_cast<unsigned long long>(world_->lastChecksum()),
                  playback_ ? " | replay" : "");
    window_.setTitle(buf);
}

int Game::run() {
    using clock = std::chrono::steady_clock;
    auto last = clock::now();
    float accumulator = 0;
    std::uint32_t frame = 0;
    bool desyncReported = false;

    while (!input_.quitRequested) {
        window_.pollEvents(input_);
        auto now = clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        if (options_.frames) dt = 1.0f / 60.0f;  // scripted runs use a fixed frame time
        dt = std::min(dt, 0.25f);
        time_ += dt;
        moveMarkerTime_ = std::max(0.0f, moveMarkerTime_ - dt);

        handleInput(dt);

        if (!paused_) accumulator += dt;
        while (accumulator >= kTickSeconds) {
            if (demo_) {
                for (auto& c : demo_->generate(*world_)) submit(std::move(c));
            }
            world_->step();
            if (recorder_) recorder_->recordTick(world_->lastChecksum());
            if (playback_ && !desyncReported) {
                std::uint32_t t = world_->tick() - 1;
                if (t < playback_->checksums.size() && playback_->checksums[t] != world_->lastChecksum()) {
                    RTS_ERROR("replay desync at tick {}", t);
                    desyncReported = true;
                }
            }
            accumulator -= kTickSeconds;
        }

        const sim::Map& map = world_->map();
        renderer_->updateFog(world_->fog().grid(kLocalPlayer), map.width(), map.height());
        buildFrame(accumulator / kTickSeconds);

        if (options_.frames && frame + 1 == options_.frames && !options_.screenshotPath.empty())
            renderer_->requestScreenshot(options_.screenshotPath);

        render::FrameParams fp;
        fp.camera = &camera_;
        fp.units = instances_;
        fp.models = modelDraws_;
        fp.overlay = overlay_;
        fp.timeSeconds = time_;
        renderer_->render(fp);
        updateTitle(dt);

        ++frame;
        if (options_.frames && frame >= options_.frames) break;
    }
    return 0;
}

}  // namespace rts::game
