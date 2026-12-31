# SPDX-License-Identifier: GPL-2.0-only
add_executable(bigtool bigtool/main.cpp)
target_link_libraries(bigtool PRIVATE core fs)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(bigtool PRIVATE -Wall -Wextra)
endif()
