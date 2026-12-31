# SPDX-License-Identifier: GPL-2.0-only
add_library(audio STATIC miniaudio/audio_miniaudio.cpp)
target_include_directories(audio PUBLIC include)
target_link_libraries(audio PUBLIC core PRIVATE miniaudio)
find_package(Threads REQUIRED)
target_link_libraries(audio PRIVATE Threads::Threads)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(audio PRIVATE -Wall -Wextra)
endif()
