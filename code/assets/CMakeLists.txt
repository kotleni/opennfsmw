# SPDX-License-Identifier: GPL-2.0-only
add_library(assets STATIC src/geometry.cpp src/texture_info.cpp src/texture.cpp src/track_height.cpp src/scenery.cpp src/vpak.cpp src/collision.cpp src/collision_resolve.cpp src/vlt_hash.cpp src/frontend.cpp src/frontend_vehicles.cpp src/frontend_multi.cpp src/music_tracks.cpp src/audio_decode.cpp)
target_include_directories(assets PUBLIC include)
target_link_libraries(assets PUBLIC core fs)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(assets PRIVATE -Wall -Wextra)
endif()
