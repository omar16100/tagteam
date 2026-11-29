# tagteam Makefile. Compatible with GNU Make 3.81 (the macOS make).
#
#   make            build build/release/tagteam
#   make test       build and run the unit tests (release flags)
#   make debug      build with -O0 -g3 in build/debug
#   make asan       build and run the unit tests with ASan and UBSan
#   make clean      remove build/
#
# GNU Make 3.81 compares file times to the second. If a script changes a
# source file in the same second as a build, run "make clean" first.

CC      ?= cc
BUILD   ?= build/release
OPT     ?= -O2
HARDEN  ?= -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fPIE
SAN     ?=

UNAME := $(shell uname -s)
ifeq ($(UNAME),Darwin)
  PLATFORM_DEFS = -D_DARWIN_C_SOURCE
else
  PLATFORM_DEFS = -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE
endif

WARN    = -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror
INCS    = -Iinclude -Ivendor/cjson -Ivendor/tomlc17
CFLAGS_SRC    = -std=c11 $(OPT) $(WARN) $(HARDEN) $(SAN) $(PLATFORM_DEFS) $(INCS)
# Vendored code does not pass the strict warnings. Do not edit it.
CFLAGS_VENDOR = -std=c11 $(OPT) -w -fPIE $(SAN) $(PLATFORM_DEFS) $(INCS)
LDFLAGS += $(SAN)

SRC_LIB  = $(filter-out src/main.c,$(wildcard src/*.c src/adapters/*.c))
VENDOR   = vendor/cjson/cJSON.c vendor/tomlc17/tomlc17.c
TESTS    = $(wildcard tests/unit/*.c)
# Developer tools (ttfix). Not part of the tagteam binary.
TOOLS_LIB = $(filter-out tools/ttfix/main.c,$(wildcard tools/ttfix/*.c))

OBJ_LIB    = $(patsubst %.c,$(BUILD)/obj/%.o,$(SRC_LIB))
OBJ_VENDOR = $(patsubst %.c,$(BUILD)/obj/%.o,$(VENDOR))
OBJ_MAIN   = $(BUILD)/obj/src/main.o
OBJ_TESTS  = $(patsubst %.c,$(BUILD)/obj/%.o,$(TESTS))
OBJ_TOOLS  = $(patsubst %.c,$(BUILD)/obj/%.o,$(TOOLS_LIB))

BIN       = $(BUILD)/tagteam
TTFIX     = $(BUILD)/ttfix
UNIT_BIN  = $(BUILD)/unit-tests
# Fake agents for the tests. They speak the agent protocols, so the tests
# never call a real model.
FAKE_CLAUDE = $(BUILD)/fake-claude
FAKE_CODEX  = $(BUILD)/fake-codex

.PHONY: all tools test unit debug asan clean size

all: $(BIN)

tools: $(TTFIX)

$(BIN): $(OBJ_MAIN) $(OBJ_LIB) $(OBJ_VENDOR)
	$(CC) $(LDFLAGS) -o $@ $^

$(TTFIX): $(BUILD)/obj/tools/ttfix/main.o $(OBJ_TOOLS) $(OBJ_LIB) $(OBJ_VENDOR)
	$(CC) $(LDFLAGS) -o $@ $^

$(UNIT_BIN): $(OBJ_TESTS) $(OBJ_TOOLS) $(OBJ_LIB) $(OBJ_VENDOR)
	$(CC) $(LDFLAGS) -o $@ $^

$(FAKE_CLAUDE): $(BUILD)/obj/tests/fake-agents/fake_claude.o $(BUILD)/obj/vendor/cjson/cJSON.o
	$(CC) $(LDFLAGS) -o $@ $^

$(FAKE_CODEX): $(BUILD)/obj/tests/fake-agents/fake_codex.o $(BUILD)/obj/vendor/cjson/cJSON.o
	$(CC) $(LDFLAGS) -o $@ $^

$(BUILD)/obj/tools/%.o: tools/%.c $(wildcard include/tagteam/*.h) $(wildcard tools/ttfix/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_SRC) -c -o $@ $<

$(BUILD)/obj/vendor/%.o: vendor/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_VENDOR) -c -o $@ $<

$(BUILD)/obj/src/%.o: src/%.c $(wildcard include/tagteam/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_SRC) -c -o $@ $<

$(BUILD)/obj/tests/%.o: tests/%.c $(wildcard include/tagteam/*.h) tests/unit/t.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_SRC) -Itests/unit -c -o $@ $<

unit: $(UNIT_BIN) $(FAKE_CLAUDE) $(FAKE_CODEX)
	cd tests && TT_FAKE_CLAUDE=$(abspath $(FAKE_CLAUDE)) TT_FAKE_CODEX=$(abspath $(FAKE_CODEX)) ../$(UNIT_BIN)

test: unit

debug:
	$(MAKE) BUILD=build/debug OPT="-O0 -g3" HARDEN="-fPIE" all

asan:
	$(MAKE) BUILD=build/asan OPT="-O1 -g" HARDEN="-fPIE" SAN="-fsanitize=address,undefined -fno-omit-frame-pointer" unit

size: $(BIN)
	@ls -l $(BIN) | awk '{ printf "binary size: %d bytes (limit 2097152)\n", $$5 }'

clean:
	rm -rf build
