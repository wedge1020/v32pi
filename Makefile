# v32pi: a bare-metal Vircon32 emulator. This Makefile builds the HOST side: the harness that runs the
# console logic with the software rasterizer on a PC, and the tests. (The Raspberry Pi kernel, built on
# Circle, will have its own Makefile under pi/.)
#
#   make            build bin/v32pi
#   make debug      build with -g and no optimization
#   make test       run the tests (tests/run_tests.sh)
#   make bench      time the rasterizer (float reference against the fast one) on worst-case scenes
#   make run CART=game.v32 FRAMES=900
#                   run a cartridge headless, dumping frames into out/ (see `bin/v32pi` usage)
#   make patch-check  check that patches/console-storage.patch applies to the ComputerSoftware tree
#   make version    stamp the version everywhere it appears: make version VERSION=YYYYMMDD-status
#   make archive    zip the sources (no build products) to ../v32pi-project-YYYYMMDD.zip
#   make clean
#
# Needs: a C++14 compiler, GNU make, patch, and a checkout of vircon32/ComputerSoftware, found in
#   CS=<dir> (default ../ComputerSoftware, then ../ComputerSoftware-main). It is never modified: the
#   console logic is copied into build/ and patched there. The BIOS compiled into the program is
#   BIOS=<file> (default: the StandardBios.v32 of that tree). GNU as's .incbin embeds it.
#
# Layout:  src/host/ harness  inc/ portable headers (the rasterizer)  patches/ changes to ConsoleLogic
#          tests/ docs/ design notes   build/ staged and compiled files   bin/ the finished tools

CXX      ?= g++
CXXFLAGS ?= -O2
PROJ     = v32pi
BUILD    = build
CS      ?= $(firstword $(wildcard ../ComputerSoftware ../ComputerSoftware-main))
# archive, version and clean only touch this project, so they do not need ComputerSoftware
NEEDCS  = $(filter-out archive version clean,$(MAKECMDGOALS))
ifeq ($(or $(CS),$(if $(MAKECMDGOALS),$(if $(NEEDCS),,x),)),)
$(error ComputerSoftware not found: set CS=/path/to/ComputerSoftware)
endif
BIOS    ?= $(CS)/DesktopEmulator/Data/Bios/StandardBios.v32
STAGE    = $(BUILD)/cs
CORE     = $(STAGE)/DesktopEmulator/ConsoleLogic
CORESRC  = $(notdir $(wildcard $(CS)/DesktopEmulator/ConsoleLogic/*.cpp))
COREOBJ  = $(addprefix $(BUILD)/core/,$(CORESRC:.cpp=.o))
override CXXFLAGS += -Wall -Wextra -Wno-unused-parameter -Wno-misleading-indentation -I$(STAGE)/DesktopEmulator -Iinc -Isrc/host
STD_CORE = -std=c++11
STD_HOST = -std=c++14 -pthread

all: bin/$(PROJ)

debug: override CXXFLAGS += -g -O0 -DDEBUG
debug: all

# ---- stage the console logic and apply the patch (patch -p0 from the ComputerSoftware root, like the v32io patches)
$(STAGE)/.patched: patches/console-storage.patch $(wildcard $(CS)/DesktopEmulator/ConsoleLogic/*) | $(BUILD)
	rm -rf $(STAGE)
	mkdir -p $(STAGE)/DesktopEmulator
	cp -R $(CS)/DesktopEmulator/ConsoleLogic $(STAGE)/DesktopEmulator/ConsoleLogic
	cp -R $(CS)/VirconDefinitions $(STAGE)/VirconDefinitions
	cd $(STAGE) && patch -s -p0 < $(CURDIR)/patches/console-storage.patch
	@touch $@

$(BUILD):
	@mkdir -p $(BUILD)

$(BUILD)/core/%.o: $(STAGE)/.patched
	@mkdir -p $(BUILD)/core
	$(CXX) $(STD_CORE) $(CXXFLAGS) -Wno-sign-compare -c -o $@ $(CORE)/$*.cpp

$(BUILD)/main.o: src/host/main.cpp $(wildcard inc/*) $(wildcard src/host/*.hpp) $(STAGE)/.patched $(BIOS)
	$(CXX) $(STD_HOST) $(CXXFLAGS) -DEMBED_BIOS='"$(abspath $(BIOS))"' -c -o $@ $<

bin/$(PROJ): $(BUILD)/main.o $(COREOBJ)
	@mkdir -p bin
	$(CXX) -pthread $(LDFLAGS) -o $@ $^

# ---- tests
bin/raster_test: tests/raster_test.cpp inc/v32raster.hpp $(COREOBJ)
	@mkdir -p bin
	$(CXX) $(STD_HOST) $(CXXFLAGS) -o $@ $< $(COREOBJ)

bin/storage_test: tests/storage_test.cpp src/host/storage_file.hpp $(COREOBJ)
	@mkdir -p bin
	$(CXX) $(STD_HOST) $(CXXFLAGS) -o $@ $< $(COREOBJ)

bin/raster_diff_test: tests/raster_diff_test.cpp inc/v32raster.hpp tests/ref_raster.hpp $(COREOBJ)
	@mkdir -p bin
	$(CXX) $(STD_HOST) $(CXXFLAGS) -I tests -o $@ $< $(COREOBJ)

bin/band_test: tests/band_test.cpp inc/v32raster.hpp inc/v32frame.hpp $(COREOBJ)
	@mkdir -p bin
	$(CXX) $(STD_HOST) $(CXXFLAGS) -pthread -o $@ $< $(COREOBJ)

bin/input_test: tests/input_test.cpp inc/v32input.hpp
	@mkdir -p bin
	$(CXX) $(STD_HOST) $(CXXFLAGS) -o $@ $<

bin/bench: tests/bench.cpp inc/v32raster.hpp inc/v32frame.hpp tests/ref_raster.hpp $(COREOBJ)
	@mkdir -p bin
	$(CXX) $(STD_HOST) $(CXXFLAGS) -I tests -o $@ $< $(COREOBJ)

bench: bin/bench
	@bin/bench

test: all bin/raster_test bin/raster_diff_test bin/storage_test bin/band_test bin/input_test
	@sh tests/run_tests.sh bin

run: all
	@mkdir -p out
	bin/$(PROJ) $(if $(CART),--cart $(CART)) --frames $(or $(FRAMES),600) --out out $(RUNFLAGS)

patch-check: | $(BUILD)
	@rm -rf $(BUILD)/pc && mkdir -p $(BUILD)/pc/DesktopEmulator && cp -R $(CS)/DesktopEmulator/ConsoleLogic $(BUILD)/pc/DesktopEmulator/
	@cd $(BUILD)/pc && patch -p0 --dry-run < $(CURDIR)/patches/console-storage.patch >/dev/null && echo "patch applies to $(CS)"

# ---- version: inc/v32pi.h is the single source
V ?= $(VERSION)
version:
	@if [ -n "$(V)" ]; then \
	  sed -i.bak 's/^#define V32PI_VERSION .*/#define V32PI_VERSION "$(V)"/' inc/v32pi.h && rm -f inc/v32pi.h.bak; \
	fi
	@v=$$(sed -n 's/^#define V32PI_VERSION "\(.*\)"/\1/p' inc/v32pi.h); \
	sed -i.bak "s/^\(set(V32PI_VERSION \)\"[^\"]*\"/\1\"$$v\"/" CMakeLists.txt && rm -f CMakeLists.txt.bak; \
	sed -i.bak "s/^\(\*\*Version:\*\* \).*/\1$$v/" README.md && rm -f README.md.bak; \
	echo "version $$v"

# no '#' or backslashes inside $(shell): make 3.81 (macOS) takes the '#' for a comment
ARCHDATE = $(shell grep 'V32PI_VERSION "' inc/v32pi.h | cut -d'"' -f2 | cut -c1-8)
ARCHIVE ?= ../$(PROJ)-project-$(ARCHDATE).zip
archive:
	@rm -f $(ARCHIVE)
	zip -qr $(ARCHIVE) . -x 'bin/*' 'build/*' 'build-cmake/*' 'out/*' '*.zip' '.git/*'
	@echo "wrote $(ARCHIVE)"

# ---- bare metal: install into circle-stdlib and build there:  make pi CIRCLE_STDLIB=~/circle-stdlib [CART=game.v32]
pi:
	@test -n "$(CIRCLE_STDLIB)" || { echo "set CIRCLE_STDLIB=/path/to/circle-stdlib"; exit 1; }
	sh pi/install.sh $(CIRCLE_STDLIB) $(CS) $(BIOS) $(CART)
	$(MAKE) -C $(CIRCLE_STDLIB)/samples/v32pi

clean:
	rm -rf $(BUILD) bin out

.PHONY: all debug test bench run patch-check version archive pi clean
