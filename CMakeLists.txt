# SPDX-License-Identifier: MIT
#
# Host build (Linux / macOS / Windows):
#   cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure
#
# The Zephyr target build lives in port/zephyr/.

cmake_minimum_required(VERSION 3.16)
project(power_hub_firmware C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(PH_SANITIZE "Build with ASan/UBSan (gcc/clang)" OFF)

file(GLOB PH_CORE_SOURCES CONFIGURE_DEPENDS src/*.c)
add_library(ph_core STATIC ${PH_CORE_SOURCES})
target_include_directories(ph_core PUBLIC include)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(ph_core PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion
    -Wstrict-prototypes -Wmissing-prototypes -Werror)
  if(PH_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
    target_compile_options(ph_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  endif()
endif()

file(GLOB PH_TEST_SOURCES CONFIGURE_DEPENDS tests/*.c)
add_executable(unit_tests ${PH_TEST_SOURCES})
target_include_directories(unit_tests PRIVATE tests)
target_link_libraries(unit_tests PRIVATE ph_core)
if(PH_SANITIZE)
  target_link_options(unit_tests PRIVATE -fsanitize=address,undefined)
endif()

add_executable(power_hub_sim sim/sim_main.c)
target_link_libraries(power_hub_sim PRIVATE ph_core)
if(PH_SANITIZE)
  target_link_options(power_hub_sim PRIVATE -fsanitize=address,undefined)
endif()

enable_testing()
add_test(NAME unit_tests COMMAND unit_tests)
add_test(NAME scenario_sim COMMAND power_hub_sim)
