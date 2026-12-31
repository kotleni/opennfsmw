# SPDX-License-Identifier: GPL-2.0-only
add_executable(opennfsmw src/main.cpp src/app.cpp src/config.cpp)
target_include_directories(opennfsmw PRIVATE include)
target_link_libraries(opennfsmw PRIVATE core platform fs render audio net game debugui)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(opennfsmw PRIVATE -Wall -Wextra)
endif()
