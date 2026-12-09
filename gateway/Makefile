# CanalGuard QNX gateway
#
#   make host-test   build and run the unit tests on this machine with gcc
#   make qnx         cross-compile for QNX 8.0 x86_64 with qcc (load qnxsdp-env first)

CFLAGS_COMMON := -std=gnu11 -O2 -Wall -Wextra -Werror -I../proto -Isrc
TEST_SRCS     := test/test_main.c test/test_proto.c test/test_alert.c src/alert_logic.c
DEPS          := $(wildcard src/*.h) $(wildcard test/*.h) ../proto/canalguard_proto.h

HOST_CC ?= gcc
ifeq ($(OS),Windows_NT)
  EXE       := .exe
  HOST_DEFS := -D__USE_MINGW_ANSI_STDIO=1
endif

QNX_CC      ?= qcc
QNX_VARIANT ?= gcc_ntox86_64
QNX_OUT     := build/qnx-x86_64

.PHONY: host-test qnx clean

host-test: build/host/cg_tests$(EXE)
	build/host/cg_tests$(EXE)

build/host/cg_tests$(EXE): $(TEST_SRCS) $(DEPS)
	@mkdir -p $(@D)
	$(HOST_CC) $(CFLAGS_COMMON) $(HOST_DEFS) -o $@ $(TEST_SRCS) -lm

qnx: $(QNX_OUT)/cg_tests

$(QNX_OUT)/cg_tests: $(TEST_SRCS) $(DEPS)
	@mkdir -p $(@D)
	$(QNX_CC) -V$(QNX_VARIANT) $(CFLAGS_COMMON) -o $@ $(TEST_SRCS) -lm

clean:
	rm -rf build
