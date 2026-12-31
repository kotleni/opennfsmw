# SPDX-License-Identifier: GPL-2.0-only
add_library(fs STATIC
  loose/loose_file_system.cpp
  jdlz/jdlz.cpp
  archive/archive.cpp
  archive/chunk_archive.cpp
  archive/big_archive.cpp
  archive/archive_fs.cpp
)
target_include_directories(fs PUBLIC include)
target_link_libraries(fs PUBLIC core)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(fs PRIVATE -Wall -Wextra)
endif()
