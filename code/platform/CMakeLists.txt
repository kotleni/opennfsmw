# SPDX-License-Identifier: GPL-2.0-only
add_library(platform STATIC src/window_sdl.cpp)
target_include_directories(platform PUBLIC include)
target_link_libraries(platform PUBLIC core PRIVATE SDL3::SDL3)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(platform PRIVATE -Wall -Wextra)
endif()
