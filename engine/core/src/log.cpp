#include "rts/core/log.hpp"

namespace rts::log {

void init(spdlog::level::level_enum level) {
    spdlog::set_pattern("[%H:%M:%S.%e] [%^%l%$] %v");
    spdlog::set_level(level);
}

}  // namespace rts::log
