# SPDX-License-Identifier: GPL-2.0-only
# Builds vendored Dear ImGui (thirdparty/imgui) with SDL3 + OpenGL3 backends.
# Upstream ships no CMakeLists, so the source list lives here.
add_library(imgui STATIC
  ${CMAKE_SOURCE_DIR}/thirdparty/imgui/imgui.cpp
  ${CMAKE_SOURCE_DIR}/thirdparty/imgui/imgui_draw.cpp
  ${CMAKE_SOURCE_DIR}/thirdparty/imgui/imgui_tables.cpp
  ${CMAKE_SOURCE_DIR}/thirdparty/imgui/imgui_widgets.cpp
  ${CMAKE_SOURCE_DIR}/thirdparty/imgui/imgui_demo.cpp
  ${CMAKE_SOURCE_DIR}/thirdparty/imgui/backends/imgui_impl_sdl3.cpp
  ${CMAKE_SOURCE_DIR}/thirdparty/imgui/backends/imgui_impl_opengl3.cpp
)
target_include_directories(imgui SYSTEM PUBLIC
  ${CMAKE_SOURCE_DIR}/thirdparty/imgui
  ${CMAKE_SOURCE_DIR}/thirdparty/imgui/backends
)
target_link_libraries(imgui PUBLIC SDL3::SDL3 OpenGL::GL)
