cmake_minimum_required(VERSION 3.20)
project(pomo VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDBUSCPP REQUIRED IMPORTED_TARGET sdbus-c++>=2.0)

add_compile_options(-Wall -Wextra -Wpedantic)
add_compile_definitions(POMO_VERSION="${PROJECT_VERSION}")

add_library(pomo_common STATIC
  src/common/util.cpp
  src/common/config.cpp
  src/common/stats.cpp
)
target_include_directories(pomo_common PUBLIC src/common)

add_executable(pomod
  src/daemon/main.cpp
  src/daemon/daemon.cpp
  src/daemon/pomodoro.cpp
  src/daemon/effects.cpp
  src/daemon/notifier.cpp
  src/daemon/tray.cpp
  src/daemon/icon.cpp
)
target_link_libraries(pomod PRIVATE pomo_common PkgConfig::SDBUSCPP)

add_executable(pomo src/cli/main.cpp)
target_link_libraries(pomo PRIVATE pomo_common)

install(TARGETS pomod pomo RUNTIME DESTINATION bin)
install(DIRECTORY contrib/ DESTINATION share/pomo/contrib)
