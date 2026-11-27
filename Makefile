# SPDX-License-Identifier: MIT
#
#   make            build and run the unit tests
#   make sim        build and run the scenario simulator
#   make clean
#
# Works with GNU make on Linux/macOS and mingw32-make on Windows.

ifeq ($(origin CC),default)
  CC := gcc
endif
CSTD    := -std=c99
WARN    := -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion \
           -Wstrict-prototypes -Wmissing-prototypes -Werror
CFLAGS  += $(CSTD) $(WARN) -O2 -g -Iinclude

BUILD   := build
LIB_SRC := $(wildcard src/*.c)
TST_SRC := $(wildcard tests/*.c)

ifeq ($(OS),Windows_NT)
  EXE := .exe
endif

TEST_BIN := $(BUILD)/unit_tests$(EXE)
SIM_BIN  := $(BUILD)/power_hub_sim$(EXE)

# mingw32-make falls back to cmd.exe when no sh.exe is on PATH; cmd has no
# `mkdir -p` (it would create a directory literally named "-p") or `rm -rf`.
# cmd does not expand $PATH, which tells the two shells apart.
ifeq ($(shell echo $$PATH),$$PATH)
  MKDIR_BUILD := if not exist $(BUILD) mkdir $(BUILD)
  RM_BUILD    := if exist $(BUILD) rmdir /s /q $(BUILD)
  RUN          = $(subst /,\,$(1))
else
  MKDIR_BUILD := mkdir -p $(BUILD)
  RM_BUILD    := rm -rf $(BUILD)
  RUN          = ./$(1)
endif

.PHONY: all test sim clean

all: test

$(BUILD):
	$(MKDIR_BUILD)

$(TEST_BIN): $(LIB_SRC) $(TST_SRC) | $(BUILD)
	$(CC) $(CFLAGS) -Itests -Wno-missing-prototypes $^ -o $@

$(SIM_BIN): $(LIB_SRC) sim/sim_main.c | $(BUILD)
	$(CC) $(CFLAGS) $^ -o $@

test: $(TEST_BIN)
	$(call RUN,$(TEST_BIN))

sim: $(SIM_BIN)
	$(call RUN,$(SIM_BIN))

clean:
	$(RM_BUILD)
