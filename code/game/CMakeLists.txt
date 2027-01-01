# SPDX-License-Identifier: GPL-2.0-only
add_library(game STATIC src/game.cpp src/vehicle.cpp src/vehicle_tires.cpp src/vehicle_setup.cpp
                      src/vehicle_suspension.cpp)
target_include_directories(game PUBLIC include)
target_link_libraries(game PUBLIC fs core)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(game PRIVATE -Wall -Wextra)
endif()
add_executable(manoeuvre_test tests/manoeuvre_test.cpp)
target_link_libraries(manoeuvre_test PRIVATE game assets fs core)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(manoeuvre_test PRIVATE -Wall -Wextra)
endif()
