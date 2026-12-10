add_library(rts_sim
    src/ai.cpp
    src/air.cpp
    src/transport.cpp
    src/combat.cpp
    src/command.cpp
    src/economy.cpp
    src/flowfield.cpp
    src/fog.cpp
    src/map.cpp
    src/map_file.cpp
    src/replay.cpp
    src/scenario.cpp
    src/soldier_ai.cpp
    src/units.cpp
    src/world.cpp
)
add_library(rts::sim ALIAS rts_sim)
target_include_directories(rts_sim PUBLIC include)
# The simulation must never depend on rendering, platform or floating-point math libraries.
target_link_libraries(rts_sim PUBLIC rts::core EnTT::EnTT)
rts_set_warnings(rts_sim)
