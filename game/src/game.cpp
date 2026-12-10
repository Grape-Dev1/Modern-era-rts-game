#include "game.hpp"

#include <SDL3/SDL_scancode.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>

#include "rts/assets/model.hpp"
#include "rts/core/log.hpp"
#include "rts/net/report.hpp"
#include "rts/sim/scenario.hpp"
#include "hud.hpp"

namespace rts::game {

namespace {

constexpr float kTickSeconds = 1.0f / static_cast<float>(sim::World::kTicksPerSecond);

glm::vec3 unitSize(std::uint16_t kind) {
    // Slightly larger than life so units read well from the RTS camera height.
    switch (kind) {
        case sim::kRifleman:
        case sim::kAtSoldier:
        case sim::kVantorRifleman:
        case sim::kMissileTeam: return {1.4f, 2.0f, 1.4f};
        case sim::kScoutCar: return {2.6f, 2.2f, 5.5f};
        case sim::kLightTank: return {3.4f, 2.3f, 7.2f};
        case sim::kIfv: return {3.4f, 2.6f, 7.0f};
        case sim::kArtillery: return {3.4f, 3.0f, 8.5f};
        case sim::kAttackHelicopter: return {2.2f, 2.6f, 13.0f};
        case sim::kTransportHelicopter: return {3.0f, 3.4f, 15.0f};
        case sim::kStrikeJet: return {2.4f, 2.2f, 15.0f};
        case sim::kAirSuperiorityJet: return {2.2f, 2.2f, 16.0f};
        case sim::kMobileAa: return {3.4f, 3.2f, 7.0f};
        case sim::kFlakTrack: return {3.2f, 2.6f, 6.5f};
        case sim::kPatrolBoat: return {4.0f, 2.6f, 14.0f};
        case sim::kMissileBoat: return {5.0f, 3.2f, 18.0f};
        case sim::kGunboat: return {5.5f, 3.6f, 17.0f};
        default: return {3.8f, 2.4f, 8.0f};
    }
}

bool isInfantryKind(std::uint16_t kind) { return sim::unitDef(kind).infantry; }

// Team colours for "team_paint" model materials, one per player slot.
glm::vec4 teamColor(sim::TeamId team) {
    static const glm::vec3 colors[8] = {{0.16f, 0.36f, 0.90f}, {0.85f, 0.16f, 0.12f}, {0.15f, 0.65f, 0.25f}, {0.92f, 0.78f, 0.12f},
                                        {0.10f, 0.75f, 0.80f}, {0.95f, 0.50f, 0.10f}, {0.60f, 0.25f, 0.80f}, {0.90f, 0.90f, 0.90f}};
    return glm::vec4(colors[team % 8], 1.0f);
}

glm::vec4 unitColor(sim::TeamId team, std::uint16_t kind) {
    // The placeholder boxes: the team colour, muted, darker for heavier vehicles.
    const float shade = isInfantryKind(kind) ? 0.75f : (kind == sim::kIfv ? 0.65f : 0.55f);
    glm::vec4 c = teamColor(team);
    return glm::vec4(glm::vec3(c) * shade + glm::vec3(0.12f), 1.0f);
}

// Models are authored at real size; infantry is drawn larger so soldiers stay readable from the
// RTS camera (the style guide allows 10-30 percent exaggeration for readability).
float modelScale(std::uint16_t kind) { return isInfantryKind(kind) ? 1.3f : 1.0f; }

// Model file for a unit kind, or nullptr while the kind is still drawn with boxes.
const char* modelFile(std::uint16_t kind) {
    switch (kind) {
        case sim::kRifleman: return "models/varkov/rifleman.glb";
        case sim::kAtSoldier: return "models/varkov/at_soldier.glb";
        // Vantor infantry borrows the Varkov soldier models until its own are made.
        case sim::kVantorRifleman: return "models/varkov/rifleman.glb";
        case sim::kMissileTeam: return "models/varkov/at_soldier.glb";
        case sim::kIfv: return "models/varkov/ifv.glb";
        case sim::kArtillery: return "models/varkov/spg.glb";
        case sim::kTank: return "models/varkov/mbt_heavy.glb";
        default: return nullptr;
    }
}

// Height above the ground an aircraft is drawn at (0 on the ground or for ground units).
float flightHeight(const entt::registry& reg, entt::entity e, std::uint16_t kind) {
    const auto* ac = reg.try_get<sim::Aircraft>(e);
    if (!ac || ac->landed) return 0.0f;
    return sim::unitDef(kind).altitude.toFloat();
}

const char* autonomyName(sim::Autonomy a) {
    switch (a) {
        case sim::Autonomy::Off: return "Off";
        case sim::Autonomy::Limited: return "Limited";
        case sim::Autonomy::Full: return "Full";
    }
    return "?";
}

// Effect colours: alpha 2 makes the renderer draw the box self-lit.
constexpr glm::vec4 kTracerColor{1.0f, 0.85f, 0.45f, 2.0f};
constexpr glm::vec4 kShellColor{1.0f, 0.6f, 0.25f, 2.0f};
constexpr glm::vec4 kFlashColor{1.0f, 0.9f, 0.6f, 2.0f};
constexpr glm::vec4 kFireColor{1.0f, 0.5f, 0.15f, 2.0f};
constexpr glm::vec4 kDustColor{0.45f, 0.4f, 0.33f, 1.0f};
constexpr glm::vec4 kWreckColor{0.08f, 0.075f, 0.07f, 1.0f};

}  // namespace

Game::Game(const GameOptions& options) : options_(options), window_("Modern Era RTS", 1600, 900) {
    menuMap_ = options.map;
    render::RendererOptions ro;
    ro.vsync = options.vsync;
    ro.validation = options.validation;
    ro.shaderDir = options.shaderDir;
    renderer_ = std::make_unique<render::Renderer>(window_, ro);
    showModels_ = options.useModels;
    if (options.useModels) loadUnitModels();

    // Interactive skirmish without a difficulty on the command line: show the start menu
    // (over a live preview of the map) and start the real match from there.
    menu_ = options.forceMenu || (options.frames == 0 && options.replayPath.empty() && !options.battle && !options.airShow && !options.difficulty && !options.noAi && !options.watchAi);
    if (options.host || !options.joinAddress.empty()) {
        std::string error;
        net::PlayerSlot me{options.playerName, 0, options.nations[0]};
        if (options.host) {
            netTransport_ = net::gnsListen(options.port, &error);
            if (netTransport_) {
                session_ = net::Session::host(*netTransport_, me, net::MatchSetup{});
                configureLobby(options.map, options.map == sim::MapPreset::Imported ? 8 : 2,
                               options.difficulty.value_or(sim::AiDifficulty::Normal));
            }
        } else {
            netTransport_ = net::gnsConnect(options.joinAddress, &error);
            if (netTransport_) session_ = net::Session::join(*netTransport_, me);
        }
        if (!session_) throw std::runtime_error("network: " + error);
        netWaiting_ = true;
        menu_ = false;
    }
    startMatch(options.difficulty.value_or(sim::AiDifficulty::Normal), options.map);
}

void Game::startMatch(sim::AiDifficulty difficulty, sim::MapPreset preset) {
    const GameOptions& options = options_;
    sim::WorldConfig config;
    sim::ScenarioDesc scenario{options.unitsPerTeam, options.seed + 1,
                               options.battle ? sim::ScenarioMode::Battle : sim::ScenarioMode::Skirmish};
    if (options.airShow) {
        scenario.mode = sim::ScenarioMode::AirShow;
    } else if (!options.battle) {
        // Team 1 is the computer; with --watch both sides are.
        scenario.computerTeams = options.noAi ? 0 : (options.watchAi ? 3 : 2);
        scenario.nations[0] = options.nations[0];
        scenario.nations[1] = options.nations[1];
        scenario.difficulty = difficulty;
        if (preset == sim::MapPreset::Imported) {
            // The real-world map is a 4v4: we and three computer allies against four computer enemies.
            config.teams = 8;
            for (std::uint32_t t = 0; t < 8; ++t) {
                scenario.alliances[t] = static_cast<std::uint8_t>(t < 4 ? 0 : 1);
                scenario.nations[t] = options.nations[t < 4 ? 0 : 1];
            }
            scenario.computerTeams = options.noAi ? 0 : (options.watchAi ? 0xFF : 0xFE);
        }
    }
    playback_.reset();
    const bool netMatch = session_ && session_->state() == net::Session::State::Running;
    if (netMatch) {
        config = session_->setup().world;
        scenario = session_->setup().scenario;
        const std::uint8_t team = session_->localTeam();
        kLocalPlayer = team == net::kSpectator ? 0 : team;
        netChecksums_.clear();
    } else if (!options.replayPath.empty()) {
        playback_ = sim::Replay::load(options.replayPath);
        if (!playback_) throw std::runtime_error("cannot read replay " + options.replayPath);
        config = playback_->world;
        scenario = playback_->scenario;
        RTS_INFO("playing replay {} ({} ticks)", options.replayPath, playback_->checksums.size());
    } else {
        config.seed = options.seed;
        config.map.seed = options.seed;
        config.map.preset = options.battle ? sim::MapPreset::Random : preset;
        if (config.map.preset == sim::MapPreset::Imported) config.map.name = sim::kImportedMaps[0].file;
    }
    std::string mapError;
    if (!sim::resolveMap(config.map, options.assetDir, &mapError)) throw std::runtime_error("map: " + mapError);
    world_ = std::make_unique<sim::World>(config);
    sim::spawnScenario(*world_, scenario);
    recorder_.reset();
    demo_.reset();
    if (playback_) {
        for (const auto& c : playback_->commands) world_->schedule(c);
    } else if (!netMatch) {
        recorder_ = std::make_unique<sim::ReplayRecorder>(config, scenario);
        if (options.demoOrders) demo_ = std::make_unique<sim::ScriptedOrders>(options.seed + 2);
    }
    selection_.clear();
    selectedSet_.clear();
    effects_.clear();
    placing_.reset();
    lastFight_.reset();

    const sim::Map& map = world_->map();
    terrain_ = {};
    terrain_.width = map.width();
    terrain_.height = map.height();
    terrain_.cellSize = map.cellSize().toFloat();
    terrain_.seaLevel = map.desc().seaLevel.toFloat();
    terrain_.heights.reserve(map.vertexHeights().size());
    float top = terrain_.seaLevel;
    for (Fixed h : map.vertexHeights()) {
        terrain_.heights.push_back(h.toFloat());
        top = std::max(top, h.toFloat());
    }
    // Hand-made maps keep their colour bands; tall real-world relief is squeezed into them.
    if (top - terrain_.seaLevel > 22.0f) terrain_.colourHeightScale = 22.0f / (top - terrain_.seaLevel);
    renderer_->waitIdle();
    renderer_->setTerrain(terrain_);

    // Start looking at the player's army.
    camera_.focus = {map.worldWidth().toFloat() * 0.25f, map.worldHeight().toFloat() * 0.25f};
    for (auto e : world_->registry().view<const sim::Building, const sim::Owner, const sim::Transform>()) {
        if (world_->registry().get<const sim::Owner>(e).team != kLocalPlayer) continue;
        const auto& tr = world_->registry().get<const sim::Transform>(e);
        camera_.focus = {tr.pos.x.toFloat() + 30.0f, tr.pos.y.toFloat() + 30.0f};  // start over our HQ
        camera_.height = 180.0f;
    }
    if (menu_) {
        camera_.focus = {map.worldWidth().toFloat() * 0.5f, map.worldHeight().toFloat() * 0.5f};
        camera_.height = 520.0f;
    }
    if (options.lookAt) camera_.focus = *options.lookAt;

    for (std::uint32_t t = 0; t < options.warmupTicks; ++t) stepSimulation();
    effects_.clear();
    // After a warm-up with no explicit camera spot, look at the latest fighting.
    if (options.warmupTicks > 0 && !options.lookAt && lastFight_) camera_.focus = *lastFight_;
    if (options.cameraHeight > 0.0f) camera_.height = options.cameraHeight;
    camera_.clamp();
    camera_.focusHeight = terrainHeight(camera_.focus.x, camera_.focus.y);
}

void Game::buildMenu() {
    Hud hud(overlay_);
    buttons_.clear();
    glm::vec2 vp = renderer_->viewportSize();
    glm::vec2 mouse{input_.mouseX, input_.mouseY};
    hud.rect({0, 0}, vp, {0.0f, 0.0f, 0.0f, 0.35f});
    glm::vec2 size{560, 560};
    glm::vec2 lo = vp * 0.5f - size * 0.5f;
    hud.rect(lo, lo + size, {0.05f, 0.06f, 0.05f, 0.92f});
    hud.frame(lo, lo + size, {0.55f, 0.65f, 0.45f, 1.0f}, 2.0f);
    const glm::vec4 fg{0.93f, 0.95f, 0.86f, 1.0f}, dim{0.7f, 0.74f, 0.66f, 1.0f};
    hud.text(lo + glm::vec2(24, 22), "MODERN ERA RTS", 4.0f, fg);
    const char* nationNames[2] = {"VARKOV UNION", "VANTOR ALLIANCE"};
    const char* nationNotes[2] = {"ARMOUR AND ARTILLERY", "AIR POWER AND PRECISION"};
    std::string vs = std::string("SKIRMISH: ") + nationNames[static_cast<int>(options_.nations[0])] + " VS " +
                     nationNames[static_cast<int>(options_.nations[1])];
    if (menuMap_ == sim::MapPreset::Imported) vs = "4V4: YOU AND 3 COMPUTER ALLIES VS 4 COMPUTERS";
    hud.text(lo + glm::vec2(26, 62), vs, 1.5f, dim);

    hud.text(lo + glm::vec2(24, 96), "MAP", 2.0f, fg);
    const char* maps[4] = {"IRON VALLEY", "HARBOR POINT", "RANDOM HILLS", "FULDA GAP 4V4"};
    const sim::MapPreset presets[4] = {sim::MapPreset::IronValley, sim::MapPreset::HarborPoint, sim::MapPreset::Random,
                                       sim::MapPreset::Imported};
    for (int i = 0; i < 4; ++i) {
        glm::vec2 blo = lo + glm::vec2(24 + i * 129, 120);
        bool on = menuMap_ == presets[i];
        hud.rect(blo, blo + glm::vec2(125, 34), on ? glm::vec4{0.3f, 0.45f, 0.25f, 0.95f} : glm::vec4{0.12f, 0.14f, 0.12f, 0.9f});
        hud.text(blo + glm::vec2(7, 12), maps[i], 1.25f, on ? fg : dim);
        buttons_.push_back({blo, blo + glm::vec2(125, 34), HudButton::Action::MenuMap, static_cast<std::uint16_t>(presets[i]), true});
    }

    // Nations: you (left column of the pair) and the computer.
    const char* sides[2] = {"YOU", "ENEMY"};
    for (int team = 0; team < 2; ++team) {
        hud.text(lo + glm::vec2(24, 170 + team * 40), sides[team], 2.0f, fg);
        for (int n = 0; n < 2; ++n) {
            glm::vec2 blo = lo + glm::vec2(110 + n * 214, 162 + team * 40);
            bool on = static_cast<int>(options_.nations[static_cast<std::size_t>(team)]) == n;
            hud.rect(blo, blo + glm::vec2(206, 32), on ? glm::vec4{0.3f, 0.45f, 0.25f, 0.95f} : glm::vec4{0.12f, 0.14f, 0.12f, 0.9f});
            hud.text(blo + glm::vec2(8, 6), nationNames[n], 1.5f, on ? fg : dim);
            hud.text(blo + glm::vec2(8, 19), nationNotes[n], 1.0f, dim);
            buttons_.push_back({blo, blo + glm::vec2(206, 32), HudButton::Action::MenuNation, static_cast<std::uint16_t>(team * 16 + n), true});
        }
    }

    const float dy = 90.0f;  // everything below moves down to make room for the nations
    hud.text(lo + glm::vec2(24, 176 + dy), "OPPONENT - PICK TO START", 2.0f, fg);
    const char* names[4] = {"EASY", "NORMAL", "HARD", "BRUTAL"};
    const char* notes[4] = {"SLOW, CAUTIOUS SOLDIERS", "FULL AUTONOMY", "FASTER, ATTACKS SOONER", "FAST AND +50% INCOME"};
    for (int i = 0; i < 4; ++i) {
        glm::vec2 blo = lo + glm::vec2(24 + (i % 2) * 258, 200 + dy + static_cast<float>(i / 2) * 62);
        hud.button(blo, {250, 54}, names[i], notes[i], mouse, true);
        buttons_.push_back({blo, blo + glm::vec2(250, 54), HudButton::Action::MenuStart, static_cast<std::uint16_t>(i + 1), true});
    }
    glm::vec2 wlo = lo + glm::vec2(24, 336 + dy);
    hud.button(wlo, {508, 46}, "WATCH COMPUTER VS COMPUTER", "BOTH SIDES PLAYED BY THE AI (NORMAL)", mouse, true);
    buttons_.push_back({wlo, wlo + glm::vec2(508, 46), HudButton::Action::MenuWatch, 2, true});
    hud.text(lo + glm::vec2(24, 404 + dy), "DESTROY THE ENEMY HEADQUARTERS TO WIN.", 1.5f, dim);
    hud.text(lo + glm::vec2(24, 424 + dy), "CAPTURE SUPPLY POINTS WITH INFANTRY FOR INCOME.", 1.5f, dim);
    hud.text(lo + glm::vec2(24, 444 + dy), "F10 DURING A MATCH OPENS THIS MENU (STARTS A NEW MATCH)", 1.5f, dim);
}

void Game::stepSimulation() {
    if (demo_) {
        for (auto& c : demo_->generate(*world_)) submit(std::move(c));
    }
    if (session_) session_->beforeStep(*world_);
    world_->step();
    if (session_) {
        session_->afterStep(*world_);
        netChecksums_.push_back(world_->lastChecksum());
    }
    collectEvents();
    if (recorder_) recorder_->recordTick(world_->lastChecksum());
}

void Game::updateNetwork() {
    session_->update();
    using State = net::Session::State;
    // Scripted runs (--frames) start as soon as someone joins; people press START in the lobby.
    if (options_.frames > 0 && session_->role() == net::Session::Role::Host && session_->state() == State::Lobby && session_->players().size() >= 2) {
        RTS_INFO("network: {} joined, starting", session_->players()[1].name);
        session_->start();
    }
    if (netWaiting_ && session_->state() == State::Running) {
        netWaiting_ = false;
        startMatch(session_->setup().scenario.difficulty, session_->setup().world.map.preset);
    }
    if (session_->state() == State::Failed && netMessage_.empty()) netMessage_ = session_->error();
    if (!session_->notice().empty() && netMessage_.empty() && world_->winner() == sim::World::kNoWinner) netMessage_ = session_->notice();
    if (session_->state() == State::Desynced && !netReported_ && !netWaiting_) {
        netReported_ = true;
        auto files = net::writeDesyncReport(*session_, *world_, netChecksums_, "desync-" + std::to_string(world_->tick()));
        netMessage_ = "OUT OF SYNC - THE MATCH IS STOPPED. REPORT SAVED TO " + (files.empty() ? std::string("(NOTHING)") : files.front());
    }
    if (!netWaiting_ && world_->winner() != sim::World::kNoWinner) session_->finish(*world_);
}

void Game::configureLobby(sim::MapPreset preset, std::uint32_t teams, sim::AiDifficulty difficulty) {
    sim::WorldConfig world;
    world.seed = options_.seed;
    world.map.seed = options_.seed;
    world.map.preset = preset;
    if (preset == sim::MapPreset::Imported) world.map.name = sim::kImportedMaps[0].file;
    world.teams = std::clamp<std::uint32_t>(teams, 2, sim::World::kMaxTeams);
    sim::ScenarioDesc scenario;
    scenario.mode = sim::ScenarioMode::Skirmish;
    scenario.seed = options_.seed + 1;
    scenario.difficulty = difficulty;
    for (std::uint32_t t = 0; t < sim::World::kMaxTeams; ++t) {
        // Two sides: the first half of the teams against the second half.
        scenario.alliances[t] = static_cast<std::uint8_t>(t < world.teams / 2 ? 0 : 1);
        scenario.nations[t] = options_.nations[t < world.teams / 2 ? 0 : 1];
    }
    // Fill in the map's size and hash now, so a player with a different file is caught.
    std::string error;
    if (!sim::resolveMap(world.map, options_.assetDir, &error)) {
        RTS_WARN("lobby: {}", error);
        return;
    }
    world.map.field.reset();  // the setup travels without the heights; each player loads their own
    session_->configure(world, scenario);
}

void Game::buildLobby() {
    Hud hud(overlay_);
    glm::vec2 vp = renderer_->viewportSize();
    glm::vec2 mouse{input_.mouseX, input_.mouseY};
    hud.rect({0, 0}, vp, {0.0f, 0.0f, 0.0f, 0.35f});
    const glm::vec2 size{620, 560};
    const glm::vec2 lo = vp * 0.5f - size * 0.5f;
    hud.rect(lo, lo + size, {0.05f, 0.06f, 0.05f, 0.92f});
    hud.frame(lo, lo + size, {0.55f, 0.65f, 0.45f, 1.0f}, 2.0f);
    const glm::vec4 fg{0.93f, 0.95f, 0.86f, 1.0f}, dim{0.7f, 0.74f, 0.66f, 1.0f};
    const glm::vec4 on{0.3f, 0.45f, 0.25f, 0.95f}, off{0.12f, 0.14f, 0.12f, 0.9f};
    const bool host = session_->role() == net::Session::Role::Host;
    const net::MatchSetup& s = session_->setup();
    const auto& players = session_->players();
    const std::size_t me = session_->localSlot();
    const std::uint8_t myTeam = session_->localTeam();
    const sim::Nation myNation = me < players.size() ? players[me].nation : options_.nations[0];

    hud.text(lo + glm::vec2(24, 22), "ONLINE MATCH", 4.0f, fg);
    std::string sub = host ? "HOSTING ON PORT " + std::to_string(options_.port) + ". FRIENDS JOIN WITH --join YOUR-IP-ADDRESS"
                           : "IN " + (players.empty() ? std::string("THE HOST") : players[0].name) + "'S LOBBY";
    for (char& ch : sub) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    hud.text(lo + glm::vec2(26, 62), sub, 1.25f, dim);

    // Map and match size: the host picks, everyone sees.
    float y = 88;
    hud.text(lo + glm::vec2(24, y), "MAP", 2.0f, fg);
    const char* maps[4] = {"IRON VALLEY", "HARBOR POINT", "RANDOM HILLS", "FULDA GAP"};
    const sim::MapPreset presets[4] = {sim::MapPreset::IronValley, sim::MapPreset::HarborPoint, sim::MapPreset::Random, sim::MapPreset::Imported};
    for (int i = 0; i < 4; ++i) {
        glm::vec2 blo = lo + glm::vec2(24 + i * 144, y + 22);
        const bool sel = s.world.map.preset == presets[i];
        hud.rect(blo, blo + glm::vec2(138, 30), sel ? on : off);
        hud.text(blo + glm::vec2(8, 10), maps[i], 1.5f, sel ? fg : dim);
        if (host) buttons_.push_back({blo, blo + glm::vec2(138, 30), HudButton::Action::LobbyMap, static_cast<std::uint16_t>(presets[i]), true});
    }
    y += 64;
    hud.text(lo + glm::vec2(24, y + 8), "SIZE", 2.0f, fg);
    for (std::uint32_t n = 1; n <= 4; ++n) {
        glm::vec2 blo = lo + glm::vec2(110 + (n - 1) * 70, y);
        const bool sel = s.world.teams == n * 2;
        hud.rect(blo, blo + glm::vec2(64, 30), sel ? on : off);
        const std::string label = std::to_string(n) + "V" + std::to_string(n);
        hud.text(blo + glm::vec2(10, 9), label, 2.0f, sel ? fg : dim);
        if (host) buttons_.push_back({blo, blo + glm::vec2(64, 30), HudButton::Action::LobbySize, static_cast<std::uint16_t>(n * 2), true});
    }
    const char* levels[4] = {"EASY", "NORMAL", "HARD", "BRUTAL"};
    hud.text(lo + glm::vec2(380, y - 6), "COMPUTER PLAYERS", 1.25f, dim);
    for (int i = 0; i < 4; ++i) {
        glm::vec2 blo = lo + glm::vec2(380 + i * 54, y + 8);
        const bool sel = static_cast<int>(s.scenario.difficulty) == i + 1;
        hud.rect(blo, blo + glm::vec2(50, 22), sel ? on : off);
        hud.text(blo + glm::vec2(4, 7), levels[i], 1.0f, sel ? fg : dim);
        if (host) buttons_.push_back({blo, blo + glm::vec2(50, 22), HudButton::Action::LobbyDifficulty, static_cast<std::uint16_t>(i + 1), true});
    }

    // The two sides, one row per team. Click a computer's row to take its place.
    y += 50;
    const char* sideNames[2] = {"SIDE A (WEST)", "SIDE B (EAST)"};
    const char* nationShort[2] = {"VARKOV", "VANTOR"};
    int rowOnSide[2] = {0, 0};
    for (int side = 0; side < 2; ++side) hud.text(lo + glm::vec2(24 + side * 290, y), sideNames[side], 2.0f, fg);
    for (std::uint32_t t = 0; t < s.world.teams; ++t) {
        const int side = s.scenario.alliances[t] == 0 ? 0 : 1;
        glm::vec2 blo = lo + glm::vec2(24 + side * 290, y + 24 + static_cast<float>(rowOnSide[side]++) * 40);
        const net::PlayerSlot* who = nullptr;
        for (const auto& p : players)
            if (p.team == t) who = &p;
        const bool mine = t == myTeam;
        hud.rect(blo, blo + glm::vec2(282, 34), mine ? on : (who ? glm::vec4{0.18f, 0.22f, 0.2f, 0.95f} : off));
        std::string name = who ? who->name : "COMPUTER";
        for (char& ch : name) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        if (name.size() > 18) name.resize(18);
        hud.text(blo + glm::vec2(8, 6), name, 1.75f, who ? fg : dim);
        const sim::Nation n = who ? who->nation : s.scenario.nations[t];
        hud.text(blo + glm::vec2(8, 22), nationShort[static_cast<int>(n) % 2], 1.0f, dim);
        if (!who) {
            hud.text(blo + glm::vec2(170, 22), "CLICK TO PLAY HERE", 1.0f, dim);
            buttons_.push_back({blo, blo + glm::vec2(282, 34), HudButton::Action::LobbyTeam, static_cast<std::uint16_t>(t), true});
        }
    }
    y += 24 + 40.0f * static_cast<float>(std::max(rowOnSide[0], rowOnSide[1])) + 10;

    // Your nation, or watch.
    hud.text(lo + glm::vec2(24, y + 8), "YOU PLAY", 2.0f, fg);
    const char* nationNames[2] = {"VARKOV UNION", "VANTOR ALLIANCE"};
    for (int n = 0; n < 2; ++n) {
        glm::vec2 blo = lo + glm::vec2(150 + n * 160, y);
        const bool sel = myTeam != net::kSpectator && static_cast<int>(myNation) == n;
        hud.rect(blo, blo + glm::vec2(154, 30), sel ? on : off);
        hud.text(blo + glm::vec2(8, 10), nationNames[n], 1.5f, sel ? fg : dim);
        buttons_.push_back({blo, blo + glm::vec2(154, 30), HudButton::Action::LobbyNation, static_cast<std::uint16_t>(n), true});
    }
    glm::vec2 wlo = lo + glm::vec2(474, y);
    const bool watching = myTeam == net::kSpectator;
    hud.rect(wlo, wlo + glm::vec2(122, 30), watching ? on : off);
    hud.text(wlo + glm::vec2(30, 10), "WATCH", 1.5f, watching ? fg : dim);
    buttons_.push_back({wlo, wlo + glm::vec2(122, 30), HudButton::Action::LobbyTeam, net::kSpectator, true});

    // Watchers (more people than teams, or by choice).
    std::string watchers;
    for (const auto& p : players)
        if (p.team == net::kSpectator) watchers += (watchers.empty() ? "" : ", ") + p.name;
    y += 40;
    if (!watchers.empty()) {
        for (char& ch : watchers) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        hud.text(lo + glm::vec2(24, y), "WATCHING: " + watchers, 1.25f, dim);
    }
    const glm::vec2 slo = lo + glm::vec2(24, size.y - 70);
    if (host) {
        hud.button(slo, {572, 46}, "START MATCH", std::to_string(players.size()) + " PLAYER(S), EMPTY PLACES ARE PLAYED BY THE COMPUTER", mouse, true);
        buttons_.push_back({slo, slo + glm::vec2(572, 46), HudButton::Action::LobbyStart, 0, true});
    } else {
        hud.text(slo + glm::vec2(0, 16), "WAITING FOR THE HOST TO START THE MATCH", 2.0f, dim);
    }
}

void Game::buildNetworkStatus() {
    Hud hud(overlay_);
    glm::vec2 vp = renderer_->viewportSize();
    const glm::vec4 fg{0.93f, 0.95f, 0.86f, 1.0f}, dim{0.7f, 0.74f, 0.66f, 1.0f};
    std::string line, sub;
    if (!netMessage_.empty()) {
        line = netMessage_;
        for (char& ch : line) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    } else if (netWaiting_) {
        if (session_->state() != net::Session::State::Joining) return;  // the lobby panel shows instead
        line = "CONNECTING TO " + options_.joinAddress;
    } else if (netStall_ > 0.5f) {
        line = "WAITING FOR THE OTHER PLAYER...";
    }
    if (line.empty()) return;
    float w = std::max(Hud::textWidth(line, 2.5f), Hud::textWidth(sub, 1.5f));
    glm::vec2 c{vp.x * 0.5f, vp.y * 0.35f};
    hud.rect({c.x - w / 2 - 20, c.y - 24}, {c.x + w / 2 + 20, c.y + (sub.empty() ? 24.0f : 44.0f)}, {0.05f, 0.06f, 0.05f, 0.85f});
    hud.text({c.x - Hud::textWidth(line, 2.5f) / 2, c.y - 10}, line, 2.5f, fg);
    if (!sub.empty()) hud.text({c.x - Hud::textWidth(sub, 1.5f) / 2, c.y + 20}, sub, 1.5f, dim);
}

Game::~Game() {
    if (renderer_) renderer_->waitIdle();
    if (session_ && world_ && !netWaiting_) {
        session_->finish(*world_, world_->winner() == sim::World::kNoWinner);
        for (int i = 0; i < 20; ++i) session_->update();  // let the goodbye go out
        if (!options_.recordPath.empty() && net::matchReplay(*session_, netChecksums_).save(options_.recordPath))
            RTS_INFO("replay saved to {} ({} ticks)", options_.recordPath, netChecksums_.size());
        return;
    }
    if (recorder_ && !options_.recordPath.empty()) {
        if (recorder_->replay().save(options_.recordPath))
            RTS_INFO("replay saved to {} ({} ticks)", options_.recordPath, recorder_->replay().checksums.size());
    }
}

void Game::loadUnitModels() {
    std::string dir = options_.assetDir;
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') dir += '/';
    for (std::uint16_t kind = 0; kind < kUnitKinds; ++kind) {
        if (!modelFile(kind)) continue;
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
    if (session_) {  // online: the order goes to everyone and runs on the same tick everywhere
        if (!netWaiting_) session_->submit(std::move(c));
        return;
    }
    if (recorder_) recorder_->recordCommand(c);
    world_->schedule(std::move(c));
}

std::optional<std::uint32_t> Game::pickTransport(glm::vec2 pixel) const {
    const auto& reg = world_->registry();
    glm::vec2 vp = renderer_->viewportSize();
    std::optional<std::uint32_t> best;
    float bestDist = 22.0f;
    for (auto e : reg.view<const sim::Transform, const sim::Owner, const sim::UnitKind>()) {
        std::uint16_t k = reg.get<const sim::UnitKind>(e).id;
        if (reg.get<const sim::Owner>(e).team != kLocalPlayer || sim::unitDef(k).carries == 0) continue;
        const auto& tr = reg.get<const sim::Transform>(e);
        float x = tr.pos.x.toFloat(), z = tr.pos.y.toFloat();
        glm::vec2 sp;
        if (!camera_.worldToScreen({x, terrainHeight(x, z) + 1.5f + flightHeight(reg, e, k), z}, vp, sp)) continue;
        float d = glm::length(sp - pixel);
        if (d < bestDist) {
            bestDist = d;
            best = sim::World::idOf(e);
        }
    }
    return best;
}

void Game::issueUnload() {
    if (selection_.empty() || playback_) return;
    auto hit = pickGround({input_.mouseX, input_.mouseY});
    if (!hit) return;
    sim::Command c;
    c.tick = world_->tick() + kInputDelayTicks;
    c.player = kLocalPlayer;
    c.type = sim::CommandType::Unload;
    c.target = {Fixed::fromDouble(hit->x), Fixed::fromDouble(hit->z)};
    c.units = selection_;
    submit(std::move(c));
    moveMarker_ = hit;
    moveMarkerTime_ = 1.0f;
    markerColor_ = {0.4f, 0.8f, 1.0f};
}

std::optional<std::uint32_t> Game::pickEnemy(glm::vec2 pixel) const {
    const auto& reg = world_->registry();
    const sim::Map& map = world_->map();
    glm::vec2 vp = renderer_->viewportSize();
    auto view = reg.view<const sim::Transform, const sim::Owner, const sim::UnitKind>();
    std::optional<std::uint32_t> best;
    float bestDist = 18.0f;
    for (auto e : view) {
        const auto& tr = view.get<const sim::Transform>(e);
        if (view.get<const sim::Owner>(e).team == kLocalPlayer || !world_->fog().visible(kLocalPlayer, map.cellOf(tr.pos))) continue;
        float x = tr.pos.x.toFloat(), z = tr.pos.y.toFloat();
        std::uint16_t pk = view.get<const sim::UnitKind>(e).id;
        float lift = (isInfantryKind(pk) ? 1.0f : 1.5f) + flightHeight(reg, e, pk);
        glm::vec2 sp;
        if (!camera_.worldToScreen({x, terrainHeight(x, z) + lift, z}, vp, sp)) continue;
        float d = glm::length(sp - pixel);
        if (d < bestDist) {
            bestDist = d;
            best = sim::World::idOf(e);
        }
    }
    if (best) return best;
    // Enemy buildings: anywhere on the footprint.
    if (auto ground = pickGround(pixel)) {
        for (auto e : reg.view<const sim::Building, const sim::Transform, const sim::Owner, const sim::UnitKind>()) {
            const auto& tr = reg.get<const sim::Transform>(e);
            if (reg.get<const sim::Owner>(e).team == kLocalPlayer || !world_->fog().visible(kLocalPlayer, map.cellOf(tr.pos))) continue;
            float half = static_cast<float>(sim::unitDef(reg.get<const sim::UnitKind>(e).id).footprint) * 2.0f;
            if (std::abs(ground->x - tr.pos.x.toFloat()) <= half && std::abs(ground->z - tr.pos.y.toFloat()) <= half) return sim::World::idOf(e);
        }
    }
    return best;
}

// Right click: attack the enemy under the cursor, otherwise move there.
// Ctrl + right click: attack-move (fight anything met on the way).
// Alt + right click: artillery barrage on that spot.
void Game::issueOrder() {
    if (selection_.empty() || playback_) return;
    glm::vec2 mouse{input_.mouseX, input_.mouseY};
    const auto& reg = world_->registry();
    bool onlyBuildings = std::all_of(selection_.begin(), selection_.end(),
                                     [&](std::uint32_t id) { return reg.all_of<sim::Building>(sim::World::entityOf(id)); });
    if (onlyBuildings) {
        auto hit = pickGround(mouse);
        if (!hit) return;
        sim::Command c;
        c.tick = world_->tick() + kInputDelayTicks;
        c.player = kLocalPlayer;
        c.type = sim::CommandType::SetRally;
        c.target = {Fixed::fromDouble(hit->x), Fixed::fromDouble(hit->z)};
        c.units = selection_;
        submit(std::move(c));
        moveMarker_ = hit;
        moveMarkerTime_ = 1.0f;
        markerColor_ = {0.4f, 0.8f, 1.0f};
        return;
    }
    sim::Command c;
    c.tick = world_->tick() + kInputDelayTicks;
    c.player = kLocalPlayer;
    c.units = selection_;
    bool alt = input_.down(SDL_SCANCODE_LALT) || input_.down(SDL_SCANCODE_RALT);
    bool ctrl = input_.down(SDL_SCANCODE_LCTRL) || input_.down(SDL_SCANCODE_RCTRL);
    if (auto ride = pickTransport(mouse); ride && !alt) {
        // Right click on one of our transports: the selected soldiers climb in.
        std::vector<std::uint32_t> soldiers;
        for (std::uint32_t id : selection_) {
            entt::entity e = sim::World::entityOf(id);
            if (id != *ride && reg.valid(e) && reg.all_of<sim::UnitKind>(e) && sim::unitDef(reg.get<sim::UnitKind>(e).id).infantry) soldiers.push_back(id);
        }
        if (!soldiers.empty()) {
            c.type = sim::CommandType::Board;
            c.targetUnit = *ride;
            c.units = soldiers;
            submit(std::move(c));
            return;
        }
    }
    if (auto enemy = pickEnemy(mouse); enemy && !alt) {
        c.type = sim::CommandType::Attack;
        c.targetUnit = *enemy;
        markerColor_ = {1.0f, 0.3f, 0.25f};
    } else {
        auto hit = pickGround(mouse);
        if (!hit) return;
        c.type = alt ? sim::CommandType::AttackGround : (ctrl ? sim::CommandType::AttackMove : sim::CommandType::Move);
        c.target = {Fixed::fromDouble(hit->x), Fixed::fromDouble(hit->z)};  // client to sim boundary: quantise once here
        markerColor_ = c.type == sim::CommandType::Move ? glm::vec3{0.4f, 1.0f, 0.4f} : glm::vec3{1.0f, 0.55f, 0.2f};
    }
    if (c.type == sim::CommandType::Attack) {
        const auto& tr = world_->registry().get<sim::Transform>(sim::World::entityOf(c.targetUnit));
        float x = tr.pos.x.toFloat(), z = tr.pos.y.toFloat();
        moveMarker_ = glm::vec3{x, terrainHeight(x, z), z};
    } else {
        moveMarker_ = glm::vec3{c.target.x.toFloat(), terrainHeight(c.target.x.toFloat(), c.target.y.toFloat()), c.target.y.toFloat()};
    }
    moveMarkerTime_ = 1.0f;
    submit(std::move(c));
}

void Game::pruneSelection() {
    const auto& reg = world_->registry();
    std::erase_if(selection_, [&](std::uint32_t id) {
        if (reg.valid(sim::World::entityOf(id))) return false;
        selectedSet_.erase(id);
        return true;
    });
}

void Game::collectEvents() {
    const sim::Map& map = world_->map();
    for (const sim::SimEvent& ev : world_->events()) {
        float x = ev.pos.x.toFloat(), z = ev.pos.y.toFloat();
        if (ev.type == sim::SimEvent::Type::Death) lastFight_ = glm::vec2{x, z};
        if (!world_->fog().visible(kLocalPlayer, map.cellOf(ev.pos))) continue;
        glm::vec3 p{x, terrainHeight(x, z), z};
        const sim::WeaponDef& w = sim::unitDef(ev.kind).weapons[ev.weapon];
        Effect fx;
        fx.pos = p;
        switch (ev.type) {
            case sim::SimEvent::Type::Fire:
                fx.type = Effect::Type::MuzzleFlash;
                fx.pos.y += sim::unitDef(ev.kind).air != sim::AirRole::None ? sim::unitDef(ev.kind).altitude.toFloat()
                                                                           : (isInfantryKind(ev.kind) ? 1.5f : 2.2f);
                fx.life = 0.08f;
                fx.size = w.damageType == sim::DamageType::SmallArms ? 0.4f : (w.indirect ? 2.2f : 1.2f);
                fx.color = kFlashColor;
                break;
            case sim::SimEvent::Type::Impact:
                if (w.damageType == sim::DamageType::SmallArms) {
                    if (ev.hit) continue;  // bullet hits are shown by the target's health bar
                    fx.type = Effect::Type::Dust;
                    fx.life = 0.4f;
                    fx.size = 0.5f;
                    fx.color = kDustColor;
                } else {
                    fx.type = w.splashRadius >= 5_fx ? Effect::Type::BigExplosion : Effect::Type::Explosion;
                    fx.life = fx.type == Effect::Type::BigExplosion ? 0.9f : 0.45f;
                    fx.size = std::max(1.2f, w.splashRadius.toFloat() * 0.8f);
                    fx.color = kFireColor;
                    Effect dust = fx;
                    dust.type = Effect::Type::Dust;
                    dust.life = fx.life * 3.0f;
                    dust.size = fx.size * 1.3f;
                    dust.color = kDustColor;
                    effects_.push_back(dust);
                }
                break;
            case sim::SimEvent::Type::Death: {
                fx.type = Effect::Type::BigExplosion;
                fx.life = 0.8f;
                fx.size = isInfantryKind(ev.kind) ? 0.0f : 4.0f;
                fx.color = kFireColor;
                if (!isInfantryKind(ev.kind)) {
                    // Burnt-out hull stays on the battlefield for a while.
                    Effect wreck;
                    wreck.type = Effect::Type::Wreck;
                    wreck.pos = p;
                    wreck.life = 40.0f;
                    wreck.size = 1.0f;
                    wreck.yaw = static_cast<float>(ev.pos.x.raw() % 628) / 100.0f;
                    wreck.color = glm::vec4(unitSize(ev.kind) * glm::vec3(1.0f, 0.6f, 1.0f), 0.0f);
                    effects_.push_back(wreck);
                }
                if (fx.size == 0.0f) continue;
                break;
            }
        }
        effects_.push_back(fx);
    }
}

void Game::buildEffects(float alpha) {
    // Projectiles in flight: bright tracers, rockets and shells (lobbed ones fly a high arc).
    const sim::Map& map = world_->map();
    auto& reg = world_->registry();
    auto shots = reg.view<const sim::Projectile>();
    for (auto e : shots) {
        const auto& pr = shots.get<const sim::Projectile>(e);
        glm::vec2 a{pr.prevPos.x.toFloat(), pr.prevPos.y.toFloat()}, b{pr.pos.x.toFloat(), pr.pos.y.toFloat()};
        glm::vec2 xz = a + (b - a) * alpha;
        if (!world_->fog().visible(kLocalPlayer, map.cellOf(pr.pos)) && !world_->fog().visible(kLocalPlayer, map.cellOf(pr.from))) continue;
        const sim::WeaponDef& w = sim::unitDef(pr.shooterKind).weapons[pr.weapon];
        float total = static_cast<float>(pr.totalTicks);
        float progress = std::clamp((total - static_cast<float>(pr.ticksLeft) - 1.0f + alpha) / total, 0.0f, 1.0f);
        const sim::UnitDef& shooter = sim::unitDef(pr.shooterKind);
        float fromH = terrainHeight(pr.from.x.toFloat(), pr.from.y.toFloat()) +
                      (shooter.air != sim::AirRole::None ? shooter.altitude.toFloat() : (isInfantryKind(pr.shooterKind) ? 1.5f : 2.2f));
        float toH = terrainHeight(pr.to.x.toFloat(), pr.to.y.toFloat()) + 1.0f;
        if (pr.air) {
            // Shooting at an aircraft: aim up at it (or where it was, if it has gone).
            entt::entity t = sim::World::entityOf(pr.target);
            toH += reg.valid(t) && reg.all_of<sim::UnitKind>(t) ? flightHeight(reg, t, reg.get<sim::UnitKind>(t).id) : 25.0f;
        }
        float y = fromH + (toH - fromH) * progress + pr.arcHeight.toFloat() * 4.0f * progress * (1.0f - progress);
        glm::vec2 dir = glm::vec2{pr.to.x.toFloat(), pr.to.y.toFloat()} - glm::vec2{pr.from.x.toFloat(), pr.from.y.toFloat()};
        float yaw = std::atan2(dir.x, dir.y);
        bool small = w.damageType == sim::DamageType::SmallArms || w.damageType == sim::DamageType::Autocannon;
        glm::vec3 size = small ? glm::vec3{0.12f, 0.12f, 3.0f} : glm::vec3{0.35f, 0.35f, w.indirect ? 1.2f : 2.5f};
        instances_.push_back({glm::vec4(xz.x, y, xz.y, yaw), glm::vec4(size, 0.0f), small ? kTracerColor : kShellColor});
    }

    for (const Effect& fx : effects_) {
        float t = std::clamp(fx.age / fx.life, 0.0f, 1.0f);
        switch (fx.type) {
            case Effect::Type::MuzzleFlash:
                instances_.push_back({glm::vec4(fx.pos, 0.0f), glm::vec4(glm::vec3(fx.size), 0.0f), fx.color});
                break;
            case Effect::Type::Explosion:
            case Effect::Type::BigExplosion: {
                float s = fx.size * (0.4f + 1.2f * t);
                glm::vec4 c = fx.color;
                c.r *= 1.0f - 0.5f * t;
                c.g *= 1.0f - 0.8f * t;
                c.b *= 1.0f - 0.9f * t;
                instances_.push_back({glm::vec4(fx.pos - glm::vec3(0, s * 0.2f, 0), fx.age * 3.0f), glm::vec4(s, s * 0.8f, s, 0.0f), c});
                break;
            }
            case Effect::Type::Dust: {
                float s = fx.size * (0.6f + 1.6f * t);
                float h = s * (1.0f - t) + 0.05f;
                instances_.push_back({glm::vec4(fx.pos, fx.age), glm::vec4(s, h, s, 0.0f), fx.color});
                break;
            }
            case Effect::Type::Wreck: {
                // Sinks into the ground over its last few seconds.
                float sink = std::max(0.0f, (fx.age - (fx.life - 5.0f)) / 5.0f);
                glm::vec3 size{fx.color.x, fx.color.y, fx.color.z};
                instances_.push_back({glm::vec4(fx.pos - glm::vec3(0, size.y * sink, 0), fx.yaw), glm::vec4(size, 0.0f), kWreckColor});
                break;
            }
        }
    }
}

void Game::buildTerrainFeatures() {
    // Trees, scrub and shell craters: drawn as simple boxes around the camera for now.
    const sim::Map& map = world_->map();
    float radius = std::clamp(camera_.height * 2.2f, 220.0f, 700.0f);
    float cs = map.cellSize().toFloat();
    auto c0x = static_cast<std::int32_t>((camera_.focus.x - radius) / cs), c1x = static_cast<std::int32_t>((camera_.focus.x + radius) / cs);
    auto c0y = static_cast<std::int32_t>((camera_.focus.y - radius) / cs), c1y = static_cast<std::int32_t>((camera_.focus.y + radius) / cs);
    c0x = std::max(c0x, 0);
    c0y = std::max(c0y, 0);
    c1x = std::min(c1x, map.width() - 1);
    c1y = std::min(c1y, map.height() - 1);
    const auto& features = map.features();
    std::size_t budget = 9000;
    for (std::int32_t y = c0y; y <= c1y && budget > 0; ++y) {
        for (std::int32_t x = c0x; x <= c1x && budget > 0; ++x) {
            sim::Feature f = features[static_cast<std::size_t>(y * map.width() + x)];
            if (f == sim::Feature::None || f == sim::Feature::Wreck) continue;
            if (world_->fog().at(kLocalPlayer, {x, y}) == sim::Visibility::Unexplored) continue;
            // Stable per-cell jitter so trees don't sit on a grid.
            auto h = static_cast<std::uint32_t>(x * 73856093) ^ static_cast<std::uint32_t>(y * 19349663);
            float jx = static_cast<float>(h & 0xFF) / 255.0f - 0.5f, jz = static_cast<float>((h >> 8) & 0xFF) / 255.0f - 0.5f;
            float r = static_cast<float>((h >> 16) & 0xFF) / 255.0f;
            float px = (static_cast<float>(x) + 0.5f + jx * 0.6f) * cs, pz = (static_cast<float>(y) + 0.5f + jz * 0.6f) * cs;
            float py = terrainHeight(px, pz);
            switch (f) {
                case sim::Feature::Woods: {
                    float hgt = 7.0f + r * 5.0f;
                    instances_.push_back({glm::vec4(px, py, pz, r * 6.28f), glm::vec4(0.4f, hgt * 0.45f, 0.4f, 0.0f), {0.22f, 0.16f, 0.1f, 1.0f}});
                    instances_.push_back({glm::vec4(px, py + hgt * 0.35f, pz, r * 6.28f), glm::vec4(3.2f + r, hgt * 0.65f, 3.2f + r, 0.0f),
                                          {0.08f + r * 0.04f, 0.16f + r * 0.05f, 0.06f, 1.0f}});
                    budget -= 2;
                    break;
                }
                case sim::Feature::Scrub:
                    instances_.push_back({glm::vec4(px, py, pz, r * 6.28f), glm::vec4(1.8f + r, 0.8f + r * 0.4f, 1.6f, 0.0f), {0.2f, 0.22f, 0.13f, 1.0f}});
                    --budget;
                    break;
                case sim::Feature::Crater:
                    instances_.push_back({glm::vec4(px, py - 0.25f, pz, r * 6.28f), glm::vec4(3.4f, 0.32f, 3.4f, 0.0f), {0.1f, 0.085f, 0.07f, 1.0f}});
                    --budget;
                    break;
                default: break;
            }
        }
    }
}

void Game::setAutonomy(sim::Autonomy a) {
    if (playback_) return;
    sim::Command c;
    c.tick = world_->tick() + kInputDelayTicks;
    c.player = kLocalPlayer;
    c.type = sim::CommandType::SetAutonomy;
    c.param = static_cast<std::uint8_t>(a);
    submit(std::move(c));
}

void Game::setStance(sim::Stance st) {
    if (playback_ || selection_.empty()) return;
    sim::Command c;
    c.tick = world_->tick() + kInputDelayTicks;
    c.player = kLocalPlayer;
    c.type = sim::CommandType::SetStance;
    c.param = static_cast<std::uint8_t>(st);
    c.units = selection_;
    submit(std::move(c));
}


namespace {

struct Part {
    glm::vec3 offset;  // local: x right, y up, z forward (metres)
    glm::vec3 size;
    int color;         // 0 concrete, 1 dark, 2 team, 3 metal, 4 glass
};

// Stand-in building shapes made of boxes until real models exist.
std::vector<Part> buildingParts(std::uint16_t kind) {
    switch (kind) {
        case sim::kHeadquarters:
            return {{{0, 0, 0}, {17, 5, 17}, 0},       {{0, 5, -1}, {12, 3.5f, 11}, 0},   {{-5.5f, 0, -5.5f}, {4, 14, 4}, 1},
                    {{0, 8.5f, -1}, {9, 0.4f, 8}, 2},  {{-5.5f, 14, -5.5f}, {0.3f, 9, 0.3f}, 3}, {{3, 8.5f, 4}, {2.5f, 1.2f, 2.5f}, 3},
                    {{0, 1.2f, 8.6f}, {6, 2.4f, 0.3f}, 4}, {{6, 5, 6}, {3.5f, 0.6f, 3.5f}, 2}};
        case sim::kHelipad:
            // Concrete pad with a big team-coloured H, a fuel tank and a small tower.
            return {{{0, 0, 0}, {15, 0.6f, 15}, 0},        {{-3, 0.6f, 0}, {1.2f, 0.1f, 7}, 2}, {{3, 0.6f, 0}, {1.2f, 0.1f, 7}, 2},
                    {{0, 0.6f, 0}, {6, 0.1f, 1.2f}, 2},     {{6, 0, 6}, {2.5f, 6, 2.5f}, 1},       {{6, 6, 6}, {3.5f, 2, 3.5f}, 4},
                    {{-6, 0, 6}, {2.5f, 2.5f, 2.5f}, 3}};
        case sim::kAirfield:
            // Runway with a centre line, apron, hangar and control tower.
            return {{{-4, 0, 0}, {9, 0.4f, 31}, 1},           {{-4, 0.4f, 0}, {0.6f, 0.05f, 26}, 0}, {{8, 0, 4}, {14, 0.4f, 22}, 0},
                    {{9, 0.4f, -9}, {12, 7, 9}, 3},             {{9, 7.4f, -9}, {12.6f, 0.6f, 9.6f}, 2}, {{13, 0.4f, 11}, {3, 11, 3}, 0},
                    {{13, 11.4f, 11}, {4.5f, 2.5f, 4.5f}, 4}};
        case sim::kDock:
            // Quay, two cranes and a boat shed in team colours.
            return {{{0, 0, 0}, {19, 1.2f, 19}, 0},          {{-5, 1.2f, -4}, {8, 6, 10}, 3},      {{-5, 7.2f, -4}, {8.6f, 0.6f, 10.6f}, 2},
                    {{6, 1.2f, 6}, {1.2f, 12, 1.2f}, 1},       {{6, 12.4f, 3}, {1, 1, 8}, 1},         {{6, 1.2f, -6}, {1.2f, 9, 1.2f}, 1},
                    {{6, 9.4f, -8}, {1, 1, 6}, 1},             {{-1, 1.2f, 7}, {4, 2, 3}, 3}};
        case sim::kBarracks:
            return {{{0, 0, 3.5f}, {14, 4, 5.5f}, 0}, {{0, 0, -3.5f}, {14, 4, 5.5f}, 0}, {{0, 4, 3.5f}, {14.4f, 0.5f, 6}, 1},
                    {{0, 4, -3.5f}, {14.4f, 0.5f, 6}, 1}, {{0, 4.5f, 3.5f}, {4, 0.2f, 3}, 2}, {{-6, 0, 0}, {1.5f, 6, 1.5f}, 3},
                    {{0, 0, 0}, {3, 3, 1.4f}, 1}};
        default:  // vehicle factory
            return {{{0, 0, -1}, {18, 8, 15}, 0},  {{0, 8, -1}, {18.6f, 0.8f, 15.6f}, 1}, {{0, 0, 6.6f}, {10, 6.5f, 0.4f}, 1},
                    {{0, 8.8f, -1}, {6, 0.2f, 12}, 2}, {{-7, 8, -6}, {1.5f, 6, 1.5f}, 3},    {{7, 0, -8}, {4, 3, 3}, 3},
                    {{0, 0, 8.5f}, {10, 0.15f, 4}, 1}};
    }
}

glm::vec4 partColor(int c, glm::vec4 team, bool built) {
    glm::vec4 col;
    switch (c) {
        case 0: col = {0.46f, 0.45f, 0.40f, 1.0f}; break;
        case 1: col = {0.17f, 0.18f, 0.17f, 1.0f}; break;
        case 2: col = team * glm::vec4(0.8f, 0.8f, 0.8f, 1.0f); break;
        case 3: col = {0.3f, 0.31f, 0.3f, 1.0f}; break;
        default: col = {0.1f, 0.14f, 0.18f, 1.0f}; break;
    }
    if (!built) col = glm::mix(col, glm::vec4{0.75f, 0.68f, 0.45f, 1.0f}, 0.45f);  // raw timber and scaffolding
    col.a = 1.0f;
    return col;
}

}  // namespace

void Game::buildBuildings(float /*alpha*/) {
    auto& reg = world_->registry();
    const sim::Map& map = world_->map();
    auto view = reg.view<const sim::Building, const sim::Transform, const sim::Owner, const sim::UnitKind>();
    for (auto e : view) {
        const auto& tr = view.get<const sim::Transform>(e);
        sim::TeamId team = view.get<const sim::Owner>(e).team;
        if (team != kLocalPlayer && world_->fog().at(kLocalPlayer, map.cellOf(tr.pos)) == sim::Visibility::Unexplored) continue;
        std::uint16_t kind = view.get<const sim::UnitKind>(e).id;
        const auto& b = view.get<const sim::Building>(e);
        const sim::UnitDef& def = sim::unitDef(kind);
        float progress = b.complete ? 1.0f : 0.15f + 0.85f * static_cast<float>(b.progress) / static_cast<float>(std::max<int>(def.buildTicks, 1));
        float x = tr.pos.x.toFloat(), z = tr.pos.y.toFloat();
        float yaw = std::atan2(tr.facing.x.toFloat(), tr.facing.y.toFloat());
        // Snap to the nearest quarter turn so buildings sit square on the grid.
        yaw = std::round(yaw / 1.5707963f) * 1.5707963f;
        float c = std::cos(yaw), sn = std::sin(yaw);
        float half = static_cast<float>(def.footprint) * 2.0f;
        float ground = std::min({terrainHeight(x - half, z - half), terrainHeight(x + half, z - half), terrainHeight(x - half, z + half),
                                 terrainHeight(x + half, z + half), terrainHeight(x, z)});
        float sel = selectedSet_.count(sim::World::idOf(e)) ? 1.0f : 0.0f;
        // Foundation slab hides uneven ground.
        instances_.push_back({glm::vec4(x, ground - 1.5f, z, yaw), glm::vec4(half * 2.0f + 1.0f, 2.0f, half * 2.0f + 1.0f, sel), {0.3f, 0.29f, 0.26f, 1.0f}});
        for (const Part& p : buildingParts(kind)) {
            glm::vec3 o = p.offset * glm::vec3(1.0f, progress, 1.0f);
            glm::vec3 world{x + c * o.x + sn * o.z, ground + 0.5f + o.y, z - sn * o.x + c * o.z};
            instances_.push_back({glm::vec4(world, yaw), glm::vec4(p.size * glm::vec3(1.0f, progress, 1.0f), sel), partColor(p.color, teamColor(team), b.complete)});
        }
    }

    // Supply points: a slab, a mast and a flag in the owner's colour (white when neutral).
    auto points = reg.view<const sim::CapturePoint, const sim::Transform>();
    for (auto e : points) {
        const auto& cp = points.get<const sim::CapturePoint>(e);
        const auto& tr = points.get<const sim::Transform>(e);
        float x = tr.pos.x.toFloat(), z = tr.pos.y.toFloat(), y = terrainHeight(x, z);
        glm::vec4 flag = cp.owner == sim::CapturePoint::kNeutral ? glm::vec4{0.85f, 0.85f, 0.8f, 1.0f} : teamColor(cp.owner);
        instances_.push_back({glm::vec4(x, y - 0.4f, z, 0.0f), glm::vec4(7.0f, 0.7f, 7.0f, 0.0f), {0.35f, 0.33f, 0.28f, 1.0f}});
        instances_.push_back({glm::vec4(x - 2.0f, y + 0.3f, z - 2.0f, 0.4f), glm::vec4(2.0f, 1.4f, 1.4f, 0.0f), {0.33f, 0.36f, 0.26f, 1.0f}});
        instances_.push_back({glm::vec4(x, y, z, 0.0f), glm::vec4(0.25f, 10.0f, 0.25f, 0.0f), {0.3f, 0.3f, 0.3f, 1.0f}});
        instances_.push_back({glm::vec4(x + 1.6f, y + 8.0f, z, 0.0f), glm::vec4(3.0f, 1.8f, 0.12f, 0.0f), flag});
        glm::vec2 sp;
        if (cp.progress < sim::CapturePoint::kFull && cp.progress > 0 && camera_.worldToScreen({x, y + 12.0f, z}, renderer_->viewportSize(), sp)) {
            float frac = static_cast<float>(cp.progress) / static_cast<float>(sim::CapturePoint::kFull);
            sim::TeamId who = cp.owner != sim::CapturePoint::kNeutral ? cp.owner : cp.capturer;
            overlay_.push_back({sp - glm::vec2(21, 4), sp + glm::vec2(21, 4), {0, 0, 0, 0.7f}});
            overlay_.push_back({sp - glm::vec2(20, 3), sp + glm::vec2(-20 + 40 * frac, 3), teamColor(who)});
        }
    }

    // Placement ghost: green where the building fits, red where it does not.
    if (placing_) {
        if (auto hit = pickGround({input_.mouseX, input_.mouseY})) {
            FVec2 want{Fixed::fromDouble(hit->x), Fixed::fromDouble(hit->z)};
            bool ok = world_->canPlaceBuilding(kLocalPlayer, *placing_, want) &&
                      world_->player(kLocalPlayer).supplyWhole() >= sim::unitDef(*placing_).cost;
            FVec2 at = world_->snapBuilding(*placing_, want);
            float side = static_cast<float>(sim::unitDef(*placing_).footprint) * map.cellSize().toFloat();
            float gx = at.x.toFloat(), gz = at.y.toFloat();
            glm::vec4 col = ok ? glm::vec4{0.3f, 1.0f, 0.4f, 2.0f} : glm::vec4{1.0f, 0.25f, 0.2f, 2.0f};
            instances_.push_back({glm::vec4(gx, terrainHeight(gx, gz), gz, 0.0f), glm::vec4(side, 0.6f, side, 0.0f), col});
            instances_.push_back({glm::vec4(gx, terrainHeight(gx, gz), gz, 0.0f), glm::vec4(side * 0.8f, 4.0f, side * 0.8f, 0.0f),
                                  col * glm::vec4(0.5f, 0.5f, 0.5f, 1.0f)});
        }
    }
}

void Game::buildHud() {
    Hud hud(overlay_);
    buttons_.clear();
    glm::vec2 vp = renderer_->viewportSize();
    glm::vec2 mouse{input_.mouseX, input_.mouseY};
    const sim::PlayerState& me = world_->player(kLocalPlayer);
    const bool skirmish = !options_.battle;
    const glm::vec4 fg{0.93f, 0.95f, 0.86f, 1.0f}, dim{0.7f, 0.74f, 0.66f, 1.0f}, panel{0.05f, 0.06f, 0.05f, 0.78f};
    char buf[160];

    // ---- Top bar: supply, income, autonomy, army sizes.
    hud.rect({0, 0}, {vp.x, 30}, panel);
    float x = 12;
    if (skirmish) {
        std::snprintf(buf, sizeof(buf), "SUPPLY %d", me.supplyWhole());
        x += hud.text({x, 8}, buf, 2.0f, {1.0f, 0.86f, 0.45f, 1.0f}) + 10;
        std::snprintf(buf, sizeof(buf), "+%d/S", me.incomePerSecond());
        x += hud.text({x, 8}, buf, 2.0f, dim) + 30;
    }
    std::snprintf(buf, sizeof(buf), "ARMY %u VS %u", armyCount_[0], armyCount_[1]);
    x += hud.text({x, 8}, buf, 2.0f, fg) + 30;
    hud.text({x, 8}, "UNIT AUTONOMY:", 2.0f, dim);
    x += Hud::textWidth("UNIT AUTONOMY:", 2.0f) + 8;
    const char* names[3] = {"OFF", "LIMITED", "FULL"};
    for (int a = 2; a >= 0; --a) {
        bool on = static_cast<int>(world_->autonomy(kLocalPlayer)) == a;
        float w = Hud::textWidth(names[a], 2.0f) + 12;
        glm::vec2 lo{x, 4}, hi{x + w, 26};
        bool hover = mouse.x >= lo.x && mouse.x <= hi.x && mouse.y >= lo.y && mouse.y <= hi.y;
        hud.rect(lo, hi, on ? glm::vec4{0.3f, 0.45f, 0.25f, 0.95f} : (hover ? glm::vec4{0.2f, 0.24f, 0.18f, 0.9f} : glm::vec4{0.1f, 0.12f, 0.1f, 0.9f}));
        hud.text({x + 6, 8}, names[a], 2.0f, on ? fg : dim);
        buttons_.push_back({lo, hi, HudButton::Action::Autonomy, static_cast<std::uint16_t>(a), true});
        x += w + 4;
    }
    std::snprintf(buf, sizeof(buf), "%.0f FPS", static_cast<double>(fps_));
    hud.text({vp.x - Hud::textWidth(buf, 2.0f) - 12, 8}, buf, 2.0f, dim);

    // ---- Bottom panel: production for a selected building, otherwise the build menu.
    if (skirmish && !playback_ && !options_.watchAi) {
        const float ph = 92;
        glm::vec2 lo{0, vp.y - ph};
        hud.rect(lo, vp, panel);
        auto& reg = world_->registry();
        auto bid = panelBuilding();
        float bx = 14;
        if (bid) {
            entt::entity be = sim::World::entityOf(*bid);
            std::uint16_t kind = reg.get<sim::UnitKind>(be).id;
            const auto& b = reg.get<sim::Building>(be);
            const auto& hp = reg.get<sim::Health>(be);
            hud.text({bx, lo.y + 10}, sim::unitDef(kind).name, 2.0f, fg);
            std::snprintf(buf, sizeof(buf), "HP %d / %d", hp.hp, hp.maxHp);
            hud.text({bx, lo.y + 32}, buf, 1.5f, dim);
            if (!b.complete) {
                std::snprintf(buf, sizeof(buf), "UNDER CONSTRUCTION %d%%",
                              static_cast<int>(100 * b.progress / std::max<int>(sim::unitDef(kind).buildTicks, 1)));
                hud.text({bx, lo.y + 46}, buf, 1.5f, {1.0f, 0.8f, 0.4f, 1.0f});
            } else if (kind == sim::kHeadquarters) {
                hud.text({bx, lo.y + 46}, "EARNS 3 SUPPLY/S. LOSE IT, LOSE THE MATCH.", 1.5f, dim);
            }
            bx = 330;
            if (b.complete) {
                for (std::uint16_t k = 0; k < sim::kUnitKindCount; ++k) {
                    const sim::UnitDef& d = sim::unitDef(k);
                    if (d.producedBy != kind || !sim::fieldedBy(k, world_->nation(kLocalPlayer))) continue;
                    std::snprintf(buf, sizeof(buf), "%d SUPPLY  %ds", d.cost, d.buildTicks / 20);
                    bool can = me.supplyWhole() >= d.cost && b.queue.size() < 5;
                    glm::vec2 blo{bx, lo.y + 10};
                    hud.button(blo, {170, 46}, d.name, buf, mouse, can);
                    buttons_.push_back({blo, blo + glm::vec2(170, 46), HudButton::Action::Train, k, can});
                    bx += 178;
                }
                // Queue: the unit in training with its progress, then the rest.
                float qx = bx + 20;
                for (std::size_t i = 0; i < b.queue.size(); ++i) {
                    const sim::UnitDef& d = sim::unitDef(b.queue[i]);
                    glm::vec2 qlo{qx, lo.y + 12};
                    hud.rect(qlo, qlo + glm::vec2(80, 40), {0.12f, 0.14f, 0.12f, 0.95f});
                    std::string_view nm = d.name;
                    hud.text(qlo + glm::vec2(4, 6), nm.substr(0, 8), 1.5f, fg);
                    if (i == 0) {
                        float f = static_cast<float>(b.trainTicks) / static_cast<float>(std::max<int>(d.buildTicks, 1));
                        hud.rect(qlo + glm::vec2(4, 28), qlo + glm::vec2(4 + 72 * f, 34), {0.4f, 0.85f, 0.35f, 1.0f});
                    }
                    qx += 86;
                }
                if (!b.queue.empty()) {
                    glm::vec2 clo{qx + 6, lo.y + 12};
                    hud.button(clo, {74, 40}, "X", "CANCEL", mouse, true);
                    buttons_.push_back({clo, clo + glm::vec2(74, 40), HudButton::Action::Cancel, 0, true});
                }
                hud.text({14, lo.y + 66}, "RIGHT CLICK THE GROUND TO SET THE RALLY POINT", 1.5f, dim);
            }
        } else {
            hud.text({bx, lo.y + 10}, "BUILD", 2.0f, fg);
            hud.text({bx, lo.y + 32}, "NEAR YOUR BASE", 1.5f, dim);
            bx = 150;
            const std::uint16_t menu[5] = {sim::kBarracks, sim::kFactory, sim::kHelipad, sim::kAirfield, sim::kDock};
            const char* keys[5] = {"[B] ", "[V] ", "[K] ", "[J] ", "[Y] "};
            for (int i = 0; i < 5; ++i) {
                if (!sim::fieldedBy(menu[i], world_->nation(kLocalPlayer))) continue;
                const sim::UnitDef& d = sim::unitDef(menu[i]);
                std::snprintf(buf, sizeof(buf), "%s%d SUPPLY  %ds", keys[i], d.cost, d.buildTicks / 20);
                bool can = me.supplyWhole() >= d.cost;
                glm::vec2 blo{bx, lo.y + 10};
                hud.button(blo, {184, 46}, d.name, buf, mouse, can);
                buttons_.push_back({blo, blo + glm::vec2(184, 46), HudButton::Action::Build, menu[i], can});
                bx += 192;
            }
            hud.text({bx + 20, lo.y + 14}, placing_ ? "LEFT CLICK TO PLACE, RIGHT CLICK TO CANCEL, SHIFT TO PLACE MORE"
                                                    : "SELECT A BUILDING TO TRAIN UNITS. CAPTURE SUPPLY POINTS WITH INFANTRY.",
                     1.0f, dim);
            if (!selection_.empty()) {
                std::size_t aboard = 0;
                for (std::uint32_t id : selection_)
                    if (const auto* cargo = reg.try_get<sim::Cargo>(sim::World::entityOf(id))) aboard += cargo->aboard.size();
                if (aboard > 0) std::snprintf(buf, sizeof(buf), "%zu SELECTED, %zu ABOARD - [T] UNLOAD AT CURSOR", selection_.size(), aboard);
                else std::snprintf(buf, sizeof(buf), "%zu SELECTED", selection_.size());
                hud.text({bx + 20, lo.y + 34}, buf, 2.0f, fg);
            }
        }
        // The panel itself swallows clicks.
        buttons_.push_back({lo, vp, HudButton::Action::Build, 0xFFFF, false});
    }

    // ---- Victory / defeat banner.
    sim::TeamId winner = world_->winner();
    if (winner != sim::World::kNoWinner) {
        const bool weWon = world_->won(kLocalPlayer);
        const char* msg = weWon ? "VICTORY" : "DEFEAT";
        glm::vec4 col = weWon ? glm::vec4{0.5f, 1.0f, 0.5f, 1.0f} : glm::vec4{1.0f, 0.4f, 0.35f, 1.0f};
        float w = Hud::textWidth(msg, 8.0f);
        glm::vec2 c = vp * 0.5f;
        hud.rect({0, c.y - 60}, {vp.x, c.y + 60}, {0, 0, 0, 0.55f});
        hud.text({c.x - w / 2, c.y - 40}, msg, 8.0f, col);
        const char* sub = weWon ? "THE ENEMY HEADQUARTERS IS DESTROYED" : "YOUR HEADQUARTERS IS DESTROYED";
        hud.text({c.x - Hud::textWidth(sub, 2.0f) / 2, c.y + 24}, sub, 2.0f, fg);
    }
}

void Game::buildHealthBars() {
    auto& reg = world_->registry();
    const sim::Map& map = world_->map();
    glm::vec2 vp = renderer_->viewportSize();
    auto view = reg.view<const sim::Transform, const sim::Owner, const sim::UnitKind, const sim::Health>();
    for (auto e : view) {
        const auto& hp = view.get<const sim::Health>(e);
        bool selected = selectedSet_.count(sim::World::idOf(e)) != 0;
        const auto* soldier = reg.try_get<sim::Soldier>(e);
        bool acting = soldier && soldier->behavior != sim::Behavior::FollowOrders;
        if (hp.hp >= hp.maxHp && !selected && !acting) continue;
        const auto& tr = view.get<const sim::Transform>(e);
        sim::TeamId team = view.get<const sim::Owner>(e).team;
        if (team != kLocalPlayer && !world_->fog().visible(kLocalPlayer, map.cellOf(tr.pos))) continue;
        std::uint16_t kind = view.get<const sim::UnitKind>(e).id;
        bool inf = isInfantryKind(kind);
        bool bld = sim::isBuilding(kind);
        float x = tr.pos.x.toFloat(), z = tr.pos.y.toFloat();
        glm::vec2 sp;
        if (!camera_.worldToScreen({x, terrainHeight(x, z) + (inf ? 2.8f : (bld ? 14.0f : 4.0f)) + flightHeight(reg, e, kind), z}, vp, sp)) continue;
        float w = inf ? 16.0f : (bld ? 60.0f : 30.0f);
        float frac = std::clamp(static_cast<float>(hp.hp) / static_cast<float>(hp.maxHp), 0.0f, 1.0f);
        glm::vec2 lo{sp.x - w * 0.5f, sp.y - 2.0f}, hi{sp.x + w * 0.5f, sp.y + 2.0f};
        overlay_.push_back({lo - glm::vec2(1.0f), hi + glm::vec2(1.0f), {0.0f, 0.0f, 0.0f, 0.65f}});
        glm::vec4 fill = team == kLocalPlayer ? glm::vec4{0.3f + 0.7f * (1.0f - frac), 0.9f * frac + 0.1f, 0.2f, 0.95f}
                                              : glm::vec4{0.95f, 0.25f, 0.2f, 0.95f};
        overlay_.push_back({lo, {lo.x + w * frac, hi.y}, fill});
        // Soldier state at a glance: a small square left of the bar.
        if (const auto* so = reg.try_get<sim::Soldier>(e); so && team == kLocalPlayer) {
            glm::vec4 icon{0.0f};
            switch (so->behavior) {
                case sim::Behavior::TakeCover:
                case sim::Behavior::InCover: icon = {0.35f, 0.65f, 1.0f, 1.0f}; break;     // blue: in cover
                case sim::Behavior::Prone: icon = {1.0f, 0.85f, 0.2f, 1.0f}; break;        // yellow: pinned
                case sim::Behavior::Retreat: icon = {1.0f, 0.3f, 0.9f, 1.0f}; break;       // magenta: retreating
                case sim::Behavior::WaitForBackup: icon = {1.0f, 1.0f, 1.0f, 1.0f}; break; // white: waiting
                default: break;
            }
            if (icon.a > 0.0f) overlay_.push_back({{lo.x - 7.0f, lo.y - 1.0f}, {lo.x - 2.0f, hi.y + 1.0f}, icon});
        }
    }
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
    if (input_.pressed(MouseButton::Left) && !mouseOverHud_ && !placing_) {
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
        if (view.get<const sim::Owner>(e).team != kLocalPlayer || reg.all_of<sim::Building>(e)) continue;
        const auto& tr = view.get<const sim::Transform>(e);
        float x = tr.pos.x.toFloat(), z = tr.pos.y.toFloat();
        glm::vec2 s;
        float up = 1.0f;
        if (const auto* k = reg.try_get<sim::UnitKind>(e)) up += flightHeight(reg, e, k->id);
        if (!camera_.worldToScreen({x, terrainHeight(x, z) + up, z}, vp, s)) continue;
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
    if (click && !found) {
        // Clicked no unit: maybe one of our buildings (anywhere on its footprint).
        if (auto ground = pickGround(end)) {
            auto bview = reg.view<const sim::Building, const sim::Transform, const sim::Owner, const sim::UnitKind>();
            for (auto e : bview) {
                if (bview.get<const sim::Owner>(e).team != kLocalPlayer) continue;
                const auto& tr = bview.get<const sim::Transform>(e);
                float half = static_cast<float>(sim::unitDef(bview.get<const sim::UnitKind>(e).id).footprint) * 2.0f;
                if (std::abs(ground->x - tr.pos.x.toFloat()) <= half && std::abs(ground->z - tr.pos.y.toFloat()) <= half) {
                    std::uint32_t id = sim::World::idOf(e);
                    if (selectedSet_.insert(id).second) selection_.push_back(id);
                    break;
                }
            }
        }
    }
    if (click && found && selectedSet_.insert(best).second) selection_.push_back(best);
}

void Game::handleInput(float dt) {
    using platform::MouseButton;
    if (input_.pressed(SDL_SCANCODE_F10) && options_.replayPath.empty() && !options_.battle && !online()) menu_ = true;
    if (menu_) {
        glm::vec2 mouse{input_.mouseX, input_.mouseY};
        mouseOverHud_ = true;
        if (input_.pressed(MouseButton::Left)) handleHudClick();
        (void)mouse;
        (void)dt;
        return;
    }
    if (input_.pressed(SDL_SCANCODE_ESCAPE)) {
        selection_.clear();
        selectedSet_.clear();
    }
    if ((input_.pressed(SDL_SCANCODE_P) || input_.pressed(SDL_SCANCODE_PAUSE)) && !online()) paused_ = !paused_;  // no pausing online yet
    if (input_.pressed(SDL_SCANCODE_F12)) renderer_->requestScreenshot("screenshot.ppm");
    if (input_.pressed(SDL_SCANCODE_M)) showModels_ = !showModels_;  // compare models with M1 boxes
    if (input_.pressed(SDL_SCANCODE_S) && !input_.down(SDL_SCANCODE_LCTRL)) issueStop();
    // Unit Autonomy (Z cycles Full -> Limited -> Off) and per-unit stances.
    if (input_.pressed(SDL_SCANCODE_Z)) {
        auto a = static_cast<std::uint8_t>(world_->autonomy(kLocalPlayer));
        setAutonomy(static_cast<sim::Autonomy>(a == 0 ? 2 : a - 1));
    }
    if (input_.pressed(SDL_SCANCODE_G)) setStance(sim::Stance::Aggressive);
    if (input_.pressed(SDL_SCANCODE_H)) setStance(sim::Stance::HoldPosition);
    if (input_.pressed(SDL_SCANCODE_N)) setStance(sim::Stance::Normal);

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

    glm::vec2 mouse{input_.mouseX, input_.mouseY};
    mouseOverHud_ = false;
    for (const auto& b : buttons_) mouseOverHud_ = mouseOverHud_ || (mouse.x >= b.lo.x && mouse.x <= b.hi.x && mouse.y >= b.lo.y && mouse.y <= b.hi.y);
    if (input_.pressed(MouseButton::Left) && mouseOverHud_) handleHudClick();

    if (input_.pressed(SDL_SCANCODE_B)) startPlacement(sim::kBarracks);
    if (input_.pressed(SDL_SCANCODE_V)) startPlacement(sim::kFactory);
    if (input_.pressed(SDL_SCANCODE_K)) startPlacement(sim::kHelipad);
    if (input_.pressed(SDL_SCANCODE_J)) startPlacement(sim::kAirfield);
    if (input_.pressed(SDL_SCANCODE_Y)) startPlacement(sim::kDock);
    if (input_.pressed(SDL_SCANCODE_T)) issueUnload();
    if (input_.pressed(SDL_SCANCODE_BACKSPACE)) cancelTrain();
    if (placing_) {
        if (input_.pressed(MouseButton::Right) || input_.pressed(SDL_SCANCODE_ESCAPE)) {
            placing_.reset();
        } else if (input_.pressed(MouseButton::Left) && !mouseOverHud_) {
            if (auto hit = pickGround(mouse); hit && !playback_) {
                sim::Command c;
                c.tick = world_->tick() + kInputDelayTicks;
                c.player = kLocalPlayer;
                c.type = sim::CommandType::Build;
                c.param = static_cast<std::uint8_t>(*placing_);
                c.target = {Fixed::fromDouble(hit->x), Fixed::fromDouble(hit->z)};
                submit(std::move(c));
            }
            if (!(input_.down(SDL_SCANCODE_LSHIFT) || input_.down(SDL_SCANCODE_RSHIFT))) placing_.reset();
        }
        return;
    }

    handleSelection();
    if (input_.pressed(MouseButton::Right)) issueOrder();
}

void Game::startPlacement(std::uint16_t kind) {
    if (playback_ || !sim::fieldedBy(kind, world_->nation(kLocalPlayer))) return;
    placing_ = kind;
    dragging_ = false;
}

std::optional<std::uint32_t> Game::panelBuilding() const {
    const auto& reg = world_->registry();
    for (std::uint32_t id : selection_) {
        entt::entity e = sim::World::entityOf(id);
        if (reg.valid(e) && reg.all_of<sim::Building>(e)) return id;
    }
    return std::nullopt;
}

void Game::trainUnit(std::uint16_t kind) {
    if (playback_) return;
    const auto& reg = world_->registry();
    sim::Command c;
    c.tick = world_->tick() + kInputDelayTicks;
    c.player = kLocalPlayer;
    c.type = sim::CommandType::Train;
    c.param = static_cast<std::uint8_t>(kind);
    for (std::uint32_t id : selection_)
        if (reg.all_of<sim::Building>(sim::World::entityOf(id))) c.units.push_back(id);
    if (!c.units.empty()) submit(std::move(c));
}

void Game::cancelTrain() {
    auto b = panelBuilding();
    if (!b || playback_) return;
    sim::Command c;
    c.tick = world_->tick() + kInputDelayTicks;
    c.player = kLocalPlayer;
    c.type = sim::CommandType::CancelTrain;
    c.units = {*b};
    submit(std::move(c));
}

void Game::handleHudClick() {
    glm::vec2 mouse{input_.mouseX, input_.mouseY};
    for (const auto& b : buttons_) {
        if (!(mouse.x >= b.lo.x && mouse.x <= b.hi.x && mouse.y >= b.lo.y && mouse.y <= b.hi.y) || !b.enabled) continue;
        switch (b.action) {
            case HudButton::Action::Build: startPlacement(b.kind); break;
            case HudButton::Action::Train: trainUnit(b.kind); break;
            case HudButton::Action::Cancel: cancelTrain(); break;
            case HudButton::Action::Autonomy: setAutonomy(static_cast<sim::Autonomy>(b.kind)); break;
            case HudButton::Action::MenuMap:
                menuMap_ = static_cast<sim::MapPreset>(b.kind);
                options_.watchAi = false;
                startMatch(sim::AiDifficulty::Normal, menuMap_);  // preview the chosen map
                break;
            case HudButton::Action::LobbyMap: {
                const auto preset = static_cast<sim::MapPreset>(b.kind);
                const auto& w = session_->setup().world;
                // The real-world map is made for 4v4; the others start as 1v1.
                configureLobby(preset, preset == sim::MapPreset::Imported ? 8 : (w.map.preset == sim::MapPreset::Imported ? 2 : w.teams),
                               session_->setup().scenario.difficulty);
                break;
            }
            case HudButton::Action::LobbySize:
                configureLobby(session_->setup().world.map.preset, b.kind, session_->setup().scenario.difficulty);
                break;
            case HudButton::Action::LobbyDifficulty:
                configureLobby(session_->setup().world.map.preset, session_->setup().world.teams, static_cast<sim::AiDifficulty>(b.kind));
                break;
            case HudButton::Action::LobbyTeam: {
                const auto& ps = session_->players();
                const sim::Nation n = session_->localSlot() < ps.size() ? ps[session_->localSlot()].nation : options_.nations[0];
                session_->choose(static_cast<std::uint8_t>(b.kind), n);
                break;
            }
            case HudButton::Action::LobbyNation: {
                const std::uint8_t team = session_->localTeam();
                session_->choose(team, static_cast<sim::Nation>(b.kind));
                break;
            }
            case HudButton::Action::LobbyStart: session_->start(); break;
            case HudButton::Action::MenuNation:
                options_.nations[b.kind / 16 % 2] = static_cast<sim::Nation>(b.kind % 16);
                options_.watchAi = false;
                startMatch(sim::AiDifficulty::Normal, menuMap_);  // preview with the new nations
                break;
            case HudButton::Action::MenuStart:
            case HudButton::Action::MenuWatch:
                menu_ = false;
                options_.watchAi = b.action == HudButton::Action::MenuWatch;
                startMatch(static_cast<sim::AiDifficulty>(b.kind), menuMap_);
                paused_ = false;
                break;
        }
        return;
    }
}

void Game::buildFrame(float alpha) {
    instances_.clear();
    overlay_.clear();
    for (auto& v : modelInstances_) v.clear();
    modelDraws_.clear();
    auto& reg = world_->registry();
    const sim::Map& map = world_->map();
    const sim::FogOfWar& fog = world_->fog();
    armyCount_[0] = armyCount_[1] = 0;
    auto view = reg.view<const sim::Transform, const sim::Owner, const sim::UnitKind>();
    for (auto e : view) {
        if (reg.all_of<sim::Building>(e)) continue;  // drawn by buildBuildings
        const auto& tr = view.get<const sim::Transform>(e);
        sim::TeamId team = view.get<const sim::Owner>(e).team;
        ++armyCount_[world_->allied(team, kLocalPlayer) ? 0 : 1];  // our side, everyone else
        if (team != kLocalPlayer && !fog.visible(kLocalPlayer, map.cellOf(tr.pos))) continue;
        float x = tr.prevPos.x.toFloat() + (tr.pos.x.toFloat() - tr.prevPos.x.toFloat()) * alpha;
        float z = tr.prevPos.y.toFloat() + (tr.pos.y.toFloat() - tr.prevPos.y.toFloat()) * alpha;
        float yaw = std::atan2(tr.facing.x.toFloat(), tr.facing.y.toFloat());
        std::uint16_t kind = view.get<const sim::UnitKind>(e).id;
        float sel = selectedSet_.count(sim::World::idOf(e)) ? 1.0f : 0.0f;
        float ground = terrainHeight(x, z);
        if (sim::unitDef(kind).layer == sim::MoveLayer::Naval) ground = std::max(ground, terrain_.seaLevel - 0.6f);  // afloat
        const float alt = flightHeight(reg, e, kind);
        glm::vec4 posYaw(x, ground + alt, z, yaw);
        if (alt > 0.0f) {
            // Aircraft: a shadow on the ground under them so their position reads from any angle,
            // wings for jets and spinning rotors for helicopters.
            glm::vec3 sz = unitSize(kind);
            const sim::UnitDef& ad = sim::unitDef(kind);
            float span = ad.air == sim::AirRole::Jet ? 11.0f : sz.x;
            instances_.push_back({glm::vec4(x, ground + 0.15f, z, yaw), glm::vec4(span, 0.05f, sz.z, 0.0f), {0.05f, 0.06f, 0.05f, 1.0f}});
            if (ad.air == sim::AirRole::Jet) {
                instances_.push_back({glm::vec4(x, ground + alt + 0.6f, z, yaw), glm::vec4(11.0f, 0.3f, 4.5f, sel), unitColor(team, kind)});
            } else {
                float spin = time_ * 25.0f + static_cast<float>(sim::World::idOf(e));
                float rotor = kind == sim::kTransportHelicopter ? 15.0f : 12.0f;
                for (float r : {0.0f, 1.5707963f})
                    instances_.push_back({glm::vec4(x, ground + alt + sz.y + 0.2f, z, spin + r), glm::vec4(rotor, 0.08f, 0.35f, 0.0f), {0.12f, 0.12f, 0.12f, 1.0f}});
            }
        }
        // Prone soldiers are drawn flattened until skinned animation lands.
        const auto* soldier = reg.try_get<sim::Soldier>(e);
        float squash = soldier && soldier->behavior == sim::Behavior::Prone ? 0.3f : 1.0f;
        if (showModels_ && kind < kUnitKinds && unitModels_[kind]) {
            float s = modelScale(kind);
            modelInstances_[kind].push_back({posYaw, glm::vec4(s * (2.0f - squash) * 0.9f, s * squash, s * (2.0f - squash) * 0.9f, sel), teamColor(team)});
        } else {
            glm::vec3 size = unitSize(kind) * glm::vec3(1.0f, squash, 1.0f);
            instances_.push_back({posYaw, glm::vec4(size, sel), unitColor(team, kind)});
        }
    }

    for (std::size_t kind = 0; kind < kUnitKinds; ++kind) {
        if (unitModels_[kind] && !modelInstances_[kind].empty()) modelDraws_.push_back({*unitModels_[kind], modelInstances_[kind]});
    }

    buildTerrainFeatures();
    buildBuildings(alpha);
    buildEffects(alpha);
    buildHealthBars();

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
    if (menu_) {
        buildMenu();
        return;
    }
    if (netWaiting_ && session_->state() == net::Session::State::Lobby) {
        buildLobby();
        return;
    }
    buildHud();
    if (session_) buildNetworkStatus();
    if (moveMarker_ && moveMarkerTime_ > 0) {
        glm::vec2 s;
        if (camera_.worldToScreen(*moveMarker_, renderer_->viewportSize(), s)) {
            float r = 4.0f + 10.0f * moveMarkerTime_;
            glm::vec4 c{markerColor_, moveMarkerTime_};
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
    std::snprintf(buf, sizeof(buf), "Modern Era RTS | %.0f fps | tick %u%s | army %u vs %u | autonomy %s | %zu selected | checksum %016llx%s", fps_,
                  world_->tick(), paused_ ? " (paused)" : "", armyCount_[0], armyCount_[1], autonomyName(world_->autonomy(kLocalPlayer)),
                  selection_.size(), static_cast<unsigned long long>(world_->lastChecksum()),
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

        pruneSelection();
        handleInput(dt);
        for (auto& fx : effects_) fx.age += paused_ ? 0.0f : dt;
        std::erase_if(effects_, [](const Effect& fx) { return fx.age >= fx.life; });

        if (session_) updateNetwork();
        if (!paused_ && !menu_ && !netWaiting_) accumulator += dt;
        bool stalled = false;
        while (accumulator >= kTickSeconds) {
            if (session_ && !session_->canStep(*world_)) {
                stalled = session_->state() == net::Session::State::Running;
                accumulator = std::min(accumulator, kTickSeconds);  // don't rush to catch up afterwards
                break;
            }
            stepSimulation();
            if (playback_ && !desyncReported) {
                std::uint32_t t = world_->tick() - 1;
                if (t < playback_->checksums.size() && playback_->checksums[t] != world_->lastChecksum()) {
                    RTS_ERROR("replay desync at tick {}", t);
                    desyncReported = true;
                }
            }
            accumulator -= kTickSeconds;
        }
        netStall_ = stalled ? netStall_ + dt : 0.0f;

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
