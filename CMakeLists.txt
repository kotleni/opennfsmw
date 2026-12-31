# SPDX-License-Identifier: GPL-2.0-only
cmake_minimum_required(VERSION 3.25)
project(opennfsmw VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

find_package(SDL3 REQUIRED)
find_package(OpenGL REQUIRED)

# Vendored single-header libraries (pinned; see docs/BUILD.md).
add_library(stb_truetype INTERFACE)
target_include_directories(stb_truetype SYSTEM INTERFACE ${CMAKE_SOURCE_DIR}/thirdparty/stb)

add_library(miniaudio INTERFACE)
target_include_directories(miniaudio SYSTEM INTERFACE ${CMAKE_SOURCE_DIR}/thirdparty/miniaudio)

include(cmake/imgui.cmake)

foreach(mod core platform fs render audio net game debugui assets app)
  add_subdirectory(code/${mod})
endforeach()

add_subdirectory(tools)
