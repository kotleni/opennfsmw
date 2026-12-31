# SPDX-License-Identifier: GPL-2.0-only
add_library(render STATIC
  src/factory.cpp
  null/null_renderer.cpp
  gl/gl_renderer.cpp
  gl/gl_loader.cpp
)
target_include_directories(render PUBLIC include)
target_link_libraries(render PUBLIC core PRIVATE OpenGL::GL SDL3::SDL3)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(render PRIVATE -Wall -Wextra)
endif()
