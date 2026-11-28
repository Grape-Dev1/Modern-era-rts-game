add_library(rts_platform
    src/window.cpp
)
add_library(rts::platform ALIAS rts_platform)
target_include_directories(rts_platform PUBLIC include)
target_link_libraries(rts_platform PUBLIC rts::core PRIVATE SDL3::SDL3)
rts_set_warnings(rts_platform)
