// Modern Era RTS prototype client.
//
//   rts_game [--units N] [--seed S] [--demo] [--replay FILE] [--record FILE]
//            [--no-vsync] [--validation] [--frames N --screenshot FILE.ppm]
//            [--shaders DIR] [--assets DIR] [--no-models]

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
        else {
            std::fprintf(stderr,
                         "usage: %s [--units N] [--seed S] [--demo] [--replay FILE] [--record FILE] [--no-vsync] [--validation] "
                         "[--frames N --screenshot FILE.ppm] [--shaders DIR] [--assets DIR] [--no-models]\n",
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
