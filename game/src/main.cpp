// Modern Era RTS prototype client.
//
//   rts_game [--difficulty easy|normal|hard|brutal] [--map valley|harbor|random|fulda] [--nation varkov|vantor] [--enemy varkov|vantor] [--watch] [--no-ai]
//            [--host [--port P] | --join ADDRESS[:PORT]] [--name NAME]   play online against one other person
//            [--battle] [--airshow] [--units N] [--seed S] [--demo] [--replay FILE] [--record FILE]
//            [--no-vsync] [--validation] [--frames N --screenshot FILE.ppm]
//            [--shaders DIR] [--assets DIR] [--no-models]
//            [--warmup TICKS]   simulate this many ticks before the first frame (for screenshots)
//            [--look X Z]       start the camera over this map position (metres)
//            [--zoom HEIGHT]    start the camera this high above the ground (metres)

#include <SDL3/SDL_filesystem.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

#include "game.hpp"
#include "rts/core/log.hpp"

int main(int argc, char** argv) {
    rts::log::init();
    rts::game::GameOptions opt;
    for (int i = 1; i < argc; ++i) {
        auto is = [&](const char* name) { return std::strcmp(argv[i], name) == 0; };
        auto value = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (is("--units")) opt.unitsPerTeam = static_cast<std::uint32_t>(std::strtoul(value(), nullptr, 10));
        else if (is("--seed")) opt.seed = std::strtoull(value(), nullptr, 10);
        else if (is("--demo")) opt.demoOrders = true;
        else if (is("--replay")) opt.replayPath = value();
        else if (is("--record")) opt.recordPath = value();
        else if (is("--frames")) opt.frames = static_cast<std::uint32_t>(std::strtoul(value(), nullptr, 10));
        else if (is("--screenshot")) opt.screenshotPath = value();
        else if (is("--no-vsync")) opt.vsync = false;
        else if (is("--validation")) opt.validation = true;
        else if (is("--shaders")) opt.shaderDir = value();
        else if (is("--assets")) opt.assetDir = value();
        else if (is("--no-models")) opt.useModels = false;
        else if (is("--battle")) opt.battle = true;
        else if (is("--airshow")) opt.airShow = true;
        else if (is("--watch")) opt.watchAi = true;
        else if (is("--menu")) opt.forceMenu = true;
        else if (is("--nation")) opt.nations[0] = std::strcmp(value(), "vantor") == 0 ? rts::sim::Nation::Vantor : rts::sim::Nation::Varkov;
        else if (is("--enemy")) opt.nations[1] = std::strcmp(value(), "vantor") == 0 ? rts::sim::Nation::Vantor : rts::sim::Nation::Varkov;
        else if (is("--no-ai")) opt.noAi = true;
        else if (is("--host")) opt.host = true;
        else if (is("--join")) opt.joinAddress = value();
        else if (is("--port")) opt.port = static_cast<std::uint16_t>(std::strtoul(value(), nullptr, 10));
        else if (is("--name")) opt.playerName = value();
        else if (is("--map")) {
            const char* m = value();
            opt.map = std::strcmp(m, "random") == 0   ? rts::sim::MapPreset::Random
                      : std::strcmp(m, "harbor") == 0 ? rts::sim::MapPreset::HarborPoint
                      : std::strcmp(m, "fulda") == 0  ? rts::sim::MapPreset::Imported
                                                      : rts::sim::MapPreset::IronValley;
        }
        else if (is("--difficulty")) {
            std::string d = value();
            opt.difficulty = d == "easy" ? rts::sim::AiDifficulty::Easy
                           : d == "hard" ? rts::sim::AiDifficulty::Hard
                           : d == "brutal" ? rts::sim::AiDifficulty::Brutal : rts::sim::AiDifficulty::Normal;
        }
        else if (is("--warmup")) opt.warmupTicks = static_cast<std::uint32_t>(std::strtoul(value(), nullptr, 10));
        else if (is("--zoom")) opt.cameraHeight = std::strtof(value(), nullptr);
        else if (is("--look")) {
            float x = std::strtof(value(), nullptr);
            float z = std::strtof(value(), nullptr);
            opt.lookAt = glm::vec2{x, z};
        }
        else {
            std::fprintf(stderr,
                         "usage: %s [--difficulty easy|normal|hard|brutal] [--map valley|harbor|random|fulda] [--nation varkov|vantor] [--enemy varkov|vantor] [--watch] [--no-ai] [--host [--port P] | --join ADDRESS[:PORT]] [--name NAME] [--battle] [--airshow] [--units N] [--seed S] [--demo] [--replay FILE] [--record FILE] [--no-vsync] [--validation] "
                         "[--frames N --screenshot FILE.ppm] [--shaders DIR] [--assets DIR] [--no-models] [--warmup TICKS] [--look X Z] [--zoom HEIGHT]\n",
                         argv[0]);
            return 2;
        }
    }
    const char* base = SDL_GetBasePath();
    if (opt.shaderDir.empty()) opt.shaderDir = std::string(base ? base : "") + "shaders";
    if (opt.assetDir.empty()) opt.assetDir = std::string(base ? base : "") + "assets";
    try {
        rts::game::Game game(opt);
        return game.run();
    } catch (const std::exception& e) {
        RTS_ERROR("fatal: {}", e.what());
        return 1;
    }
}
