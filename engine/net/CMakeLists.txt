# Multiplayer: lockstep turn exchange on top of a small transport interface. Transports are
# Valve's GameNetworkingSockets (real UDP, with fake lag and loss for tests) and an in-memory
# loopback for unit tests.
# A static GameNetworkingSockets needs its own dependencies found first (vcpkg's package does
# this itself; a hand-built one may not).
find_package(Threads REQUIRED)
find_package(OpenSSL QUIET)
find_package(Protobuf QUIET)
find_package(GameNetworkingSockets CONFIG REQUIRED)

add_library(rts_net
    src/protocol.cpp
    src/session.cpp
    src/loopback.cpp
    src/gns_transport.cpp
    src/report.cpp
)
add_library(rts::net ALIAS rts_net)
target_include_directories(rts_net PUBLIC include)
target_link_libraries(rts_net PUBLIC rts::sim)
if(TARGET GameNetworkingSockets::GameNetworkingSockets_s)
    target_link_libraries(rts_net PRIVATE GameNetworkingSockets::GameNetworkingSockets_s)
elseif(TARGET GameNetworkingSockets::static)
    target_link_libraries(rts_net PRIVATE GameNetworkingSockets::static)
elseif(TARGET GameNetworkingSockets::shared)
    target_link_libraries(rts_net PRIVATE GameNetworkingSockets::shared)
else()
    target_link_libraries(rts_net PRIVATE GameNetworkingSockets::GameNetworkingSockets)
endif()
rts_set_warnings(rts_net)
