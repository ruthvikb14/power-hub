# SPDX-License-Identifier: MIT
#
# Zephyr / nRF Connect SDK application that links the portable core.
#   west build -b <your_board> port/zephyr
# You must provide a board.c implementing board.h for your hardware.

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(power_hub)

set(CORE ${CMAKE_CURRENT_SOURCE_DIR}/../..)
file(GLOB CORE_SOURCES ${CORE}/src/*.c)
list(FILTER CORE_SOURCES EXCLUDE REGEX ".*/kv_mem\\.c$")

target_sources(app PRIVATE
  ${CORE_SOURCES}
  app_main.c
  bus_i2c.c
  kv_nvs.c
  pulse_counter_nrfx.c
  board.c
)
target_include_directories(app PRIVATE ${CORE}/include .)
