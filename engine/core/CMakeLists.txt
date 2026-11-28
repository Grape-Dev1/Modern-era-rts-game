add_library(rts_core
    src/log.cpp
)
add_library(rts::core ALIAS rts_core)
target_include_directories(rts_core PUBLIC include)
target_link_libraries(rts_core PUBLIC spdlog::spdlog)
rts_set_warnings(rts_core)
