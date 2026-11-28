#pragma once

#include <spdlog/spdlog.h>

namespace rts::log {

// Sets up the default console logger with the engine's format. Safe to call more than once.
void init(spdlog::level::level_enum level = spdlog::level::info);

}  // namespace rts::log

#define RTS_TRACE(...) ::spdlog::trace(__VA_ARGS__)
#define RTS_DEBUG(...) ::spdlog::debug(__VA_ARGS__)
#define RTS_INFO(...) ::spdlog::info(__VA_ARGS__)
#define RTS_WARN(...) ::spdlog::warn(__VA_ARGS__)
#define RTS_ERROR(...) ::spdlog::error(__VA_ARGS__)
