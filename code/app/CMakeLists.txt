# SPDX-License-Identifier: GPL-2.0-only
add_executable(opennfsmw src/main.cpp src/app.cpp src/config.cpp src/viewer.cpp src/car_textures.cpp src/light_materials.cpp src/screenshot.cpp src/drive.cpp src/drive_fx.cpp src/drive_hud.cpp src/race.cpp src/race_data.cpp src/race_traffic.cpp src/frontend.cpp src/frontend_build.cpp src/frontend_overlay.cpp src/frontend_backdrop.cpp src/frontend_backdrop_car.cpp src/frontend_vm.cpp src/profile.cpp src/career.cpp)
target_include_directories(opennfsmw PRIVATE include)
target_link_libraries(opennfsmw PRIVATE core platform fs render audio net game debugui assets stb_truetype)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(opennfsmw PRIVATE -Wall -Wextra)
endif()
