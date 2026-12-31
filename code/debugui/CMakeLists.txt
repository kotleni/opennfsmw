# SPDX-License-Identifier: GPL-2.0-only
add_library(debugui STATIC imgui/debug_ui_imgui.cpp)
target_include_directories(debugui PUBLIC include)
target_link_libraries(debugui PUBLIC platform core PRIVATE imgui)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(debugui PRIVATE -Wall -Wextra)
endif()
