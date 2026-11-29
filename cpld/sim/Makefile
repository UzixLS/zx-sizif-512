.DEFAULT_GOAL := all

VERILATOR ?= verilator
PYTHON ?= python3
JOBS ?= 4
LTO ?= 1
TRACE ?= 0

ifeq ($(LTO),1)
LTO_CFLAGS := -flto
LTO_LDFLAGS := -flto=$(JOBS)
else ifneq ($(LTO),0)
$(error LTO must be 0 or 1)
endif
ifeq ($(TRACE),1)
BUILD_KIND := vcd
TRACE_FLAGS := --trace-vcd
else ifeq ($(TRACE),0)
BUILD_KIND := release
else
$(error TRACE must be 0 or 1)
endif

SDL_CFLAGS = $(shell pkg-config --cflags sdl3)
SDL_LIBS = $(shell pkg-config --libs-only-L --libs-only-l sdl3)
EXEEXT := $(if $(filter Windows_NT,$(OS)),.exe,)
BUILD_DIR := obj_dir/$(BUILD_KIND)-lto$(LTO)
EXECUTABLE := $(BUILD_DIR)/Vsizif$(EXEEXT)

CPU_RTL := $(wildcard ../vendor/z80-silicon-rtl/rtl/*.v)
RTL := ../rtl/common.sv sizif.sv cpu.v ../rtl/top.sv \
       $(filter-out ../rtl/common.sv ../rtl/top.sv,$(wildcard ../rtl/*.sv)) \
       $(wildcard ../rtl/*.v) \
       $(CPU_RTL)
RTL_HEADERS := $(wildcard ../rtl/*.vh *.vh)
VFLAGS := --top-module sizif --timescale 1ps/1ps --pins-inout-enables \
          -I../rtl -DREV_E -Wno-fatal \
          -Wno-WIDTHTRUNC -Wno-WIDTHEXPAND -Wno-PINMISSING
MODEL_FLAGS := -O3 -fno-ico-change-detect --threads 1 $(TRACE_FLAGS)
CPP := main.cpp machine.cpp frontend.cpp timing.cpp memory.cpp peripherals.cpp sdcard.cpp audio.cpp
HEADERS := $(wildcard *.h)

SIM_CXXFLAGS = -std=c++17 -DVL_TIME_CONTEXT $(SDL_CFLAGS) $(CPPFLAGS) $(CXXFLAGS) $(LTO_CFLAGS)
SIM_LDFLAGS = $(SDL_LIBS) $(LDFLAGS) $(LTO_LDFLAGS)

.PHONY: all build clean run lint test system-test frontend-test model-test \
        build-vcd run-vcd test-vcd cpu-bus-test
all: build

build: $(EXECUTABLE)

clean:
	rm -rf obj_dir

$(BUILD_DIR):
	mkdir -p "$@"

# Pass user flags via Verilator so its generated Makefile can add its own flags.
$(EXECUTABLE): private override MAKEOVERRIDES =
$(EXECUTABLE): $(RTL) $(RTL_HEADERS) $(CPP) $(HEADERS) Makefile | $(BUILD_DIR)
	@test "$(JOBS)" -gt 0 || { echo "JOBS must be a positive integer" >&2; exit 1; }
	+CPPFLAGS= CXXFLAGS= LDFLAGS= $(VERILATOR) --cc --exe --build -j $(JOBS) $(VFLAGS) $(MODEL_FLAGS) \
		-MAKEFLAGS "CXX='$(CXX)' LINK='$(CXX)' OPT_FAST=-O3 OPT_GLOBAL=-O3" \
		-CFLAGS "$(SIM_CXXFLAGS)" \
		-LDFLAGS "$(SIM_LDFLAGS)" --Mdir $(BUILD_DIR) $(RTL) $(CPP)

run: build
	./$(EXECUTABLE) $(ARGS)

build-vcd run-vcd test-vcd:
	+$(MAKE) TRACE=1 $(patsubst %-vcd,%,$@)

cpu-bus-test:
	mkdir -p obj_dir
	iverilog -g2012 -s cpu_bus_tb -o obj_dir/cpu_bus_tb cpu_bus_tb.sv cpu.v $(CPU_RTL)
	vvp obj_dir/cpu_bus_tb

lint:
	$(VERILATOR) --lint-only $(VFLAGS) $(RTL)

$(BUILD_DIR)/frontend_test$(EXEEXT): frontend_test.cpp frontend.cpp frontend.h peripherals.h timing.h Makefile | $(BUILD_DIR)
	$(CXX) $(SIM_CXXFLAGS) -Wall -Wextra -Werror \
		frontend_test.cpp frontend.cpp $(SIM_LDFLAGS) -o $@

frontend-test: $(BUILD_DIR)/frontend_test$(EXEEXT)
	./$<

$(BUILD_DIR)/model_test$(EXEEXT): model_test.cpp timing.cpp memory.cpp peripherals.cpp sdcard.cpp audio.cpp $(HEADERS) Makefile | $(BUILD_DIR)
	$(CXX) $(SIM_CXXFLAGS) -O2 -Wall -Wextra -Werror \
		model_test.cpp timing.cpp memory.cpp peripherals.cpp sdcard.cpp audio.cpp $(SIM_LDFLAGS) -o $@

model-test: $(BUILD_DIR)/model_test$(EXEEXT)
	./$<

test: build frontend-test model-test
	$(PYTHON) tests.py --exe "$(EXECUTABLE)"

system-test: build
	$(PYTHON) tests.py --exe "$(EXECUTABLE)" --system
