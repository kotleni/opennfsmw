# SPDX-License-Identifier: GPL-2.0-only
add_library(game STATIC src/game.cpp src/vehicle.cpp)
target_include_directories(game PUBLIC include)
target_link_libraries(game PUBLIC fs core)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(game PRIVATE -Wall -Wextra)
endif()
