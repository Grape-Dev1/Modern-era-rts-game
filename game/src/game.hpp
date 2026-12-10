#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include <glm/glm.hpp>

#include "rts/net/session.hpp"
#include "rts/net/transport.hpp"
#include "rts/platform/window.hpp"
#include "rts/render/camera.hpp"
#include "rts/render/renderer.hpp"
#include "rts/sim/replay.hpp"
#include "rts/sim/units.hpp"
#include "rts/sim/world.hpp"

namespace rts::game {

struct GameOptions {
    std::uint32_t unitsPerTeam = 500;
    std::uint64_t seed = 1;
    std::string replayPath;       // play back this replay instead of a live match
    std::string recordPath = "last.rtsreplay";
    std::string screenshotPath;   // with `frames`: save the last frame and exit
    std::uint32_t frames = 0;     // 0 = run until closed
    bool demoOrders = false;      // issue scripted orders for both sides
    bool vsync = true;
    bool validation = false;
    std::string shaderDir;
    std::string assetDir;         // folder with models/ (unit .glb files)
    bool useModels = true;        // false = draw the M1 placeholder boxes
    bool battle = false;          // M1/M2 mass battle instead of a skirmish with bases
    bool airShow = false;        // the small air battle scenario (implies no menu)
    std::optional<sim::AiDifficulty> difficulty;  // skip the start menu with this opponent
    bool watchAi = false;         // computer plays both sides
    bool forceMenu = false;       // show the start menu even in scripted runs (screenshots)
    bool noAi = false;            // nobody plays the other side (sandbox)
    sim::MapPreset map = sim::MapPreset::IronValley;
    std::array<sim::Nation, 2> nations{sim::Nation::Varkov, sim::Nation::Vantor};  // you, the opponent
    std::uint32_t warmupTicks = 0;  // simulate before the first frame (screenshots, testing)
    std::optional<glm::vec2> lookAt;  // initial camera focus in metres
    float cameraHeight = 0.0f;        // initial camera height in metres (0 = default)
    // Network play: host a match for one other player, or join someone's.
    bool host = false;
    std::uint16_t port = 27450;
    std::string joinAddress;
    std::string playerName = "Player";
};

class Game {
public:
    explicit Game(const GameOptions& options);
    ~Game();
    int run();

private:
    // Commands are scheduled this many ticks ahead, as lockstep multiplayer will need.
    static constexpr std::uint32_t kInputDelayTicks = 2;
    std::uint8_t kLocalPlayer = 0;  // our team (1 when we joined someone else's match)

    void stepSimulation();
    void startMatch(sim::AiDifficulty difficulty, sim::MapPreset preset);
    void buildMenu();
    void handleInput(float dt);
    void handleSelection();
    void issueOrder();
    void issueStop();
    // The enemy unit drawn closest to a screen pixel (within a few pixels), if the player can see one.
    std::optional<std::uint32_t> pickEnemy(glm::vec2 pixel) const;
    // One of our own transports under the cursor, for boarding orders.
    std::optional<std::uint32_t> pickTransport(glm::vec2 pixel) const;
    void issueUnload();
    void pruneSelection();
    void collectEvents();
    void buildEffects(float alpha);
    void buildHealthBars();
    void buildTerrainFeatures();
    void buildBuildings(float alpha);
    void buildHud();
    void handleHudClick();
    void startPlacement(std::uint16_t kind);
    void trainUnit(std::uint16_t kind);
    void cancelTrain();
    // The selected building that the production panel shows, if any.
    std::optional<std::uint32_t> panelBuilding() const;
    void setAutonomy(sim::Autonomy a);
    void setStance(sim::Stance st);
    void submit(sim::Command command);
    std::optional<glm::vec3> pickGround(glm::vec2 pixel) const;
    float terrainHeight(float x, float z) const;
    void buildFrame(float alpha);
    void updateTitle(float dt);
    // Network play: read the network, start the match when everyone is in, report desyncs.
    void updateNetwork();
    void buildNetworkStatus();
    void buildLobby();
    void configureLobby(sim::MapPreset preset, std::uint32_t teams, sim::AiDifficulty difficulty);
    bool online() const { return session_ != nullptr; }

    GameOptions options_;
    platform::Window window_;
    platform::InputState input_;
    std::unique_ptr<render::Renderer> renderer_;
    render::RtsCamera camera_;
    render::TerrainData terrain_;

    std::unique_ptr<sim::World> world_;
    std::unique_ptr<sim::ReplayRecorder> recorder_;
    std::optional<sim::Replay> playback_;
    std::unique_ptr<sim::ScriptedOrders> demo_;

    std::unique_ptr<net::Transport> netTransport_;
    std::unique_ptr<net::Session> session_;
    bool netWaiting_ = false;          // in the network lobby, before the match starts
    float netStall_ = 0.0f;            // seconds spent waiting for the other player's turn
    bool netReported_ = false;
    std::string netMessage_;           // shown on screen (errors, desync report paths)
    std::vector<std::uint64_t> netChecksums_;

    std::vector<std::uint32_t> selection_;
    std::unordered_set<std::uint32_t> selectedSet_;
    bool dragging_ = false;
    glm::vec2 dragStart_{};
    std::optional<glm::vec3> moveMarker_;
    float moveMarkerTime_ = 0;
    glm::vec3 markerColor_{0.4f, 1.0f, 0.4f};

    void loadUnitModels();

    // One optional model per unit kind; kinds without one fall back to boxes.
    static constexpr std::size_t kUnitKinds = sim::kUnitKindCount;
    std::array<std::optional<render::ModelId>, kUnitKinds> unitModels_{};
    std::array<std::vector<render::UnitInstance>, kUnitKinds> modelInstances_{};
    std::vector<render::ModelDraw> modelDraws_;
    bool showModels_ = true;

    // Short-lived visual effects driven by simulation events (client only, never part of the sim).
    struct Effect {
        enum class Type : std::uint8_t { MuzzleFlash, Explosion, BigExplosion, Dust, Wreck };
        Type type = Type::Explosion;
        glm::vec3 pos{};
        float age = 0.0f;
        float life = 0.5f;
        float size = 1.0f;
        float yaw = 0.0f;
        glm::vec4 color{1.0f};
    };
    // HUD buttons from the last drawn frame, for click handling.
    struct HudButton {
        glm::vec2 lo, hi;
        enum class Action : std::uint8_t { Build, Train, Cancel, Autonomy, MenuMap, MenuStart, MenuWatch, MenuNation,
                                            LobbyMap, LobbySize, LobbyDifficulty, LobbyTeam, LobbyNation, LobbyStart } action;
        std::uint16_t kind = 0;
        bool enabled = true;
    };
    std::vector<HudButton> buttons_;
    std::optional<std::uint16_t> placing_;  // building kind being placed
    bool mouseOverHud_ = false;
    bool menu_ = false;  // start menu showing; the simulation is paused
    sim::MapPreset menuMap_ = sim::MapPreset::IronValley;
    float bannerTime_ = 0.0f;

    std::vector<Effect> effects_;
    std::optional<glm::vec2> lastFight_;
    std::uint32_t armyCount_[2] = {0, 0};

    std::vector<render::UnitInstance> instances_;
    std::vector<render::OverlayRect> overlay_;
    bool paused_ = false;
    float time_ = 0;
    float titleTimer_ = 0;
    std::uint32_t framesThisSecond_ = 0;
    float fps_ = 0;
};

}  // namespace rts::game
