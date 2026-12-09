# CanalGuard QNX gateway
#
#   make host-test   build and run the unit tests on this machine with gcc
#   make qnx         cross-compile everything for QNX 8.0 x86_64 with qcc (load qnxsdp-env first)

CFLAGS_COMMON := -std=gnu11 -O2 -Wall -Wextra -Werror -I../proto -Isrc
CORE_SRCS     := src/alert_logic.c src/forecast.c src/gateway_core.c src/latency.c src/status_json.c
TEST_SRCS     := test/test_main.c test/test_proto.c test/test_alert.c test/test_forecast.c \
                 test/test_core.c test/test_latency.c test/test_ring.c test/test_status.c $(CORE_SRCS)
DEPS          := $(wildcard src/*.h) $(wildcard test/*.h) ../proto/canalguard_proto.h

HOST_CC   ?= gcc
HOST_LIBS := -lm -lpthread
ifeq ($(OS),Windows_NT)
  EXE       := .exe
  HOST_DEFS := -D__USE_MINGW_ANSI_STDIO=1
endif

# On QNX, pthreads are part of libc; sockets are in libsocket.
QNX_CC      ?= qcc
QNX_VARIANT ?= gcc_ntox86_64
QNX_OUT     := build/qnx-x86_64
QNX_CFLAGS  := -V$(QNX_VARIANT) $(CFLAGS_COMMON)
QNX_BINS    := $(QNX_OUT)/cg_tests $(QNX_OUT)/canalguardd $(QNX_OUT)/cg-sim $(QNX_OUT)/cg-hog \
               $(QNX_OUT)/cg-cloud

.PHONY: host-test qnx clean

host-test: build/host/cg_tests$(EXE)
	build/host/cg_tests$(EXE)

build/host/cg_tests$(EXE): $(TEST_SRCS) $(DEPS)
	@mkdir -p $(@D)
	$(HOST_CC) $(CFLAGS_COMMON) $(HOST_DEFS) -o $@ $(TEST_SRCS) $(HOST_LIBS)

qnx: $(QNX_BINS)

$(QNX_OUT)/cg_tests: $(TEST_SRCS) $(DEPS)
	@mkdir -p $(@D)
	$(QNX_CC) $(QNX_CFLAGS) -o $@ $(TEST_SRCS) -lm

$(QNX_OUT)/canalguardd: src/canalguardd.c src/resmgr.c $(CORE_SRCS) $(DEPS)
	@mkdir -p $(@D)
	$(QNX_CC) $(QNX_CFLAGS) -o $@ src/canalguardd.c src/resmgr.c $(CORE_SRCS) -lsocket -lm

$(QNX_OUT)/cg-sim: src/cg_sim.c src/alert_logic.c $(DEPS)
	@mkdir -p $(@D)
	$(QNX_CC) $(QNX_CFLAGS) -o $@ src/cg_sim.c src/alert_logic.c -lsocket -lm

$(QNX_OUT)/cg-hog: src/cg_hog.c
	@mkdir -p $(@D)
	$(QNX_CC) $(QNX_CFLAGS) -o $@ src/cg_hog.c

# libcurl, OpenSSL and zlib come with QNX SDP 8.0 (and are in the target image).
$(QNX_OUT)/cg-cloud: src/cg_cloud.c src/gateway_core.c src/alert_logic.c src/forecast.c $(DEPS)
	@mkdir -p $(@D)
	$(QNX_CC) $(QNX_CFLAGS) -o $@ src/cg_cloud.c src/gateway_core.c src/alert_logic.c src/forecast.c -lcurl -lm

clean:
	rm -rf build
